"""Phase 2 (UAE story / Chronicle): patches MainActivity.kt, Renderer.h/.cpp, GameLogic.h/.cpp.
Usage: patch_story.py <app/src/main dir>. Atomic: nothing is written unless every edit matches."""
import sys, os

base = sys.argv[1]
K = os.path.join(base, 'java/com/koh/myapplication/MainActivity.kt')
C = os.path.join(base, 'cpp')

def load(p):
    raw = open(p, newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)

def sub(text, old, new):
    n = text.count(old)
    if n != 1:
        raise SystemExit(f'expected 1 match, found {n}:\n{old[:240]}')
    return text.replace(old, new)

files = {}
def edit(path, fn):
    t, crlf = files.get(path) or load(path)
    files[path] = (fn(t), crlf)

# ============================================================== GameLogic.h
def gl_h(h):
    h = sub(h, '    bool consumeLevelUpSoundPending();',
'''    bool consumeLevelUpSoundPending();
    // 2026-11-28 (UAE story): true once per newly reached level (and once for
    // level 1 in a fresh game) -- outStage is the 0-based goal stage whose
    // Chronicle chapter should be shown. Never fires during offline catch-up.
    bool consumeStoryPending(int &outStage);''')
    h = sub(h, '    bool hasDefeatedGiantApe_ = false;',
'''    // 2026-11-28 (UAE story): highest goal stage whose Chronicle chapter has
    // been shown; -1 = none yet. Persisted as the optional "STY" save tag.
    int storyShownStage_ = -1;
    bool hasDefeatedGiantApe_ = false;''')
    return h
edit(os.path.join(C, 'GameLogic.h'), gl_h)

# ============================================================== GameLogic.cpp
def gl_c(c):
    c = sub(c, 'void GameLogic::updateGoalProgress() {',
'''bool GameLogic::consumeStoryPending(int &outStage) {
    if (catchingUpSilently_ || goalStage_ <= storyShownStage_) return false;
    storyShownStage_ = goalStage_; // levels passed while away are skipped; the Chronicle can still page back to them
    outStage = goalStage_;
    return true;
}

void GameLogic::updateGoalProgress() {''')
    c = sub(c, '''        << ' ' << (hasDefeatedBear_ ? 1 : 0) << '\\n';
''', '''        << ' ' << (hasDefeatedBear_ ? 1 : 0) << '\\n';
    // 2026-11-28: UAE story -- which Chronicle chapter was last shown.
    // Optional trailing tag like the ones above (no version bump).
    out << "STY " << storyShownStage_ << '\\n';
''')
    c = sub(c, '''    bool loadedDefeatedBear = false;
''', '''    bool loadedDefeatedBear = false;
    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
''')
    c = sub(c, '''            haveBeastFlags = true;
        } else {''', '''            haveBeastFlags = true;
        } else if (trailingTag == "STY") {
            in >> loadedStoryShownStage;
            if (!in) { haveStoryShown = false; break; }
            haveStoryShown = true;
        } else {''')
    c = sub(c, '''    if (haveBeastFlags) {
        hasDefeatedGiantApe_ = loadedDefeatedGiantApe;''', '''    // 2026-11-28: a save from before the UAE story has no "STY" tag -- show
    // the player's current chapter once, so they meet the story where they are.
    storyShownStage_ = haveStoryShown ? loadedStoryShownStage : goalStage_ - 1;

    if (haveBeastFlags) {
        hasDefeatedGiantApe_ = loadedDefeatedGiantApe;''')
    return c
edit(os.path.join(C, 'GameLogic.cpp'), gl_c)

# ============================================================== Renderer.h
def r_h(h):
    return sub(h, '    void openAchievementsNative();',
'''    void openAchievementsNative();

    /*!
     * 2026-11-28 (UAE story): opens the Chronicle card for 0-based goal stage
     * `stage` (MainActivity.openChronicle), letting the player page back
     * through chapters up to `unlockedStage`. isNew = a just-reached level
     * (shows the "New chapter" ribbon and waits for other overlays to close).
     */
    void openChronicleNative(int stage, int unlockedStage, bool isNew);''')
