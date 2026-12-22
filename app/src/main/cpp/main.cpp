#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <game-activity/GameActivity.h>

#include "AndroidOut.h"
#include "GameLogic.h"
#include "Renderer.h"

extern "C" {

// --- Persistent game state ---------------------------------------------
//
// The user asked that wood/gold/food/xp and every villager/soldier/building
// ("the scores") survive the app being minimized or fully closed, and keep
// progressing (jobs still gathering/building/fighting) for as long as the
// process is alive in the background, not just while a window is on
// screen.
//
// Previously, handle_cmd() created a *new* Renderer (which itself owned a
// brand-new GameLogic) on every APP_CMD_INIT_WINDOW and deleted it on every
// APP_CMD_TERM_WINDOW -- i.e. every single minimize/restore cycle silently
// reset the entire game. To fix that, GameLogic now lives here, in
// android_main, for the whole lifetime of the process: it's created once,
// outlives any number of window create/destroy cycles, and is only handed
// to each Renderer as a non-owning pointer (see Renderer.h).
static std::unique_ptr<GameLogic> gGame;
static std::string gSavePath;
static bool gSavePathResolved = false;

// 2026-09-09: set (from the UI thread, via the JNI entry point below) when
// the player confirms "Factory Reset" in the Kotlin-side Settings overlay.
// A plain atomic flag rather than touching gGame directly from the UI
// thread -- gGame is otherwise only ever read/written from the single
// native game thread running android_main() below (no mutex protects it
// anywhere in this file), so an atomic "please reset" signal checked once
// per loop iteration on that same thread is what keeps this safe, the same
// hand-off pattern GameActivity itself uses for input events.
static std::atomic<bool> gFactoryResetRequested{false};

// 2026-09-27: mirrors gGame's "is the kingdom in trouble right now" state
// for the King portrait badge (see MainActivity.kt's showHeroNameLabel()),
// which lives on the Kotlin/UI thread and has no direct access to gGame
// (only ever touched from this native game thread, same as
// gFactoryResetRequested above). Updated once per loop iteration below;
// read from Kotlin via nativeIsKingSad(), polled on a timer rather than
// pushed, since a mood swing a second or two late is imperceptible.
static std::atomic<bool> gKingIsSad{false};

// 2026-09-27: a snapshot of GameLogic::getKingdomStatsSummary() for the
// King-info popup the user asked for ("clicking the king shows a popup with
// his total farmers, his wealth, his army, and his health"). A plain
// std::string can't be an atomic like gKingIsSad above, so this is guarded
// by a small mutex instead -- still never lets the UI thread touch gGame
// directly, same invariant as every other cross-thread value in this file.
// Refreshed once per native game-thread loop iteration, right next to the
// gKingIsSad update below; read (once, when the popup opens, not polled) via
// nativeGetKingdomStats().
static std::mutex gKingdomStatsMutex;
static std::string gKingdomStatsSnapshot;

// 2026-09-27: per the user's request -- when the King is sad because of an
// attack, the King-info popup should say what's wrong and offer a way to
// see where. Snapshot of GameLogic::getNearbyThreatInfo(), same cadence and
// cross-thread rule as gKingdomStatsSnapshot just above (refreshed once per
// native game-thread loop iteration, read once via nativeGetThreatInfo()
// when the popup opens). gThreatInfoHasThreat is false whenever the King is
// happy, or sad only over food -- the other three fields are meaningless
// (left at their last value) in that case, same as the description already
// being "invalid" if you ignore the bool.
static std::mutex gThreatInfoMutex;
static bool gThreatInfoHasThreat = false;
static std::string gThreatInfoDescription;
static float gThreatInfoX = 0.0f;
static float gThreatInfoY = 0.0f;

// 2026-09-27: the "Locate" button on the King-info popup's attack
// description sets this (via nativeFocusCameraOnThreat()) to hand a target
// world position from the UI thread to the native game thread, which owns
// the Renderer and its camera -- same one-way hand-off shape as
// gFactoryResetRequested above, just carrying a position along with the
// flag. Consumed once per loop iteration by
// focusCameraOnThreatIfRequested() below.
// 2026-10-17: snapshot of GameLogic::getAchievementsSnapshot() for the
// redesigned (native Android) Achievements screen -- same cadence and
// cross-thread rule as gKingdomStatsSnapshot above. Read once via
// nativeGetAchievementsSnapshot() when the screen opens.
static std::mutex gAchievementsMutex;
static std::string gAchievementsSnapshot;

// 2026-10-17: a fallen hero tapped on that screen (Call to the Ancestors).
// Set from the UI thread by nativeInvokeAncestorBlessing(), consumed once
// per loop iteration on the game thread by
// invokeAncestorBlessingIfRequested() below, which is the only place
// tryInvokeAncestorBlessing() is called from now. -1 = nothing pending.
static std::atomic<int> gBlessingRequestIndex{-1};

// 2026-11-28 (emirates): Emirates screen data (GameLogic::getRegionsSnapshot(),
// refreshed on the game thread like gAchievementsSnapshot) and its
// "Send army" request (region id, -1 = none), consumed on the game thread.
static std::mutex gRegionsMutex;
static std::string gRegionsSnapshot;
static std::atomic<int> gSendArmyRegion{-1};

// 2026-10-17: Android Back button support. gNativePopupOpen mirrors
// Renderer::isAnyPopupOpen() once per loop iteration so the UI thread can
// decide, without touching the Renderer, whether Back should close an
// in-game panel or offer to leave the game (nativeIsAnyGamePopupOpen()).
// gCloseNativePopupsRequested is set by nativeCloseGamePopups() and
// consumed in the loop by syncGamePopupsForBackButton() below.
static std::atomic<bool> gNativePopupOpen{false};
static std::atomic<bool> gCloseNativePopupsRequested{false};

static std::mutex gCameraFocusMutex;
static bool gCameraFocusRequested = false;
static float gCameraFocusX = 0.0f;
static float gCameraFocusY = 0.0f;

// How often to write the save file as a safety net while the app is
// running (in case Android kills the whole process outright while
// backgrounded, rather than just tearing down the window -- there's no
// TERM_WINDOW/PAUSE event in that case to hook a save onto).
constexpr double kPeriodicSaveIntervalSeconds = 15.0;

/*!
 * Asks the Kotlin side (MainActivity.getSaveFilePath()) where the save file
 * should live, via JNI. Mirrors the attach/call/detach pattern used by
 * Renderer::showAndroidMessage() -- this runs on the native game thread,
 * which has no JNIEnv already attached (unlike app_->activity->env).
 * Returns an empty string on any failure, in which case persistence is
 * silently skipped for this run rather than crashing the app over it.
 */
static std::string resolveSaveFilePath(android_app *pApp) {
    if (!pApp || !pApp->activity || !pApp->activity->vm || !pApp->activity->javaGameActivity) {
        return "";
    }

    JavaVM *vm = pApp->activity->vm;
    JNIEnv *env = nullptr;
    jint attachResult = vm->AttachCurrentThread(&env, nullptr);
    if (attachResult != JNI_OK || env == nullptr) {
        return "";
    }

    std::string result;
    jobject activityObj = pApp->activity->javaGameActivity;
    jclass activityClass = env->GetObjectClass(activityObj);
    if (activityClass) {
        jmethodID method = env->GetMethodID(activityClass, "getSaveFilePath", "()Ljava/lang/String;");
        if (method) {
            auto jpath = (jstring) env->CallObjectMethod(activityObj, method);
            if (jpath) {
                const char *chars = env->GetStringUTFChars(jpath, nullptr);
                if (chars) {
                    result = chars;
                    env->ReleaseStringUTFChars(jpath, chars);
                }
                env->DeleteLocalRef(jpath);
            }
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
    return result;
}

/*!
 * Creates the persistent GameLogic the first time it's needed and loads any
 * existing save. Any offline time since that save is only *queued* here
 * (GameLogic::beginCatchUp()) rather than actually simulated -- that used to
 * happen right in this function, in one uninterrupted blocking loop, before
 * a single frame had ever been rendered. On a slow phone, fast-forwarding a
 * multi-hour gap that way (thousands of back-to-back update() calls with no
 * window/EGL surface yet to draw anything to) is exactly what produced the
 * reported "black screen for 10 minutes" on startup. The actual catch-up
 * work now happens in small per-frame chunks inside Renderer::render(),
 * once the window/Renderer below exists to show a loading screen while it
 * runs -- see GameLogic::processCatchUpChunk()'s doc comment.
 */
static void ensureGameCreated(android_app *pApp) {
    if (gGame) return;

    gGame = std::make_unique<GameLogic>(20, 20);

    if (!gSavePathResolved) {
        gSavePath = resolveSaveFilePath(pApp);
        gSavePathResolved = true;
    }

    if (!gSavePath.empty() && gGame->loadFromFile(gSavePath)) {
        auto nowEpoch = (int64_t) std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        int64_t elapsed = nowEpoch - gGame->getLastSaveEpochSeconds();
        if (elapsed > 0) {
            gGame->beginCatchUp((float) elapsed);
        }
    }
}

static void saveGameIfPossible() {
    if (gGame && !gSavePath.empty()) {
        gGame->saveToFile(gSavePath);
    }
}

/*!
 * 2026-09-09: checked once per android_main() loop iteration (the single
 * native game thread), so it always runs from the same thread that reads
 * and writes gGame everywhere else in this file, never concurrently with
 * it. If the Kotlin-side "Factory Reset" confirmation set the flag (see
 * Java_com_koh_myapplication_MainActivity_nativeRequestFactoryReset
 * below), wipes gGame back to a brand-new game (GameLogic::resetToDefaults())
 * and immediately writes that wiped state to disk -- without the explicit
 * save here, the reset would only live in memory and the old save would
 * silently come back on the next cold start. Also clears the Renderer's own
 * UI-only state (selection, popups, build mode, camera) if a window/Renderer
 * currently exists, so the screen doesn't show stale UI pointed at entities
 * that no longer exist.
 */
static void performFactoryResetIfRequested(android_app *pApp) {
    if (!gFactoryResetRequested.exchange(false)) return;
    if (!gGame) return;

    gGame->resetToDefaults();
    saveGameIfPossible();

    if (pApp && pApp->userData) {
        auto *pRenderer = reinterpret_cast<Renderer *>(pApp->userData);
        pRenderer->resetUiStateForFactoryReset();
    }
}

/*!
 * 2026-09-27: mirrors performFactoryResetIfRequested() above -- checked once
 * per native game-thread loop iteration, consumes gCameraFocusRequested (see
 * its doc comment) and, only if a window/Renderer currently exists, pans the
 * camera to the requested world position via Renderer::focusCameraOn(). A
 * no-op (does nothing, doesn't even clear the request) if there's currently
 * no window -- e.g. the app was backgrounded between the popup opening and
 * the button tap somehow reaching here -- so the pan simply happens next
 * time a window does exist rather than being silently dropped.
 */
static void focusCameraOnThreatIfRequested(android_app *pApp) {
    if (!pApp || !pApp->userData) return;

    bool requested;
    float x, y;
    {
        std::lock_guard<std::mutex> lock(gCameraFocusMutex);
        requested = gCameraFocusRequested;
        x = gCameraFocusX;
        y = gCameraFocusY;
        if (requested) gCameraFocusRequested = false;
    }
    if (!requested) return;

    auto *pRenderer = reinterpret_cast<Renderer *>(pApp->userData);
    pRenderer->focusCameraOn(x, y);
}

/*!
 * 2026-10-17: consumes gBlessingRequestIndex (see its doc comment). The
 * screen only offers heroes when the blessing is available, and
 * tryInvokeAncestorBlessing() queues its own message naming the hero on
 * success; a request that lost a race (already used today) is just dropped.
 */
/*!
 * 2026-10-17: see gNativePopupOpen's doc comment. Closes the game's panels
 * if Back asked for it, then republishes whether any are still open. With
 * no window (no Renderer) nothing can be open.
 */
static void syncGamePopupsForBackButton(android_app *pApp) {
    if (!pApp || !pApp->userData) {
        gCloseNativePopupsRequested.store(false);
        gNativePopupOpen.store(false);
        return;
    }
    auto *pRenderer = reinterpret_cast<Renderer *>(pApp->userData);
    if (gCloseNativePopupsRequested.exchange(false)) {
        pRenderer->closeAllPopups();
    }
    gNativePopupOpen.store(pRenderer->isAnyPopupOpen());
}

static void sendArmyToRegionIfRequested() {
    int region = gSendArmyRegion.exchange(-1);
    if (region < 0 || !gGame) return;
    gGame->sendArmyToRegion(region);
}

static void invokeAncestorBlessingIfRequested() {
    int index = gBlessingRequestIndex.exchange(-1);
    if (index < 0 || !gGame) return;
    gGame->tryInvokeAncestorBlessing(index);
}

/*!
 * Handles commands sent to this Android application
 * @param pApp the app the commands are coming from
 * @param cmd the command to handle
 */
void handle_cmd(android_app *pApp, int32_t cmd) {
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            // A new window is created, associate a renderer with it. The
            // renderer no longer owns the game state -- it's handed the
            // single long-lived GameLogic instance (created lazily here on
            // first use, e.g. covering a cold start with no window yet).
            ensureGameCreated(pApp);
            pApp->userData = new Renderer(pApp, gGame.get());
            break;
        case APP_CMD_TERM_WINDOW:
            // The window is being destroyed (e.g. the app was minimized).
            // Only the Renderer (GL context, textures, etc.) goes away --
            // gGame is untouched and keeps existing so the background
            // update loop below can keep simulating it. Save now too, as
            // a matter of course, since "minimized" is one of the moments
            // the user asked progress to be preserved from.
            if (pApp->userData) {
                auto *pRenderer = reinterpret_cast<Renderer *>(pApp->userData);
                pApp->userData = nullptr;
                delete pRenderer;
            }
            saveGameIfPossible();
            break;
        case APP_CMD_PAUSE:
        case APP_CMD_STOP:
        case APP_CMD_SAVE_STATE:
        case APP_CMD_DESTROY:
            // Any of these can be the last callback we get before the OS
            // kills the process outright, so save defensively on all of
            // them rather than trying to guess which one a given Android
            // version/OEM will actually deliver.
            saveGameIfPossible();
            break;
        default:
            break;
    }
}

/*!
 * 2026-09-09: JNI entry point Kotlin calls directly (see MainActivity's
 * `external fun nativeRequestFactoryReset()` and the Factory Reset button
 * in showSettingsOverlay()) when the player confirms wiping their progress.
 * Runs on the UI thread, so it must NOT touch gGame itself -- it only sets
 * the atomic flag performFactoryResetIfRequested() above picks up on the
 * native game thread on its next loop iteration. Unlike every other JNI
 * call in this file (all of which go native -> Kotlin, attach/call/detach),
 * this is the one Kotlin -> native call, so it's declared JNIEXPORT/JNICALL
 * and named to match Java's expected symbol instead.
 */
JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeRequestFactoryReset(JNIEnv *env, jobject activity) {
    gFactoryResetRequested.store(true);
}

/*!
 * 2026-09-27: Kotlin -> native JNI call the King-portrait badge polls
 * periodically (see MainActivity.kt's showHeroNameLabel()) to decide
 * whether to show the happy or sad King image. Just reads the atomic
 * gKingIsSad kept up to date once per android_main() loop iteration below --
 * never touches gGame directly from this (UI) thread.
 */
JNIEXPORT jboolean JNICALL
Java_com_koh_myapplication_MainActivity_nativeIsKingSad(JNIEnv *env, jobject activity) {
    return gKingIsSad.load() ? JNI_TRUE : JNI_FALSE;
}

/*!
 * 2026-09-27: Kotlin -> native JNI call the King-info popup makes once, the
 * moment the player taps the King's portrait badge -- returns a snapshot
 * multi-line report (see GameLogic::getKingdomStatsSummary()'s doc comment)
 * of farmers/army/health/wealth/level/kills/palace/wonders/playtime. Just
 * copies gKingdomStatsSnapshot under its mutex -- never touches gGame
 * directly from this (UI) thread, same rule as nativeIsKingSad() above.
 */
JNIEXPORT jstring JNICALL
Java_com_koh_myapplication_MainActivity_nativeGetKingdomStats(JNIEnv *env, jobject activity) {
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(gKingdomStatsMutex);
        snapshot = gKingdomStatsSnapshot;
    }
    return env->NewStringUTF(snapshot.c_str());
}

/*!
 * 2026-09-27: Kotlin -> native JNI call the King-info popup makes right
 * alongside nativeGetKingdomStats() above, to find out whether the King is
 * sad specifically because of a nearby attack (as opposed to a food
 * shortage, or not sad at all) and if so, what to say and where to offer a
 * "Locate" button for. Copies gThreatInfoHasThreat/Description/X/Y under
 * their mutex and packs them into one delimited string ("hasThreat|
 * description|x|y") since JNI has no simple way to hand back a small struct
 * -- Kotlin splits on "|" (see showKingInfoPopup()). The description can
 * never itself contain "|" (see GameLogic::getNearbyThreatInfo()'s fixed set
 * of messages), so a naive split is safe.
 */
JNIEXPORT jstring JNICALL
Java_com_koh_myapplication_MainActivity_nativeGetThreatInfo(JNIEnv *env, jobject activity) {
    bool hasThreat;
    std::string description;
    float x, y;
    {
        std::lock_guard<std::mutex> lock(gThreatInfoMutex);
        hasThreat = gThreatInfoHasThreat;
        description = gThreatInfoDescription;
        x = gThreatInfoX;
        y = gThreatInfoY;
    }
    std::string result = std::string(hasThreat ? "1|" : "0|") + description + "|" +
                          std::to_string(x) + "|" + std::to_string(y);
    return env->NewStringUTF(result.c_str());
}

/*!
 * 2026-09-27: Kotlin -> native JNI call from the King-info popup's "Locate"
 * button (only shown when nativeGetThreatInfo() reported a threat) -- hands
 * the world position that call already returned back to the native game
 * thread, which sets gCameraFocusRequested for
 * focusCameraOnThreatIfRequested() to pick up on its next loop iteration.
 * Runs on the UI thread, so it must NOT touch gGame/the Renderer directly,
 * same rule as nativeRequestFactoryReset() above.
 */
JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeFocusCameraOnThreat(JNIEnv *env, jobject activity,
                                                                   jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lock(gCameraFocusMutex);
    gCameraFocusX = x;
    gCameraFocusY = y;
    gCameraFocusRequested = true;
}

/*!
 * 2026-10-17: Kotlin -> native, called when the Achievements screen opens
 * (MainActivity.showAchievementsOverlay()). Copies gAchievementsSnapshot
 * under its mutex -- never touches gGame from this (UI) thread.
 */
JNIEXPORT jstring JNICALL
Java_com_koh_myapplication_MainActivity_nativeGetAchievementsSnapshot(JNIEnv *env, jobject activity) {
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(gAchievementsMutex);
        snapshot = gAchievementsSnapshot;
    }
    return env->NewStringUTF(snapshot.c_str());
}

