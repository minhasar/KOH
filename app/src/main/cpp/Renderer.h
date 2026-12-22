#ifndef ANDROIDGLINVESTIGATIONS_RENDERER_H
#define ANDROIDGLINVESTIGATIONS_RENDERER_H

#include <EGL/egl.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Model.h"
#include "Shader.h"
#include "GameLogic.h"

struct android_app;

class Renderer {
public:
    /*!
     * @param pApp the android_app this Renderer belongs to, needed to configure GL
     * @param game the long-lived GameLogic instance owned by main.cpp/android_main,
     *        not by this Renderer -- it must survive minimize/restore (window
     *        destroy/recreate) cycles so simulation and saved progress aren't
     *        reset every time the app is backgrounded. See main.cpp.
     */
    inline Renderer(android_app *pApp, GameLogic *game) :
            app_(pApp),
            display_(EGL_NO_DISPLAY),
            surface_(EGL_NO_SURFACE),
            context_(EGL_NO_CONTEXT),
            width_(0),
            height_(0),
            shaderNeedsNewProjectionMatrix_(true),
            game_(game) {
        initRenderer();
    }

    virtual ~Renderer();

    /*!
     * Handles input from the android_app.
     *
     * Note: this will clear the input queue
     */
    void handleInput();

    /*!
     * Renders all the models in the renderer
     */
    void render();

    /*!
     * 2026-09-09: called from main.cpp right after GameLogic::resetToDefaults()
     * wipes every entity, per the user's factory-reset request -- clears the
     * Renderer's own UI-only state that could otherwise reference an entity
     * that no longer exists (the person popup's lastSelectedEntityId_) or
     * leave a stale mode active (an in-progress House/Farm/Monument
     * placement, the market popup, either scrollable menu's scroll
     * position), so the screen reads as a genuinely fresh game rather than
     * just an empty map with leftover UI state.
     */
    void resetUiStateForFactoryReset();

    /*!
     * Pans (and resets zoom on) the camera so the given game-space point is
     * centered on screen -- the same math recenterOnPalace() uses to center
     * on the town center's fixed origin, generalized to any point. Used by
     * issueChallenge() to shift focus onto the fighting location.
     */
    void focusCameraOn(float gameX, float gameY);

    /*!
     * 2026-10-17: for the Android Back button (see main.cpp's
     * gNativePopupOpen / MainActivity's back handler). True while any of the
     * game's own in-world panels is open (person/upgrade, Market, Build,
     * Army, the old Achievements popup) or a House/Farm/Monument placement
     * is in progress -- i.e. while Back should mean "close this" rather
     * than "leave the game".
     */
    bool isAnyPopupOpen() const;

    /*! 2026-10-17: closes every panel isAnyPopupOpen() checks and cancels a pending placement. */
    void closeAllPopups();

private:
    /*!
     * Performs necessary OpenGL initialization. Customize this if you want to change your EGL
     * context or application-wide settings.
     */
    void initRenderer();

    /*!
     * @brief we have to check every frame to see if the framebuffer has changed in size. If it has,
     * update the viewport accordingly
     */
    void updateRenderArea();

    /*!
     * Creates the models for this sample. You'd likely load a scene configuration from a file or
     * use some other setup logic in your full game.
     *
     * 2026-09-09: with 100+ sprites now in the game (up from the handful the
     * original sample shipped with), doing every single one of these loads
     * synchronously in one go -- which is what this used to do, decoding and
     * GL-uploading each PNG right here -- was the actual source of the
     * "slight delay in loading the game" the user reported: the very first
     * frame couldn't appear until this whole function returned. It no longer
     * loads anything itself; every call that used to be `member_ = addSprite
     * (name)` is now `member_ = queueSprite(name)`, which just records
     * {name, &member_} in spriteLoadQueue_ and returns instantly. A small
     * fixed set of sprites the loading screen itself needs to draw
     * (modelPanelBg_, modelUiBar_, modelDigits_[]) are loaded for real right
     * here regardless, via loadSpriteNow(), since the loading screen can't
     * show a progress bar/percentage before those exist. See
     * processSpriteLoadQueue()/renderLoadingScreen() in Renderer.cpp for the
     * other half of this.
     */
    void createModels();

    /*!
     * Actually decodes and GL-uploads one sprite (the logic every addSprite()
     * call used to run inline) -- called both eagerly, for the handful of
     * loading-screen sprites createModels() needs immediately, and
     * incrementally by processSpriteLoadQueue() for everything else. Returns
     * the new model's index into models_, or -1 on a failed/missing asset
     * (same "not loaded" sentinel every modelXxx_ field already starts at).
     */
    int loadSpriteNow(const char *assetName);

    /*!
     * Loads up to `maxToLoad` sprites off the front of spriteLoadQueue_,
     * advancing spriteLoadIndex_ and writing each result into the int* that
     * was queued alongside it. Called once per render() frame while
     * modelsFullyLoaded_ is still false -- see render()'s loading-screen
     * branch.
     */
    void processSpriteLoadQueue(int maxToLoad);

    /*!
     * Draws the progress bar + percentage + a rotating flavor-text message
     * ("Loading Farmers", "Mustering Army", ...) the user sees during either
     * of render()'s two loading phases -- sprite loading and, since
     * 2026-09-26, offline catch-up (see GameLogic::processCatchUpChunk()'s
     * doc comment) -- both call this with their own progress fraction
     * (spriteLoadIndex_/spriteLoadQueue_.size(), or
     * game_->getCatchUpProgressFraction()). This engine has no letter font
     * (every other Toast/label here is icon+number, not text -- see
     * renderGame()'s showPersonPopup_ doc comment), so besides the
     * percentage readout, the message itself is one of the five pre-made
     * label PNGs in modelLoadingMessages_, cycled every
     * kLoadingMessageIntervalMs of real time via nextLoadingMessageModel().
     */
    void renderLoadingScreen(float fraction);

    /*!
     * Picks which of modelLoadingMessages_ renderLoadingScreen() should draw
     * this frame, advancing to the next one every kLoadingMessageIntervalMs
     * of real elapsed time (tracked independently of animTime_/lastTime_,
     * since those are both reset/unused while either loading phase is
     * active -- see render()'s early-return branches). Shared by both
     * loading phases so the same rotation continues seamlessly from sprite
     * loading straight into catch-up if both happen to run in one cold
     * start.
     */
    int nextLoadingMessageModel();

    android_app *app_;
    EGLDisplay display_;
    EGLSurface surface_;
    EGLContext context_;
    EGLint width_;
    EGLint height_;

    bool shaderNeedsNewProjectionMatrix_;

    std::unique_ptr<Shader> shader_;
    std::vector<Model> models_;

    // 2026-09-09: incremental sprite loading -- see createModels()'s doc
    // comment for why this exists. Each entry pairs an asset filename with
    // the int* member that should receive its loaded model index;
    // processSpriteLoadQueue() drains a handful of these per frame.
    struct SpriteLoadTask {
        std::string assetName;
        int *target;
    };
    std::vector<SpriteLoadTask> spriteLoadQueue_;
    size_t spriteLoadIndex_ = 0;
    // How many sprites processSpriteLoadQueue() loads per render() call
    // while draining the queue -- small enough that each loading-screen
    // frame still presents promptly (no long single-frame stall), large
    // enough that ~100 sprites finish in well under a second.
    static constexpr int kSpritesPerLoadFrame = 6;
    // True once spriteLoadQueue_ is fully drained -- render() shows the
    // loading screen (see renderLoadingScreen()) instead of the game for
    // every frame this is still false.
    bool modelsFullyLoaded_ = false;