edit(os.path.join(C, 'Renderer.h'), r_h)

# ============================================================== Renderer.cpp
def r_c(c):
    c = sub(c, '''        bool levelUpSound = game_->consumeLevelUpSoundPending();''',
'''        // 2026-11-28 (UAE story): a newly reached level opens its Chronicle chapter.
        int storyStage = 0;
        if (game_->consumeStoryPending(storyStage)) {
            openChronicleNative(storyStage, storyStage, true);
        }
        bool levelUpSound = game_->consumeLevelUpSoundPending();''')
    c = sub(c, '''            openAchievementsNative();
            return true;
        }
    }
''', '''            openAchievementsNative();
            return true;
        }
    }

    // 2026-11-28 (UAE story): tapping the "Level N" strip under the banner
    // opens the Chronicle at the current chapter. Same box as its backdrop
    // in renderHud() (row2Y = statRowY() - 0.22, half-size 0.62 x 0.13).
    {
        float row2Y = statRowY() - 0.22f;
        if (viewX >= -0.62f && viewX <= 0.62f && viewY >= row2Y - 0.13f && viewY <= row2Y + 0.13f) {
            int stage = std::min(game_->getGoalStage(), game_->getGoalStageCount());
            openChronicleNative(stage, stage, false);
            return true;
        }
    }
''')
    c = sub(c, 'void Renderer::openAchievementsNative() {',
'''void Renderer::openChronicleNative(int stage, int unlockedStage, bool isNew) {
    // Same attach/call/detach pattern as openSettingsNative().
    if (!app_ || !app_->activity || !app_->activity->vm || !app_->activity->javaGameActivity) {
        return;
    }
    JavaVM *vm = app_->activity->vm;
    JNIEnv *env = nullptr;
    jint attachResult = vm->AttachCurrentThread(&env, nullptr);
    if (attachResult != JNI_OK || env == nullptr) {
        return;
    }
    jobject activityObj = app_->activity->javaGameActivity;
    jclass activityClass = env->GetObjectClass(activityObj);
    if (activityClass) {
        jmethodID method = env->GetMethodID(activityClass, "openChronicle", "(IIZ)V");
        if (method) {
            env->CallVoidMethod(activityObj, method, (jint) stage, (jint) unlockedStage,
                                (jboolean) (isNew ? JNI_TRUE : JNI_FALSE));
        }
        env->DeleteLocalRef(activityClass);
    }
    vm->DetachCurrentThread();
}

void Renderer::openAchievementsNative() {''')
    return c
edit(os.path.join(C, 'Renderer.cpp'), r_c)

# ============================================================== MainActivity.kt
KOTLIN_BLOCK = r'''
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
'''

def kt(k):
    # 1) the Chronicle code, right before the Achievements section
    k = sub(k, '    // --- Achievements screen (2026-10-17) -----------------------------------\n',
            KOTLIN_BLOCK + '\n    // --- Achievements screen (2026-10-17) -----------------------------------\n')
    # 2) tag the welcome overlay so a new chapter waits for it
    k = sub(k, '''        val overlay = FrameLayout(this).apply {
            setBackgroundColor(0xAA000000.toInt())''', '''        val overlay = FrameLayout(this).apply {
            tag = kWelcomeOverlayTag // 2026-11-28: the first Chronicle chapter waits for this to close
            setBackgroundColor(0xAA000000.toInt())''')
    # 3) UAE-flavoured how-to-play tips (also covers farms needing a crop)
    start = k.index('        val tips = listOf(\n            "You start with one villager and an axe.')
    end = k.index('        )\n', start) + len('        )\n')
    k = k[:start] + '''        // 2026-11-28: reworded for the UAE map (palms, pearls, the island start)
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
            "Pinch with two fingers to zoom; drag with one finger to scroll the map.",
            "Keep an eye on food. You'll get a warning if it runs low for your people."
        )
''' + k[end:]
    return k
edit(K, kt)

for path, (text, crlf) in files.items():
    open(path, 'w', newline='').write(text.replace('\n', '\r\n') if crlf else text)
print('story patch OK:', len(files), 'files')