/*!
 * 2026-10-17: Kotlin -> native, a fallen hero confirmed on the Achievements
 * screen. Just records the request for the game thread (see
 * gBlessingRequestIndex), same hand-off rule as every other UI-thread call
 * in this file.
 */
/*!
 * 2026-10-17: Kotlin -> native, Back button: is one of the game's own
 * panels open right now? Reads the atomic kept current on the game thread.
 */
JNIEXPORT jboolean JNICALL
Java_com_koh_myapplication_MainActivity_nativeIsAnyGamePopupOpen(JNIEnv *env, jobject activity) {
    return gNativePopupOpen.load() ? JNI_TRUE : JNI_FALSE;
}

/*! 2026-10-17: Kotlin -> native, Back button: close the game's open panels (next loop iteration). */
JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeCloseGamePopups(JNIEnv *env, jobject activity) {
    gCloseNativePopupsRequested.store(true);
    gNativePopupOpen.store(false); // so a second quick Back press doesn't get swallowed too
}

JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeInvokeAncestorBlessing(JNIEnv *env, jobject activity,
                                                                      jint fallenHeroIndex) {
    gBlessingRequestIndex.store((int) fallenHeroIndex);
}

/*! 2026-11-28: Kotlin -> native, the Emirates screen's data (copied under its mutex). */
JNIEXPORT jstring JNICALL
Java_com_koh_myapplication_MainActivity_nativeGetRegionsSnapshot(JNIEnv *env, jobject activity) {
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(gRegionsMutex);
        snapshot = gRegionsSnapshot;
    }
    return env->NewStringUTF(snapshot.c_str());
}