    // 2026-09-26: five pre-made "flavor text" labels rotated through by
    // renderLoadingScreen() during both loading phases (see its doc comment
    // and nextLoadingMessageModel()) -- purely cosmetic, so nothing reads
    // them besides that function; loaded eagerly in createModels() alongside
    // modelPanelBg_/modelUiBar_/modelDigits_[] since the loading screen can
    // need them from its very first frame.
    int modelLoadingMessages_[5] = {-1, -1, -1, -1, -1};
    int loadingMessageIndex_ = 0;
    uint64_t loadingMessageLastSwitchMs_ = 0;
    static constexpr uint64_t kLoadingMessageIntervalMs = 1600;

    // How much simulated wall-clock time GameLogic::processCatchUpChunk()
    // is allowed to fast-forward per rendered frame during the catch-up
    // loading phase (see render()'s doc comment on that branch) -- small
    // enough that each frame still presents promptly, large enough that
    // even the full 2-hour cap (see GameLogic::beginCatchUp()) finishes in
    // well under a minute rather than the old single-blocking-call approach
    // taking several minutes on a slow phone with nothing on screen at all.
    static constexpr float kCatchUpSecondsPerFrame = 10.0f;

    // Non-owning: this GameLogic instance is owned by main.cpp/android_main
    // (see the constructor comment above) and outlives this Renderer, which
    // is destroyed and recreated every time the window is (e.g. minimize).
    GameLogic *game_ = nullptr;
    uint64_t lastTime_ = 0;
    float animTime_ = 0.0f; // accumulated seconds, drives idle bob / selection pulse / gather animation
    float lastFrameDeltaTime_ = 0.0f; // most recent per-frame delta, stashed by render() so renderGame() (which has no deltaTime parameter of its own) can decay the hit-flash timers

    // Indices into models_ for each distinct sprite, set up in createModels().
    int modelGrass_ = -1;
    int modelWood_ = -1;
    int modelGold_ = -1;
    // 2026-11-28 (UAE map): ground tile per TerrainType (indexed by its value)
    // and the resource overlays drawn on top of WOOD/GOLD tiles.
    int modelTerrain_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelResPalm_ = -1;
    int modelResGhaf_ = -1;
    int modelResMangrove_ = -1;
    int modelResPearl_ = -1;
    int modelResCopper_ = -1;
    // 2026-11-28: soft coastline + water (tools/uae_map/make_shore.py) and
    // "juice" sprites (tools/uae_map/make_fx.py).
    int modelShoreEdge_ = -1;
    int modelShoreEdgeFoam_ = -1;
    int modelLandCut_ = -1;
    int modelLandCutFoam_ = -1;
    int modelSeaFill_ = -1;
    int modelSeaFillFoam_ = -1;
    int modelSeaGlint_ = -1;
    int modelDigitPlus_ = -1;
    int modelFxWood_ = -1;
    int modelFxGold_ = -1;
    int modelFxDot_ = -1;
    int modelFxSpark_ = -1;
    int modelFxPuff_ = -1;
    int modelOutpost_ = -1; // 2026-11-28: claimed emirate fort

