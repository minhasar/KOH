package com.koh.myapplication

import android.animation.ObjectAnimator
import android.animation.PropertyValuesHolder
import android.animation.ValueAnimator
import android.app.AlertDialog
import android.app.backup.BackupManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.content.Intent
import android.media.AudioAttributes
import android.media.MediaPlayer
import android.media.SoundPool
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.InputFilter
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowManager
import android.view.WindowInsetsController
import android.view.animation.AccelerateDecelerateInterpolator
import android.view.animation.LinearInterpolator
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.annotation.Keep
import androidx.core.content.edit
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import com.google.androidgamesdk.GameActivity

class MainActivity : GameActivity() {
    companion object {
        init {
            System.loadLibrary("myapplication")
        }
    }

    /**
     * 2026-09-09: the one Kotlin -> native JNI call in this app (everything
     * else goes the other direction -- see e.g. openSettings() below, called
     * FROM native code). Implemented in main.cpp
     * (Java_com_koh_myapplication_MainActivity_nativeRequestFactoryReset) as
     * just setting an atomic flag; the actual reset happens on the native
     * game thread on its next loop iteration, never directly on this (UI)
     * thread, since gGame there isn't otherwise touched from any thread but
     * its own. See showSettingsOverlay()'s Factory Reset button for the
     * confirmation flow that calls this.
     */
    private external fun nativeRequestFactoryReset()

    /*!
     * 2026-09-27: polled from showHeroNameLabel()'s King-portrait badge on a
     * timer (see kingMoodPollRunnable below) to decide whether to show the
     * happy or sad King face. Implemented in main.cpp as a plain read of an
     * atomic kept current on the native game thread
     * (GameLogic::hasNearbyThreat()/isFoodShortage(), snapshotted once per
     * loop iteration) -- never touches game state directly from this (UI)
     * thread, same reasoning as nativeRequestFactoryReset() above.
     */
    private external fun nativeIsKingSad(): Boolean

    /*!
     * 2026-09-27: called once, the moment the player taps the King's
     * portrait badge (see showKingInfoPopup() below) -- returns a snapshot
     * multi-line report of the kingdom's stats (farmers, army + its health,
     * wealth, level progress, lifetime kills, palace level, wonders built,
     * time played), formatted entirely in native code
     * (GameLogic::getKingdomStatsSummary()) and just copied out of a
     * mutex-guarded snapshot here -- same "never touch game state directly
     * from the UI thread" rule as nativeIsKingSad() above.
     */
    private external fun nativeGetKingdomStats(): String

    /*!
     * 2026-09-27: per the user's request -- called alongside
     * nativeGetKingdomStats() when the King-info popup opens, to find out
     * whether the King is sad specifically because of a nearby attack (as
     * opposed to a food shortage, or not sad at all) and if so, what to say
     * and where. Returns one delimited string, "hasThreat|description|x|y"
     * (see main.cpp's doc comment on the native side for why it's packed
     * this way rather than four separate calls) -- see
     * parseThreatInfo() below for the Kotlin-side unpacking.
     */
    private external fun nativeGetThreatInfo(): String