/*! 2026-11-28: Kotlin -> native, "Send army" on the Emirates screen (handled on the game thread). */
JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeSendArmyToRegion(JNIEnv *env, jobject activity, jint region) {
    gSendArmyRegion.store((int) region);
}

/*!
 * Enable the motion events you want to handle; not handled events are
 * passed back to OS for further processing. For this example case,
 * only pointer and joystick devices are enabled.
 *
 * @param motionEvent the newly arrived GameActivityMotionEvent.
 * @return true if the event is from a pointer or joystick device,
 *         false for all other input devices.
 */
/*!
 * 2026-10-17: key-event filter. GameActivity hands every key to native
 * code first, and anything this filter accepts is treated as handled there
 * and never reaches the Java/Kotlin side. Back must reach Kotlin (see
 * MainActivity's OnBackPressedCallback) so it can close panels or offer to
 * leave the game, and volume/camera/zoom keys should keep their normal
 * system behaviour; everything else goes to native as before.
 */
bool key_event_filter_func(const GameActivityKeyEvent *keyEvent) {
    switch (keyEvent->keyCode) {
        case AKEYCODE_BACK:
        case AKEYCODE_VOLUME_UP:
        case AKEYCODE_VOLUME_DOWN:
        case AKEYCODE_VOLUME_MUTE:
        case AKEYCODE_CAMERA:
        case AKEYCODE_ZOOM_IN:
        case AKEYCODE_ZOOM_OUT:
            return false;
        default:
            return true;
    }
}