    // "Juice" state, all cosmetic (see renderFx()).
    struct FxParticle {
        float x, y, vx, vy, gravity, age, life, size, grow, r, g, b, alpha;
        int model;
    };
    struct FxFloater {
        float x, y, age, life, scale;
        int amount, icon;
    };
    std::vector<FxParticle> fxParticles_;
    std::vector<FxFloater> fxFloaters_;
    std::vector<FxEvent> fxScratch_;
    float constructionDustTimer_ = 0.0f;
    static constexpr float kShakeSeconds = 0.35f;
    float shakeTime_ = 0.0f;
    float shakeMag_ = 0.0f;
    float shakeX_ = 0.0f;
    float shakeY_ = 0.0f;
    void renderFx();
    void fxBurst(float x, float y, int count, int model, float r, float g, float b, float speed, float size);
    void fxFloater(float x, float y, int amount, int icon, float scale);
    // 2026-09-09: villager animation, rebuilt from the user's own detailed
    // reference sprite sheet (8 walk frames, 8 run frames, 8 axe-swing
    // frames) -- same treatment as the FOOT soldier's own sheet just before
    // this, and the same reasoning throughout: see
    // modelSoldierWalk_[]/modelSoldierRun_[]/modelSoldierAttack_[]'s doc
    // comment for the walk->run speed-blend and multi-frame-cycle approach,
    // mirrored here for the villager. Idle reuses walk frame 1. Gold-mining
    // has no dedicated reference art (never has -- see the 2026-09-09 image
    // audit entry), so it continues to just reuse the chop cycle for both
    // TileType::WOOD and TileType::GOLD gathering, same as before.
    static constexpr int kVillagerWalkFrameCount = 8;
    static constexpr int kVillagerRunFrameCount = 8;
    static constexpr int kVillagerChopFrameCount = 8;
    int modelVillagerIdle_ = -1;
    int modelVillagerWalk_[kVillagerWalkFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelVillagerRun_[kVillagerRunFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelVillagerChop_[kVillagerChopFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    static constexpr float kVillagerRunSpeedFracThreshold = 0.5f;
    static constexpr float kVillagerWalkCycleSeconds = 0.9f;
    static constexpr float kVillagerRunCycleSeconds = 0.6f;
    static constexpr float kVillagerChopCycleSeconds = 0.8f; // full 8-frame swing loop
    int modelSoldierIdle_ = -1;
    int modelTownCenter_ = -1;
    int modelHouse_ = -1;
    int modelFarm_ = -1;
    int modelSelectionRing_ = -1;
    int modelUiBar_ = -1;
    int modelDigits_[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};

    // Round progress ring (2026-09-07): a pre-rendered sprite-sheet "clock
    // wipe" -- kProgressRingFrameCount frames going from an empty ring
    // (frame 0) to a full one (last frame), stepping evenly by fraction --
    // used to show live progress on a button while something takes time
    // (hiring a villager, training a soldier). No arc/stencil drawing exists
    // in this renderer, so the sweep itself is baked into the art (see
    // make_progress_ring() in the asset-generation notes) rather than drawn
    // procedurally; drawProgressRing() below just rounds a 0..1 fraction to
    // the nearest frame index and draws it like any other sprite.
    static constexpr int kProgressRingFrameCount = 21;
    int modelProgressRing_[kProgressRingFrameCount] = {
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};

    int modelResourceFood_ = -1;
    int modelCropWheat_ = -1;
    int modelCropCorn_ = -1;
    int modelCropPumpkin_ = -1;
    int modelBtnBuildHouse_ = -1; // reuses modelHouse_ icon-style, but keep a dedicated slot in case art differs
    int modelBtnBuildFarm_ = -1;
    int modelBtnHireWorker_ = -1;
    int modelBtnBuildMenu_ = -1; // the single bottom-bar button that opens the House/Farm/Hire submenu
    int modelBtnTeamwork_ = -1; // bottom-bar toggle: auto-assigns idle villagers to nearby work
    int modelButtonBg_ = -1;
    int modelPanelBg_ = -1;
    int modelGoalComplete_ = -1;
    int modelIconXp_ = -1;
    int modelIconUpgrade_ = -1;
    // 2026-09-26: real caption for the person popup's upgrade button, per the
    // user's request for "proper visibility of the upgrade button" -- every
    // other popup row in this file (Build/Army/Market) already pairs an
    // icon with a text caption, but the upgrade row here previously showed
    // only bare icons/numbers.
    int modelLabelUpgrade_ = -1;

    // 2026-09-26: 25-level progression HUD readout -- see renderHud()'s
    // "Level N" block for how this is drawn (task icon is chosen per-stage
    // from already-loaded models below, no new art needed for that part).
    int modelLabelLevel_ = -1;

    // 2026-09-26: user-supplied "upgrade page" character art for the person
    // popup's portrait -- replaces the plain in-game idle sprite for these
    // three unit types specifically (Cavalier/King Kong/House/Farm/Town
    // Center/Monument keep reusing their existing in-game sprite as before,
    // since no new art was provided for those). Pre-trimmed/squared PNGs
    // with a transparent background (see the King portrait's own doc
    // comment above for the general "pre-made PNG, no runtime clipping"
    // convention this follows).
    int modelPortraitFootSoldier_ = -1;
    int modelPortraitArcher_ = -1;
    int modelPortraitFarmer_ = -1;

    // 2026-09-09: flat red trash-can icon for the person popup's Delete
    // button -- see renderGame()'s showPersonPopup_ block and
    // handleUiTap()'s matching hit-test, and GameLogic::tryDeleteEntity()'s
    // doc comment for which entity types this applies to (HOUSE/FARM/
    // MONUMENT only).
    int modelIconDelete_ = -1;

    // Small green "+" sparkle drawn rising and fading above a villager/
    // soldier while GameLogic::Entity::isHealing is true -- see renderGame()
    // for the animation, which loops for as long as the unit stays in
    // palace-heal range and wounded (see GameLogic's kPalaceHealRadius).
    int modelHealPlus_ = -1;

    // Phase 2: wildlife/hostile sprites and the Barracks button/panel icons.
    int modelWolf_ = -1;
    int modelSheep_ = -1;
    int modelEnemyCamp_ = -1;
    int modelRaiderIdle_ = -1;
    int modelRaiderWalk1_ = -1;
    int modelRaiderWalk2_ = -1;
    // 2026-09-09: replaced with a horned-demon reference sheet the user
    // provided ("replace the ape or gorilla with this monster") -- same
    // multi-frame treatment as the FOOT soldier/villager/archer rebuilds
    // just before this (idle reuses the sheet's own standing pose, full
    // 8-frame walk, full 5-frame attack -- see kApeBossWalkFrameCount/
    // kApeBossAttackFrameCount below). The GIANT_APE hostile mini-boss and
    // SoldierType::KING_KONG (the villager evolution chain's final tier,
    // see its own doc comment) both still share this same art, same as
    // before -- the model* names below kept their "ApeBoss" naming despite
    // the reskin so every existing call site (both entity types, the hire-
    // menu preview, the info-panel portrait) needed no renaming, just new
    // texture content.
    int modelApeBossIdle_ = -1;
    static constexpr int kApeBossWalkFrameCount = 8;
    static constexpr int kApeBossAttackFrameCount = 5;
    int modelApeBossWalk_[kApeBossWalkFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelApeBossAttack_[kApeBossAttackFrameCount] = {-1, -1, -1, -1, -1};
    static constexpr float kApeBossWalkCycleSeconds = 0.7f;   // a hulking stride, a bit slower-cadenced than a human's
    static constexpr float kApeBossAttackCycleSeconds = 0.75f;

    // Phase 3: decorative rocks (selectable/destroyable map clutter) and the
    // elephant/bear rare hostile wildlife (both roughly "5 soldiers" tough).
    int modelRock_ = -1;
    int modelElephant_ = -1;
    int modelBear_ = -1;
    int modelRabbit_ = -1;
    // 2026-09-09: chickens, unlike every other wildlife sprite above, only
    // ever spawn near a completed Farm -- see GameLogic::trySpawnChickenNearFarm.
    int modelChicken_ = -1;
    int modelMerchant_ = -1;
    int modelNightOverlay_ = -1;
    int modelHitFlash_ = -1;
    int modelArcher_ = -1;
    int modelBtnBarracks_ = -1;

    // Monuments ("Wonders"): purely decorative, expensive end-game
    // structures the player can place -- see GameLogic::tryBuildMonument.
    // 2026-09-09: TAJ_MAHAL/BURJ_KHALIFA/CAR/PARK/HEALING_FOUNTAIN removed
    // entirely per the user's request -- only EIFFEL_TOWER remains. See
    // MonumentType's doc comment in GameLogic.h.
    int modelMonumentEiffel_ = -1;

    // Per-item captions for the left scrollable menu (2026-09-07) -- one
    // label per individually-tappable row that didn't already have its own
    // (Summon Peasants/Soldiers, Teamwork, Select Peasants/Soldiers, Group,
    // Home, Exit, and Challenge already have labels declared elsewhere).
    int modelLabelHouse_ = -1;
    int modelLabelFarm_ = -1;
    int modelLabelHire_ = -1;
    int modelLabelFoot_ = -1;
    int modelLabelArcher_ = -1;
    int modelLabelCavalier_ = -1;
    int modelLabelEiffel_ = -1;
    int modelLabelVolume_ = -1;

    // Soldier attack-swing animation frames (a small rotation either side of
    // the idle pose), alternated the same way villager_chop_1/2 are while
    // entity->isGathering (reused as a generic "busy" flag) is true -- see
    // renderGame(). One pair per soldier type, matching soldierType.
    //
    // 2026-09-09: FOOT specifically was upgraded from a 2-frame alternation
    // to a full 4-frame aim->fire->muzzle-flash->smoke cycle (see
    // modelSoldierAttack_[]/kSoldierAttackFrameCount below), cut from the
    // user's own detailed reference sprite sheet -- CAVALIER keeps its
    // original 2-frame swing, unaffected. ARCHER got the same multi-frame
    // treatment shortly after -- see modelArcherAttack_[] below.
    //
    // 2026-09-09: superseded -- CAVALIER (now visually a samurai) got its own
    // full animation set from a dedicated reference sheet, same as every
    // other soldier type before it. See modelCavalierIdle_[]/
    // modelCavalierWalk_[]/modelCavalierRun_[]/modelCavalierAttack_[] below;
    // the 2-frame modelCavalierAttack1_/2_ pair these frames used to draw
    // through is gone, and the old single-pose modelCavalier_ (used for both
    // walking and idle) is replaced by the arrays below plus
    // modelCavalierIdle_[0] standing in for the old single icon/portrait
    // sprite wherever a menu/portrait slot needs just one representative
    // frame rather than the full animated cycle.
    //
    // The sheet's own 6-frame idle-ready stance (row 1) IS wired up here,
    // unlike every previous reskin's idle (which just reused walk frame 1)
    // -- this sheet happened to include a proper dedicated idle cycle, so it
    // gets used instead of being left on the table. The sheet's second row
    // (8 frames, a static two-handed-grip gesture with no leg movement) was
    // extracted but deliberately left unwired: it doesn't fit "walk" (no
    // stride) and there's no secondary-idle/taunt slot in this animation
    // system to hang it on.
    static constexpr int kCavalierIdleFrameCount = 6;
    static constexpr int kCavalierWalkFrameCount = 8;
    static constexpr int kCavalierRunFrameCount = 8;
    static constexpr int kCavalierAttackFrameCount = 8;
    int modelCavalierIdle_[kCavalierIdleFrameCount] = {-1, -1, -1, -1, -1, -1};
    int modelCavalierWalk_[kCavalierWalkFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelCavalierRun_[kCavalierRunFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    // Attack is an 8-frame dash-in -> two-handed windup -> slash -> follow-
    // through swing with motion-trail lines, cut whole from the sheet's own
    // 5th row rather than split into separate "approach"/"swing" phases.
    int modelCavalierAttack_[kCavalierAttackFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    static constexpr float kCavalierIdleCycleSeconds = 1.3f;  // slow breathing sway
    static constexpr float kCavalierWalkCycleSeconds = 0.9f;
    static constexpr float kCavalierRunCycleSeconds = 0.6f;
    static constexpr float kCavalierAttackCycleSeconds = 0.85f;
    // Same walk->run speed-blend convention as FOOT/VILLAGER -- see
    // kSoldierRunSpeedFracThreshold's doc comment above.
    static constexpr float kCavalierRunSpeedFracThreshold = 0.5f;

    // 2026-09-09: ARCHER's own full walk/attack animation, cut from a
    // second reference sheet the user provided just for the archer (also
    // 6 idle-breathing frames and hit/death frames -- the idle frames
    // weren't used, keeping parity with every other unit's single static
    // idle pose, and the hit/death frames have no use yet since nothing in
    // the game currently plays a hit-reaction or death animation for any
    // entity -- worth revisiting if that's ever added). Same
    // fmod-based-frame-index approach as modelSoldierWalk_[]/
    // modelSoldierAttack_[], just with this sheet's own frame counts (8
    // walk, 7 aim-to-release shoot frames -- one fewer than the soldier's
    // 4, so no run cycle: this sheet had no separate running poses to pull
    // from, so archers keep a single walk speed regardless of
    // currentSpeedFrac, unlike FOOT/VILLAGER).
    static constexpr int kArcherWalkFrameCount = 8;
    static constexpr int kArcherAttackFrameCount = 7;
    int modelArcherWalk_[kArcherWalkFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelArcherAttack_[kArcherAttackFrameCount] = {-1, -1, -1, -1, -1, -1, -1};
    static constexpr float kArcherWalkCycleSeconds = 0.9f;
    static constexpr float kArcherAttackCycleSeconds = 0.9f; // 7 frames, a touch slower per-frame than the soldier's 4

    // 2026-09-09: FOOT soldier animation, rebuilt from the user's own
    // higher-detail reference sprite sheet (8 walk frames, 8 run frames, 4
    // shoot frames) -- replacing the old single idle pose + 2-frame
    // walk/attack alternation with full multi-frame cycles. Idle reuses
    // walk frame 1 (a natural standing pose) rather than a separate asset.
    // Movement smoothly transitions from the walk cycle into the run cycle
    // as the soldier's own ease-in acceleration (Entity::currentSpeedFrac)
    // ramps up, instead of a single canned "moving" animation regardless of
    // actual speed -- see renderGame()'s SOLDIER case for the selection
    // logic and kSoldierRunSpeedFracThreshold for the cutover point.
    static constexpr int kSoldierWalkFrameCount = 8;
    static constexpr int kSoldierRunFrameCount = 8;
    static constexpr int kSoldierAttackFrameCount = 4;
    int modelSoldierWalk_[kSoldierWalkFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelSoldierRun_[kSoldierRunFrameCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int modelSoldierAttack_[kSoldierAttackFrameCount] = {-1, -1, -1, -1};
    // Below this fraction of full speed (right as a move starts, or right
    // before it eases to a stop -- see Entity::currentSpeedFrac), a FOOT
    // soldier plays the walk cycle; at or above it, the run cycle. Most of
    // any real move happens above this threshold, so it mostly reads as
    // "walks off, then breaks into a run."
    static constexpr float kSoldierRunSpeedFracThreshold = 0.5f;
    static constexpr float kSoldierWalkCycleSeconds = 0.9f; // full 8-frame walk loop duration
    static constexpr float kSoldierRunCycleSeconds = 0.6f;  // full 8-frame run loop -- faster stride
    static constexpr float kSoldierAttackCycleSeconds = 0.7f; // full 4-frame aim->fire->flash->smoke loop

    // The flying-arrow sprite an archer's shot becomes for the moment
    // between its release pose and hitting the target -- see the Arrow
    // struct and arrows_ below, and the "Arrow projectiles" block in
    // render()/renderGame().
    int modelArrow_ = -1;

    // 2026-09-08: combined Summon bell -- see GameLogic::summonAll(),
    // renderHud()'s draw block, and handleUiTap()'s matching hit-test.
    // Replaces the old separate modelBtnSummonPeasants_/modelBtnSummonSoldiers_
    // menu-row icons. Originally floated in world space above the palace,
    // but that made it shrink/pan out of view with the camera and read as
    // barely visible -- moved to a fixed bottom-right corner button instead,
    // the same always-on-screen treatment as the Market button it visually
    // paired with at the opposite corner.
    //
    // 2026-09-11: per the user's request ("move the marketplace icon and the
    // bell icon to the down banner"), both round corner buttons were folded
    // into the bottom scrollable menu as ordinary tappable cells (see
    // kBottomMenuBellIndex/kBottomMenuMarketIndex below) instead of staying
    // as separately-positioned fixed buttons -- kBellIconHalf/kMarketIconHalf
    // and marketBtnPos()/bellBtnPos() were removed along with that fixed
    // positioning; the bell's summon-pulse animation moved into the bottom
    // menu's draw loop.
    int modelBtnBell_ = -1;

    // 2026-09-11: caption sprites for the Market and Summon Bell cells, per
    // the user's request ("give a title name for the market and bell icon.
    // bell icon can be named 'All hands'") -- until now neither had one,
    // matching their old standalone-round-button days when no label sprite
    // was needed. label_market.png / label_all_hands.png are new assets.
    int modelLabelMarket_ = -1;
    int modelLabelAllHands_ = -1;

    // Select Peasants / Select Soldiers: a plain "select everyone of this
    // type right now" action (see handleUiTap case 5/6), distinct from the
    // Group button above -- that one is a persistent drag-rectangle,
    // per-task grouping system, these are a one-tap "select all" shortcut.
    int modelBtnSelectPeasants_ = -1;
    int modelBtnSelectSoldiers_ = -1;
    int modelLabelSelectPeasants_ = -1;
    int modelLabelSelectSoldiers_ = -1;

    // Small text-label strips drawn under each bottom-bar button (see
    // renderHud) -- the renderer has no font/glyph rendering of its own, so
    // these are pre-rendered PNG assets (see koh-art-and-roadmap.md for how
    // they were generated) rather than drawn letter-by-letter.
    int modelLabelBuild_ = -1;
    int modelLabelPeasants_ = -1;
    int modelLabelSoldiers_ = -1;
    int modelLabelTeamwork_ = -1;
    int modelLabelBarracks_ = -1;

    // Top-corner buttons, separate from the bottom action bar: Volume
    // cycles the background music level, Home recenters the camera on the
    // palace, Challenge sends the whole army at the nearest enemy camp, Exit
    // closes the app.
    int modelBtnHome_ = -1;
    int modelBtnExit_ = -1;
    int modelLabelHome_ = -1;
    int modelLabelExit_ = -1;
    int modelBtnChallenge_ = -1;
    int modelLabelChallenge_ = -1;

    // Volume button: tapping cycles 0/25/50/75/100% and calls into Kotlin
    // (setMusicVolumeNative(), mirroring showAndroidMessage()'s JNI attach/
    // call/detach pattern) since the actual MediaPlayer playing the music
    // lives in MainActivity.kt, not here -- the native renderer has no
    // audio pipeline of its own. modelBtnVolume_ is drawn while volume > 0,
    // modelBtnVolumeMuted_ (a speaker with a red slash through it, matching
    // Exit's red) while it's 0, so the icon itself communicates mute state
    // without needing extra UI. The current percentage is also drawn under
    // the icon using the existing digit sprites (see drawNumber()).
    // 2026-09-08: the standalone right-menu Volume row (with its own icon
    // that swapped to a muted-speaker glyph, and a live percentage readout)
    // was replaced by a Settings row -- see modelBtnSettings_ below. These
    // two icon models are unused now but left in place along with
    // musicVolume_/queryMusicVolumeNative() in case a mute indicator
    // elsewhere wants them later; see the roadmap's cleanup notes.
    int modelBtnVolume_ = -1;
    int modelBtnVolumeMuted_ = -1;
    // Synced from Kotlin's persisted preference once, in initRenderer() --
    // see queryMusicVolumeNative() in Renderer.cpp. No longer written back
    // from a menu tap (Sound is now controlled directly in the Kotlin
    // Settings overlay, which already owns the MediaPlayer and the
    // persisted preference) -- this is read-only from here on.
    float musicVolume_ = 0.5f;

    // 2026-09-08: opens the Kotlin-side Settings overlay (Sound/Display
    // Name/About/Contact) via openSettingsNative(). Originally its own row
    // in the right menu (replacing the old standalone Volume row); 2026-09-
    // 09: moved to a fixed icon in the top HUD banner instead, per the
    // user's request, alongside Home/Exit -- see renderHud()'s stat row and
    // handleUiTap()'s matching "top banner stat icons" hit-test.
    // modelLabelSettings_ is now unused (the banner icons don't draw a
    // caption underneath, unlike the menu rows) but left in place rather
    // than deleting the sprite load, matching this project's usual pattern
    // for art that becomes orphaned by a UI change.
    int modelBtnSettings_ = -1;
    int modelLabelSettings_ = -1;

    // Edge-detection state for the looping chop sound (see render() and
    // startChopSoundLoopNative()/stopChopSoundLoopNative()) -- defaults to
    // false on every fresh Renderer, which is exactly right: a Renderer is
    // destroyed/recreated on every minimize/restore cycle (see main.cpp),
    // and MainActivity's onPause() unconditionally stops the loop when the
    // app is backgrounded, so a freshly (re)created Renderer should always
    // re-evaluate from "not chopping" and fire a fresh start if chopping
    // turns out to still be happening, rather than assuming it's already
    // playing.
    bool wasChoppingWoodLastFrame_ = false;

    // Backdrop plaque drawn behind the top stats row (wood/xp/gold/food/
    // villager/soldier counts) so the numbers read clearly over any terrain
    // instead of floating directly on the map.
    int modelHudBanner_ = -1;

    // Camera pan offset, in game-tile units. Lets the player drag to scroll
    // the map when it's larger than the screen.
    float cameraX_ = 0.0f;
    float cameraY_ = 0.0f;

    // Pinch-to-zoom. zoomLevel_ multiplies the effective tile size: >1 zooms
    // in (tiles bigger), <1 zooms out (see more world). zoomTarget_ is what
    // the current pinch gesture (or the last one) wants; zoomLevel_ eases
    // toward it every frame (see render()) so the zoom feels smooth even if
    // touch events arrive in irregular bursts.
    float zoomLevel_ = 1.0f;
    float zoomTarget_ = 1.0f;
    static constexpr float kMinZoom = 0.35f;
    static constexpr float kMaxZoom = 2.5f;
    bool pinchActive_ = false;
    float pinchStartDistance_ = 0.0f;
    float zoomAtPinchStart_ = 1.0f;
    // The two pointer IDs (not indices -- indices can be reordered by the
    // platform between events, which was making the pinch feel jumpy) being
    // tracked for the active pinch gesture.
    int pinchPointerId0_ = -1;
    int pinchPointerId1_ = -1;

    // Drag-vs-tap disambiguation state for the primary pointer.
    bool pointerDown_ = false;
    float pointerDownScreenX_ = 0.0f;
    float pointerDownScreenY_ = 0.0f;
    float pointerLastScreenX_ = 0.0f;
    float pointerLastScreenY_ = 0.0f;
    bool isDragging_ = false;

    // Long-press ("right click") detection: held in place, not dragging and
    // not part of a pinch, for at least kLongPressSeconds. Used to open the
    // person-info popup (see handleLongPress()) without hijacking a plain
    // tap, which stays reserved for select/move/crop-cycle. longPressTriggered_
    // guards against firing more than once per touch-down and against the
    // matching ACTION_UP still being processed as a normal tap.
    bool longPressTriggered_ = false;
    float pressHeldSeconds_ = 0.0f;
    static constexpr float kLongPressSeconds = 0.45f;

    // What tapping the map does right now: place a House, place a Farm,
    // place a Monument (see selectedMonumentType_ for which one), or (the
    // default) fall through to normal select/move/crop-cycle handling.
    enum class BuildMode { NONE, HOUSE, FARM, MONUMENT };
    BuildMode buildMode_ = BuildMode::NONE;

    // Which MonumentType a BuildMode::MONUMENT placement will place -- set
    // when a row is tapped in the left menu, consumed by the next map tap
    // (see the BuildMode::MONUMENT branch alongside HOUSE/FARM).
    MonumentType selectedMonumentType_ = MonumentType::EIFFEL_TOWER;

    // Person popup: opened automatically whenever a tap makes a *new*
    // villager/soldier the sole selection (lastSelectedEntityId_ tracks this
    // so re-tapping the same already-selected unit, or tapping the map to
    // move it, doesn't keep re-opening the popup). Shows the unit's level/
    // strength and an upgrade button.
    bool showPersonPopup_ = false;
    int lastSelectedEntityId_ = -1;

    // 2026-09-08: the old per-resource trade popup (opened by tapping the
    // Wood/Gold/Food icon in the top banner, showing only the row(s)
    // relevant to whichever icon was tapped) was replaced by a single
    // unified Market popup covering all four trades at once -- opened by
    // tapping the Market cell (see modelBtnMarket_, kBottomMenuMarketIndex)
    // in the bottom scrollable menu instead. The top banner's Wood/Gold/
    // Food icons no longer open anything on tap. Mutually exclusive with
    // showPersonPopup_ (opening one closes the other) so only one modal
    // panel is ever on screen at a time.
    bool showMarketPopup_ = false;

    // Market icon -- drawn as an ordinary tappable cell in the bottom
    // scrollable menu (2026-09-11, see kBottomMenuMarketIndex); previously a
    // separately-positioned round button in the bottom-left corner.
    int modelBtnMarket_ = -1;

    // 2026-09-08: the Market popup's 4 trade rows used to be bare icon+
    // number pairs with no visible button shape and no way to tell a sell
    // row from a buy row apart at a glance -- the user found it cumbersome.
    // Each row now draws on its own pill-shaped button (tinted pale green
    // for the two sell rows, pale blue for the two buy rows) with a small
    // arrow between the "give" and "get" side, so the direction and
    // category of each trade reads clearly without needing to squint at
    // icon order. See the Market popup draw/tap blocks in Renderer.cpp.
    //
    // 2026-09-11: per the user's request to make this popup "bigger and
    // easy to understand with a proper sell and buy button and a title
    // 'Market'" -- the panel grew, and each row now also carries an
    // explicit "Sell"/"Buy" caption chip (modelLabelSell_/modelLabelBuy_,
    // new assets) at its left edge instead of relying on the pale green/
    // blue tint alone to convey which is which. The panel's own title
    // gained matching caption text (modelLabelMarket_, the same label
    // sprite the bottom menu's Market cell uses) next to its icon.
    int modelMarketRowBtn_ = -1;
    int modelIconArrow_ = -1;
    int modelLabelSell_ = -1;
    int modelLabelBuy_ = -1;

    // 2026-09-11: per the user's follow-up request for "clear details" on
    // each trade row ("Sell Trees to buy Gold... a button Sell. Next Sell
    // fruits for gold... Buy Trees for Gold and Buy food for Gold") -- each
    // row now carries its own full descriptive caption above the icon/
    // number line, instead of every Sell row (or every Buy row) sharing the
    // same generic modelLabelSell_/modelLabelBuy_ chip. Those two generic
    // labels stay in use too, now as a small pinned "Sell"/"Buy" button chip
    // at the row's right edge (see renderHud()'s Market popup draw block).
    int modelLabelSellTrees_ = -1;
    int modelLabelSellFruits_ = -1;
    int modelLabelBuyTrees_ = -1;
    int modelLabelBuyFood_ = -1;

    // 2026-09-11: Achievements popup, per the user's request for "an
    // achievements icon in the top banner, where the user can see all the
    // trophies for achievement in a popup screen" -- mirrors showMarketPopup_/
    // showPersonPopup_'s modal-popup convention (mutually exclusive with
    // both; opening this one closes the other two). modelLabelAchievements_
    // is the popup's title caption; modelLabelAchievement_[i] is achievement
    // i's own title caption (indices follow AchievementId's declaration
    // order in GameLogic.h -- see loadModels() for the matching
    // queueSprite() calls).
    //
    // 2026-09-27: per the user's request to rethink this popup, each trophy
    // now draws an icon that already exists elsewhere in this file and
    // matches its theme (see renderHud()'s per-achievement icon switch) --
    // modelGoalComplete_ is kept only for KINGDOM_COMPLETE itself, no longer
    // shared by every trophy. modelLabelAchievementDesc_[i] is achievement
    // i's one-line description caption (GameLogic::getAchievementDescription()),
    // shown under the title for a locked trophy so the player can see what
    // actually earns it, not just its name -- see loadModels() for the
    // matching queueSprite() calls.
    bool showAchievementsPopup_ = false;
    int modelLabelAchievements_ = -1;
    // Sized off AchievementId::_COUNT (currently 12) rather than a bare
    // literal, and defaulted to -1 (the "not loaded" sentinel every other
    // modelXxx_ field uses, checked via `>= 0`) like the rest of this file --
    // the static_asserts below fire at compile time if AchievementId ever
    // grows without these initializer lists being extended to match.
    int modelLabelAchievement_[(size_t) AchievementId::_COUNT] =
            {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    int modelLabelAchievementDesc_[(size_t) AchievementId::_COUNT] =
            {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    static_assert((size_t) AchievementId::_COUNT == 12,
                   "AchievementId grew -- extend modelLabelAchievement_/modelLabelAchievementDesc_'s initializer lists to match");

    // 2026-09-11: Veterans & Fallen Heroes, per the user's follow-up request
    // ("let's go with the first idea" -- individual soldiers building their
    // own reputation instead of being fully interchangeable). One pre-made
    // name label per entry in GameLogic::kVeteranNameCount's pool, indexed
    // by Entity::nameIndex/GameLogic::getFallenHeroNameIndex() -- see
    // GameLogic.cpp's kVeteranNames array for the actual name list these
    // must stay in the same order as. Drawn in the person-info popup (next
    // to a rank badge -- modelLabelRankVeteran_/modelLabelRankElite_) for a
    // living Veteran/Elite soldier, and in the Achievements popup's Fallen
    // Heroes memorial for one who has since died in battle.
    int modelLabelVeteranName_[GameLogic::kVeteranNameCount] = {
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
            -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    static_assert(GameLogic::kVeteranNameCount == 30,
                   "kVeteranNameCount changed -- modelLabelVeteranName_ sizing and loadModels() must follow");
    int modelLabelRankVeteran_ = -1;
    int modelLabelRankElite_ = -1;
    int modelLabelFallenHeroes_ = -1;

    // 2026-09-07: the old Build/Barracks/Monuments popup submenus (and the
    // bottom action bar + top-right corner buttons that opened them) were
    // replaced with two always-open, scrollable vertical menus running down
    // the left and right edges of the screen.
    //
    // 2026-09-11: per the user's request ("keep just one menu down
    // stretching from left to right with all the icons, including the
    // number of soldiers and farmers"), those two vertical columns were
    // replaced again with a single horizontally-scrollable strip along the
    // bottom of the screen -- every action is still its own directly
    // tappable icon+caption cell, just laid out left-to-right instead of in
    // two separate top-to-bottom columns. See renderHud()'s "Bottom
    // scrollable menu" block and the matching hit-test in handleUiTap(),
    // which must stay in sync with this exact geometry.
    // 2026-09-11: pushed further down (was -1.25f), per the user's request
    // to place this row "even more down" -- still comfortably clear of the
    // -2.0 screen edge (kProjectionHalfHeight) now that the round Market/
    // Bell corner buttons that used to need clearance below this row are
    // gone (folded into the row itself, see kBottomMenuMarketIndex/
    // BellIndex above).
    static constexpr float kBottomMenuY = -1.62f;         // fixed row center, view space
    static constexpr float kBottomMenuHalfHeight = 0.28f; // half-height of the backdrop strip
    static constexpr float kBottomMenuColStride = 0.62f;  // horizontal spacing between cells
    static constexpr float kBottomMenuColStartOffset = 0.34f; // first cell's inset from the left edge
    static constexpr float kBottomMenuIconHalf = 0.14f;
    static constexpr float kBottomMenuLabelHalfW = 0.20f;
    static constexpr float kBottomMenuLabelHalfH = 0.05f;

    // 2026-09-12: per the user's request ("Create a new icon 'Build' ...
    // Move House and farm option inside that as a menu. Create another icon
    // 'Army' and in that menu add all the soldier icons") -- House/Farm
    // collapsed into a new "Build" cell that opens showBuildPopup_, and
    // Foot/Archer/Cavalier collapsed into a new "Army" cell that opens
    // showArmyPopup_ (see those bools' doc comments below), shrinking this
    // row from 13 cells to 10: Build, Army, Hire Villager, Teamwork, Select
    // Peasants, Select Soldiers, Eiffel Tower, Challenge, Market, Summon
    // Bell. Every index below this point shifted left by 3 (Hire Villager
    // 2->2 stays put since Build/Army fill the two slots House/Farm used to
    // occupy; everything from Eiffel Tower on shifts down by 3 -- see
    // renderHud()'s draw block and handleUiTap()'s matching switch, which
    // must both stay in sync with this new order).
    static constexpr int kBottomMenuItemCount = 10;
    static constexpr int kBottomMenuMarketIndex = 8;
    static constexpr int kBottomMenuBellIndex = 9;

    // 2026-09-12: Build popup (House/Farm) and Army popup (Foot/Archer/
    // Cavalier) -- mirror showMarketPopup_/showAchievementsPopup_'s modal-
    // popup convention (mutually exclusive with each other and every other
    // popup). Unlike Market/Achievements, tapping any row inside closes the
    // popup immediately after performing that row's action (see
    // handleUiTap()'s matching blocks) -- Build because picking House/Farm
    // sets buildMode_ and the player needs the map visible right away to
    // place it, Army for the same one-pick-then-done simplicity even though
    // hiring a soldier has no follow-up placement step.
    bool showBuildPopup_ = false;
    bool showArmyPopup_ = false;
    // "Army" title caption -- reuses modelBtnBarracks_ (an unused leftover
    // icon from the old pre-bottom-bar UI, a crossed-swords shield, a good
    // fit here) as the icon, but that icon's own pre-made label
    // (modelLabelBarracks_, "Barracks") says the wrong thing for this
    // feature, so this is a fresh label generated to say "Army" instead.
    // The Build popup's title reuses modelBtnBuildMenu_/modelLabelBuild_,
    // another unused leftover from that same old UI that already says
    // exactly "Build".
    int modelLabelArmy_ = -1;

    // How far the row has been scrolled horizontally (0 = first item flush
    // against the left inset; negative reveals further-right items) -- see
    // the ACTION_MOVE branch in handleInput() gated on
    // touchStartedOnBottomMenu_ below, clamped each drag so it can never
    // scroll past either end of the row.
    float bottomMenuScrollX_ = 0.0f;

    // Set on ACTION_DOWN (see handleInput()) when the touch landed inside
    // the bottom menu's screen region -- makes the rest of that gesture
    // scroll the row instead of panning the camera.
    bool touchStartedOnBottomMenu_ = false;

    /*!
     * Whether the given view-space point falls inside the bottom menu's
     * on-screen bounding rectangle (its full scrollable width, not just
     * whichever cells happen to be visible right now) -- used by
     * handleInput()'s ACTION_DOWN case to decide whether a drag starting
     * here should scroll the row, and by handleLongPress() to avoid
     * long-pressing a world entity that happens to sit underneath it.
     */
    bool isPointInBottomMenu(float viewX, float viewY) const;

    // Camp-conquest celebration: a brief pulsing burst of icons drawn at the
    // camp's last position, alongside the reward Toast (see
    // GameLogic::consumeCampConquestCelebration()). Counts down to zero in
    // render(); renderGame() draws the effect while it's still active.
    float celebrationTimeRemaining_ = 0.0f;
    float celebrationX_ = 0.0f;
    float celebrationY_ = 0.0f;
    static constexpr float kCelebrationDuration = 1.6f;

    // How long one rise-and-fade loop of the palace-healing "+" sparkle
    // takes (see renderGame()'s Entity::isHealing block) -- purely cosmetic,
    // easy to retune for a snappier or gentler pulse.
    static constexpr float kHealPlusCycleSeconds = 1.1f;

    // Challenge-victory fireworks: a bigger, longer-lived burst of sparks
    // radiating outward from the challenged camp's position, layered on top
    // of the ordinary camp-conquest celebration above (see
    // GameLogic::consumeChallengeVictory(), polled in render() the same way
    // consumeCampConquestCelebration() is) -- the visual payoff for winning
    // a Challenge specifically, not just clearing any old camp.
    int modelFirework_ = -1;
    float fireworkTimeRemaining_ = 0.0f;
    float fireworkX_ = 0.0f;
    float fireworkY_ = 0.0f;
    static constexpr float kFireworkDuration = 3.0f;
    static constexpr int kFireworkSparkCount = 8;

    // 2026-09-10: "villager/soldier speech bubbles" (an "under attack"
    // reaction), per the user's request -- purely Renderer-side, no
    // GameLogic/save-format changes needed. Each damageable entity's health
    // is compared frame-to-frame; a drop starts (or refreshes) a brief
    // fading exclamation-mark bubble over that entity, same rise-and-fade
    // treatment as the heal "+" sparkle above. Keyed by entity id rather
    // than storing state on Entity itself, since this is cosmetic-only and
    // GameLogic shouldn't need to know or care that the renderer is
    // tracking it. hitFlashSweepTimer_ periodically drops entries for
    // entities that no longer exist (killed, demolished, despawned) so this
    // map doesn't grow unbounded over a very long session.
    struct HitFlashState {
        int lastHealth;
        float flashRemaining;
    };
    std::unordered_map<int, HitFlashState> entityHitFlash_;
    float hitFlashSweepTimer_ = 0.0f;
    static constexpr float kHitFlashSweepIntervalSeconds = 30.0f;
    static constexpr float kHitFlashDuration = 0.6f;

    // Arrow projectiles: purely visual (combat/hunting is still resolved by
    // GameLogic's tick timer, same as before -- these don't deal damage or
    // affect anything) -- a short-lived straight-line flight from an
    // archer's position to its target's, spawned the instant an archer's
    // attack animation flips from the draw pose to the release pose (see
    // the "wasArcherSwingPhase_" edge-detection and Arrow-spawning block in
    // render()). Cleared out once they've traveled kArrowFlightSeconds.
    struct Arrow {
        float startX, startY;
        float targetX, targetY;
        float elapsed = 0.0f;
    };
    std::vector<Arrow> arrows_;
    static constexpr float kArrowFlightSeconds = 0.22f;

    // Shared cadence for every archer's draw/release animation (see the
    // SOLDIER case in renderGame()) is a single global "swingPhase" derived
    // from animTime_, not a per-entity timer -- so the moment it flips from
    // true (drawn) to false (released) is also global and only needs to be
    // tracked once here, not per archer.
    bool wasArcherSwingPhase_ = true;

    // 2026-09-09: the "Group" and "Select Area" left-menu rows (and their
    // drag-rectangle gestures below) were removed entirely per the user's
    // request. The underlying GameLogic-side group system (Entity::groupId,
    // assignGroup(), cycleGroupTask(), selectInRect(), the persisted
    // groupTasks_ field, teamwork's per-group auto-work branching) is left
    // in place as harmless, now-unreachable code rather than torn out too,
    // to keep this change scoped to the UI layer.

    /*!
     * Handles a long-press ("right click") at the primary pointer's
     * touch-down position: if it landed on a villager/soldier, selects that
     * unit and opens the person-info popup. Does nothing for a long-press
     * anywhere else (ground, buildings) or while a modal panel (person
     * popup / build menu / inventory) is already open, and never issues a
     * move/gather/crop-cycle command -- that's what a plain tap is for.
     */
    void handleLongPress();

    // Smaller than before -- shrinking the base tile (and everything scaled
    // from it: trees, ore, villagers, buildings) so more of the map fits on
    // screen at once, especially when zoomed out on a phone.
    static constexpr float kTileSize = 0.32f;
    static constexpr float kDragThresholdPx = 24.0f;

    void renderGame();

    /*!
     * 2026-09-10: draws a full-screen, soft navy tint over the just-drawn
     * world (fixed to view space, ignoring camera pan/zoom, same as the
     * HUD) whose alpha fades in and out with GameLogic::getDayNightPhase()
     * -- 0 at dawn/dusk, peaking at midnight, never fully opaque so the map
     * stays readable/playable at night rather than going black. Called
     * between renderGame() and renderHud() so the tint sits over the world
     * but under every HUD element (which stays at full, constant
     * brightness for legibility, day or night).
     */
    void renderNightOverlay();

    /*!
     * Converts a screen-space touch coordinate into game-tile space, taking
     * the current camera pan, zoom, and isometric projection into account
     * (the inverse of gameToView()).
     */
    void screenToGame(float screenX, float screenY, float &outGameX, float &outGameY) const;

    /*!
     * Converts a screen-space touch coordinate into view space (the fixed
     * [-aspect*2..aspect*2] x [-2..2] coordinate system the HUD/buttons use,
     * unaffected by camera pan or zoom).
     */
    void screenToView(float screenX, float screenY, float &outViewX, float &outViewY) const;

    /*!
     * Projects a game-tile coordinate to view space using the isometric
     * (2:1 diamond) transform: moving along either grid axis shifts the
     * result diagonally on screen, which is what gives the map its
     * diamond-tiled look instead of a plain top-down square grid.
     */
    void gameToView(float gameX, float gameY, bool useCamera, float &outViewX, float &outViewY) const;

    /*!
     * Draws a single sprite quad at the given game-tile coordinate.
     * extraViewYOffset shifts the sprite vertically in view space *after*
     * projection (so it stays a pure up/down screen nudge under isometric
     * projection) -- used to anchor a sprite at its own base/bottom edge
     * instead of its center, so it appears to stand on its tile. flipX
     * mirrors the sprite horizontally (negates the X scale) -- used so a
     * moving villager/soldier can visibly turn to face the direction it's
     * actually walking (see Entity::facingLeft) instead of every unit always
     * facing the same fixed way regardless of travel direction.
     */
    void drawSprite(int modelIndex, float gameX, float gameY, float scale, bool useCamera,
                     float extraViewYOffset = 0.0f, bool flipX = false);

    /*!
     * View-space X center of stat slot `index` (0-5: Wood, Gold, Food,
     * Villagers, Soldiers, Settings) in the top HUD banner's 6-slot row --
     * the same formula renderHud()'s local `statX` lambda uses, factored out
     * here so handleUiTap()'s stat-icon tap hit-test can never silently
     * drift out of sync with where the icons are actually drawn.
     *
     * 2026-09-11: Villagers/Soldiers (slots 3/4) moved in from the bottom
     * scrollable menu's own trailing count cells, per the user's request to
     * move those counts up to the top banner "before settings icon" --
     * Settings shifted from slot 3 to slot 5 to make room.
     */
    float statIconX(int index, float aspect) const;

    /*!
     * View-space Y of the top HUD banner's stat row -- the same formula
     * renderHud() uses locally (`row1Y`), factored out so handleUiTap()'s
     * stat-icon hit-test reads the identical value rather than a
     * hand-copied literal that could drift out of sync later.
     */
    float statRowY() const;

    /*!
     * Like drawSprite(), but rotated in-plane by angleRadians around its
     * own center (0 = the sprite's natural unrotated orientation, i.e.
     * whatever direction it was drawn facing -- for arrow.png that's
     * pointing along +X/east). There's no general rotation support
     * elsewhere in this renderer (every other sprite is axis-aligned), so
     * this builds its own rotation+scale+translation matrix directly rather
     * than extending Utility::buildTranslationMatrix, which every other
     * caller relies on staying a pure scale+translate. Used only for the
     * flying-arrow projectiles (see Arrow/arrows_ in Renderer.h) so they
     * visibly point the direction they're actually flying, instead of
     * always facing the same fixed way.
     */
    void drawSpriteRotated(int modelIndex, float gameX, float gameY, float scale, float angleRadians);

    /*!
     * Draws a single sprite quad directly in view-space (for UI chrome),
     * with an optional non-uniform width/height.
     */
    void drawUiSprite(int modelIndex, float viewX, float viewY, float halfWidth, float halfHeight);

    /*!
     * Draws the wood/gold/food resource counters, the goal banner, the
     * bottom action bar, any construction/hiring notifications, and (when
     * toggled) the inventory panel. All fixed to view space.
     */
    void renderHud();

    /*!
     * Draws the bottom row of action buttons and returns whether the given
     * view-space tap point landed on one (and handles it) -- true means the
     * tap was consumed by the UI and should not fall through to the game.
     */
    bool handleUiTap(float viewX, float viewY);

    /*!
     * Draws a non-negative integer as a row of digit sprites in view space
     * (the same fixed coordinate system the HUD uses), left-aligned starting
     * at (x, y). Returns the total width drawn, in view-space units, so
     * callers can lay out what comes next.
     */
    float drawNumber(int value, float x, float y, float digitHalfHeight, float alpha = 1.0f);

    /*!
     * Draws the round progress ring (see modelProgressRing_/
     * kProgressRingFrameCount above) centered at (viewX, viewY) in view
     * space, sized halfSize, showing the given 0..1 completion fraction --
     * used to overlay live hiring/training progress on top of the
     * left/right menu's Hire Villager and soldier-type icons. fraction is
     * clamped to [0, 1] and rounded to the nearest baked frame; a fraction
     * of exactly 0 still draws the empty-ring frame so the track is visible
     * the instant hiring starts, rather than popping in a frame late.
     */
    void drawProgressRing(float viewX, float viewY, float halfSize, float fraction);

    /*!
     * Shows a short native Android Toast with the given text (e.g. "Not
     * enough resources. 100 wood needed for a House."). The renderer has no
     * letter/font rendering of its own -- only digit sprites -- so free-text
     * messages are handed off to the Java/Kotlin side via JNI, using the
     * GameActivity object handle (app_->activity->javaGameActivity) and its
     * process-wide JavaVM (app_->activity->vm). This runs on the native game
     * thread, not the JVM main thread, so it attaches/detaches around the
     * single call rather than assuming a JNIEnv is already available.
     */
    void showAndroidMessage(const std::string &message);

    /*!
     * Resets the camera pan/zoom so the palace (town center) is centered on
     * screen at default zoom -- the top-corner Home button.
     */
    void recenterOnPalace();



    /*!
     * The top-corner Challenge button: asks GameLogic to send every soldier
     * at the nearest enemy camp, and if one was found, shifts the camera to
     * that camp's location so the player can watch the fight unfold.
     */
    void issueChallenge();

    /*!
     * Closes the app -- the top-corner Exit button. Uses GameActivity_finish
     * rather than any Kotlin/Java-side call, since GameActivity itself is
     * already the native<->Java bridge this project runs on.
     */
    void exitGame();

    /*!
     * Reads MainActivity.getMusicVolume() (a 0..1 float, persisted in
     * Kotlin-side SharedPreferences) via JNI, so a freshly-constructed
     * Renderer's volume icon/readout start out matching whatever the player
     * last set, not always defaulting back to 50%. Returns 0.5f (the
     * MediaPlayer's own default) if anything about the JNI call fails.
     */
    float queryMusicVolumeNative();

    /*!
     * Calls MainActivity.setMusicVolume(volume) via JNI -- the top-corner
     * Volume button. Mirrors showAndroidMessage()'s attach/call/detach
     * pattern; a failure here is silently ignored the same way, since a
     * volume change that doesn't take is a minor annoyance, not something
     * worth surfacing an error for.
     */
    void setMusicVolumeNative(float volume);

    /*!
     * Starts/stops the looping axe-on-wood sound effect (MainActivity's
     * startChopSoundLoop()/stopChopSoundLoop()) via JNI. Called on a
     * false->true / true->false transition of GameLogic::isAnyoneChoppingWood()
     * (see render()) rather than once per wood-gather tick, the way the
     * original one-shot version worked -- that fired a fixed-length clip
     * every ~second per villager, which didn't line up with the axe-swing
     * animation ("off sync") and kept audibly playing after chopping had
     * actually stopped. Both mirror setMusicVolumeNative()'s attach/call/
     * detach pattern.
     */
    void startChopSoundLoopNative();
    void stopChopSoundLoopNative();

    /*!
     * Plays the one-shot house-building sound effect (MainActivity.playBuildSound())
     * via JNI, once per successful House/Farm placement (see
     * GameLogic::consumeBuildSoundPending()). Mirrors setMusicVolumeNative()'s
     * attach/call/detach pattern.
     */
    void playBuildSoundNative();

    /*! 2026-10-17: plays a one-shot game sound through Kotlin: 1 = level-up fanfare, 2 = achievement chime. */
    void playGameSoundNative(int soundId);

    /*!
     * 2026-09-08: calls MainActivity.openSettings() via JNI -- the right
     * menu's Settings row (replacing the old standalone Volume row, case 9;
     * see the icons[]/labels[] arrays and switch in handleUiTap()). Opens a
     * Kotlin-side overlay (mirroring showWelcomeOverlay()'s pattern) with
     * Sound, Display Name, About the Game, and Contact for Support --
     * content the native OpenGL renderer has no way to draw itself (no live
     * text rendering at all, see showAndroidMessage()'s doc comment).
     * Sound is now controlled entirely on the Kotlin side (it already owns
     * the MediaPlayer and the persisted SharedPreferences volume, via
     * getMusicVolume()/setMusicVolume()) rather than round-tripping through
     * native the way the old Volume button did -- so musicVolume_ here is
     * only ever read at startup (queryMusicVolumeNative()) for anything
     * that still cares what the last-known volume was, never written to
     * from a menu tap any more. Mirrors setMusicVolumeNative()'s attach/
     * call/detach pattern.
     */
    void openSettingsNative();

    /*!
     * 2026-10-17: opens the redesigned Achievements screen, which is now a
     * native Android overlay (MainActivity.openAchievements() ->
     * showAchievementsOverlay()) with real text instead of the old OpenGL
     * popup. Same attach/call/detach pattern as openSettingsNative().
     */
    void openAchievementsNative();

    /*!
     * 2026-11-28 (UAE story): opens the Chronicle card for 0-based goal stage
     * `stage` (MainActivity.openChronicle), letting the player page back
     * through chapters up to `unlockedStage`. isNew = a just-reached level
     * (shows the "New chapter" ribbon and waits for other overlays to close).
     */
    void openChronicleNative(int stage, int unlockedStage, bool isNew);
};

#endif //ANDROIDGLINVESTIGATIONS_RENDERER_H