    /*!
     * 2026-09-27: called from the King-info popup's "Locate" button (see
     * showKingInfoPopup() below), passing straight through the x/y this
     * Activity already got from nativeGetThreatInfo() when the popup
     * opened. Just hands the position to the native game thread, which owns
     * the camera -- never touches it directly from this (UI) thread, same
     * rule as every other native* call here.
     */
    private external fun nativeFocusCameraOnThreat(x: Float, y: Float)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Let the native game surface draw edge-to-edge, underneath the
        // (hidden) system bars, instead of being padded/offset by them.
        WindowCompat.setDecorFitsSystemWindows(window, false)
        hideSystemUi()
        showSplashScreen()
        initSoundPool()
        // 2026-10-17: keep the screen on while the game is in the foreground
        // -- a kingdom builder involves a lot of watching villagers work, and
        // the phone dimming and locking mid-game was annoying. The flag only
        // applies while this window is visible.
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setupBackButton()
    }

    // --- Back button (2026-10-17) -------------------------------------------
    //
    // Before this, Back did nothing useful: with a panel open it didn't close
    // it. Now, in order: close the topmost Settings/Achievements overlay;
    // otherwise close the game's own in-world panel (Market, Build, Army,
    // unit info, a pending building placement -- see main.cpp's
    // gNativePopupOpen); otherwise ask before leaving the game. Uses
    // OnBackPressedDispatcher, which also covers Android's predictive-back
    // gesture; main.cpp's key_event_filter_func() makes sure the Back key
    // reaches here instead of being swallowed by native code.

    private external fun nativeIsAnyGamePopupOpen(): Boolean
    private external fun nativeCloseGamePopups()

    /** Tag on overlays (Settings, Achievements) that Back should close. */
    private val kClosableOverlayTag = "koh_closable_overlay"

    /**
     * 2026-10-17: public privacy-policy page, linked from Settings (Google
     * Play requires the link both in the app and on the store listing). If
     * the policy is ever hosted somewhere else, change it here and in Play
     * Console's "Privacy policy" field.
     */
    private val kPrivacyPolicyUrl = "https://minhasar.github.io/koh-privacy/"

    private fun setupBackButton() {
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                val root = findViewById<ViewGroup>(android.R.id.content)
                for (i in root.childCount - 1 downTo 0) {
                    val child = root.getChildAt(i)
                    if (child.tag == kClosableOverlayTag) {
                        root.removeView(child)
                        if (achievementsOverlay === child) achievementsOverlay = null
                        return
                    }
                }
                val gamePopupOpen = try {
                    nativeIsAnyGamePopupOpen()
                } catch (e: Exception) {
                    false // native side not ready yet
                }
                if (gamePopupOpen) {
                    try {
                        nativeCloseGamePopups()
                    } catch (e: Exception) {
                        // native side not ready -- nothing to close
                    }
                    return
                }
                AlertDialog.Builder(this@MainActivity)
                    .setTitle("Leave the kingdom?")
                    .setMessage("Your progress is saved. Your kingdom will be waiting for you.")
                    .setPositiveButton("Leave") { dialog, _ ->
                        dialog.dismiss()
                        finish()
                    }
                    .setNegativeButton("Stay", null)
                    .show()
            }
        })
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            hideSystemUi()
        }
    }

    // --- Background music -------------------------------------------------
    //
    // The native renderer has no audio pipeline (OpenSL ES/Oboe were never
    // wired in), so this plays res/raw/background_music.mp3 -- copied in
    // from the Music folder the user pointed at -- with a plain looping
    // MediaPlayer up here in Kotlin instead. It's created lazily on first
    // resume (not in onCreate) and paused/resumed alongside the activity so
    // it never keeps playing after the user has left the app, and is
    // released in onDestroy so it doesn't leak across activity recreation
    // (e.g. a config change).
    private var backgroundMusicPlayer: MediaPlayer? = null

    // The volume level (0f..1f) the in-game top-corner Volume button was
    // last set to, persisted in SharedPreferences so it survives the app
    // being closed and relaunched -- not just paused/resumed. Native code
    // reads/writes this through getMusicVolume()/setMusicVolume() below,
    // via JNI (see Renderer::queryMusicVolumeNative/setMusicVolumeNative in
    // Renderer.cpp); there's no UI for it up here in Kotlin at all.
    private val musicPrefs by lazy { getSharedPreferences("koh_prefs", MODE_PRIVATE) }
    private val KEY_MUSIC_VOLUME = "music_volume"

    // --- In-game messages toggle -----------------------------------------
    //
    // 2026-09-11: per the user's request for an enable/disable option in
    // Settings. Lives in the same "koh_prefs" store as the music volume/hero
    // name above, entirely up here in Kotlin -- native code has no idea this
    // preference exists, it just keeps calling showGameMessage() exactly as
    // before (see that function's own doc comment) for every event it wants
    // shown; this is purely a display-time gate on the Kotlin side, so a
    // toggle flip takes effect immediately without any native/JNI plumbing.
    private val KEY_MESSAGES_ENABLED = "messages_enabled"

    private fun getMessagesEnabled(): Boolean = musicPrefs.getBoolean(KEY_MESSAGES_ENABLED, true)

    private fun setMessagesEnabled(enabled: Boolean) {
        musicPrefs.edit { putBoolean(KEY_MESSAGES_ENABLED, enabled) }
    }

    // --- Hero name -----------------------------------------------------
    //
    // 2026-09-08: the player names their hero on first login (see
    // showHeroNameDialog(), triggered from showSplashScreen()'s Continue
    // button the first time getHeroName() comes back empty), and from then
    // on KOH addresses them by it (showWelcomeOverlay()'s title) and keeps
    // it visible near the top of the screen for the rest of the session
    // (showHeroNameLabel()). Lives in the same "koh_prefs" SharedPreferences
    // store as the music volume above, entirely up here in Kotlin -- there's
    // no reason for the native GameLogic save file to know about it, and
    // keeping it out avoids touching the save format at all.
    private val KEY_HERO_NAME = "hero_name"
    private val kDefaultHeroName = "Traveler" // used if the player leaves the name blank
    private val kMaxHeroNameLength = 20

    private fun getHeroName(): String = musicPrefs.getString(KEY_HERO_NAME, "") ?: ""

    private fun setHeroName(name: String) {
        musicPrefs.edit { putString(KEY_HERO_NAME, name) }
    }

    // The persistent hero-name badge, since 2026-09-27 docked at the
    // bottom-right corner alongside the King's circular portrait (see
    // showHeroNameLabel()) -- the container is the whole badge (King image +
    // name), heroNameOverlayView is just the text child and kingPortraitView
    // just the image child, both tracked separately so a repeat call updates
    // the existing views instead of stacking a second badge on top of them.
    private var heroNameOverlayContainer: LinearLayout? = null
    private var heroNameOverlayView: TextView? = null
    private var kingPortraitView: ImageView? = null

    // 2026-09-27: the King's two expressions (see showHeroNameLabel()'s doc
    // comment) -- decoded once and cached here since the mood-poll runnable
    // below swaps between them every kKingMoodPollIntervalMs while the
    // badge is on screen.
    private var kingHappyBitmap: Bitmap? = null
    private var kingSadBitmap: Bitmap? = null
    private var kingIsCurrentlySad = false

    // 2026-09-27: per the user's request for "slight movement or animation
    // for the King's face" -- a purely cosmetic idle "breathing" loop
    // (gentle scale pulse + a small vertical bob) on the portrait ImageView
    // itself, independent of the mood-swap above (which still keeps
    // deciding *which* static bitmap is showing underneath this
    // animation). No new art needed. Tracked here so onDestroy() can cancel
    // it -- an infinite ObjectAnimator left running would otherwise keep a
    // reference to the view (and Activity) alive after teardown.
    private var kingIdleAnimator: ObjectAnimator? = null

    private val kKingMoodPollIntervalMs = 2000L
    private val kingMoodHandler = Handler(Looper.getMainLooper())
    private val kingMoodPollRunnable = object : Runnable {
        override fun run() {
            val sad = try {
                nativeIsKingSad()
            } catch (e: Exception) {
                false // native side not ready yet (e.g. called before the game thread exists)
            }
            if (sad != kingIsCurrentlySad) {
                kingIsCurrentlySad = sad
                kingPortraitView?.setImageBitmap(if (sad) kingSadBitmap else kingHappyBitmap)
            }
            kingMoodHandler.postDelayed(this, kKingMoodPollIntervalMs)
        }
    }

    // --- House-building sound effect ----------------------------------------
    //
    // A one-shot SFX played once per successful House/Farm placement (see
    // GameLogic::consumeBuildSoundPending() / Renderer::playBuildSoundNative()).
    // Uses SoundPool rather than MediaPlayer because it has a natural single
    // start/end -- unlike the axe-chopping sound below, which needed to loop
    // for the actual duration of chopping instead of firing a fixed-length
    // clip on every resource tick.
    private var soundPool: SoundPool? = null
    private var buildSoundId = 0
    private var buildSoundLoaded = false
    private var levelUpSoundId = 0
    private var levelUpSoundLoaded = false
    private var achievementSoundId = 0
    private var achievementSoundLoaded = false

    private fun initSoundPool() {
        if (soundPool != null) return
        val attributes = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
            .build()
        val pool = SoundPool.Builder()
            .setMaxStreams(4)
            .setAudioAttributes(attributes)
            .build()
        pool.setOnLoadCompleteListener { _, sampleId, status ->
            if (status == 0 && sampleId == buildSoundId) buildSoundLoaded = true
            if (status == 0 && sampleId == levelUpSoundId) levelUpSoundLoaded = true
            if (status == 0 && sampleId == achievementSoundId) achievementSoundLoaded = true
        }
        buildSoundId = pool.load(this, R.raw.building_house, 1)
        // 2026-10-17: level-up fanfare and achievement chime -- both
        // original sounds generated for this game, so no licensing concerns.
        levelUpSoundId = pool.load(this, R.raw.level_up, 1)
        achievementSoundId = pool.load(this, R.raw.achievement_chime, 1)
        soundPool = pool
    }

    // --- Axe-chopping sound effect ------------------------------------------
    //
    // 2026-09-07: originally fired as a one-shot SoundPool clip once per
    // wood-gather resource tick (~once a second per villager). That clip's
    // own internal timing didn't line up with the axe-swing animation (which
    // runs on its own faster cycle), so it read as "off sync", and because
    // it played to completion regardless of what the villager was doing by
    // the time the clip finished, it kept audibly chopping for a moment
    // after the villager had actually stopped. Switched to a small looping
    // MediaPlayer (like the background music) that native code explicitly
    // starts the instant any villager begins chopping wood and stops the
    // instant none are -- see GameLogic::isAnyoneChoppingWood() and
    // Renderer::startChopSoundLoopNative()/stopChopSoundLoopNative(). This
    // still doesn't perfectly sync each individual axe swing to the audio
    // waveform (that would need per-swing timing plumbed all the way from
    // the renderer's animation state), but it now starts and stops with the
    // actual chopping instead of drifting from it.
    private var chopLoopPlayer: MediaPlayer? = null

    override fun onResume() {
        super.onResume()
        resumeBackgroundMusic()
    }

    override fun onPause() {
        super.onPause()
        backgroundMusicPlayer?.let { player ->
            if (player.isPlaying) {
                player.pause()
            }
        }
        // Unconditionally stop (not just pause) the chop loop when leaving
        // the app -- see stopChopSoundLoop() below for why a full rewind
        // matters here, not just pausing in place.
        stopChopSoundLoop()

        // 2026-09-09: onPause is one of the moments main.cpp's handle_cmd()
        // (APP_CMD_PAUSE, and usually APP_CMD_TERM_WINDOW right alongside
        // it) writes koh_save.dat with the latest wood/gold/food/xp and
        // every villager/soldier/building -- i.e. exactly the moment the
        // save file most likely just changed. dataChanged() just flags the
        // file dirty for Android's Auto Backup job (see
        // data_extraction_rules.xml / backup_rules.xml, which explicitly
        // include koh_save.dat) to pick up next time it runs -- it does not
        // force an immediate backup itself, but without this hint the OS
        // wouldn't know a backup is worth scheduling until its own
        // periodic content-provider scan eventually notices. This is what
        // lets progress survive an uninstall/reinstall (same Google
        // account, backup enabled on the device) per the user's request,
        // rather than only surviving as long as the app itself is never
        // removed.
        BackupManager(this).dataChanged()
    }

    override fun onDestroy() {
        backgroundMusicPlayer?.release()
        backgroundMusicPlayer = null
        chopLoopPlayer?.release()
        chopLoopPlayer = null
        soundPool?.release()
        soundPool = null
        // 2026-09-27: stop the King-mood poll loop (see showHeroNameLabel())
        // -- it reposts itself indefinitely via postDelayed, so without this
        // it would keep firing (and calling into native code) after the
        // Activity is gone.
        kingMoodHandler.removeCallbacksAndMessages(null)
        // 2026-09-27: stop the King's idle breathing loop too (see
        // kingIdleAnimator's doc comment) -- it's an infinite ObjectAnimator
        // and would otherwise keep the portrait view (and this Activity)
        // alive past teardown.
        kingIdleAnimator?.cancel()
        kingIdleAnimator = null
        super.onDestroy()
    }

    private fun resumeBackgroundMusic() {
        val existing = backgroundMusicPlayer
        if (existing == null) {
            try {
                val player = MediaPlayer.create(this, R.raw.background_music)
                if (player != null) {
                    player.isLooping = true
                    // AudioAttributes replaces the older, now-deprecated
                    // setAudioStreamType(STREAM_MUSIC) -- same effect (routes
                    // through the music volume stream), just the modern API.
                    player.setAudioAttributes(
                        AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_GAME)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .build()
                    )
                    val savedVolume = musicPrefs.getFloat(KEY_MUSIC_VOLUME, 0.5f)
                    player.setVolume(savedVolume, savedVolume)
                    player.start()
                    backgroundMusicPlayer = player
                }
            } catch (_: Exception) {
                // Music is a nice-to-have; a missing/corrupt audio file
                // should never crash or block the game from starting.
            }
        } else if (!existing.isPlaying) {
            try {
                existing.start()
            } catch (_: Exception) {
                // Same reasoning as above -- swallow and carry on silently.
            }
        }
    }

    private fun hideSystemUi() {
        window.insetsController?.apply {
            hide(WindowInsets.Type.systemBars())
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
    }

    /**
     * Pads a full-screen overlay so its content clears both the (mostly
     * hidden, swipe-revealable) system bars and any display cutout -- in
     * forced landscape a lot of devices put their camera cutout on one of
     * the long edges, right where centered panel content used to sit, which
     * is what was cutting into the tutorial panel/button before this.
     */
    private fun applySafeInsetsPadding(view: View) {
        ViewCompat.setOnApplyWindowInsetsListener(view) { v, insets ->
            val bars = insets.getInsets(
                WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout()
            )
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }
    }

    /**
     * Called from native code (Renderer::showAndroidMessage, via JNI) to show
     * a short text message -- e.g. "Not enough resources. 100 wood needed
     * for a House." The native renderer only has digit sprites, no letters,
     * so anything with real words is shown here instead. Uses a custom Toast
     * view (res/layout/toast_message.xml: a small chat-bubble icon next to
     * the text, res/drawable/ic_message.png) instead of the plain system
     * Toast, so an in-game alert reads as a message from the game rather
     * than a generic system popup. JNI calls land on the native game thread,
     * not the UI thread, so this always hops back to the UI thread before
     * touching any view/Toast APIs.
     */
    // @Keep stops R8 from stripping this in a minified release build (the
    // only caller is native code via JNI reflection, which R8 can't see);
    // @Suppress("unused") quiets the IDE's identical "no references found"
    // warning for the same reason. Applies to every JNI-callable function
    // below. @Suppress("DEPRECATION") is for Toast.setView(), deprecated in
    // API 30+ but still functional for a foreground app showing its own
    // Toast -- exactly this call site -- with no non-deprecated replacement
    // that keeps a custom icon+text layout.
    @Keep
    @Suppress("unused", "DEPRECATION")
    fun showGameMessage(message: String) {
        // 2026-09-11: the Settings "Messages" toggle (see
        // showSettingsOverlay() and KEY_MESSAGES_ENABLED's doc comment
        // above) -- checked before even hopping to the UI thread, so a
        // disabled player sees and pays for nothing beyond this one
        // SharedPreferences read.
        if (!getMessagesEnabled()) return
        runOnUiThread {
            val view = layoutInflater.inflate(R.layout.toast_message, null)
            view.findViewById<TextView>(R.id.toast_text).text = message
            val toast = Toast(this)
            toast.duration = Toast.LENGTH_LONG
            toast.view = view
            // 2026-09-11: per the user's request ("suggest me a place for
            // displaying the messages, its overlapping the bottom banner")
            // -- an unpositioned Toast defaults to Android's standard
            // bottom-center placement, which now lands right on top of the
            // bottom scrollable menu (pushed further down by an earlier
            // request, see kBottomMenuY in Renderer.h). Pinned to the TOP
            // of the screen instead, with enough of a downward offset to
            // clear the top stat banner (Wood/Gold/Food/.../Home/Exit/
            // Settings, see renderHud()'s header block) -- that's the one
            // stretch of screen neither HUD banner ever occupies, so a
            // message here can never overlap either one, regardless of how
            // long the message text is or how either banner's layout
            // changes in the future.
            toast.setGravity(Gravity.TOP or Gravity.CENTER_HORIZONTAL, 0,
                (72 * resources.displayMetrics.density).toInt())
            toast.show()
        }
    }

    /**
     * Called from native code (main.cpp, via JNI) to find out where the save
     * file lives -- wood/gold/food/xp and every villager/soldier/building
     * survive the app closing, per the user's request that "scores" never
     * reset. filesDir is private app storage that survives across launches;
     * on its own it would still be wiped on uninstall (there's no reason to
     * ask for broader storage permissions for a simple save file), but
     * koh_save.dat is now explicitly included in Android's Auto Backup (see
     * data_extraction_rules.xml, backup_rules.xml, and the dataChanged()
     * hint in onPause() below), so on a normal reinstall on the same Google
     * account with backup enabled, the OS restores this exact file before
     * the app even runs for the first time -- covering the user's later,
     * stronger request that scores survive an uninstall/reinstall too, not
     * just the app being closed. This is a plain getter, not a UI action,
     * so unlike showGameMessage it doesn't need to hop to the UI thread and
     * is safe to call from the native game thread as-is.
     */
    @Keep
    @Suppress("unused")
    fun getSaveFilePath(): String {
        return java.io.File(filesDir, "koh_save.dat").absolutePath
    }

    /**
     * Called from native code (Renderer::queryMusicVolumeNative, via JNI)
     * when a Renderer is (re)created, so the top-corner Volume button's
     * icon/percentage readout start out matching whatever the player last
     * set rather than always showing the MediaPlayer's 50% default. A plain
     * getter like getSaveFilePath() above, so it's safe to call directly
     * from the native game thread.
     */
    @Keep
    @Suppress("unused")
    fun getMusicVolume(): Float {
        return musicPrefs.getFloat(KEY_MUSIC_VOLUME, 0.5f)
    }

    /**
     * Called from native code (Renderer::setMusicVolumeNative, via JNI)
     * whenever the top-corner Volume button is tapped. Applies the new
     * level to the actual MediaPlayer (if one exists yet -- it might not,
     * e.g. if this fires before the first onResume) and persists it so it
     * survives a full app close/relaunch, not just this session. JNI calls
     * land on the native game thread; MediaPlayer.setVolume() is documented
     * as safe to call from any thread, unlike Toast/View APIs, so this
     * doesn't need showGameMessage()'s runOnUiThread hop.
     */
    @Keep
    @Suppress("unused")
    fun setMusicVolume(volume: Float) {
        val clamped = volume.coerceIn(0f, 1f)
        backgroundMusicPlayer?.setVolume(clamped, clamped)
        chopLoopPlayer?.setVolume(clamped, clamped)
        musicPrefs.edit { putFloat(KEY_MUSIC_VOLUME, clamped) }
    }

    /**
     * Called from native code (Renderer::startChopSoundLoopNative, via JNI)
     * the instant any villager starts chopping wood -- see
     * GameLogic::isAnyoneChoppingWood(), which the renderer polls every
     * frame for a false->true transition. Creates the looping chop
     * MediaPlayer on first use (mirrors resumeBackgroundMusic()'s lazy
     * creation) and (re)starts it from the beginning; a no-op if it's
     * already playing (e.g. a second villager joins in while a first is
     * already chopping -- one shared ambient loop covers however many are
     * chopping at once, rather than trying to layer one per villager).
     */
    @Keep
    @Suppress("unused")
    fun startChopSoundLoop() {
        val existing = chopLoopPlayer
        if (existing != null) {
            if (!existing.isPlaying) {
                try {
                    existing.seekTo(0)
                    existing.start()
                } catch (_: Exception) {
                    // Same "never let audio break the game" reasoning as
                    // resumeBackgroundMusic().
                }
            }
            return
        }
        try {
            val player = MediaPlayer.create(this, R.raw.axe_chop)
            if (player != null) {
                player.isLooping = true
                player.setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                        .build()
                )
                val savedVolume = musicPrefs.getFloat(KEY_MUSIC_VOLUME, 0.5f)
                player.setVolume(savedVolume, savedVolume)
                player.start()
                chopLoopPlayer = player
            }
        } catch (_: Exception) {
            // Ditto.
        }
    }

    /**
     * Called from native code (Renderer::stopChopSoundLoopNative, via JNI)
     * the instant no villager is chopping wood any more -- the matching
     * true->false transition of isAnyoneChoppingWood(). Pauses AND rewinds
     * (seekTo(0)) rather than just pausing, so the next startChopSoundLoop()
     * always begins the clip from its natural starting point instead of
     * resuming mid-swing, which read as even more "off sync" than the
     * original one-shot-per-tick approach this replaced.
     */
    @Keep
    @Suppress("unused")
    fun stopChopSoundLoop() {
        chopLoopPlayer?.let { player ->
            try {
                if (player.isPlaying) {
                    player.pause()
                }
                player.seekTo(0)
            } catch (_: Exception) {
                // Ditto.
            }
        }
    }

    /**
     * Called from native code (Renderer::playBuildSoundNative, via JNI) once
     * per successful House/Farm placement -- see
     * GameLogic::consumeBuildSoundPending(). A one-shot SoundPool play, not
     * a loop, since a build placement is a single instantaneous event with
     * no ongoing "still building" state to track (unlike chopping above).
     */
    @Keep
    @Suppress("unused")
    fun playBuildSound() {
        if (!buildSoundLoaded) return
        val volume = musicPrefs.getFloat(KEY_MUSIC_VOLUME, 0.5f)
        soundPool?.play(buildSoundId, volume, volume, 1, 0, 1.0f)
    }

    /**
     * 2026-10-17: called from native code (Renderer::playGameSoundNative)
     * for one-shot game sounds: 1 = level-up fanfare, 2 = achievement chime
     * (see GameLogic::consumeLevelUpSoundPending()/consumeAchievementSoundPending()).
     * Same volume setting as the other sound effects.
     */
    @Keep
    @Suppress("unused")
    fun playGameSound(soundId: Int) {
        val (sampleId, loaded) = when (soundId) {
            1 -> Pair(levelUpSoundId, levelUpSoundLoaded)
            2 -> Pair(achievementSoundId, achievementSoundLoaded)
            else -> Pair(0, false)
        }
        if (!loaded) return
        val volume = musicPrefs.getFloat(KEY_MUSIC_VOLUME, 0.5f)
        soundPool?.play(sampleId, volume, volume, 2, 0, 1.0f)
    }

    /**
     * Called from native code (Renderer::openSettingsNative, via JNI) when
     * the right menu's Settings row is tapped (2026-09-08 -- replaced the
     * old standalone Volume row at the same slot). Builds and shows the
     * Settings overlay, same pattern as showWelcomeOverlay(): plain Android
     * views on top of the native game surface, since that's the only place
     * in this app with real text rendering. JNI calls land on the native
     * game thread, not the UI thread, so this hops to the UI thread before
     * touching any views -- same reasoning as showGameMessage().
     */
    @Keep
    @Suppress("unused")
    fun openSettings() {
        runOnUiThread {
            showSettingsOverlay()
        }
    }


    // --- Chronicle: the UAE story (2026-11-28) --------------------------------
    //
    // One chapter per level, from the 1761 well on Abu Dhabi island to the
    // Union in 1971 (text in ChronicleStory.kt). Opened by native code when a
    // level is reached (isNew) and when the player taps the "Level N" strip.
    // A new chapter waits until the player has a name and the welcome / other
    // overlays are closed, so it never stacks on top of them.

    private val kWelcomeOverlayTag = "koh_welcome_overlay"
    private var chronicleOverlay: View? = null
    private var chronicleIndex = 0       // chapter on screen
    private var chronicleUnlocked = 0    // furthest chapter the player may page to
    private var chronicleNewFrom = -1    // first chapter of the batch just unlocked (-1 = none)
    private var pendingChronicle: Triple<Int, Int, Boolean>? = null
    private val chronicleHandler = Handler(Looper.getMainLooper())

    @Keep
    @Suppress("unused")
    fun openChronicle(stage: Int, unlockedStage: Int, isNew: Boolean) {
        runOnUiThread { requestChronicle(stage, unlockedStage, isNew) }
    }

    private fun requestChronicle(stage: Int, unlockedStage: Int, isNew: Boolean) {
        val root = findViewById<ViewGroup>(android.R.id.content)
        // Several levels can complete in the same moment (e.g. a House was
        // already built when the wood target is met). Keep the reader on the
        // first new chapter and let "Next" walk through the rest.
        if (isNew && chronicleNewFrom >= 0 && chronicleOverlay?.parent != null) {
            chronicleUnlocked = maxOf(chronicleUnlocked, unlockedStage)
            showChronicleOverlay(chronicleIndex, chronicleUnlocked, false)
            return
        }
        var busy = false
        if (isNew) {
            if (getHeroName().isEmpty()) busy = true
            for (i in 0 until root.childCount) {
                val child = root.getChildAt(i)
                if (child.tag == kWelcomeOverlayTag ||
                    (child.tag == kClosableOverlayTag && child !== chronicleOverlay)) {
                    busy = true
                }
            }
        }
        if (busy) {
            val prev = pendingChronicle
            pendingChronicle = if (prev == null) Triple(stage, unlockedStage, isNew)
                else Triple(minOf(prev.first, stage), maxOf(prev.second, unlockedStage), true)
            chronicleHandler.removeCallbacksAndMessages(null)
            chronicleHandler.postDelayed({
                val p = pendingChronicle
                pendingChronicle = null
                if (p != null) requestChronicle(p.first, p.second, p.third)
            }, 700L)
            return
        }
        chronicleNewFrom = if (isNew) stage else -1
        showChronicleOverlay(stage, unlockedStage, isNew)
    }

    private fun showChronicleOverlay(stage: Int, unlockedStage: Int, isNew: Boolean) {
        val root = findViewById<ViewGroup>(android.R.id.content)
        chronicleOverlay?.let { root.removeView(it) } // never stack two copies
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels

        val colorParchment = 0xFFFBF5E6.toInt()
        val colorGold = 0xFFC9A227.toInt()
        val colorInk = 0xFF2B1D0E.toInt()
        val colorInkSoft = 0xFF6B5A44.toInt()
        val colorSection = 0xFF8A5A00.toInt()
        val colorCardStroke = 0xFFE5D8BD.toInt()
        val colorHeritageBg = 0xFFFFF4D2.toInt()
        val colorGreen = 0xFF2E7D32.toInt()
        val colorTeal = 0xFF00796B.toInt()

        val lastIndex = ChronicleStory.chapters.size - 1
        val index = stage.coerceIn(0, lastIndex)
        val unlocked = unlockedStage.coerceIn(0, lastIndex)
        val chapter = ChronicleStory.chapter(index)
        val part = ChronicleStory.part(chapter.part)
        val name = getHeroName().ifEmpty { kDefaultHeroName }
        val isEpilogue = index == lastIndex
        val isCurrent = index == unlocked
        chronicleIndex = index
        chronicleUnlocked = unlocked
        val showRibbon = chronicleNewFrom in 0..index

        val overlay = FrameLayout(this).apply {
            tag = kClosableOverlayTag // Back closes it (see setupBackButton())
            setBackgroundColor(0xCC000000.toInt())
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            isClickable = true
            isFocusable = true
        }
        fun close() {
            root.removeView(overlay)
            if (chronicleOverlay === overlay) {
                chronicleOverlay = null
                chronicleNewFrom = -1
            }
        }
        overlay.setOnClickListener { close() }
        applySafeInsetsPadding(overlay)

        val panelWidth = minOf((screenW * 0.78f).toInt(), dp(780f))
        val panelHeight = (screenH * 0.92f).toInt()
        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = GradientDrawable().apply {
                cornerRadius = dp(22f).toFloat()
                setColor(colorParchment)
                setStroke(dp(2f), colorGold)
            }
            setPadding(dp(24f), dp(14f), dp(24f), dp(12f))
            isClickable = true // swallow taps so they don't close the overlay
        }

        // Header: part / chapter on the left, level counter on the right, close button.
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(this).apply {
            text = "PART ${part.number} · ${part.title.uppercase()}"
            textSize = 12.5f
            typeface = Typeface.DEFAULT_BOLD
            letterSpacing = 0.08f
            setTextColor(colorSection)
        }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        header.addView(TextView(this).apply {
            val united = readRegions().first
            text = "Emirates ${united.first}/${united.second}"
            textSize = 13f
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                cornerRadius = dp(14f).toFloat()
                setColor(colorSection)
            }
            setPadding(dp(12f), dp(6f), dp(12f), dp(6f))
            setOnClickListener {
                close()
                showEmiratesOverlay()
            }
        }, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { marginEnd = dp(12f) })
        header.addView(TextView(this).apply {
            text = if (isEpilogue) "Epilogue" else "Level ${index + 1} of ${lastIndex}"
            textSize = 12.5f
            setTextColor(colorInkSoft)
        }, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { marginEnd = dp(12f) })
        header.addView(TextView(this).apply {
            text = "×"
            textSize = 24f
            gravity = Gravity.CENTER
            setTextColor(colorInk)
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(0xFFEDE4CF.toInt())
            }
            setOnClickListener { close() }
        }, LinearLayout.LayoutParams(dp(38f), dp(38f)))
        panel.addView(header)

        // Scrolling body: ribbon, title, year, story, task, heritage note.
        val body = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }

        if (showRibbon) {
            body.addView(TextView(this).apply {
                text = if (index == 0) "  Your story begins  " else "  New chapter  "
                textSize = 12f
                typeface = Typeface.DEFAULT_BOLD
                setTextColor(0xFFFFFFFF.toInt())
                background = GradientDrawable().apply {
                    cornerRadius = dp(10f).toFloat()
                    setColor(colorGold)
                }
                setPadding(dp(8f), dp(3f), dp(8f), dp(3f))
            }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(8f) })
        }

        body.addView(TextView(this).apply {
            text = ChronicleStory.withName(chapter.title, name)
            textSize = 25f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(colorInk)
        }, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(6f) })
        body.addView(TextView(this).apply {
            text = "${chapter.year}  ·  ${part.era}"
            textSize = 13.5f
            setTextColor(colorInkSoft)
        })
        body.addView(View(this).apply { setBackgroundColor(colorGold) },
            LinearLayout.LayoutParams(dp(64f), dp(2f)).apply { topMargin = dp(8f); bottomMargin = dp(10f) })

        body.addView(TextView(this).apply {
            text = ChronicleStory.withName(chapter.story, name)
            textSize = 16f
            typeface = Typeface.SERIF
            setTextColor(colorInk)
            setLineSpacing(dp(3f).toFloat(), 1.05f)
        })

        fun card(label: String, labelColor: Int, textValue: String, bg: Int, italic: Boolean): View {
            val box = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                background = GradientDrawable().apply {
                    cornerRadius = dp(14f).toFloat()
                    setColor(bg)
                    setStroke(dp(1f), colorCardStroke)
                }
                setPadding(dp(14f), dp(10f), dp(14f), dp(11f))
            }
            box.addView(TextView(this).apply {
                text = label
                textSize = 11.5f
                typeface = Typeface.DEFAULT_BOLD
                letterSpacing = 0.08f
                setTextColor(labelColor)
            })
            box.addView(TextView(this).apply {
                text = textValue
                textSize = if (italic) 14f else 15f
                if (italic) setTypeface(typeface, Typeface.ITALIC)
                setTextColor(colorInk)
                setLineSpacing(dp(2f).toFloat(), 1.0f)
            }, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(3f) })
            return box
        }
        val taskLabel = when {
            isEpilogue -> "THE STORY IS COMPLETE"
            isCurrent -> "YOUR TASK"
            else -> "COMPLETED ✓"
        }
        body.addView(card(taskLabel, if (isCurrent && !isEpilogue) colorTeal else colorGreen,
            chapter.task, 0xFFFFFFFF.toInt(), false),
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                .apply { topMargin = dp(14f) })
        body.addView(card("DID YOU KNOW?", colorSection, chapter.heritage, colorHeritageBg, true),
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                .apply { topMargin = dp(10f); bottomMargin = dp(6f) })

        val scroll = ScrollView(this).apply {
            addView(body, ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT
            ))
            isVerticalScrollBarEnabled = true
        }
        panel.addView(scroll, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))

        // Footer: page back / forward through unlocked chapters, Continue closes.
        val footer = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(8f), 0, 0)
        }
        fun pill(label: String, enabled: Boolean, filled: Boolean, onTap: () -> Unit): TextView =
            TextView(this).apply {
                text = label
                textSize = 14.5f
                typeface = Typeface.DEFAULT_BOLD
                gravity = Gravity.CENTER
                setPadding(dp(16f), dp(9f), dp(16f), dp(9f))
                setTextColor(if (filled) 0xFFFFFFFF.toInt() else if (enabled) colorInk else 0x553B2A14)
                background = GradientDrawable().apply {
                    cornerRadius = dp(18f).toFloat()
                    if (filled) setColor(colorSection) else {
                        setColor(0x00000000)
                        setStroke(dp(1.5f), if (enabled) colorGold else 0x33C9A227)
                    }
                }
                isEnabled = enabled
                if (enabled) setOnClickListener { onTap() }
            }
        footer.addView(pill("‹  Previous", index > 0, false) {
            showChronicleOverlay(index - 1, unlocked, false)
        })
        footer.addView(View(this), LinearLayout.LayoutParams(0, 1, 1f))
        footer.addView(pill("Continue", true, true) { close() })
        footer.addView(View(this), LinearLayout.LayoutParams(0, 1, 1f))
        footer.addView(pill("Next  ›", index < unlocked, false) {
            showChronicleOverlay(index + 1, unlocked, false)
        })
        panel.addView(footer)

        overlay.addView(panel, FrameLayout.LayoutParams(panelWidth, panelHeight, Gravity.CENTER))
        root.addView(overlay)
        chronicleOverlay = overlay
        if (isNew) {
            overlay.alpha = 0f
            overlay.animate().alpha(1f).setDuration(280L).start()
        }
    }

    // --- Emirates screen (2026-11-28) ---------------------------------------
    // Lists the eight regions (six emirates + Al Ain and Liwa): who holds
    // them, their bonus, "Show" (pans the camera there) and "Send army"
    // (selects every soldier and attacks the region's guard camp).
    // Opened from the Chronicle card's header.

    private external fun nativeGetRegionsSnapshot(): String
    private external fun nativeSendArmyToRegion(region: Int)

    private data class RegionRow(
        val id: Int, val held: Boolean, val name: String, val bonus: String,
        val x: Float, val y: Float, val campLevel: Int, val isEmirate: Boolean,
        val unlockLevel: Int = 1, val campPresent: Boolean = true
    )

    private fun readRegions(): Pair<Pair<Int, Int>, List<RegionRow>> {
        val raw = try { nativeGetRegionsSnapshot() } catch (e: Exception) { "" }
        var held = 1
        var total = 7
        val rows = mutableListOf<RegionRow>()
        for (line in raw.lines()) {
            val f = line.split("|")
            if (f.getOrNull(0) == "U" && f.size >= 3) {
                held = f[1].toIntOrNull() ?: 1
                total = f[2].toIntOrNull() ?: 7
            } else if (f.getOrNull(0) == "R" && f.size >= 11) {
                rows.add(RegionRow(f[1].toIntOrNull() ?: continue, f[2] == "1", f[3], f[4],
                    f[5].toFloatOrNull() ?: 0f, f[6].toFloatOrNull() ?: 0f, f[7].toIntOrNull() ?: 1, f[8] == "1",
                    f[9].toIntOrNull() ?: 1, f[10] == "1"))
            }
        }
        return Pair(Pair(held, total), rows)
    }

    private var emiratesOverlay: View? = null

    private fun showEmiratesOverlay() {
        val root = findViewById<ViewGroup>(android.R.id.content)
        emiratesOverlay?.let { root.removeView(it) }
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels
        val colorParchment = 0xFFFBF5E6.toInt()
        val colorGold = 0xFFC9A227.toInt()
        val colorInk = 0xFF2B1D0E.toInt()
        val colorInkSoft = 0xFF6B5A44.toInt()
        val colorSection = 0xFF8A5A00.toInt()
        val colorGreen = 0xFF2E7D32.toInt()
        val colorRed = 0xFFB23A2E.toInt()
        val colorCardStroke = 0xFFE5D8BD.toInt()

        val (counts, rows) = readRegions()
        val overlay = FrameLayout(this).apply {
            tag = kClosableOverlayTag
            setBackgroundColor(0xCC000000.toInt())
            layoutParams = ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
            isClickable = true
            isFocusable = true
        }
        fun close() {
            root.removeView(overlay)
            if (emiratesOverlay === overlay) emiratesOverlay = null
        }
        overlay.setOnClickListener { close() }
        applySafeInsetsPadding(overlay)

        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = GradientDrawable().apply {
                cornerRadius = dp(22f).toFloat()
                setColor(colorParchment)
                setStroke(dp(2f), colorGold)
            }
            setPadding(dp(22f), dp(14f), dp(22f), dp(12f))
            isClickable = true
        }
        val header = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val titleCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        titleCol.addView(TextView(this).apply {
            text = "Unite the Emirates"
            textSize = 22f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(colorInk)
        })
        titleCol.addView(TextView(this).apply {
            text = "${counts.first} of ${counts.second} emirates united  ·  clear a region's raider camp to claim it. More open as your story unfolds."
            textSize = 13f
            setTextColor(colorInkSoft)
        })
        header.addView(titleCol, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        header.addView(TextView(this).apply {
            text = "×"
            textSize = 24f
            gravity = Gravity.CENTER
            setTextColor(colorInk)
            background = GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(0xFFEDE4CF.toInt()) }
            setOnClickListener { close() }
        }, LinearLayout.LayoutParams(dp(38f), dp(38f)))
        panel.addView(header)

        val list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        fun pill(label: String, filled: Boolean, onTap: () -> Unit): TextView = TextView(this).apply {
            text = label
            textSize = 13.5f
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
            setPadding(dp(12f), dp(7f), dp(12f), dp(7f))
            setTextColor(if (filled) 0xFFFFFFFF.toInt() else colorInk)
            background = GradientDrawable().apply {
                cornerRadius = dp(16f).toFloat()
                if (filled) setColor(colorSection) else { setColor(0x00000000); setStroke(dp(1.5f), colorGold) }
            }
            setOnClickListener { onTap() }
        }
        // Abu Dhabi first, always held.
        val all = listOf(RegionRow(-1, true, "Abu Dhabi", "Your home and capital", 0f, 0f, 0, true)) + rows
        for (r in all) {
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                background = GradientDrawable().apply {
                    cornerRadius = dp(14f).toFloat()
                    setColor(if (r.held) 0xFFF1F8E9.toInt() else 0xFFFFFFFF.toInt())
                    setStroke(dp(1f), colorCardStroke)
                }
                setPadding(dp(14f), dp(9f), dp(10f), dp(9f))
            }
            val col = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            col.addView(TextView(this).apply {
                text = if (r.isEmirate) r.name else "${r.name} (Abu Dhabi region)"
                textSize = 16f
                typeface = Typeface.DEFAULT_BOLD
                setTextColor(colorInk)
            })
            col.addView(TextView(this).apply {
                text = when {
                    r.held -> "United ✓  ·  ${r.bonus}"
                    !r.campPresent -> "Opens at Level ${r.unlockLevel}  ·  Bonus: ${r.bonus}"
                    else -> "Held by raiders (camp level ${r.campLevel})  ·  Bonus: ${r.bonus}"
                }
                textSize = 13f
                setTextColor(if (r.held) colorGreen else if (!r.campPresent) colorInkSoft else colorRed)
            })
            card.addView(col, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            if (r.id >= 0) {
                card.addView(pill("Show", false) {
                    close()
                    try { nativeFocusCameraOnThreat(r.x, r.y) } catch (e: Exception) { }
                }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                    .apply { marginStart = dp(6f) })
                if (!r.held && r.campPresent) {
                    card.addView(pill("Send army", true) {
                        close()
                        try {
                            nativeSendArmyToRegion(r.id)
                            nativeFocusCameraOnThreat(r.x, r.y)
                        } catch (e: Exception) { }
                    }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                        .apply { marginStart = dp(6f) })
                }
            }
            list.addView(card, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                .apply { topMargin = dp(8f) })
        }
        val scroll = ScrollView(this).apply {
            addView(list, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        }
        panel.addView(scroll, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))

        overlay.addView(panel, FrameLayout.LayoutParams(minOf((screenW * 0.82f).toInt(), dp(820f)),
            (screenH * 0.92f).toInt(), Gravity.CENTER))
        root.addView(overlay)
        emiratesOverlay = overlay
    }

    // --- Achievements screen (2026-10-17) -----------------------------------
    //
    // Per the user's "redesign the entire achievements section, it's not user
    // friendly and not visible": the trophy screen is now built from plain
    // Android views like Settings and the King-info popup, instead of the
    // OpenGL popup that could only show pre-rendered text images. Real,
    // readable text; a light parchment panel; one card per trophy with its
    // icon, name, description and a progress bar; trophies closest to being
    // earned listed first; and the Fallen Heroes memorial (Call to the
    // Ancestors) as a proper list at the bottom. Data comes from
    // GameLogic::getAchievementsSnapshot() via nativeGetAchievementsSnapshot().

    /*! See main.cpp -- returns the snapshot described in GameLogic::getAchievementsSnapshot(). */
    private external fun nativeGetAchievementsSnapshot(): String

    /*! See main.cpp -- asks the game thread to invoke a fallen hero's blessing. */
    private external fun nativeInvokeAncestorBlessing(fallenHeroIndex: Int)

    /**
     * Called from native code (Renderer::openAchievementsNative()) when the
     * player taps the trophy icon in the top banner. Runs on the native game
     * thread, so the actual view work is posted to the UI thread.
     */
    @Keep
    @Suppress("unused")
    fun openAchievements() {
        runOnUiThread {
            showAchievementsOverlay()
        }
    }

    private data class AchievementRow(
        val id: Int, val unlocked: Boolean, val progress: Int, val target: Int,
        val name: String, val description: String
    )

    private data class FallenHeroRow(val index: Int, val name: String, val rank: Int, val kills: Int)

    /** A simple rounded progress bar, drawn directly so it needs no theme styling. */
    private class RoundedBarView(
        context: android.content.Context,
        private val fraction: Float,
        private val trackColor: Int,
        private val fillColor: Int
    ) : View(context) {
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rect = RectF()
        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            val r = height / 2f
            paint.color = trackColor
            rect.set(0f, 0f, width.toFloat(), height.toFloat())
            canvas.drawRoundRect(rect, r, r, paint)
            val f = fraction.coerceIn(0f, 1f)
            if (f > 0f) {
                paint.color = fillColor
                rect.set(0f, 0f, maxOf(height.toFloat(), width * f), height.toFloat())
                canvas.drawRoundRect(rect, r, r, paint)
            }
        }
    }

    // Icon per trophy, indexed by AchievementId (GameLogic.h) -- the same
    // art the old popup used for each one. A trophy added later without an
    // entry here falls back to the generic trophy.
    private val achievementIconAssets = arrayOf(
        "building_house.png",        // FIRST_HOUSE
        "farm.png",                  // FIRST_FARM
        "goal_complete.png",         // KINGDOM_COMPLETE
        "wolf.png",                  // MONSTER_HUNTER
        "bear.png",                  // WARLORD
        "icon_xp.png",               // RISING_HERO
        "monument_eiffel_tower.png", // GRAND_WONDER
        "ape_boss_idle.png",         // ELITE_WARRIOR
        "building_towncenter.png",   // GRAND_PALACE
        "soldier_idle.png",          // FULL_ARMY
        "icon_upgrade.png",          // LEVEL_10
        "elephant.png"               // LEVEL_20
    )

    private fun loadAssetBitmap(name: String): Bitmap? = try {
        assets.open(name).use { BitmapFactory.decodeStream(it) }
    } catch (e: Exception) {
        null
    }

    private var achievementsOverlay: View? = null

    private fun showAchievementsOverlay() {
        val root = findViewById<ViewGroup>(android.R.id.content)
        achievementsOverlay?.let { root.removeView(it) } // never stack two copies
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels

        val colorParchment = 0xFFFBF5E6.toInt()
        val colorGold = 0xFFC9A227.toInt()
        val colorInk = 0xFF2B1D0E.toInt()
        val colorInkSoft = 0xFF6B5A44.toInt()
        val colorSection = 0xFF8A5A00.toInt()
        val colorCard = 0xFFFFFFFF.toInt()
        val colorCardStroke = 0xFFE5D8BD.toInt()
        val colorEarnedBg = 0xFFFFF4D2.toInt()
        val colorGreen = 0xFF2E7D32.toInt()
        val colorBarTrack = 0xFFEDE4CF.toInt()
        val colorBarFill = 0xFFD4A017.toInt()

        // --- Parse the snapshot ---------------------------------------------
        val raw = try {
            nativeGetAchievementsSnapshot()
        } catch (e: Exception) {
            "" // native side not ready yet -- show the "records" message below instead of crashing
        }
        val achievements = mutableListOf<AchievementRow>()
        val heroes = mutableListOf<FallenHeroRow>()
        var canBless = false
        for (line in raw.lines()) {
            val f = line.split("|")
            val tag = f.getOrNull(0)
            if (tag == "A" && f.size >= 7) {
                val id = f[1].toIntOrNull()
                if (id != null) {
                    achievements.add(AchievementRow(id, f[2] == "1", f[3].toIntOrNull() ?: 0,
                        f[4].toIntOrNull() ?: 1, f[5], f[6]))
                }
            } else if (tag == "H" && f.size >= 5) {
                val index = f[1].toIntOrNull()
                if (index != null) {
                    heroes.add(FallenHeroRow(index, f[2], f[3].toIntOrNull() ?: 1, f[4].toIntOrNull() ?: 0))
                }
            } else if (tag == "B") {
                canBless = f.getOrNull(1) == "1"
            }
        }

        // --- Overlay + panel ------------------------------------------------
        val overlay = FrameLayout(this).apply {
            tag = kClosableOverlayTag // 2026-10-17: Back closes it (see setupBackButton())
            setBackgroundColor(0xCC000000.toInt())
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            isClickable = true
            isFocusable = true
        }
        fun close() {
            root.removeView(overlay)
            if (achievementsOverlay === overlay) achievementsOverlay = null
        }
        overlay.setOnClickListener { close() } // tap outside the panel closes it
        applySafeInsetsPadding(overlay)

        val panelWidth = minOf((screenW * 0.90f).toInt(), dp(1000f))
        val panelHeight = (screenH * 0.92f).toInt()
        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = GradientDrawable().apply {
                cornerRadius = dp(22f).toFloat()
                setColor(colorParchment)
                setStroke(dp(2f), colorGold)
            }
            setPadding(dp(22f), dp(16f), dp(22f), dp(16f))
            isClickable = true // swallow taps so they don't reach the overlay's close handler
        }

        // Header: trophy, title + "N of M earned", close button.
        val earnedCount = achievements.count { it.unlocked }
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(ImageView(this).apply {
            setImageBitmap(loadAssetBitmap("goal_complete.png"))
            scaleType = ImageView.ScaleType.FIT_CENTER
        }, LinearLayout.LayoutParams(dp(46f), dp(46f)).apply { marginEnd = dp(12f) })
        val titleCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        titleCol.addView(TextView(this).apply {
            text = "Achievements"
            textSize = 22f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(colorInk)
        })
        titleCol.addView(TextView(this).apply {
            text = if (achievements.isEmpty()) "" else "$earnedCount of ${achievements.size} earned"
            textSize = 14f
            setTextColor(colorInkSoft)
        })
        header.addView(titleCol, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        header.addView(TextView(this).apply {
            text = "×"
            textSize = 26f
            gravity = Gravity.CENTER
            setTextColor(colorInk)
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(colorBarTrack)
            }
            setOnClickListener { close() }
        }, LinearLayout.LayoutParams(dp(46f), dp(46f)))
        panel.addView(header, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ))

        // Overall progress bar under the header.
        val overallFraction = if (achievements.isEmpty()) 0f else earnedCount.toFloat() / achievements.size
        panel.addView(RoundedBarView(this, overallFraction, colorBarTrack, colorBarFill),
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(10f)).apply {
                topMargin = dp(12f)
                bottomMargin = dp(6f)
            })

        // --- Scrolling body ---------------------------------------------------
        val content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }

        fun sectionHeader(text: String): TextView = TextView(this).apply {
            this.text = text
            textSize = 15.5f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(colorSection)
            setPadding(dp(6f), dp(14f), 0, dp(4f))
        }

        fun achievementCard(a: AchievementRow): View {
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(14f), dp(12f), dp(14f), dp(12f))
                background = GradientDrawable().apply {
                    cornerRadius = dp(14f).toFloat()
                    setColor(if (a.unlocked) colorEarnedBg else colorCard)
                    setStroke(if (a.unlocked) dp(2f) else dp(1f), if (a.unlocked) colorGold else colorCardStroke)
                }
            }
            val iconFrame = FrameLayout(this).apply {
                background = GradientDrawable().apply {
                    shape = GradientDrawable.OVAL
                    setColor(if (a.unlocked) 0xFFFFE6A0.toInt() else 0xFFF1EBDD.toInt())
                }
            }
            val icon = ImageView(this).apply {
                setImageBitmap(loadAssetBitmap(achievementIconAssets.getOrElse(a.id) { "goal_complete.png" }))
                scaleType = ImageView.ScaleType.FIT_CENTER
                if (!a.unlocked) {
                    // Locked: shown in grey, still clearly recognisable.
                    colorFilter = ColorMatrixColorFilter(ColorMatrix().apply { setSaturation(0f) })
                    alpha = 0.65f
                }
            }
            iconFrame.addView(icon, FrameLayout.LayoutParams(dp(50f), dp(50f), Gravity.CENTER))
            card.addView(iconFrame, LinearLayout.LayoutParams(dp(64f), dp(64f)))

            val col = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            col.addView(TextView(this).apply {
                text = a.name
                textSize = 16.5f
                typeface = Typeface.DEFAULT_BOLD
                setTextColor(colorInk)
            })
            col.addView(TextView(this).apply {
                text = a.description
                textSize = 13.5f
                setTextColor(colorInkSoft)
            }, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(2f) })
            if (a.unlocked) {
                col.addView(TextView(this).apply {
                    text = "✓ Earned"
                    textSize = 13.5f
                    typeface = Typeface.DEFAULT_BOLD
                    setTextColor(colorGreen)
                }, LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(6f) })
            } else {
                val progressRow = LinearLayout(this).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                }
                val frac = if (a.target > 0) a.progress.toFloat() / a.target else 0f
                progressRow.addView(RoundedBarView(this, frac, colorBarTrack, colorBarFill),
                    LinearLayout.LayoutParams(0, dp(9f), 1f))
                progressRow.addView(TextView(this).apply {
                    text = "${a.progress} / ${a.target}"
                    textSize = 13f
                    typeface = Typeface.DEFAULT_BOLD
                    setTextColor(colorInk)
                }, LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { marginStart = dp(10f) })
                col.addView(progressRow, LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(8f) })
            }
            card.addView(col, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = dp(14f)
            })
            return card
        }

        // Two cards per row (the game is always landscape, so there's room).
        // MATCH_PARENT height inside a WRAP_CONTENT row makes both cards in a
        // row the same height even when one description wraps to two lines.
        fun addGrid(items: List<AchievementRow>) {
            var i = 0
            while (i < items.size) {
                val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
                for (k in 0 until 2) {
                    val lp = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f).apply {
                        setMargins(dp(6f), dp(6f), dp(6f), dp(6f))
                    }
                    if (i + k < items.size) row.addView(achievementCard(items[i + k]), lp)
                    else row.addView(View(this), lp)
                }
                content.addView(row, LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ))
                i += 2
            }
        }

        if (achievements.isEmpty()) {
            content.addView(TextView(this).apply {
                text = "The kingdom's records are still being drawn up -- try again in a moment."
                textSize = 15f
                setTextColor(colorInkSoft)
                setPadding(dp(6f), dp(16f), dp(6f), dp(16f))
            })
        } else {
            // Closest to being earned first, so the screen answers "what
            // should I go for next?" at a glance.
            val inProgress = achievements.filter { !it.unlocked }
                .sortedByDescending { if (it.target > 0) it.progress.toFloat() / it.target else 0f }
            val earned = achievements.filter { it.unlocked }
            if (inProgress.isNotEmpty()) {
                content.addView(sectionHeader("Next to earn"))
                addGrid(inProgress)
            }
            if (earned.isNotEmpty()) {
                content.addView(sectionHeader("Earned"))
                addGrid(earned)
            }
        }

        // --- Fallen Heroes / Call to the Ancestors ---------------------------
        content.addView(sectionHeader("Fallen Heroes"))
        content.addView(TextView(this).apply {
            text = when {
                heroes.isEmpty() -> "No heroes have fallen yet. Soldiers who reach Veteran rank and die " +
                    "in battle are remembered here."
                canBless -> "Tap a hero to call on their blessing: a gold reward and a stronger army " +
                    "for a while. Once per day."
                else -> "You have already called on the ancestors today. Their blessing returns tomorrow."
            }
            textSize = 13.5f
            setTextColor(colorInkSoft)
            setPadding(dp(6f), 0, dp(6f), dp(6f))
        })
        if (heroes.isNotEmpty()) {
            val heroPortrait = loadAssetBitmap("portrait_foot_soldier.png")
            val heroRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            for (h in heroes) {
                val rankName = if (h.rank >= 2) "Elite" else "Veteran"
                val heroCard = LinearLayout(this).apply {
                    orientation = LinearLayout.VERTICAL
                    gravity = Gravity.CENTER_HORIZONTAL
                    setPadding(dp(12f), dp(10f), dp(12f), dp(10f))
                    background = GradientDrawable().apply {
                        cornerRadius = dp(14f).toFloat()
                        setColor(colorCard)
                        setStroke(dp(if (canBless) 2f else 1f), if (canBless) colorGold else colorCardStroke)
                    }
                    alpha = if (canBless) 1f else 0.6f
                    if (canBless) {
                        isClickable = true
                        setOnClickListener {
                            AlertDialog.Builder(this@MainActivity)
                                .setTitle("Call on ${h.name}?")
                                .setMessage("Ask ${h.name} for a blessing: a gold reward and a stronger " +
                                    "army for a while. You can do this once per day.")
                                .setPositiveButton("Call on ${h.name}") { dialog, _ ->
                                    dialog.dismiss()
                                    try {
                                        nativeInvokeAncestorBlessing(h.index)
                                    } catch (e: Exception) {
                                        // native side not ready -- nothing to fall back to
                                    }
                                    close()
                                }
                                .setNegativeButton("Cancel", null)
                                .show()
                        }
                    }
                }
                heroCard.addView(ImageView(this).apply {
                    setImageBitmap(heroPortrait)
                    scaleType = ImageView.ScaleType.FIT_CENTER
                }, LinearLayout.LayoutParams(dp(56f), dp(56f)))
                heroCard.addView(TextView(this).apply {
                    text = h.name
                    textSize = 15f
                    typeface = Typeface.DEFAULT_BOLD
                    setTextColor(colorInk)
                    gravity = Gravity.CENTER
                }, LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(6f) })
                heroCard.addView(TextView(this).apply {
                    text = "$rankName · ${h.kills} kills"
                    textSize = 12.5f
                    setTextColor(colorInkSoft)
                    gravity = Gravity.CENTER
                })
                heroRow.addView(heroCard, LinearLayout.LayoutParams(dp(150f), LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    setMargins(dp(6f), dp(4f), dp(6f), dp(8f))
                })
            }
            content.addView(HorizontalScrollView(this).apply {
                isHorizontalScrollBarEnabled = false
                addView(heroRow)
            }, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ))
        }

        panel.addView(ScrollView(this).apply {
            addView(content, ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            ))
            isVerticalScrollBarEnabled = true
        }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))

        overlay.addView(panel, FrameLayout.LayoutParams(panelWidth, panelHeight, Gravity.CENTER))
        root.addView(overlay)
        achievementsOverlay = overlay
    }

    /**
     * A small hand-drawn spinning ring, used as the "loading" indicator on
     * the splash screen. Implemented with a plain Canvas + ValueAnimator
     * instead of a GIF/video so it needs no extra assets or libraries and
     * always renders crisply at any density.
     */
    private class LoadingSpinnerView(context: android.content.Context) : View(context) {
        private var angle = 0f
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeCap = Paint.Cap.ROUND
        }
        private val animator = ValueAnimator.ofFloat(0f, 360f).apply {
            duration = 1100
            repeatCount = ValueAnimator.INFINITE
            interpolator = LinearInterpolator()
            addUpdateListener {
                angle = it.animatedValue as Float
                invalidate()
            }
        }

        // Reused across every onDraw() call instead of allocating a new
        // RectF per frame -- its bounds only actually change when the view
        // is laid out, so onSizeChanged() is where it's recomputed.
        private val rect = android.graphics.RectF()

        fun start() = animator.start()
        fun stop() = animator.cancel()

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            val strokeWidth = w.coerceAtMost(h) * 0.09f
            paint.strokeWidth = strokeWidth
            val inset = strokeWidth
            rect.set(inset, inset, w - inset, h - inset)
        }

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)

            // Faint full track
            paint.color = 0x33E6C97A
            canvas.drawArc(rect, 0f, 360f, false, paint)

            // Bright moving arc on top, gold to match the game's HUD accents
            paint.color = 0xFFE6C97A.toInt()
            canvas.drawArc(rect, angle, 100f, false, paint)
        }

        override fun onDetachedFromWindow() {
            super.onDetachedFromWindow()
            stop()
        }
    }

    /**
     * The game's title screen: a full-bleed painted night scene (a castle on
     * a hill, under a moon) behind the title art, a brief "loading" beat,
     * and then a Continue button. This screen no longer auto-advances --
     * it stays up until the player taps Continue, at which point it fades
     * into the "how to play" tutorial. Pure Android views on top of the
     * (not yet visible) GameActivity surface, same approach as the tutorial
     * overlay.
     */
    private fun showSplashScreen() {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val root = findViewById<ViewGroup>(android.R.id.content)

        val overlay = FrameLayout(this).apply {
            setBackgroundColor(0xFF0B0E14.toInt())
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            isClickable = true
            isFocusable = true
        }
        applySafeInsetsPadding(overlay)

        // Full-screen painted background -- falls back to the plain dark
        // color above if the art asset is ever missing, so launch never
        // breaks.
        val bgBitmap: Bitmap? = try {
            BitmapFactory.decodeStream(assets.open("splash_bg.jpg"))
        } catch (_: Exception) {
            null
        }
        if (bgBitmap != null) {
            val bgView = ImageView(this).apply {
                setImageBitmap(bgBitmap)
                scaleType = ImageView.ScaleType.CENTER_CROP
            }
            overlay.addView(bgView, FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            ))
            // A gentle bottom-to-top scrim so the title/button stay readable
            // over whatever part of the scene sits behind them.
            val scrim = View(this).apply {
                background = GradientDrawable(
                    GradientDrawable.Orientation.BOTTOM_TOP,
                    intArrayOf(0xCC05060A.toInt(), 0x33000000, 0x00000000)
                )
            }
            overlay.addView(scrim, FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            ))
        }

        val content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
        }

        val titleBitmap: Bitmap? = try {
            BitmapFactory.decodeStream(assets.open("title_logo.png"))
        } catch (_: Exception) {
            null
        }

        if (titleBitmap != null) {
            val logo = ImageView(this).apply {
                setImageBitmap(titleBitmap)
                adjustViewBounds = true
            }
            // Landscape-safe sizing: cap by both a fraction of width and a
            // fraction of height (using the bitmap's own aspect ratio) so a
            // wide-but-short window never gets a logo taller than the
            // screen -- percent-of-width alone (the old portrait-era rule)
            // could do that once the app was locked to landscape.
            val maxWidthPx = (resources.displayMetrics.widthPixels * 0.5f).toInt()
            val maxHeightPx = (resources.displayMetrics.heightPixels * 0.30f).toInt()
            val aspect = titleBitmap.width.toFloat() / titleBitmap.height.toFloat()
            var targetWidth = maxWidthPx
            var targetHeight = (targetWidth / aspect).toInt()
            if (targetHeight > maxHeightPx) {
                targetHeight = maxHeightPx
                targetWidth = (targetHeight * aspect).toInt()
            }
            content.addView(logo, LinearLayout.LayoutParams(targetWidth, targetHeight))
        } else {
            // Fallback if the art asset is ever missing, so launch never breaks.
            val fallbackTitle = TextView(this).apply {
                text = "Kingdom of Heaven"
                setTextColor(0xFFE6C97A.toInt())
                textSize = 30f
                typeface = Typeface.DEFAULT_BOLD
                gravity = Gravity.CENTER
            }
            content.addView(fallbackTitle)
        }

        val spinner = LoadingSpinnerView(this)
        val spinnerSize = dp(36f)
        content.addView(spinner, LinearLayout.LayoutParams(spinnerSize, spinnerSize).apply {
            topMargin = dp(30f)
        })
        spinner.start()

        val loadingLabel = TextView(this).apply {
            text = "Loading the realm..."
            setTextColor(0xFFCBD6EE.toInt())
            textSize = 13f
            gravity = Gravity.CENTER
        }
        content.addView(loadingLabel, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(12f) })

        val continueButton = Button(this).apply {
            text = "Continue"
            isAllCaps = false
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                cornerRadius = dp(14f).toFloat()
                setColor(0xFFCE9B3F.toInt())
            }
            setPadding(dp(36f), dp(12f), dp(36f), dp(12f))
            alpha = 0f
            isEnabled = false
            visibility = View.GONE
            setOnClickListener {
                overlay.animate()
                    .alpha(0f)
                    .setDuration(280)
                    .withEndAction {
                        root.removeView(overlay)
                        // 2026-09-08: first login (no hero name saved yet) asks
                        // for one before anything else; every login after that
                        // already has a name, so the dialog is skipped.
                        // 2026-09-09: per the user's request, the "how to play"
                        // welcome/instructions overlay itself is now also
                        // shown only that one first time (whenever a hero name
                        // is being set for the very first time, including
                        // right after a Factory Reset -- see
                        // showSettingsOverlay()'s Factory Reset button, which
                        // clears the saved hero name for exactly this reason).
                        // Every later login with a name already on file skips
                        // straight past it.
                        val existingHeroName = getHeroName()
                        if (existingHeroName.isEmpty()) {
                            showHeroNameDialog { heroName ->
                                setHeroName(heroName)
                                showHeroNameLabel(heroName)
                                showWelcomeOverlay(heroName)
                            }
                        } else {
                            showHeroNameLabel(existingHeroName)
                        }
                    }
                    .start()
            }
        }
        content.addView(continueButton, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(30f) })

        overlay.addView(content, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { gravity = Gravity.CENTER })

        root.addView(overlay)

        // A short, purely cosmetic "loading" beat (there's a real native
        // renderer starting up underneath, so this isn't fake busywork),
        // then swap the spinner out for the Continue button and STOP --
        // unlike before, nothing here auto-advances the screen anymore.
        overlay.postDelayed({
            spinner.stop()
            spinner.animate().alpha(0f).setDuration(220).withEndAction { spinner.visibility = View.GONE }.start()
            loadingLabel.animate().alpha(0f).setDuration(220).withEndAction { loadingLabel.visibility = View.GONE }.start()
            continueButton.visibility = View.VISIBLE
            continueButton.isEnabled = true
            continueButton.animate().alpha(1f).setDuration(320).start()
        }, 900)
    }

    /**
     * Shows a one-time "how to play" panel on top of the native game surface
     * once the splash finishes. Built with plain Android views (not drawn by
     * the OpenGL renderer) so the text stays crisp regardless of the game's
     * own art, and so we don't need an in-engine font renderer just for a
     * tutorial screen. Tapping the button removes it and lets touches reach
     * the game underneath as normal.
     *
     * 2026-09-08: takes the player's hero name (set on first login via
     * showHeroNameDialog(), or already saved from a prior login) so the
     * greeting addresses them by it directly, per the user's request.
     */
    private fun showWelcomeOverlay(heroName: String) {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val root = findViewById<ViewGroup>(android.R.id.content)
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels

        val overlay = FrameLayout(this).apply {
            tag = kWelcomeOverlayTag // 2026-11-28: the first Chronicle chapter waits for this to close
            setBackgroundColor(0xAA000000.toInt())
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            isClickable = true
            isFocusable = true
        }
        applySafeInsetsPadding(overlay)

        val panelBackground = GradientDrawable().apply {
            cornerRadius = dp(20f).toFloat()
            setColor(0xF0192436.toInt())
            setStroke(dp(1.5f), 0x33FFFFFF)
        }

        // The panel used to be sized as a percentage of screen WIDTH only,
        // which was fine in portrait but, now that the game is locked to
        // landscape, made it far too wide and (with nine tips of text
        // wrapping across that width) too tall for the much shorter
        // landscape screen -- the bottom of the panel, including the play
        // button, ran off the bottom edge. It's now capped by height too,
        // and the tips list scrolls internally so the title and button
        // always stay on screen regardless of how much text there is.
        val panelWidth = minOf((screenW * 0.62f).toInt(), dp(640f))
        val panelMaxHeight = (screenH * 0.90f).toInt()

        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = panelBackground
            setPadding(dp(26f), dp(20f), dp(26f), dp(18f))
        }

        val title = TextView(this).apply {
            text = "Welcome, $heroName!"
            setTextColor(0xFFFFFFFF.toInt())
            textSize = 19f
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
        }
        panel.addView(title, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ))

        val subtitle = TextView(this).apply {
            text = "How to play"
            setTextColor(0xFF9FB3D8.toInt())
            textSize = 12f
            gravity = Gravity.CENTER
        }
        panel.addView(subtitle, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(2f); bottomMargin = dp(12f) })

        // 2026-11-28: reworded for the UAE map (palms, pearls, the island start)
        // and the Chronicle; the old "inventory button" tip is gone with that button.
        val tips = listOf(
            "You start on Abu Dhabi island with one villager. Tap them, then tap a date palm, ghaf tree or mangrove to gather wood.",
            "Gold comes from pearl beds along the shore and copper in the mountains. Tap one to send a villager there.",
            "Tap open sand to move your selected unit. Units walk around the sea; the island joins the mainland at Al Maqta.",
            "Tap more palms or pearl beds while a villager is working to queue up to 5 jobs.",
            "Tapping a villager opens their panel: level, queued jobs, and an upgrade for faster work.",
            "Once you have 100 wood, open Build in the bottom bar and build a House. Each House holds 2 villagers.",
            "Build a Farm, then tap it to plant a crop. A farm grows nothing until something is planted.",
            "Switch on Teamwork in the bottom bar and idle villagers will find work by themselves.",
            "Tap the Level strip under the top banner to read your chapter of the story.",
            "From the story card, open Emirates to find the other emirates. Clear each one's raider camp to unite it with yours.",
            "Pinch with two fingers to zoom; drag with one finger to scroll the map.",
            "Keep an eye on food. You'll get a warning if it runs low for your people."
        )

        val tipsContainer = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }
        for (tip in tips) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
            }

            val bullet = TextView(this).apply {
                text = "•"
                setTextColor(0xFFFFC24B.toInt())
                textSize = 14f
                setPadding(0, 0, dp(10f), 0)
            }
            row.addView(bullet)

            val label = TextView(this).apply {
                text = tip
                setTextColor(0xFFE9EDF5.toInt())
                textSize = 13.5f
                setLineSpacing(dp(2f).toFloat(), 1.05f)
            }
            row.addView(label, LinearLayout.LayoutParams(
                0,
                LinearLayout.LayoutParams.WRAP_CONTENT,
                1f
            ))

            tipsContainer.addView(row, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { bottomMargin = dp(8f) })
        }

        // Reserve roughly this much of the panel's max height for the
        // title/subtitle/button/padding that sit outside the scroll area,
        // and give the rest to the scrollable tips -- so the total panel
        // height stays within panelMaxHeight (keeping the button on
        // screen) no matter how many tips there are or how tall a given
        // device's landscape window is.
        val reservedHeight = dp(150f)
        val tipsAreaHeight = (panelMaxHeight - reservedHeight).coerceAtLeast(dp(100f))
        val tipsScroll = ScrollView(this).apply {
            addView(tipsContainer, ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            ))
            isVerticalScrollBarEnabled = true
        }
        panel.addView(tipsScroll, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            tipsAreaHeight
        ))

        val playButton = Button(this).apply {
            text = "Got it — let's play"
            isAllCaps = false
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                cornerRadius = dp(14f).toFloat()
                setColor(0xFF3D6BFF.toInt())
            }
            setPadding(dp(20f), dp(12f), dp(20f), dp(12f))
            setOnClickListener {
                root.removeView(overlay)
            }
        }
        panel.addView(playButton, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(12f) })

        // The panel itself stays WRAP_CONTENT: its height is title + subtitle
        // + the fixed-height tipsScroll + button + padding, which by
        // construction (tipsAreaHeight = panelMaxHeight - reservedHeight)
        // comes out at ~panelMaxHeight regardless of tip count. Forcing an
        // exact height here instead would risk clipping the button if the
        // reservedHeight estimate ever runs a little low.
        overlay.addView(panel, FrameLayout.LayoutParams(
            panelWidth,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { gravity = Gravity.CENTER })

        root.addView(overlay)
    }

    /**
     * 2026-09-08: shown once, on first login (see showSplashScreen()'s
     * Continue button), to ask the player what their hero is called. A
     * plain native AlertDialog rather than a custom overlay -- unlike the
     * splash/welcome/settings panels, this needs a real text-input field and
     * modal behavior Android already provides for free, so there's no
     * reason to hand-roll it. Blank input falls back to kDefaultHeroName
     * rather than leaving the name empty (which would keep re-prompting on
     * every future login, since getHeroName().isEmpty() is the check).
     */
    private fun showHeroNameDialog(onNamed: (String) -> Unit) {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val input = EditText(this).apply {
            hint = "e.g. Alric the Bold"
            setSingleLine(true)
            filters = arrayOf(InputFilter.LengthFilter(kMaxHeroNameLength))
        }
        val inputContainer = FrameLayout(this).apply {
            setPadding(dp(24f), dp(4f), dp(24f), dp(4f))
            addView(input)
        }

        AlertDialog.Builder(this)
            .setTitle("Name Your Hero")
            .setMessage("Every great kingdom starts with a hero. What shall we call you?")
            .setView(inputContainer)
            .setCancelable(false)
            .setPositiveButton("Begin Your Reign") { dialog, _ ->
                val typed = input.text?.toString()?.trim().orEmpty()
                val heroName = typed.ifEmpty { kDefaultHeroName }
                dialog.dismiss()
                onNamed(heroName)
            }
            .show()
    }

    /**
     * 2026-09-09: runs after the player confirms "Factory Reset" in
     * showSettingsOverlay() -- tells native code to wipe the game
     * (nativeRequestFactoryReset(), handled asynchronously on the native
     * game thread, see main.cpp), clears the saved hero name so the game
     * once again looks like a first-ever login, then immediately asks for
     * a new hero name the same way showSplashScreen()'s Continue button
     * does on a real first login, and shows the welcome/instructions
     * overlay once for this fresh game -- per the user's separate request
     * that those instructions only ever show once per game, a Factory
     * Reset is exactly the case where showing them again is correct, since
     * it *is* a new game.
     */
    private fun performFactoryReset() {
        nativeRequestFactoryReset()
        setHeroName("")
        showHeroNameDialog { heroName ->
            setHeroName(heroName)
            showHeroNameLabel(heroName)
            showWelcomeOverlay(heroName)
        }
    }

    /**
     * 2026-09-08: a small, non-interactive badge docked near the top of the
     * screen showing the player's hero name -- the "display the hero name
     * somewhere on the top banner" part of the request. It's a plain Kotlin
     * view layered on top of the native GameActivity surface (same pattern
     * as every other piece of real text in this file, since the native
     * renderer has no font rendering of its own), not literally part of the
     * native-drawn resource banner -- there's no way to hand arbitrary
     * player-entered text to the OpenGL renderer, which only knows
     * pre-baked label PNGs and digit sprites. isClickable/isFocusable are
     * left false (unlike the modal overlays elsewhere in this file) so taps
     * pass straight through to the game underneath instead of being
     * swallowed by this label.
     */
    private fun showHeroNameLabel(name: String) {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val existingText = heroNameOverlayView
        if (existingText != null) {
            existingText.text = name
            return
        }

        val root = findViewById<ViewGroup>(android.R.id.content)

        // 2026-09-27: per the user's request, the hero *is* the King, so the
        // generic soldier_idle.png stand-in avatar is replaced with two real
        // King portraits -- king_happy.png/king_sad.png, both pre-cropped
        // into a circular gold-ringed medallion (there's no letter font here
        // for a caption, so the circular framing + gold ring is what reads
        // as "portrait" rather than just another square icon). Which one
        // shows is polled from native code (see kingMoodPollRunnable's doc
        // comment) rather than decided here -- this Activity has no view
        // into GameLogic's live state on its own.
        kingHappyBitmap = try {
            BitmapFactory.decodeStream(assets.open("king_happy.png"))
        } catch (e: Exception) {
            null
        }
        kingSadBitmap = try {
            BitmapFactory.decodeStream(assets.open("king_sad.png"))
        } catch (e: Exception) {
            null
        }
        kingIsCurrentlySad = false
        val king = ImageView(this).apply {
            setImageBitmap(kingHappyBitmap)
            scaleType = ImageView.ScaleType.FIT_CENTER
        }
        kingPortraitView = king

        val label = TextView(this).apply {
            text = name
            setTextColor(0xFFFFE9B8.toInt())
            textSize = 12f
            typeface = Typeface.DEFAULT_BOLD
            // 2026-09-27: a text shadow instead of the old pill background
            // -- the King's own medallion now carries the framing, and a
            // second background box right next to it read as visual clutter.
            setShadowLayer(dp(2.5f).toFloat(), 0f, 0f, 0xFF000000.toInt())
        }
        heroNameOverlayView = label

        // 2026-09-27: per the user's request, tapping the King's badge
        // (portrait + name together, same hit area) opens an info popup
        // with his stats, and offers a way to rename him from there --
        // isClickable/isFocusable flip to true here (they were false above
        // so taps passed through to the game underneath before this
        // feature existed).
        val badge = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            isClickable = true
            isFocusable = true
            setOnClickListener { showKingInfoPopup() }
        }

        // 2026-09-27: per the user's request to make the portrait "a bit
        // bigger than the size of the banner" -- kBottomMenuHalfHeight
        // (0.28 world units, see Renderer.h) times 2 over the
        // +/-kProjectionHalfHeight=2.0 projection span is 14% of the screen
        // height for the banner's own height; the King's circle is sized to
        // ~1.25x that, so it visibly overlaps the banner's top/bottom edges
        // rather than fitting flush inside it.
        val screenH = resources.displayMetrics.heightPixels
        val bannerHeightPx = screenH * 0.14f
        val kingDiameterPx = (bannerHeightPx * 1.25f).toInt()

        badge.addView(label, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { rightMargin = dp(8f) })
        badge.addView(king, LinearLayout.LayoutParams(kingDiameterPx, kingDiameterPx))
        heroNameOverlayContainer = badge

        // 2026-09-27: moved from the top banner (center) to the bottom
        // banner's right side, per the user's request. The bottom menu bar
        // sits at world Y = kBottomMenuY = -1.62 (see Renderer.h) inside the
        // same +/-kProjectionHalfHeight=2.0 projection statRowY() uses for
        // the top banner -- i.e. 9.5% of the screen height up from the
        // bottom edge, mirroring statRowY()'s 9.5%-down-from-top. This badge
        // has no matching native geometry constant to import, so that
        // fraction is reproduced here (same as before); if the native
        // bottom-menu's vertical position ever changes, the calculation
        // below must be updated to match. Anchored to the screen's bottom-
        // right corner rather than tracking the bottom menu's horizontal
        // scroll -- the badge represents the player/King, not one of the
        // scrollable menu's cells, so it stays fixed while that bar scrolls
        // underneath it.
        val bannerCenterFromBottomPx = screenH * 0.095f
        val marginBottomPx = maxOf(dp(2f), (bannerCenterFromBottomPx - kingDiameterPx / 2f).toInt())
        root.addView(badge, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply {
            gravity = Gravity.BOTTOM or Gravity.END
            bottomMargin = marginBottomPx
            marginEnd = dp(10f)
        })

        // Start polling native code for the King's mood now that the badge
        // (and its two cached bitmaps) exist -- see kingMoodPollRunnable's
        // doc comment. Removed again in onDestroy().
        kingMoodHandler.removeCallbacks(kingMoodPollRunnable)
        kingMoodHandler.post(kingMoodPollRunnable)

        // 2026-09-27: idle breathing animation, see kingIdleAnimator's doc
        // comment -- started once the view has actually been added to the
        // layout above rather than before, so it has a real size/pivot to
        // animate around.
        startKingIdleAnimation(king)
    }

    /**
     * 2026-09-27: see kingIdleAnimator's doc comment above. A slow (1.4s
     * half-cycle), small (6% scale, ~4dp bob) loop -- meant to read as "the
     * portrait is alive," not to draw attention away from the game itself,
     * so it's deliberately subtle rather than a bouncy/attention-grabbing
     * motion. Scale pivot defaults to the view's center, which is exactly
     * what a "breathing" pulse wants.
     */
    private fun startKingIdleAnimation(view: ImageView) {
        kingIdleAnimator?.cancel()
        val density = resources.displayMetrics.density
        val scaleX = PropertyValuesHolder.ofFloat(View.SCALE_X, 1.0f, 1.06f)
        val scaleY = PropertyValuesHolder.ofFloat(View.SCALE_Y, 1.0f, 1.06f)
        val bob = PropertyValuesHolder.ofFloat(View.TRANSLATION_Y, 0f, -4f * density)
        kingIdleAnimator = ObjectAnimator.ofPropertyValuesHolder(view, scaleX, scaleY, bob).apply {
            duration = 1400L
            repeatCount = ValueAnimator.INFINITE
            repeatMode = ValueAnimator.REVERSE
            interpolator = AccelerateDecelerateInterpolator()
            start()
        }
    }

    /**
     * 2026-09-27: small holder for nativeGetThreatInfo()'s unpacked result
     * (see parseThreatInfo() below) -- x/y are only meaningful when
     * hasThreat is true, same "the other fields are meaningless otherwise"
     * convention as the native-side snapshot this mirrors.
     */
    private data class ThreatInfo(val hasThreat: Boolean, val description: String, val x: Float, val y: Float)

    /**
     * 2026-09-27: unpacks nativeGetThreatInfo()'s "hasThreat|description|x|y"
     * string (see that function's doc comment for why it's packed this way)
     * into a ThreatInfo. Deliberately permissive -- any malformed/short
     * result (native side not ready yet, same class of failure
     * showKingInfoPopup() already guards nativeGetKingdomStats() against)
     * just comes back as "no threat" rather than throwing, since a missing
     * attack callout is a lot less jarring than a crashed popup.
     */
    private fun parseThreatInfo(raw: String): ThreatInfo {
        val parts = raw.split("|")
        if (parts.size < 4 || parts[0] != "1") return ThreatInfo(false, "", 0f, 0f)
        val x = parts[2].toFloatOrNull() ?: return ThreatInfo(false, "", 0f, 0f)
        val y = parts[3].toFloatOrNull() ?: return ThreatInfo(false, "", 0f, 0f)
        return ThreatInfo(true, parts[1], x, y)
    }

    /**
     * 2026-09-27: per the user's request -- tapping the King's badge (see
     * showHeroNameLabel()'s onClickListener above) shows his current stats:
     * farmers, army (with its health), wealth, level progress, lifetime
     * kills, palace level, wonders built, and time played. The report
     * itself is built natively (nativeGetKingdomStats(), see its doc
     * comment) -- this just wraps it in a titled AlertDialog with a Rename
     * option, the same visual language as every other modal in this file.
     *
     * 2026-09-27 (follow-up): per the user's further request -- when the
     * King is sad specifically because of a nearby attack (not just a food
     * shortage), the message now leads with a short callout naming the
     * threat (see GameLogic::getNearbyThreatInfo()), and a third "Locate"
     * button appears that pans the game camera straight to it
     * (nativeFocusCameraOnThreat()) and closes the popup so the player can
     * immediately see what's happening. Absent entirely when there's no
     * attack right now, so a happy King (or one only sad over food) sees
     * exactly the same two-button popup as before.
     */
    private fun showKingInfoPopup() {
        val heroName = getHeroName().ifEmpty { kDefaultHeroName }
        val stats = try {
            nativeGetKingdomStats()
        } catch (e: Exception) {
            "" // native side not ready yet (e.g. tapped an instant after cold start) -- fail quiet, not crash
        }
        val threat = try {
            parseThreatInfo(nativeGetThreatInfo())
        } catch (e: Exception) {
            ThreatInfo(false, "", 0f, 0f)
        }
        val statsBody = stats.ifEmpty { "The kingdom's records are still being drawn up -- try again in a moment." }
        val message = if (threat.hasThreat) "⚠ ${threat.description}\n\n$statsBody" else statsBody

        val builder = AlertDialog.Builder(this)
            .setTitle(heroName)
            .setMessage(message)
            .setPositiveButton("Rename") { dialog, _ ->
                dialog.dismiss()
                showRenameHeroDialog()
            }
            .setNegativeButton("Close", null)
        if (threat.hasThreat) {
            builder.setNeutralButton("Locate") { dialog, _ ->
                dialog.dismiss()
                try {
                    nativeFocusCameraOnThreat(threat.x, threat.y)
                } catch (e: Exception) {
                    // native side not ready -- nothing to fall back to, fail quiet like every other native* call here
                }
            }
        }
        builder.show()
    }

    /**
     * 2026-09-27: the actual rename flow, offered from showKingInfoPopup()'s
     * "Rename" button. Deliberately its own function rather than reusing
     * showHeroNameDialog() as-is -- that one is the mandatory first-login/
     * factory-reset prompt (setCancelable(false), no pre-filled text, no
     * way to back out); this one is an optional mid-game rename, so it's
     * cancelable and starts pre-filled with the current name.
     */
    private fun showRenameHeroDialog() {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val input = EditText(this).apply {
            hint = "e.g. Alric the Bold"
            setSingleLine(true)
            filters = arrayOf(InputFilter.LengthFilter(kMaxHeroNameLength))
            setText(getHeroName().ifEmpty { kDefaultHeroName })
            setSelection(text?.length ?: 0)
        }
        val inputContainer = FrameLayout(this).apply {
            setPadding(dp(24f), dp(4f), dp(24f), dp(4f))
            addView(input)
        }

        AlertDialog.Builder(this)
            .setTitle("Rename Your Hero")
            .setMessage("What shall the kingdom call you now?")
            .setView(inputContainer)
            .setCancelable(true)
            .setPositiveButton("Save") { dialog, _ ->
                val typed = input.text?.toString()?.trim().orEmpty()
                val newName = typed.ifEmpty { kDefaultHeroName }
                setHeroName(newName)
                showHeroNameLabel(newName)
                dialog.dismiss()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    /**
     * Settings panel opened from the right menu's Settings row (see
     * openSettings() above) -- Sound, Display Name, About the Game, and
     * Contact for Support, all in one scrollable panel. Same visual
     * language and construction as showWelcomeOverlay() (a dark scrim, a
     * centered rounded panel, safe-inset padding), since this is the same
     * "plain Android views on top of the native surface" pattern used
     * throughout this file for anything needing real text.
     *
     * Sound is now controlled entirely here rather than round-tripping
     * through native code the way the old top-corner Volume button did --
     * this class already owns backgroundMusicPlayer/chopLoopPlayer and the
     * persisted SharedPreferences volume (see setMusicVolume() above), so
     * there's no reason to call back into C++ just to change a value that
     * lives up here anyway. Display Name shows the player's hero name (see
     * getHeroName()/showHeroNameDialog()).
     */
    private fun showSettingsOverlay() {
        val density = resources.displayMetrics.density
        fun dp(value: Float): Int = (value * density).toInt()

        val root = findViewById<ViewGroup>(android.R.id.content)
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels

        val overlay = FrameLayout(this).apply {
            tag = kClosableOverlayTag // 2026-10-17: Back closes it (see setupBackButton())
            setBackgroundColor(0xAA000000.toInt())
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            isClickable = true
            isFocusable = true
        }
        applySafeInsetsPadding(overlay)

        val panelBackground = GradientDrawable().apply {
            cornerRadius = dp(20f).toFloat()
            setColor(0xF0192436.toInt())
            setStroke(dp(1.5f), 0x33FFFFFF)
        }

        val panelWidth = minOf((screenW * 0.62f).toInt(), dp(640f))
        val panelMaxHeight = (screenH * 0.90f).toInt()

        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = panelBackground
            setPadding(dp(26f), dp(20f), dp(26f), dp(18f))
        }

        val title = TextView(this).apply {
            text = "Settings"
            setTextColor(0xFFFFFFFF.toInt())
            textSize = 19f
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
        }
        panel.addView(title, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(14f) })

        fun sectionLabel(text: String): TextView = TextView(this).apply {
            this.text = text
            setTextColor(0xFFFFC24B.toInt())
            textSize = 13f
            typeface = Typeface.DEFAULT_BOLD
        }

        val scrollContent = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }

        // --- Sound -----------------------------------------------------
        scrollContent.addView(sectionLabel("Sound"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })

        val volumeRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val volumePercentLabel = TextView(this).apply {
            val startPercent = (getMusicVolume() * 100f).toInt()
            text = "$startPercent%"
            setTextColor(0xFFE9EDF5.toInt())
            textSize = 13f
            minWidth = dp(40f)
        }
        val volumeSeekBar = SeekBar(this).apply {
            max = 100
            progress = (getMusicVolume() * 100f).toInt()
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                    if (!fromUser) return
                    volumePercentLabel.text = "$progress%"
                    setMusicVolume(progress / 100f)
                }
                override fun onStartTrackingTouch(seekBar: SeekBar?) {}
                override fun onStopTrackingTouch(seekBar: SeekBar?) {}
            })
        }
        volumeRow.addView(volumeSeekBar, LinearLayout.LayoutParams(
            0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f
        ))
        volumeRow.addView(volumePercentLabel, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = dp(10f) })
        scrollContent.addView(volumeRow, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Messages -------------------------------------------------
        // 2026-09-11: per the user's request ("add a enable and disable
        // option for messages in the settings section") -- toggles the
        // in-game Toast alerts (build results, raids, hires, etc. -- see
        // showGameMessage()) on/off. Purely a Kotlin-side preference; native
        // code keeps requesting messages exactly as before, this just gates
        // whether they're actually shown.
        scrollContent.addView(sectionLabel("Messages"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        val messagesRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val messagesLabel = TextView(this).apply {
            text = "Show in-game messages"
            setTextColor(0xFFE9EDF5.toInt())
            textSize = 13.5f
        }
        val messagesSwitch = Switch(this).apply {
            isChecked = getMessagesEnabled()
            setOnCheckedChangeListener { _, isChecked -> setMessagesEnabled(isChecked) }
        }
        messagesRow.addView(messagesLabel, LinearLayout.LayoutParams(
            0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f
        ))
        messagesRow.addView(messagesSwitch, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = dp(10f) })
        scrollContent.addView(messagesRow, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Display Name -------------------------------------------------
        // 2026-09-08: now shows the player's own hero name (set on first
        // login, see showHeroNameDialog()) rather than the game's static
        // title -- KOH does have a player-identity concept now.
        scrollContent.addView(sectionLabel("Display Name"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        scrollContent.addView(TextView(this).apply {
            val heroName = getHeroName()
            text = heroName.ifEmpty { kDefaultHeroName }
            setTextColor(0xFFE9EDF5.toInt())
            textSize = 14f
        }, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- About the Game ----------------------------------------------
        scrollContent.addView(sectionLabel("About the Game"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        scrollContent.addView(TextView(this).apply {
            text = "Build a kingdom from a single villager: gather wood, gold, and food, " +
                "raise houses and farms, train soldiers, fend off wolves and raiders, and " +
                "raise grand monuments as your realm grows."
            setTextColor(0xFFE9EDF5.toInt())
            textSize = 13.5f
            setLineSpacing(dp(2f).toFloat(), 1.05f)
        }, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Version ------------------------------------------------------
        // 2026-10-10: the "add the version of the game in the settings
        // section" request from 2026-09-08, finally done. Read from the
        // installed package at runtime (versionName/versionCode in
        // app/build.gradle.kts) rather than BuildConfig, which this project
        // doesn't generate -- so bumping the numbers in Gradle for a release
        // is all it takes for this row to follow.
        val versionText = try {
            @Suppress("DEPRECATION")
            val info = packageManager.getPackageInfo(packageName, 0)
            "${info.versionName ?: "?"} (build ${info.longVersionCode})"
        } catch (_: Exception) {
            "Unknown"
        }
        scrollContent.addView(sectionLabel("Version"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        scrollContent.addView(TextView(this).apply {
            text = versionText
            setTextColor(0xFFE9EDF5.toInt())
            textSize = 14f
        }, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Privacy Policy -------------------------------------------------
        // 2026-10-17: Google Play requires a link to the privacy policy inside
        // the app as well as on the store listing. Opens kPrivacyPolicyUrl in
        // the phone's browser.
        scrollContent.addView(sectionLabel("Privacy Policy"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        scrollContent.addView(TextView(this).apply {
            text = "View our privacy policy"
            setTextColor(0xFF7FB2FF.toInt())
            textSize = 14f
            paintFlags = paintFlags or Paint.UNDERLINE_TEXT_FLAG
            isClickable = true
            setOnClickListener {
                try {
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(kPrivacyPolicyUrl)))
                } catch (_: Exception) {
                    // No browser available -- nothing sensible to fall back to.
                }
            }
        }, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Contact for Support ------------------------------------------
        scrollContent.addView(sectionLabel("Contact for Support"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        val supportEmail = "maximozzilla@gmail.com"
        val contactRow = TextView(this).apply {
            text = supportEmail
            setTextColor(0xFF7FB2FF.toInt())
            textSize = 14f
            isClickable = true
            setOnClickListener {
                try {
                    val intent = Intent(Intent.ACTION_SENDTO).apply {
                        data = Uri.parse("mailto:$supportEmail")
                        putExtra(Intent.EXTRA_SUBJECT, "Kingdom of Heaven -- Support")
                    }
                    startActivity(intent)
                } catch (_: Exception) {
                    // No mail app installed, or some other resolver failure --
                    // this is a "nice to have" convenience tap, not something
                    // worth crashing over. The email address is still visible
                    // and copyable-by-eye on screen either way.
                }
            }
        }
        scrollContent.addView(contactRow, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(18f) })

        // --- Factory Reset --------------------------------------------------
        // 2026-09-09: per the user's request -- wipes every villager,
        // soldier, house, farm, and the Eiffel Tower, and resets wood/gold/
        // food/xp ("the scores") back to zero, same as a brand-new install.
        // A destructive, irreversible action, so it gets its own red button
        // plus a confirmation dialog rather than firing straight from this
        // panel -- the same caution the "Delete" button in the person popup
        // uses for demolishing a single building, just for the whole game
        // this time. See nativeRequestFactoryReset()/resetGameAfterFactoryReset()
        // for what actually happens once confirmed.
        scrollContent.addView(sectionLabel("Danger Zone"), LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4f) })
        scrollContent.addView(TextView(this).apply {
            text = "Permanently erases this kingdom -- every villager, soldier, and building, " +
                "and all wood, gold, food, and score -- and starts a brand-new game."
            setTextColor(0xFFB9C2D6.toInt())
            textSize = 12.5f
            setLineSpacing(dp(2f).toFloat(), 1.05f)
        }, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(8f) })
        val factoryResetButton = Button(this).apply {
            text = "Factory Reset"
            isAllCaps = false
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                cornerRadius = dp(14f).toFloat()
                setColor(0xFFB6402F.toInt())
            }
            setPadding(dp(20f), dp(10f), dp(20f), dp(10f))
            setOnClickListener {
                AlertDialog.Builder(this@MainActivity)
                    .setTitle("Factory Reset?")
                    .setMessage("This permanently deletes your entire kingdom -- every " +
                        "villager, soldier, and building, plus all wood, gold, food, and " +
                        "score -- and cannot be undone. Continue?")
                    .setCancelable(true)
                    .setPositiveButton("Erase Everything") { dialog, _ ->
                        dialog.dismiss()
                        root.removeView(overlay)
                        performFactoryReset()
                    }
                    .setNegativeButton("Cancel") { dialog, _ -> dialog.dismiss() }
                    .show()
            }
        }
        scrollContent.addView(factoryResetButton, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ))

        // Same "reserve space for what's outside the scroll area, give the
        // rest to a scrolling middle section" approach as showWelcomeOverlay(),
        // so the title and close button always stay on screen regardless of
        // how tall this content or a given device's landscape window is.
        val reservedHeight = dp(140f)
        val scrollAreaHeight = (panelMaxHeight - reservedHeight).coerceAtLeast(dp(120f))
        val settingsScroll = ScrollView(this).apply {
            addView(scrollContent, ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            ))
            isVerticalScrollBarEnabled = true
        }
        panel.addView(settingsScroll, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            scrollAreaHeight
        ))

        val closeButton = Button(this).apply {
            text = "Close"
            isAllCaps = false
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                cornerRadius = dp(14f).toFloat()
                setColor(0xFF3D6BFF.toInt())
            }
            setPadding(dp(20f), dp(12f), dp(20f), dp(12f))
            setOnClickListener {
                root.removeView(overlay)
            }
        }
        panel.addView(closeButton, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = dp(14f) })

        overlay.addView(panel, FrameLayout.LayoutParams(
            panelWidth,
            ViewGroup.LayoutParams.WRAP_CONTENT
        ).apply { gravity = Gravity.CENTER })

        root.addView(overlay)
    }
}