bool motion_event_filter_func(const GameActivityMotionEvent *motionEvent) {
    auto sourceClass = motionEvent->source & AINPUT_SOURCE_CLASS_MASK;
    return (sourceClass == AINPUT_SOURCE_CLASS_POINTER ||
            sourceClass == AINPUT_SOURCE_CLASS_JOYSTICK);
}

/*!
 * This the main entry point for a native activity
 */
void android_main(struct android_app *pApp) {
    // Can be removed, useful to ensure your code is running
    aout << "Welcome to android_main" << std::endl;

    // Register an event handler for Android events
    pApp->onAppCmd = handle_cmd;

    // Set input event filters (set it to NULL if the app wants to process all inputs).
    // Note that for key inputs, this example uses the default default_key_filter()
    // implemented in android_native_app_glue.c.
    android_app_set_motion_event_filter(pApp, motion_event_filter_func);
    android_app_set_key_event_filter(pApp, key_event_filter_func);

    // Wall-clock bookkeeping for keeping the simulation moving while there's
    // no window (i.e. no Renderer, e.g. minimized) -- Renderer::render()
    // already does its own per-frame game_->update() while a window exists,
    // so this only fires the *other* half of the time, never both at once.
    std::chrono::steady_clock::time_point lastBgUpdate{};
    bool haveLastBgUpdate = false;
    std::chrono::steady_clock::time_point lastPeriodicSave = std::chrono::steady_clock::now();

    // This sets up a typical game/event loop. It will run until the app is destroyed.
    do {
        // Process all pending events before running game logic.
        bool done = false;
        while (!done) {
            // 0 is non-blocking.
            int timeout = 0;
            int events;
            android_poll_source *pSource;
            int result = ALooper_pollOnce(timeout, nullptr, &events,
                                          reinterpret_cast<void**>(&pSource));
            switch (result) {
                case ALOOPER_POLL_TIMEOUT:
                    [[clang::fallthrough]];
                case ALOOPER_POLL_WAKE:
                    // No events occurred before the timeout or explicit wake. Stop checking for events.
                    done = true;
                    break;
                case ALOOPER_EVENT_ERROR:
                    aout << "ALooper_pollOnce returned an error" << std::endl;
                    break;
                case ALOOPER_POLL_CALLBACK:
                    break;
                default:
                    if (pSource) {
                        pSource->process(pApp, pSource);
                    }
            }
        }

        // 2026-09-09: handle a pending Factory Reset (see the JNI entry
        // point above) right here, once per loop iteration on the native
        // game thread -- before either the "window exists" render path or
        // the "no window, background simulation" path below touch gGame,
        // so neither one can ever observe a half-reset state.
        performFactoryResetIfRequested(pApp);

        // 2026-09-27: consume any pending "Locate" tap from the King-info
        // popup (see gCameraFocusRequested's doc comment) -- same
        // once-per-iteration placement as performFactoryResetIfRequested()
        // above, for the same reason (neither the render path nor the
        // background-simulation path below should run before this).
        focusCameraOnThreatIfRequested(pApp);
        invokeAncestorBlessingIfRequested();
        sendArmyToRegionIfRequested();
        syncGamePopupsForBackButton(pApp);

        // 2026-09-27: keep the King-mood snapshot (see gKingIsSad's doc
        // comment above) current every loop iteration -- cheap (a short
        // entity scan, see GameLogic::hasNearbyThreat()/isFoodShortage()),
        // and simplest to just recompute unconditionally rather than trying
        // to invalidate it only when something relevant changes.
        if (gGame) {
            gKingIsSad.store(gGame->hasNearbyThreat() || gGame->isFoodShortage());

            // 2026-09-27: keep the King-info popup's stats snapshot current
            // too -- see gKingdomStatsSnapshot's doc comment above. A tiny
            // bit more work than the boolean above (builds a short string
            // every loop iteration instead of just two entity scans), but
            // still trivial at this project's scale and simplest to just
            // recompute unconditionally, same reasoning as gKingIsSad.
            std::string statsSnapshot = gGame->getKingdomStatsSummary();
            {
                std::lock_guard<std::mutex> lock(gKingdomStatsMutex);
                gKingdomStatsSnapshot = std::move(statsSnapshot);
            }

            // 2026-09-27: keep the threat-info snapshot current too (see
            // gThreatInfoMutex's doc comment) -- another short entity scan,
            // same "trivial at this project's scale" reasoning as the two
            // updates above.
            std::string threatDescription;
            float threatX = 0.0f;
            float threatY = 0.0f;
            bool hasThreat = gGame->getNearbyThreatInfo(threatDescription, threatX, threatY);
            {
                std::lock_guard<std::mutex> lock(gThreatInfoMutex);
                gThreatInfoHasThreat = hasThreat;
                gThreatInfoDescription = std::move(threatDescription);
                gThreatInfoX = threatX;
                gThreatInfoY = threatY;
            }

            // 2026-10-17: Achievements screen snapshot (see
            // gAchievementsMutex's doc comment). A dozen short lines,
            // trivial to rebuild every iteration like the two above.
            std::string achievementsSnapshot = gGame->getAchievementsSnapshot();
            {
                std::lock_guard<std::mutex> lock(gAchievementsMutex);
                gAchievementsSnapshot = std::move(achievementsSnapshot);
            }
            std::string regionsSnapshot = gGame->getRegionsSnapshot();
            {
                std::lock_guard<std::mutex> lock(gRegionsMutex);
                gRegionsSnapshot = std::move(regionsSnapshot);
            }
        }

        // Check if any user data is associated. This is assigned in handle_cmd
        if (pApp->userData) {
            // We know that our user data is a Renderer, so reinterpret cast it. If you change your
            // user data remember to change it here
            auto *pRenderer = reinterpret_cast<Renderer *>(pApp->userData);

            // Process game input
            pRenderer->handleInput();

            // Render a frame (this also advances gGame via game_->update())
            pRenderer->render();

            haveLastBgUpdate = false; // reset so the next background stretch starts clean
        } else if (gGame) {
            // No window right now (minimized, or briefly during startup/
            // teardown) but the process is still alive and the game exists
            // -- keep simulating so jobs keep gathering/building/fighting
            // "as long as the app is running", per the user's request.
            auto now = std::chrono::steady_clock::now();
            if (!haveLastBgUpdate) {
                lastBgUpdate = now;
                haveLastBgUpdate = true;
            }
            float deltaTime = std::chrono::duration<float>(now - lastBgUpdate).count();
            lastBgUpdate = now;
            if (deltaTime > 0.0f) {
                // Clamp a single step so a long OS scheduling gap (the
                // process was frozen/backgrounded by the OS scheduler
                // between poll cycles) doesn't feed one enormous deltaTime
                // into update() -- catch-up-after-load already handles the
                // "big gap" case properly via beginCatchUp()/
                // processCatchUpChunk().
                gGame->update(std::min(deltaTime, 1.0f));
            }
        }

        // Safety-net periodic save: covers the process being killed
        // outright while backgrounded, with none of the lifecycle
        // callbacks above having fired first.
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - lastPeriodicSave).count() >=
            kPeriodicSaveIntervalSeconds) {
            saveGameIfPossible();
            lastPeriodicSave = now;
        }
    } while (!pApp->destroyRequested);

    // Final save on the way out, covering a clean app-swipe-away close that
    // for whatever reason didn't already save via handle_cmd().
    saveGameIfPossible();
}
}
