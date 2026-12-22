#include "Renderer.h"

#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <game-activity/GameActivity.h>
#include <GLES3/gl3.h>
#include <memory>
#include <vector>
#include <android/imagedecoder.h>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <jni.h>

#include "AndroidOut.h"
#include "Shader.h"
#include "Utility.h"
#include "TextureAsset.h"

//! executes glGetString and outputs the result to logcat
#define PRINT_GL_STRING(s) {aout << #s": "<< glGetString(s) << std::endl;}

/*!
 * @brief if glGetString returns a space separated list of elements, prints each one on a new line
 *
 * This works by creating an istringstream of the input c-style string. Then that is used to create
 * a vector -- each element of the vector is a new element in the input string. Finally a foreach
 * loop consumes this and outputs it to logcat using @a aout
 */
#define PRINT_GL_STRING_AS_LIST(s) { \
std::istringstream extensionStream((const char *) glGetString(s));\
std::vector<std::string> extensionList(\
        std::istream_iterator<std::string>{extensionStream},\
        std::istream_iterator<std::string>());\
aout << #s":\n";\
for (auto& extension: extensionList) {\
    aout << extension << "\n";\
}\
aout << std::endl;\
}

//! Color for cornflower blue. Can be sent directly to glClearColor
#define CORNFLOWER_BLUE 100 / 255.f, 149 / 255.f, 237 / 255.f, 1

// Vertex shader, you'd typically load this from assets
static const char *vertex = R"vertex(#version 300 es
in vec3 inPosition;
in vec2 inUV;

out vec2 fragUV;

uniform mat4 uProjection;
uniform mat4 uModel;

void main() {
    fragUV = inUV;
    gl_Position = uProjection * uModel * vec4(inPosition, 1.0);
}
)vertex";

// Fragment shader, you'd typically load this from assets
static const char *fragment = R"fragment(#version 300 es
precision mediump float;

in vec2 fragUV;

uniform sampler2D uTexture;
uniform vec4 uColor;

out vec4 outColor;

void main() {
    outColor = texture(uTexture, fragUV) * uColor;
}
)fragment";

/*!
 * Half the height of the projection matrix. This gives you a renderable area of height 4 ranging
 * from -2 to 2. This is fixed -- zoom is implemented by scaling the world (see kTileSize /
 * getEffectiveTileSize()) rather than by touching the projection, so that UI/HUD elements drawn
 * in this same view space never change size as the player zooms the map.
 */
static constexpr float kProjectionHalfHeight = 2.f;

// Top HUD banner stat row geometry, shared between renderHud() (drawing)
// and Renderer::statIconX()/statRowY() (hit-testing in handleUiTap()) so
// the two can never drift out of sync -- see the "Market" trade-popup
// feature below for why the hit-test needed this factored out.
static constexpr float kStatIconHalf = 0.13f;
// 2026-09-08: Wood, Gold, Food, Villagers, Soldiers, Home, Exit (XP dropped,
// Home/Exit moved in from the right menu -- see renderHud()'s header block).
// 2026-09-09: was 8 -- Settings moved in from the right menu too, per the
// user's request, taking the 8th slot after Exit.
// 2026-09-10: back down to 4 -- per the user's request, the Villager/Soldier
// counts and the Home/Exit buttons were removed from the banner entirely
// (see renderHud()'s header block and handleUiTap()'s now-gone Home/Exit hit
// tests), leaving just Wood, Gold, Food, and Settings evenly spaced.
// 2026-09-11: back up to 6 -- per the user's request ("move the count icon
// of soldier and farmer to the top banner before settings icon"), the
// Villager and Soldier counts moved back in (from the bottom scrollable
// menu's own trailing cells, where they'd landed earlier that same day) as
// slots 3/4, with Settings shifting from slot 3 to slot 5 to stay last.
// 2026-09-11: up to 8 -- per the user's request ("bring back the home
// button and logout button on the upper banner"), Home and Exit are back
// too, as slots 5/6, with Settings pushed one further to slot 7 (still
// last). See renderHud()'s header block for the draw side and this block's
// hit-test in handleUiTap().
// 2026-09-11: up to 9 -- an Achievements/trophy icon (slot 8, after
// Settings) per the user's request ("add a achievements icon in the top
// banner, where the user can see all the trophies for achievement in a
// popup screen"). See showAchievementsPopup_ in Renderer.h.
static constexpr int kNumStatSlots = 9;

/*!
 * The near plane distance for the projection matrix. Since this is an orthographic projection
 * matrix, it's convenient to have negative values for sorting (and avoiding z-fighting at 0).
 */
static constexpr float kProjectionNearPlane = -1.f;

/*!
 * The far plane distance for the projection matrix. Since this is an orthographic porjection
 * matrix, it's convenient to have the far plane equidistant from 0 as the near plane.
 */
static constexpr float kProjectionFarPlane = 1.f;

Renderer::~Renderer() {
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT) {
            eglDestroyContext(display_, context_);
            context_ = EGL_NO_CONTEXT;
        }
        if (surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(display_, surface_);
            surface_ = EGL_NO_SURFACE;
        }
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
    }
}

void Renderer::render() {
    // Check to see if the surface has changed size. This is _necessary_ to do every frame when
    // using immersive mode as you'll get no other notification that your renderable area has
    // changed.
    updateRenderArea();

    // 2026-09-09: incremental sprite loading -- see createModels()'s doc
    // comment in Renderer.h for why this exists (it's the fix for the
    // "slight delay in loading the game" the user reported). While
    // spriteLoadQueue_ still has anything left in it, skip the game
    // entirely this frame: build/refresh the projection matrix (the loading
    // bar needs it too, so this duplicates a few lines of the block below
    // rather than restructuring both to share it), load a small batch of
    // sprites, draw the progress bar, swap, and return. The very first real
    // game frame only happens once the queue is fully drained.
    if (!modelsFullyLoaded_) {
        if (shaderNeedsNewProjectionMatrix_) {
            float projectionMatrix[16] = {0};
            Utility::buildOrthographicMatrix(
                    projectionMatrix,
                    kProjectionHalfHeight,
                    float(width_) / height_,
                    kProjectionNearPlane,
                    kProjectionFarPlane);
            shader_->setProjectionMatrix(projectionMatrix);
            shaderNeedsNewProjectionMatrix_ = false;
        }

        processSpriteLoadQueue(kSpritesPerLoadFrame);

        size_t totalSprites = spriteLoadQueue_.size();
        float fraction = totalSprites == 0 ? 1.0f
                                            : (float) spriteLoadIndex_ / (float) totalSprites;

        glClear(GL_COLOR_BUFFER_BIT);
        renderLoadingScreen(fraction);
        auto swapResult = eglSwapBuffers(display_, surface_);
        assert(swapResult == EGL_TRUE);

        if (spriteLoadIndex_ >= spriteLoadQueue_.size()) {
            modelsFullyLoaded_ = true;
            // Reset the delta-time baseline so the first real game frame
            // doesn't get fed one huge deltaTime covering however long
            // loading itself took -- see lastTime_'s own clamping logic
            // just below for why an oversized deltaTime is worth avoiding.
            lastTime_ = 0;
        }
        return;
    }

    // 2026-09-26: offline catch-up, run here in small per-frame chunks
    // instead of one giant blocking call before this Renderer even existed
    // (which is what used to cause the reported "black screen for 10
    // minutes" on startup after being away for a while) -- see
    // GameLogic::processCatchUpChunk()'s doc comment. Structured exactly
    // like the sprite-loading branch above (which always runs first and
    // unconditionally falls through to here once done, so this is the
    // second and last loading phase before real gameplay), reusing the same
    // renderLoadingScreen()/message-rotation machinery so the two phases
    // read as one continuous "loading" experience rather than two different
    // screens back to back.
    if (game_ && game_->isCatchingUp()) {
        if (shaderNeedsNewProjectionMatrix_) {
            float projectionMatrix[16] = {0};
            Utility::buildOrthographicMatrix(
                    projectionMatrix,
                    kProjectionHalfHeight,
                    float(width_) / height_,
                    kProjectionNearPlane,
                    kProjectionFarPlane);
            shader_->setProjectionMatrix(projectionMatrix);
            shaderNeedsNewProjectionMatrix_ = false;
        }

        game_->processCatchUpChunk(kCatchUpSecondsPerFrame);

        glClear(GL_COLOR_BUFFER_BIT);
        renderLoadingScreen(game_->getCatchUpProgressFraction());
        auto swapResult = eglSwapBuffers(display_, surface_);
        assert(swapResult == EGL_TRUE);

        if (!game_->isCatchingUp()) {
            // Same reasoning as the sprite-loading phase above: don't let
            // the first real frame's deltaTime cover however long catch-up
            // took to display.
            lastTime_ = 0;
        }
        return;
    }

    // Calculate delta time.
    //
    // 2026-09-08: switched from system_clock to steady_clock, and added
    // clamping -- this is the fix for "instead of healing, it's reducing
    // power" near the palace. system_clock is wall-clock time and isn't
    // guaranteed monotonic (an NTP time correction, a DST transition, or
    // the user changing the device clock can all make it tick backward);
    // when it did, `currentTime - lastTime_` -- an unsigned uint64_t
    // subtraction, since lastTime_ is uint64_t -- wrapped around to a huge
    // positive number instead of going negative, and that huge deltaTime
    // fed straight into every per-frame *deltaTime calculation in the game
    // uncapped. The most visible casualty was the palace's passive health
    // regen (Entity::isHealing, kHealthRegenPerSecond * deltaTime): the
    // wrapped value overflowed float-to-int rounding (std::lround/the (int)
    // cast) as undefined behavior, which in practice came out as a large
    // *negative* health delta instead of a small positive one -- so the
    // "heal" near the palace actually damaged the unit. steady_clock is
    // monotonic by contract (never jumps backward, immune to wall-clock/
    // timezone changes), and the explicit clamp below is defense-in-depth
    // against any other stray/huge frame gap (the very first frame, or the
    // app resuming after being backgrounded for a while) doing the same
    // kind of damage to any other deltaTime-scaled system -- movement,
    // zoom smoothing, animation timers, not just regen.
    auto currentTime = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (lastTime_ == 0) lastTime_ = (uint64_t) currentTime;
    float deltaTime = (float) (currentTime - (int64_t) lastTime_) / 1000.0f;
    deltaTime = std::max(0.0f, std::min(deltaTime, 0.25f));
    lastTime_ = (uint64_t) currentTime;
    animTime_ += deltaTime;
    // 2026-11-28: screen shake after a heavy blow (see renderFx()) -- offsets
    // the camera in gameToView() only, so taps are unaffected.
    if (shakeTime_ > 0.0f) {
        shakeTime_ = std::max(0.0f, shakeTime_ - deltaTime);
        float k = shakeTime_ / kShakeSeconds;
        shakeX_ = shakeMag_ * k * std::sin(animTime_ * 73.0f);
        shakeY_ = shakeMag_ * k * std::cos(animTime_ * 61.0f);
    } else {
        shakeX_ = 0.0f;
        shakeY_ = 0.0f;
    }
    lastFrameDeltaTime_ = deltaTime; // stashed for renderGame()'s hit-flash decay, which has no deltaTime of its own

    // Ease the current zoom toward whatever the pinch gesture (or the last
    // one) requested, rather than snapping straight to it. This is what
    // makes zooming feel smooth/fluid instead of jittery, independent of how
    // bursty the incoming touch events are.
    if (zoomLevel_ != zoomTarget_) {
        float smoothing = std::min(1.0f, deltaTime * 12.0f);
        zoomLevel_ += (zoomTarget_ - zoomLevel_) * smoothing;
        if (std::fabs(zoomLevel_ - zoomTarget_) < 0.001f) {
            zoomLevel_ = zoomTarget_;
        }
    }

    // Update game logic
    if (game_) {
        game_->update(deltaTime);
        if (game_->consumeFoodAlertPending()) {
            showAndroidMessage("Food running low -- gather food to feed your people and soldiers.");
        }

        // Phase 2: drain any Toast-worthy events GameLogic queued up this
        // frame (wolf raids, combat outcomes, camp conquests, hunts) -- there
        // can be more than one in a single tick, so loop until empty.
        std::string queuedMessage;
        while (game_->consumePendingMessage(queuedMessage)) {
            showAndroidMessage(queuedMessage);
        }

        // Sound effects: a one-shot hammering sound when a House/Farm is
        // placed, played through Kotlin's SoundPool (see MainActivity.kt).
        if (game_->consumeBuildSoundPending()) {
            playBuildSoundNative();
        }
        // 2026-10-17: level-up fanfare and achievement chime (ids match
        // MainActivity.playGameSound()). If both fire on the same frame,
        // the level-up fanfare wins -- playing both at once is just noise.
        // 2026-11-28 (UAE story): a newly reached level opens its Chronicle chapter.
        int storyStage = 0;
        if (game_->consumeStoryPending(storyStage)) {
            openChronicleNative(storyStage, storyStage, true);
        }
        bool levelUpSound = game_->consumeLevelUpSoundPending();
        bool achievementSound = game_->consumeAchievementSoundPending();
        if (levelUpSound) {
            playGameSoundNative(1);
        } else if (achievementSound) {
            playGameSoundNative(2);
        }

        // Axe-on-wood: unlike the build sound above, this needs to *loop*
        // for exactly as long as chopping is actually happening, not fire a
        // fixed-length clip per resource tick (the original approach, which
        // read as out of sync with the axe-swing animation and kept playing
        // after chopping had already stopped -- see isAnyoneChoppingWood()'s
        // comment in GameLogic.h). So this watches for the state changing
        // between frames and only calls into Kotlin on that transition, not
        // every frame.
        bool choppingNow = game_->isAnyoneChoppingWood();
        if (choppingNow && !wasChoppingWoodLastFrame_) {
            startChopSoundLoopNative();
        } else if (!choppingNow && wasChoppingWoodLastFrame_) {
            stopChopSoundLoopNative();
        }
        wasChoppingWoodLastFrame_ = choppingNow;

        // Camp-conquest celebration effect: latch the burst position when a
        // camp falls, then count it down every frame; renderGame() draws the
        // pulsing icons while celebrationTimeRemaining_ is still positive.
        float celebX, celebY;
        if (game_->consumeCampConquestCelebration(celebX, celebY)) {
            celebrationX_ = celebX;
            celebrationY_ = celebY;
            celebrationTimeRemaining_ = kCelebrationDuration;
        } else if (celebrationTimeRemaining_ > 0.0f) {
            celebrationTimeRemaining_ -= deltaTime;
            if (celebrationTimeRemaining_ < 0.0f) celebrationTimeRemaining_ = 0.0f;
        }

        // Challenge-victory fireworks: same latch-then-countdown pattern as
        // the camp-conquest celebration above, just its own longer-lived
        // effect (see GameLogic::consumeChallengeVictory()) -- both can be
        // playing at once, since a challenge win is still a camp kill.
        float fireworkX, fireworkY;
        if (game_->consumeChallengeVictory(fireworkX, fireworkY)) {
            fireworkX_ = fireworkX;
            fireworkY_ = fireworkY;
            fireworkTimeRemaining_ = kFireworkDuration;
        } else if (game_->consumeMilestoneCelebration(fireworkX, fireworkY)) {
            // 2026-09-10: milestone celebrations (an XP tier, a goal-ladder
            // stage, or a session goal completing -- see GameLogic::
            // consumeMilestoneCelebration()'s doc comment) reuse this exact
            // same firework burst rather than a separate visual effect of
            // their own, centered on the town center it always returns.
            fireworkX_ = fireworkX;
            fireworkY_ = fireworkY;
            fireworkTimeRemaining_ = kFireworkDuration;
        } else if (fireworkTimeRemaining_ > 0.0f) {
            fireworkTimeRemaining_ -= deltaTime;
            if (fireworkTimeRemaining_ < 0.0f) fireworkTimeRemaining_ = 0.0f;
        }

        // Arrow projectiles: purely visual, spawned the instant every
        // archer's shared draw/release swing (see the identical formula in
        // renderGame()'s SOLDIER case) flips from drawn to released --
        // GameLogic::update() already resolved the actual combat/hunting
        // tick this happens alongside; this doesn't deal any damage of its
        // own. entity->targetPosition holds whatever the archer is
        // currently fighting/hunting while isGathering is true (see the
        // comment on that field's reuse in GameLogic::update()).
        bool archerSwingPhase = std::fmod(animTime_, 0.7f) < 0.35f;
        if (wasArcherSwingPhase_ && !archerSwingPhase) {
            for (const auto &e : game_->getEntities()) {
                if (e->type == EntityType::SOLDIER && e->soldierType == SoldierType::ARCHER &&
                    e->isGathering) {
                    Arrow arrow;
                    arrow.startX = e->position.x;
                    arrow.startY = e->position.y;
                    arrow.targetX = e->targetPosition.x;
                    arrow.targetY = e->targetPosition.y;
                    arrow.elapsed = 0.0f;
                    arrows_.push_back(arrow);
                }
            }
        }
        wasArcherSwingPhase_ = archerSwingPhase;

        // Advance every in-flight arrow and drop the ones that have finished
        // their (short, fixed-duration) flight -- see kArrowFlightSeconds.
        for (auto &arrow : arrows_) {
            arrow.elapsed += deltaTime;
        }
        arrows_.erase(
                std::remove_if(arrows_.begin(), arrows_.end(),
                                [](const Arrow &a) { return a.elapsed >= kArrowFlightSeconds; }),
                arrows_.end());
    }

    // Long-press ("right click") detection: as long as the primary pointer
    // is held down without turning into a drag or a pinch, keep accumulating
    // hold time; once it crosses the threshold, fire the person-info popup
    // exactly once for this touch-down (see handleLongPress() and the
    // ACTION_UP case in handleInput(), which skips normal tap handling for a
    // touch-down that was already consumed this way).
    if (pointerDown_ && !isDragging_ && !pinchActive_) {
        pressHeldSeconds_ += deltaTime;
        if (!longPressTriggered_ && pressHeldSeconds_ >= kLongPressSeconds) {
            longPressTriggered_ = true;
            handleLongPress();
        }
    } else {
        pressHeldSeconds_ = 0.0f;
    }

    // When the renderable area changes, the projection matrix has to also be updated. This is true
    // even if you change from the sample orthographic projection matrix as your aspect ratio has
    // likely changed. Note the projection itself never changes with zoom -- see the comment on
    // kProjectionHalfHeight above.
    if (shaderNeedsNewProjectionMatrix_) {
        // a placeholder projection matrix allocated on the stack. Column-major memory layout
        float projectionMatrix[16] = {0};

        // build an orthographic projection matrix for 2d rendering
        Utility::buildOrthographicMatrix(
                projectionMatrix,
                kProjectionHalfHeight,
                float(width_) / height_,
                kProjectionNearPlane,
                kProjectionFarPlane);

        // send the matrix to the shader
        // Note: the shader must be active for this to work. Since we only have one shader for this
        // demo, we can assume that it's active.
        shader_->setProjectionMatrix(projectionMatrix);

        // make sure the matrix isn't generated every frame
        shaderNeedsNewProjectionMatrix_ = false;
    }

    // clear the color buffer
    glClear(GL_COLOR_BUFFER_BIT);

    // Render the game
    renderGame();

    // 2026-09-10: day/night tint, over the world but under the HUD -- see
    // renderNightOverlay()'s doc comment.
    renderNightOverlay();

    // 2026-11-28: floating numbers, particles (see renderFx()).
    renderFx();

    // Draw the HUD on top: resource counters, goal banner, notifications,
    // action bar, and (when toggled) the inventory panel. All fixed to
    // screen/view space, ignoring camera pan and zoom.
    renderHud();

    // Present the rendered image. This is an implicit glFlush.
    auto swapResult = eglSwapBuffers(display_, surface_);
    assert(swapResult == EGL_TRUE);
}

void Renderer::screenToView(float screenX, float screenY, float &outViewX, float &outViewY) const {
    float aspect = (float) width_ / height_;
    outViewX = (screenX / width_ - 0.5f) * 2.0f * kProjectionHalfHeight * aspect;
    outViewY = (1.0f - screenY / height_ - 0.5f) * 2.0f * kProjectionHalfHeight; // screen Y is flipped vs GL
}

bool Renderer::isPointInBottomMenu(float viewX, float viewY) const {
    float aspect = (height_ > 0) ? (float) width_ / height_ : 1.0f;
    float leftEdge = -kProjectionHalfHeight * aspect + 0.14f;
    float rightEdge = kProjectionHalfHeight * aspect - 0.14f;
    return viewX >= leftEdge && viewX <= rightEdge &&
           viewY >= kBottomMenuY - kBottomMenuHalfHeight && viewY <= kBottomMenuY + kBottomMenuHalfHeight;
}

void Renderer::gameToView(float gameX, float gameY, bool useCamera, float &outViewX, float &outViewY) const {
    // Plain top-down square grid: moving along either game axis shifts the
    // point along the matching screen axis only, one-to-one. (An isometric
    // diamond projection was tried here and reverted -- it broke tap-to-
    // select/move hit-testing and made multi-digit HUD numbers overlap, so
    // simplicity won.)
    float tileSize = kTileSize * zoomLevel_;

    // The world origin is fixed at the spot the town center was first placed
    // (see GameLogic::getOriginX/Y) -- it never moves, even as more terrain
    // gets generated around it, so this offset stays stable across the whole
    // game rather than jumping every time the explored area grows.
    float offsetX = -game_->getOriginX() * tileSize + (useCamera ? cameraX_ + shakeX_ : 0.0f);
    float offsetY = -game_->getOriginY() * tileSize + (useCamera ? cameraY_ + shakeY_ : 0.0f);

    outViewX = offsetX + gameX * tileSize;
    outViewY = offsetY + gameY * tileSize;
}

void Renderer::screenToGame(float screenX, float screenY, float &outGameX, float &outGameY) const {
    float viewX, viewY;
    screenToView(screenX, screenY, viewX, viewY);

    float tileSize = kTileSize * zoomLevel_;
    float offsetX = -game_->getOriginX() * tileSize + cameraX_;
    float offsetY = -game_->getOriginY() * tileSize + cameraY_;

    outGameX = (viewX - offsetX) / tileSize;
    outGameY = (viewY - offsetY) / tileSize;
}

void Renderer::drawSprite(int modelIndex, float gameX, float gameY, float scale, bool useCamera,
                           float extraViewYOffset, bool flipX) {
    if (modelIndex < 0 || modelIndex >= (int) models_.size()) return;

    float viewX, viewY;
    gameToView(gameX, gameY, useCamera, viewX, viewY);
    viewY += extraViewYOffset;

    // scale is expressed in game-tile units (0.5 == half a tile, i.e. a
    // sprite that exactly fills one grid cell), matching how callers already
    // use it for game-space offsets elsewhere (e.g. "one tile above this
    // building"). It must be converted to view-space the same way
    // gameToView() converts positions -- by the current tile size -- or
    // sprites stay a fixed on-screen size while the grid spacing shrinks/
    // grows with kTileSize, which is exactly what made tiles and entities
    // balloon far past their grid cells and overlap into a mess once
    // kTileSize was shrunk for a smaller map view.
    float tileSize = kTileSize * zoomLevel_;
    float modelMatrix[16];
    Utility::buildTranslationMatrix(modelMatrix, viewX, viewY, 0.0f);
    // Negating just the X scale mirrors the sprite left/right in place
    // (same center, same Y) without needing a second texture per direction
    // -- used so a walking unit can visibly turn to face where it's
    // actually headed (see Entity::facingLeft).
    modelMatrix[0] *= scale * tileSize * (flipX ? -1.0f : 1.0f);
    modelMatrix[5] *= scale * tileSize;

    shader_->drawModel(models_[modelIndex], modelMatrix);
}

void Renderer::drawSpriteRotated(int modelIndex, float gameX, float gameY, float scale,
                                  float angleRadians) {
    if (modelIndex < 0 || modelIndex >= (int) models_.size()) return;

    float viewX, viewY;
    gameToView(gameX, gameY, true, viewX, viewY);

    float tileSize = kTileSize * zoomLevel_;
    float s = scale * tileSize;
    float c = std::cos(angleRadians);
    float sn = std::sin(angleRadians);

    // A column-major rotate(angleRadians) * scale(s, s) * translate(viewX,
    // viewY) matrix, built directly rather than via
    // Utility::buildTranslationMatrix (which only ever does a pure
    // scale+translate, matching every other sprite in this renderer, all
    // of which are axis-aligned).
    float m[16];
    m[0] = c * s;    m[1] = sn * s;   m[2] = 0.0f; m[3] = 0.0f;
    m[4] = -sn * s;  m[5] = c * s;    m[6] = 0.0f; m[7] = 0.0f;
    m[8] = 0.0f;     m[9] = 0.0f;     m[10] = 1.0f; m[11] = 0.0f;
    m[12] = viewX;   m[13] = viewY;   m[14] = 0.0f; m[15] = 1.0f;

    shader_->drawModel(models_[modelIndex], m);
}

void Renderer::drawUiSprite(int modelIndex, float viewX, float viewY, float halfWidth, float halfHeight) {
    if (modelIndex < 0 || modelIndex >= (int) models_.size()) return;

    float m[16];
    Utility::buildTranslationMatrix(m, viewX, viewY, 0.0f);
    m[0] *= halfWidth;
    m[5] *= halfHeight;
    shader_->drawModel(models_[modelIndex], m);
}

// ---- 2026-11-28: "juice" -- floating numbers, particles, screen shake -------
void Renderer::fxBurst(float x, float y, int count, int model, float r, float g, float b, float speed, float size) {
    if (model < 0) return;
    for (int i = 0; i < count && fxParticles_.size() < 400; ++i) {
        float a = (float) (rand() % 628) / 100.0f;
        float v = speed * (0.5f + (float) (rand() % 1000) / 1000.0f);
        FxParticle p{};
        p.x = x;
        p.y = y + 0.15f;
        p.vx = std::cos(a) * v;
        p.vy = std::sin(a) * v * 0.6f + speed * 0.7f;
        p.gravity = speed * 2.4f;
        p.life = 0.45f + 0.3f * (float) (rand() % 1000) / 1000.0f;
        p.size = size * (0.7f + 0.6f * (float) (rand() % 1000) / 1000.0f);
        p.grow = 0.0f;
        p.r = r;
        p.g = g;
        p.b = b;
        p.alpha = 1.0f;
        p.model = model;
        fxParticles_.push_back(p);
    }
}

void Renderer::fxFloater(float x, float y, int amount, int icon, float scale) {
    // Merge with a fresh floater of the same kind at the same spot, so one
    // villager's ticks read as one growing number instead of a stack.
    for (auto &f : fxFloaters_) {
        if (f.icon == icon && f.age < 0.25f && std::fabs(f.x - x) < 0.4f && std::fabs(f.y - y) < 0.4f) {
            f.amount += amount;
            return;
        }
    }
    if (fxFloaters_.size() >= 40) fxFloaters_.erase(fxFloaters_.begin());
    fxFloaters_.push_back({x, y, 0.0f, 1.2f, scale, amount, icon});
}

void Renderer::renderFx() {
    if (!game_) return;
    float dt = lastFrameDeltaTime_;
    float aspect = (float) width_ / height_;
    auto onScreen = [&](float gx, float gy) {
        float vx, vy;
        gameToView(gx, gy, true, vx, vy);
        return std::fabs(vx) < kProjectionHalfHeight * aspect + 0.2f && std::fabs(vy) < kProjectionHalfHeight + 0.2f;
    };

    fxScratch_.clear();
    game_->takeFxEvents(fxScratch_);
    for (const auto &ev : fxScratch_) {
        if (!onScreen(ev.x, ev.y)) continue;
        switch (ev.type) {
            case FxType::WOOD:
                fxFloater(ev.x, ev.y, ev.amount, modelFxWood_, 1.0f);
                fxBurst(ev.x, ev.y, 3, modelFxDot_, 0.62f, 0.42f, 0.22f, 0.9f, 0.06f);
                break;
            case FxType::GOLD:
                fxFloater(ev.x, ev.y, ev.amount, modelFxGold_, 1.0f);
                fxBurst(ev.x, ev.y, 3, modelFxSpark_, 1.0f, 0.93f, 0.65f, 1.1f, 0.07f);
                break;
            case FxType::FOOD:
                fxFloater(ev.x, ev.y, ev.amount, modelResourceFood_, 1.0f);
                fxBurst(ev.x, ev.y, 2, modelFxDot_, 0.55f, 0.85f, 0.35f, 0.8f, 0.05f);
                break;
            case FxType::HIT:
                fxBurst(ev.x, ev.y + 0.15f, 4, modelFxSpark_, 1.0f, 0.95f, 0.75f, 1.5f, 0.06f);
                break;
            case FxType::HEAVY_HIT:
                fxBurst(ev.x, ev.y + 0.15f, 8, modelFxSpark_, 1.0f, 0.62f, 0.3f, 2.0f, 0.09f);
                fxBurst(ev.x, ev.y, 4, modelFxPuff_, 0.85f, 0.75f, 0.6f, 0.6f, 0.22f);
                shakeTime_ = kShakeSeconds;
                shakeMag_ = std::min(0.03f, 0.01f + (float) ev.amount * 0.0004f);
                break;
            case FxType::BUILT:
                for (int i = 0; i < 12 && fxParticles_.size() < 400; ++i) {
                    float a = (float) i * 0.5236f;
                    FxParticle p{};
                    p.x = ev.x + std::cos(a) * 0.9f;
                    p.y = ev.y + std::sin(a) * 0.6f;
                    p.vx = std::cos(a) * 0.5f;
                    p.vy = 0.25f;
                    p.life = 0.9f;
                    p.size = 0.28f;
                    p.grow = 1.2f;
                    p.r = 0.9f;
                    p.g = 0.82f;
                    p.b = 0.66f;
                    p.alpha = 0.8f;
                    p.model = modelFxPuff_;
                    if (p.model >= 0) fxParticles_.push_back(p);
                }
                fxBurst(ev.x, ev.y + 0.5f, 8, modelFxSpark_, 1.0f, 0.95f, 0.7f, 1.6f, 0.08f);
                break;
            case FxType::REWARD:
                fxFloater(ev.x, ev.y + 0.4f, ev.amount, modelFxGold_, 1.5f);
                fxBurst(ev.x, ev.y + 0.3f, 10, modelFxSpark_, 1.0f, 0.86f, 0.3f, 1.8f, 0.08f);
                break;
        }
    }

    // Dust puffs around anything under construction.
    constructionDustTimer_ += dt;
    if (constructionDustTimer_ >= 0.3f) {
        constructionDustTimer_ = 0.0f;
        for (const auto &e : game_->getEntities()) {
            if (!e->isUnderConstruction || !onScreen(e->position.x, e->position.y)) continue;
            if (fxParticles_.size() >= 400) break;
            FxParticle p{};
            p.x = e->position.x + ((float) (rand() % 1000) / 1000.0f - 0.5f) * 1.6f;
            p.y = e->position.y - 0.3f + ((float) (rand() % 1000) / 1000.0f) * 0.4f;
            p.vx = ((float) (rand() % 1000) / 1000.0f - 0.5f) * 0.3f;
            p.vy = 0.35f;
            p.life = 1.1f;
            p.size = 0.18f;
            p.grow = 1.0f;
            p.r = 0.86f;
            p.g = 0.76f;
            p.b = 0.58f;
            p.alpha = 0.7f;
            p.model = modelFxPuff_;
            if (p.model >= 0) fxParticles_.push_back(p);
        }
    }

    // Particles (game space).
    for (auto &p : fxParticles_) {
        p.age += dt;
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vy -= p.gravity * dt;
    }
    fxParticles_.erase(std::remove_if(fxParticles_.begin(), fxParticles_.end(),
                                      [](const FxParticle &p) { return p.age >= p.life; }),
                       fxParticles_.end());
    for (const auto &p : fxParticles_) {
        float t = p.age / p.life;
        shader_->setColor(p.r, p.g, p.b, p.alpha * (1.0f - t));
        drawSprite(p.model, p.x, p.y, p.size * (1.0f + p.grow * t), true);
    }

    // Floating "+N" numbers: icon, plus sign, digits; rise and fade.
    for (auto &f : fxFloaters_) f.age += dt;
    fxFloaters_.erase(std::remove_if(fxFloaters_.begin(), fxFloaters_.end(),
                                     [](const FxFloater &f) { return f.age >= f.life; }),
                      fxFloaters_.end());
    for (const auto &f : fxFloaters_) {
        float t = f.age / f.life;
        float vx, vy;
        gameToView(f.x, f.y + 0.35f + t * 0.9f, true, vx, vy);
        float alpha = t < 0.6f ? 1.0f : 1.0f - (t - 0.6f) / 0.4f;
        float dh = 0.028f * std::max(0.7f, std::min(1.4f, zoomLevel_)) * f.scale;
        if (t < 0.12f) dh *= 0.7f + 0.45f * (t / 0.12f); // quick pop-in
        int digits = 1;
        for (int v = f.amount; v >= 10; v /= 10) ++digits;
        float digitHalfW = dh * (64.0f / 96.0f);
        float iconHalf = dh * 1.25f;
        float gap = dh * 0.25f;
        float total = iconHalf * 2.0f + gap + digitHalfW * 2.0f + gap + digitHalfW * 2.15f * (float) digits;
        float cx = vx - total * 0.5f;
        shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
        drawUiSprite(f.icon, cx + iconHalf, vy, iconHalf, iconHalf);
        cx += iconHalf * 2.0f + gap;
        drawUiSprite(modelDigitPlus_, cx + digitHalfW, vy, digitHalfW, dh);
        cx += digitHalfW * 2.0f + gap;
        drawNumber(f.amount, cx, vy, dh, alpha);
    }
    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void Renderer::renderGame() {
    if (!game_ || models_.empty()) return;

    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

    // Periodically prune entityHitFlash_ of entities that no longer exist
    // (killed, demolished, despawned) so this cosmetic-only map doesn't grow
    // unbounded over a very long session.
    hitFlashSweepTimer_ += lastFrameDeltaTime_;
    if (hitFlashSweepTimer_ >= kHitFlashSweepIntervalSeconds && !entityHitFlash_.empty()) {
        hitFlashSweepTimer_ = 0.0f;
        std::unordered_map<int, bool> liveIds;
        liveIds.reserve(game_->getEntities().size());
        for (const auto &entity : game_->getEntities()) liveIds[entity->id] = true;
        for (auto it = entityHitFlash_.begin(); it != entityHitFlash_.end();) {
            if (liveIds.find(it->first) == liveIds.end()) it = entityHitFlash_.erase(it);
            else ++it;
        }
    }

    float tileSize = kTileSize * zoomLevel_;

    // The explored world can grow arbitrarily large as units wander, so we
    // only draw the terrain tiles that could actually be visible on screen
    // (with a small margin), rather than the entire explored bounding box.
    float aspect = (float) width_ / height_;
    float offsetX = -game_->getOriginX() * tileSize + cameraX_;
    float offsetY = -game_->getOriginY() * tileSize + cameraY_;

    int viewMinX = (int) std::floor((-kProjectionHalfHeight * aspect - offsetX) / tileSize) - 1;
    int viewMaxX = (int) std::ceil((kProjectionHalfHeight * aspect - offsetX) / tileSize) + 1;
    int viewMinY = (int) std::floor((-kProjectionHalfHeight - offsetY) / tileSize) - 1;
    int viewMaxY = (int) std::ceil((kProjectionHalfHeight - offsetY) / tileSize) + 1;

    int drawMinX = std::max(viewMinX, game_->getMinX());
    int drawMaxX = std::min(viewMaxX, game_->getMaxX());
    int drawMinY = std::max(viewMinY, game_->getMinY());
    int drawMaxY = std::min(viewMaxY, game_->getMaxY());

    // Draw Map: each tile gets its own sprite (grass / wood / gold) instead of
    // a tinted placeholder, so the terrain actually reads at a glance.
    // 2026-11-28 (UAE map): ground first (sea, sand, beach, mountain...),
    // then resources on top in a second pass from north to south, so a palm
    // standing in front (further south) overlaps the one behind it.
    for (int y = drawMinY; y <= drawMaxY; ++y) {
        for (int x = drawMinX; x <= drawMaxX; ++x) {
            int modelIndex = modelTerrain_[(int) game_->getTerrain(x, y) & 7];
            if (modelIndex < 0) modelIndex = modelGrass_;
            drawSprite(modelIndex, (float) x, (float) y, 0.5f, true);
        }
    }
    // 2026-11-28: soft coastline and moving water (art: tools/uae_map/make_shore.py).
    // On LAND tiles a corner facing open water is cut into a curve; on SEA tiles
    // a wavy beach strip faces each land neighbour and inner corners are filled
    // with beach. A foam line on each piece drifts in and out; open water gets a
    // few fading glints. All pieces are drawn rotated from one "land to the
    // north / top-left" image (positive angle = counter-clockwise).
    {
        auto isLand = [&](int ax, int ay) { return game_->getTerrain(ax, ay) != TerrainType::SEA; };
        const float kHalfPi = 1.5707963f;
        const int cdx[4] = {-1, -1, 1, 1};   // corners: NW, SW, SE, NE
        const int cdy[4] = {1, -1, -1, 1};
        const float cang[4] = {0.0f, kHalfPi, 2.0f * kHalfPi, -kHalfPi};
        const int edx[4] = {0, -1, 0, 1};    // edges (land side): N, W, S, E
        const int edy[4] = {1, 0, -1, 0};
        const float eang[4] = {0.0f, kHalfPi, 2.0f * kHalfPi, -kHalfPi};
        for (int y = drawMinY; y <= drawMaxY; ++y) {
            for (int x = drawMinX; x <= drawMaxX; ++x) {
                float phase = animTime_ * 1.7f + (float) (x * 3 + y * 5) * 0.37f;
                float foamAlpha = 0.6f + 0.4f * std::sin(phase);
                float surf = 0.035f * std::sin(phase);
                if (isLand(x, y)) {
                    for (int k = 0; k < 4; ++k) {
                        if (isLand(x + cdx[k], y) || isLand(x, y + cdy[k])) continue;
                        drawSpriteRotated(modelLandCut_, (float) x, (float) y, 0.5f, cang[k]);
                        shader_->setColor(1.0f, 1.0f, 1.0f, foamAlpha);
                        drawSpriteRotated(modelLandCutFoam_, (float) x, (float) y, 0.5f, cang[k]);
                        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                    }
                    continue;
                }
                if (((x * 7 + y * 13) & 3) == 0 && modelSeaGlint_ >= 0) {
                    float glint = std::sin(animTime_ * 0.9f + (float) x * 1.7f + (float) y * 2.3f);
                    if (glint > 0.0f) {
                        shader_->setColor(1.0f, 1.0f, 1.0f, 0.35f * glint);
                        drawSprite(modelSeaGlint_, (float) x + 0.06f * std::sin(animTime_ * 0.5f + (float) y),
                                   (float) y, 0.5f, true);
                        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                    }
                }
                for (int k = 0; k < 4; ++k) {
                    if (!isLand(x + edx[k], y + edy[k])) continue;
                    drawSpriteRotated(modelShoreEdge_, (float) x, (float) y, 0.5f, eang[k]);
                    shader_->setColor(1.0f, 1.0f, 1.0f, foamAlpha);
                    drawSpriteRotated(modelShoreEdgeFoam_, (float) x - (float) edx[k] * surf,
                                      (float) y - (float) edy[k] * surf, 0.5f, eang[k]);
                    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                }
                for (int k = 0; k < 4; ++k) {
                    if (!isLand(x + cdx[k], y) || !isLand(x, y + cdy[k])) continue;
                    drawSpriteRotated(modelSeaFill_, (float) x, (float) y, 0.5f, cang[k]);
                    shader_->setColor(1.0f, 1.0f, 1.0f, foamAlpha);
                    drawSpriteRotated(modelSeaFillFoam_, (float) x, (float) y, 0.5f, cang[k]);
                    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                }
            }
        }
    }

    for (int y = drawMaxY; y >= drawMinY; --y) {
        for (int x = drawMinX; x <= drawMaxX; ++x) {
            TileType resource = game_->getTileType(x, y);
            if (resource == TileType::GRASS) continue;
            TerrainType ground = game_->getTerrain(x, y);
            int overlay;
            float scale = 0.5f;
            if (resource == TileType::WOOD) {
                scale = 0.58f;
                if (ground == TerrainType::MANGROVE) overlay = modelResMangrove_;
                else if (ground == TerrainType::OASIS || ground == TerrainType::COAST) overlay = modelResPalm_;
                else overlay = modelResGhaf_;
                if (overlay < 0) overlay = modelWood_;
            } else {
                overlay = (ground == TerrainType::COAST) ? modelResPearl_ : modelResCopper_;
                if (overlay < 0) overlay = modelGold_;
            }
            drawSprite(overlay, (float) x, (float) y, scale, true);
        }
    }

    // Draw Entities: a distinct sprite per unit/building type, with a
    // selection ring drawn underneath whichever entity the player picked.
    // Villagers alternate between two action frames while actively gathering
    // wood or gold, producing a simple chopping/mining animation. Buildings
    // under construction are tinted and get a small progress bar overhead.
    for (const auto& entity : game_->getEntities()) {
        float baseScale = 0.5f;
        bool isBuilding = (entity->type == EntityType::TOWN_CENTER ||
                           entity->type == EntityType::HOUSE ||
                           entity->type == EntityType::FARM ||
                           entity->type == EntityType::ENEMY_CAMP ||
                           entity->type == EntityType::MONUMENT ||
                           entity->type == EntityType::OUTPOST);
        // 2026-09-07: bumped House/Farm/Soldier/Villager/Wolf/Sheep 50% on
        // top of the 2026-09-06 pass, then followed up with the same 50%
        // bump for Town Center and Enemy Camp too.
        if (entity->type == EntityType::TOWN_CENTER) baseScale *= 3.3f;
        if (entity->type == EntityType::HOUSE) baseScale *= 2.4f;
        if (entity->type == EntityType::FARM) baseScale *= 2.7f;
        if (entity->type == EntityType::ENEMY_CAMP) baseScale *= 2.25f;
        if (entity->type == EntityType::OUTPOST) baseScale *= 2.6f;
        // 2026-09-10: a camp that's been left alone and grown stronger (see
        // GameLogic::updateCampGrowth()) reads that way visually too -- same
        // small per-level growth curve as a House/Farm's upgrade bump below,
        // so a max-level camp looks noticeably more imposing than a fresh
        // one, at a glance, before the player even taps it.
        if (entity->type == EntityType::ENEMY_CAMP && entity->level > 1) {
            baseScale *= (1.0f + 0.06f * (float) (entity->level - 1));
        }
        // People/wildlife read as oversized standing on a full tile at 1.0,
        // so they're still scaled down from that, just less aggressively
        // than before. Soldiers stay a bit larger than villagers so they
        // read clearly at a glance during combat.
        if (entity->type == EntityType::VILLAGER) baseScale *= 1.425f;
        if (entity->type == EntityType::SOLDIER) baseScale *= 1.575f;
        // 2026-09-09: a King Kong-tier soldier (the top of the villager->
        // soldier evolution chain -- see SoldierType::KING_KONG) is drawn
        // at the same imposing scale as the wild Giant Ape it's reskinned
        // from, on top of the flat SOLDIER bump just above, rather than
        // reading like an ordinary-sized soldier that merely swapped art.
        if (entity->type == EntityType::SOLDIER && entity->soldierType == SoldierType::KING_KONG) {
            baseScale *= 1.9f;
        }
        if (entity->type == EntityType::WOLF) baseScale *= 1.125f;
        if (entity->type == EntityType::SHEEP) baseScale *= 1.05f;
        if (entity->type == EntityType::RAIDER) baseScale *= 1.575f; // reads as a person, same scale as a soldier
        if (entity->type == EntityType::GIANT_APE) baseScale *= 2.4f; // a mini-boss should visibly tower over everyone else
        if (entity->type == EntityType::MONUMENT) baseScale *= 2.6f; // a wonder should read as grander than any ordinary building
        if (entity->type == EntityType::ROCK) baseScale *= 0.7f; // small decorative clutter, shouldn't compete with real units
        if (entity->type == EntityType::ELEPHANT) baseScale *= 2.1f; // as strong as 5 soldiers -- should look the part
        if (entity->type == EntityType::BEAR) baseScale *= 1.7f;
        if (entity->type == EntityType::RABBIT) baseScale *= 0.7f; // smaller than a sheep -- reads as quick, minor prey
        if (entity->type == EntityType::CHICKEN) baseScale *= 0.55f; // smaller still -- a chicken is minor even next to a rabbit
        if (entity->type == EntityType::MERCHANT) baseScale *= 1.2f; // a random event should stand out and read as tappable

        // 2026-09-09: a House/Farm grows slightly larger with each upgrade
        // level, per the user's request -- a small, purely visual cue that
        // a building has been invested in, on top of its stats getting
        // better (see GameLogic::tryUpgradeEntity). Capped at
        // kMaxUpgradeLevel (5), so this tops out at +32% (a level-1,
        // un-upgraded building is unaffected).
        if (entity->type == EntityType::HOUSE || entity->type == EntityType::FARM) {
            baseScale *= (1.0f + 0.08f * (float) (entity->level - 1));
        }

        // A tiny idle bob makes units feel alive; buildings stay put.
        float drawY = entity->position.y;
        if (!isBuilding) {
            drawY += std::sin(animTime_ * 2.5f + entity->id * 1.7f) * 0.05f;
        }

        // A grouped villager (see GameLogic::assignGroup/cycleGroupTask)
        // shows a small color-coded ring underneath it at all times (not
        // just while selected) matching its group's tab color in the Group
        // UI, so it's visible which villagers belong to which group without
        // having to reselect them.
        if (entity->type == EntityType::VILLAGER && entity->groupId >= 1 && entity->groupId <= 3) {
            static const float kGroupRingColors[3][3] = {
                    {0.85f, 0.3f, 0.3f}, {0.3f, 0.5f, 0.9f}, {0.35f, 0.75f, 0.4f}};
            const float *col = kGroupRingColors[entity->groupId - 1];
            shader_->setColor(col[0], col[1], col[2], 0.85f);
            drawSprite(modelSelectionRing_, entity->position.x, entity->position.y, baseScale * 1.15f, true);
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        }

        if (entity->isSelected) {
            // Selection ring gently pulses so it reads as "active" rather than
            // a static decal.
            float pulse = 1.0f + 0.08f * std::sin(animTime_ * 4.0f);
            drawSprite(modelSelectionRing_, entity->position.x, entity->position.y,
                       baseScale * 1.3f * pulse, true);

            // Also highlight whichever wood/gold tile this unit is walking to
            // or currently standing on and working -- otherwise picking a
            // tree or ore deposit to gather gives no feedback about which
            // resource was actually targeted until wood/gold starts ticking
            // up. Tinted gold for ore, green for wood, and pulses like the
            // unit's own selection ring.
            if (entity->type == EntityType::VILLAGER) {
                float workX = entity->isMoving ? entity->targetPosition.x : entity->position.x;
                float workY = entity->isMoving ? entity->targetPosition.y : entity->position.y;
                int wtx = (int) std::lround(workX);
                int wty = (int) std::lround(workY);
                TileType workTileType = game_->getTileType(wtx, wty);
                if (workTileType == TileType::WOOD || workTileType == TileType::GOLD) {
                    if (workTileType == TileType::GOLD) {
                        shader_->setColor(1.0f, 0.85f, 0.25f, 0.9f);
                    } else {
                        shader_->setColor(0.55f, 1.0f, 0.4f, 0.9f);
                    }
                    drawSprite(modelSelectionRing_, (float) wtx, (float) wty, 0.56f * pulse, true);
                    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                }
            }
        }

        int modelIndex;
        switch (entity->type) {
            case EntityType::VILLAGER: {
                if (entity->isGathering) {
                    // Full 8-frame axe-swing cycle, cut from the user's own
                    // reference sheet -- reused for gold-mining too (no
                    // dedicated mining art exists, same as before -- see
                    // modelVillagerChop_[]'s doc comment in Renderer.h).
                    int frame = (int) (std::fmod(animTime_, kVillagerChopCycleSeconds) /
                                        kVillagerChopCycleSeconds * kVillagerChopFrameCount);
                    frame = std::min(frame, kVillagerChopFrameCount - 1);
                    modelIndex = modelVillagerChop_[frame];
                } else if (entity->isMoving) {
                    // Same walk->run speed-blend as the FOOT soldier -- see
                    // kVillagerRunSpeedFracThreshold's doc comment in
                    // Renderer.h.
                    bool running = entity->currentSpeedFrac >= kVillagerRunSpeedFracThreshold;
                    float cycleSeconds = running ? kVillagerRunCycleSeconds : kVillagerWalkCycleSeconds;
                    int frameCount = running ? kVillagerRunFrameCount : kVillagerWalkFrameCount;
                    int frame = (int) (std::fmod(animTime_, cycleSeconds) / cycleSeconds * frameCount);
                    frame = std::min(frame, frameCount - 1);
                    modelIndex = running ? modelVillagerRun_[frame] : modelVillagerWalk_[frame];
                } else {
                    modelIndex = modelVillagerIdle_;
                }
                break;
            }
            case EntityType::SOLDIER: {
                // entity->isGathering is reused (see GameLogic::update()) as
                // a generic "busy" flag for a soldier mid-combat or mid-hunt.
                // 2026-09-09: every soldier type now plays its own full
                // multi-frame attack cycle below (the old 2-frame swingPhase
                // alternation this used to drive was CAVALIER's last user,
                // retired along with its 2-frame attack -- see
                // modelCavalierAttack_[]'s doc comment in Renderer.h).
                if (entity->isGathering) {
                    switch (entity->soldierType) {
                        case SoldierType::ARCHER: {
                            // 2026-09-09: full 7-frame draw->aim->release
                            // cycle, cut from the archer's own reference
                            // sheet -- see modelArcherAttack_[]'s doc
                            // comment in Renderer.h.
                            int frame = (int) (std::fmod(animTime_, kArcherAttackCycleSeconds) /
                                                kArcherAttackCycleSeconds * kArcherAttackFrameCount);
                            frame = std::min(frame, kArcherAttackFrameCount - 1);
                            modelIndex = modelArcherAttack_[frame];
                            break;
                        }
                        case SoldierType::CAVALIER: {
                            // 2026-09-09: full 8-frame dash-in->windup->slash
                            // cycle, cut from the samurai reference sheet --
                            // see modelCavalierAttack_[]'s doc comment in
                            // Renderer.h.
                            int frame = (int) (std::fmod(animTime_, kCavalierAttackCycleSeconds) /
                                                kCavalierAttackCycleSeconds * kCavalierAttackFrameCount);
                            frame = std::min(frame, kCavalierAttackFrameCount - 1);
                            modelIndex = modelCavalierAttack_[frame];
                            break;
                        }
                        case SoldierType::KING_KONG: {
                            // Reuses the Giant Ape's own full attack cycle --
                            // see SoldierType::KING_KONG's doc comment and
                            // modelApeBossAttack_[]'s doc comment in
                            // Renderer.h.
                            int frame = (int) (std::fmod(animTime_, kApeBossAttackCycleSeconds) /
                                                kApeBossAttackCycleSeconds * kApeBossAttackFrameCount);
                            frame = std::min(frame, kApeBossAttackFrameCount - 1);
                            modelIndex = modelApeBossAttack_[frame];
                            break;
                        }
                        case SoldierType::FOOT:
                        default: {
                            // 2026-09-09: full 4-frame aim->fire->muzzle-
                            // flash->smoke cycle, cut from the user's own
                            // reference sheet -- see modelSoldierAttack_[]'s
                            // doc comment in Renderer.h.
                            int frame = (int) (std::fmod(animTime_, kSoldierAttackCycleSeconds) /
                                                kSoldierAttackCycleSeconds * kSoldierAttackFrameCount);
                            frame = std::min(frame, kSoldierAttackFrameCount - 1);
                            modelIndex = modelSoldierAttack_[frame];
                            break;
                        }
                    }
                } else if (entity->isMoving) {
                    // Walking: ARCHER/FOOT/KING_KONG/CAVALIER all now play
                    // their own full multi-frame walk cycle (see each case
                    // below).
                    switch (entity->soldierType) {
                        case SoldierType::ARCHER: {
                            // 2026-09-09: full 8-frame walk cycle, cut from
                            // the archer's own reference sheet -- see
                            // modelArcherWalk_[]'s doc comment in
                            // Renderer.h. No run cycle (that sheet had no
                            // separate running poses), unlike FOOT/VILLAGER.
                            int frame = (int) (std::fmod(animTime_, kArcherWalkCycleSeconds) /
                                                kArcherWalkCycleSeconds * kArcherWalkFrameCount);
                            frame = std::min(frame, kArcherWalkFrameCount - 1);
                            modelIndex = modelArcherWalk_[frame];
                            break;
                        }
                        case SoldierType::CAVALIER: {
                            // 2026-09-09: same walk->run speed-blend as
                            // FOOT/VILLAGER -- see kCavalierRunSpeedFracThreshold's
                            // doc comment in Renderer.h.
                            bool running = entity->currentSpeedFrac >= kCavalierRunSpeedFracThreshold;
                            float cycleSeconds = running ? kCavalierRunCycleSeconds : kCavalierWalkCycleSeconds;
                            int frameCount = running ? kCavalierRunFrameCount : kCavalierWalkFrameCount;
                            int frame = (int) (std::fmod(animTime_, cycleSeconds) /
                                                cycleSeconds * frameCount);
                            frame = std::min(frame, frameCount - 1);
                            modelIndex = running ? modelCavalierRun_[frame] : modelCavalierWalk_[frame];
                            break;
                        }
                        case SoldierType::KING_KONG: {
                            // Reuses the Giant Ape's own full walk cycle --
                            // see modelApeBossWalk_[]'s doc comment in
                            // Renderer.h.
                            int frame = (int) (std::fmod(animTime_, kApeBossWalkCycleSeconds) /
                                                kApeBossWalkCycleSeconds * kApeBossWalkFrameCount);
                            frame = std::min(frame, kApeBossWalkFrameCount - 1);
                            modelIndex = modelApeBossWalk_[frame];
                            break;
                        }
                        case SoldierType::FOOT:
                        default: {
                            // 2026-09-09: smoothly hands off from the 8-frame
                            // walk cycle to the 8-frame run cycle as the
                            // soldier's own ease-in acceleration ramps up --
                            // see kSoldierRunSpeedFracThreshold's doc comment
                            // in Renderer.h. Below the threshold (right as a
                            // move starts or right before it stops), it's
                            // walking; at/above it, running.
                            bool running = entity->currentSpeedFrac >= kSoldierRunSpeedFracThreshold;
                            float cycleSeconds = running ? kSoldierRunCycleSeconds : kSoldierWalkCycleSeconds;
                            int frameCount = running ? kSoldierRunFrameCount : kSoldierWalkFrameCount;
                            int frame = (int) (std::fmod(animTime_, cycleSeconds) /
                                                cycleSeconds * frameCount);
                            frame = std::min(frame, frameCount - 1);
                            modelIndex = running ? modelSoldierRun_[frame] : modelSoldierWalk_[frame];
                            break;
                        }
                    }
                } else {
                    switch (entity->soldierType) {
                        case SoldierType::ARCHER: modelIndex = modelArcher_; break;
                        case SoldierType::CAVALIER: {
                            // 2026-09-09: animated 6-frame idle-ready sway,
                            // cut from the samurai sheet's own idle row --
                            // see modelCavalierIdle_[]'s doc comment in
                            // Renderer.h for why this one got a real
                            // animated idle instead of just reusing walk
                            // frame 1 like every other reskin's idle.
                            int frame = (int) (std::fmod(animTime_, kCavalierIdleCycleSeconds) /
                                                kCavalierIdleCycleSeconds * kCavalierIdleFrameCount);
                            frame = std::min(frame, kCavalierIdleFrameCount - 1);
                            modelIndex = modelCavalierIdle_[frame];
                            break;
                        }
                        case SoldierType::KING_KONG: modelIndex = modelApeBossIdle_; break;
                        case SoldierType::FOOT:
                        default: modelIndex = modelSoldierIdle_; break;
                    }
                }
                break;
            }
            case EntityType::TOWN_CENTER: modelIndex = modelTownCenter_; break;
            case EntityType::HOUSE: modelIndex = modelHouse_; break;
            case EntityType::ENEMY_CAMP: modelIndex = modelEnemyCamp_; break;
            case EntityType::WOLF: modelIndex = modelWolf_; break;
            case EntityType::SHEEP: modelIndex = modelSheep_; break;
            case EntityType::RAIDER: {
                if (entity->isMoving) {
                    bool walkPhase = std::fmod(animTime_, 0.44f) < 0.22f;
                    modelIndex = walkPhase ? modelRaiderWalk1_ : modelRaiderWalk2_;
                } else {
                    modelIndex = modelRaiderIdle_;
                }
                break;
            }
            case EntityType::GIANT_APE: {
                // isGathering doubles as the ape's "mid-attack" busy flag,
                // same convention as every other combatant. 2026-09-09: full
                // multi-frame walk/attack cycles, cut from the user's own
                // horned-demon reference sheet -- see
                // modelApeBossWalk_[]/modelApeBossAttack_[]'s doc comment in
                // Renderer.h (was a 2-frame alternation each before this).
                if (entity->isGathering) {
                    int frame = (int) (std::fmod(animTime_, kApeBossAttackCycleSeconds) /
                                        kApeBossAttackCycleSeconds * kApeBossAttackFrameCount);
                    frame = std::min(frame, kApeBossAttackFrameCount - 1);
                    modelIndex = modelApeBossAttack_[frame];
                } else if (entity->isMoving) {
                    int frame = (int) (std::fmod(animTime_, kApeBossWalkCycleSeconds) /
                                        kApeBossWalkCycleSeconds * kApeBossWalkFrameCount);
                    frame = std::min(frame, kApeBossWalkFrameCount - 1);
                    modelIndex = modelApeBossWalk_[frame];
                } else {
                    modelIndex = modelApeBossIdle_;
                }
                break;
            }
            case EntityType::MONUMENT: {
                modelIndex = modelMonumentEiffel_;
                break;
            }
            case EntityType::ROCK: modelIndex = modelRock_; break;
            case EntityType::ELEPHANT: modelIndex = modelElephant_; break;
            case EntityType::BEAR: modelIndex = modelBear_; break;
            case EntityType::RABBIT: modelIndex = modelRabbit_; break;
            case EntityType::CHICKEN: modelIndex = modelChicken_; break;
            case EntityType::MERCHANT: modelIndex = modelMerchant_; break;
            case EntityType::OUTPOST: modelIndex = modelOutpost_; break;
            case EntityType::FARM:
            default: modelIndex = modelFarm_; break;
        }

        // Buildings under construction are drawn dimmed/tinted so they read
        // as "not ready yet" at a glance.
        if (entity->isUnderConstruction) {
            shader_->setColor(0.6f, 0.6f, 0.6f, 0.75f);
        }
        // 2026-09-10: a grown camp (see GameLogic::updateCampGrowth()) also
        // gets a deepening red tint on top of the size bump above -- a
        // fresh level-1 camp is untinted, ramping to a noticeably angrier
        // red at max level, so "this one's dangerous" reads at a glance
        // without needing to tap it and check its level.
        bool campTinted = (entity->type == EntityType::ENEMY_CAMP && entity->level > 1);
        if (campTinted) {
            // 4 here mirrors GameLogic::kCampMaxLevel (5) minus 1 -- that
            // constant is private to GameLogic, so this just matches its
            // value directly rather than exposing a getter for a single
            // cosmetic ramp.
            constexpr int kCampMaxLevelMinusOne = 4;
            float t = (float) (entity->level - 1) / (float) kCampMaxLevelMinusOne;
            shader_->setColor(1.0f, 1.0f - 0.5f * t, 1.0f - 0.5f * t, 1.0f);
        }
        // 2026-09-10: a House/Farm damaged by a raid (see GameLogic's
        // kRaidBuildingDamage/kBuildingRepairGoldCost doc comment) is drawn
        // with a scorched/smoky dim tint -- distinct from the gray
        // under-construction one below -- so a damaged-but-still-standing
        // building reads as "needs attention" at a glance, not just "not
        // ready yet". 100 mirrors GameLogic::kBuildingMaxHealth (private to
        // GameLogic, so matched directly here, same as the camp tint above).
        bool buildingDamaged = ((entity->type == EntityType::HOUSE || entity->type == EntityType::FARM) &&
                                 !entity->isUnderConstruction && entity->health < 100);
        if (buildingDamaged) {
            shader_->setColor(0.75f, 0.55f, 0.4f, 1.0f);
        }
        drawSprite(modelIndex, entity->position.x, drawY, baseScale, true, 0.0f, entity->facingLeft);
        if (campTinted || buildingDamaged) {
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        }
        if (entity->isUnderConstruction) {
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

            // Small progress bar hovering above the building.
            if (entity->constructionDuration > 0.0f) {
                float fraction = 1.0f - (entity->constructionTimeRemaining / entity->constructionDuration);
                if (fraction < 0.0f) fraction = 0.0f;
                if (fraction > 1.0f) fraction = 1.0f;

                float barWorldHalfWidth = baseScale * 0.9f;
                float barWorldY = entity->position.y + baseScale * 1.3f;

                float centerX = offsetX + entity->position.x * tileSize;
                float centerY = offsetY + barWorldY * tileSize;

                // barWorldHalfWidth/fillHalfWidth are in game-tile units (like
                // baseScale), so they need the same tileSize conversion as
                // drawSprite() -- using zoomLevel_ alone here left the bar a
                // fixed size while the grid shrank around it.
                float bg[16];
                Utility::buildTranslationMatrix(bg, centerX, centerY, 0.0f);
                bg[0] *= barWorldHalfWidth * tileSize;
                bg[5] *= 0.05f * tileSize;
                shader_->setColor(0.1f, 0.1f, 0.1f, 0.6f);
                shader_->drawModel(models_[modelUiBar_], bg);

                if (fraction > 0.02f) {
                    float fillHalfWidth = barWorldHalfWidth * fraction;
                    float fg[16];
                    Utility::buildTranslationMatrix(
                            fg, centerX - barWorldHalfWidth * tileSize + fillHalfWidth * tileSize,
                            centerY, 0.0f);
                    fg[0] *= fillHalfWidth * tileSize;
                    fg[5] *= 0.045f * tileSize;
                    shader_->setColor(0.9f, 0.75f, 0.2f, 1.0f);
                    shader_->drawModel(models_[modelUiBar_], fg);
                }
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            }
        }

        // Hostile entities (wolves, enemy camps) show a small health bar
        // hovering above them, same bar art/geometry as the construction
        // progress bar above -- red-to-green fill so their remaining
        // "strength" reads at a glance during combat, without needing to
        // open the person-info popup (which they don't have one of anyway).
        //
        // 2026-09-07: villagers and soldiers now get the same bar -- but
        // only while actually hurt, not at a permanent full-health green bar
        // hovering over every single one of them (there can be up to 50
        // soldiers on screen at once). They heal back up on their own via
        // GameLogic's passive regen (see update()) whenever not fighting, so
        // the bar fades back out a few seconds after a fight ends.
        bool isFriendlyUnit = entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER;
        bool isHostile = entity->type == EntityType::WOLF || entity->type == EntityType::ENEMY_CAMP ||
                          entity->type == EntityType::RAIDER || entity->type == EntityType::GIANT_APE ||
                          entity->type == EntityType::ELEPHANT || entity->type == EntityType::BEAR;
        if ((isHostile || isFriendlyUnit) && modelUiBar_ >= 0) {
            // 2026-09-11: veteranRank passed through -- a Veteran/Elite
            // soldier's actual max health is higher than the flat default
            // (see getVeteranBonusFrac()), so omitting this would make a
            // healthy veteran's bar read as permanently not-quite-full.
            int maxHealth = game_->getMaxHealthForType(entity->type, entity->soldierType, entity->veteranRank);
            if (maxHealth > 0 && (isHostile || entity->health < maxHealth)) {
                float fraction = (float) entity->health / (float) maxHealth;
                if (fraction < 0.0f) fraction = 0.0f;
                if (fraction > 1.0f) fraction = 1.0f;

                float barWorldHalfWidth = baseScale * 0.9f;
                float barWorldY = entity->position.y + baseScale * 1.25f;
                float centerX = offsetX + entity->position.x * tileSize;
                float centerY = offsetY + barWorldY * tileSize;

                float bg[16];
                Utility::buildTranslationMatrix(bg, centerX, centerY, 0.0f);
                bg[0] *= barWorldHalfWidth * tileSize;
                bg[5] *= 0.05f * tileSize;
                shader_->setColor(0.1f, 0.1f, 0.1f, 0.6f);
                shader_->drawModel(models_[modelUiBar_], bg);

                if (fraction > 0.02f) {
                    float fillHalfWidth = barWorldHalfWidth * fraction;
                    float fg[16];
                    Utility::buildTranslationMatrix(
                            fg, centerX - barWorldHalfWidth * tileSize + fillHalfWidth * tileSize,
                            centerY, 0.0f);
                    fg[0] *= fillHalfWidth * tileSize;
                    fg[5] *= 0.045f * tileSize;
                    // Red when badly hurt, easing to green near full health.
                    shader_->setColor(1.0f - 0.8f * fraction, 0.2f + 0.7f * fraction, 0.15f, 1.0f);
                    shader_->drawModel(models_[modelUiBar_], fg);
                }
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            }
        }

        // Palace-proximity healing: a small green "+" rises and fades above
        // a villager/soldier for as long as GameLogic::Entity::isHealing
        // stays true (wounded, not fighting, within kPalaceHealRadius of the
        // town center -- see GameLogic::update()). Looping rise-and-fade
        // cycle (kHealPlusCycleSeconds) rather than a one-shot burst, since
        // isHealing itself is a live per-frame flag, not a one-shot event --
        // offset by entity->id so a whole group healing together doesn't
        // pulse in perfect unison.
        if (entity->isHealing && modelHealPlus_ >= 0) {
            float cyclePos = std::fmod(animTime_ + (float) entity->id * 0.37f, kHealPlusCycleSeconds) /
                              kHealPlusCycleSeconds;
            float rise = cyclePos * 0.5f;
            float fade = std::sin(cyclePos * 3.14159265f); // 0 at start/end, peaks mid-rise
            float scale = 0.22f + 0.05f * fade;
            shader_->setColor(1.0f, 1.0f, 1.0f, fade);
            drawSprite(modelHealPlus_, entity->position.x, entity->position.y + baseScale * 1.5f + rise,
                       scale, true);
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        }

        // "Under attack" speech-bubble reaction: compare this entity's
        // health frame-to-frame; a drop (re)starts a brief fading
        // exclamation-mark bubble above it. Keyed by entity id in
        // entityHitFlash_ rather than stored on Entity, since this is
        // cosmetic-only and GameLogic doesn't need to know about it.
        if (modelHitFlash_ >= 0) {
            auto flashIt = entityHitFlash_.find(entity->id);
            if (flashIt == entityHitFlash_.end()) {
                entityHitFlash_[entity->id] = HitFlashState{entity->health, 0.0f};
            } else {
                HitFlashState &state = flashIt->second;
                if (entity->health < state.lastHealth) {
                    state.flashRemaining = kHitFlashDuration;
                } else if (state.flashRemaining > 0.0f) {
                    state.flashRemaining -= lastFrameDeltaTime_;
                }
                state.lastHealth = entity->health;
            }
            const HitFlashState &state = entityHitFlash_[entity->id];
            if (state.flashRemaining > 0.0f) {
                float t = state.flashRemaining / kHitFlashDuration; // 1 -> 0
                float rise = (1.0f - t) * 0.35f;
                shader_->setColor(1.0f, 1.0f, 1.0f, t);
                drawSprite(modelHitFlash_, entity->position.x, entity->position.y + baseScale * 1.7f + rise,
                           0.22f, true);
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            }
        }

        // A completed, planted farm shows a small crop badge above it.
        if (entity->type == EntityType::FARM && !entity->isUnderConstruction &&
            entity->plantedCrop != CropType::NONE) {
            int cropModel;
            switch (entity->plantedCrop) {
                case CropType::WHEAT: cropModel = modelCropWheat_; break;
                case CropType::CORN: cropModel = modelCropCorn_; break;
                case CropType::PUMPKIN:
                default: cropModel = modelCropPumpkin_; break;
            }
            drawSprite(cropModel, entity->position.x, entity->position.y + baseScale * 1.2f, 0.18f, true);
        }
    }

    // Camp-conquest celebration: a brief pulsing burst of XP/gold icons at the
    // spot where the camp fell, giving visual payoff alongside the reward
    // Toast (see GameLogic::consumeCampConquestCelebration(), polled in
    // render()).
    if (celebrationTimeRemaining_ > 0.0f) {
        float t = 1.0f - (celebrationTimeRemaining_ / kCelebrationDuration);
        float rise = t * 0.9f;
        float fade = celebrationTimeRemaining_ / kCelebrationDuration;
        float pulse = 0.35f + 0.15f * std::sin(animTime_ * 10.0f);
        shader_->setColor(1.0f, 1.0f, 1.0f, fade);
        drawSprite(modelIconXp_, celebrationX_ - 0.25f, celebrationY_ + rise, pulse, true);
        drawSprite(modelGoalComplete_, celebrationX_ + 0.25f, celebrationY_ + rise, pulse, true);
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    }

    // Challenge-victory fireworks: kFireworkSparkCount sparks burst outward
    // from the fallen camp in a ring that expands and fades over
    // kFireworkDuration, with a gentle rise and a per-spark pulse so it
    // reads as a proper firework rather than a static ring of icons.
    if (fireworkTimeRemaining_ > 0.0f && modelFirework_ >= 0) {
        float t = 1.0f - (fireworkTimeRemaining_ / kFireworkDuration);
        float fade = fireworkTimeRemaining_ / kFireworkDuration;
        float radius = 0.2f + t * 1.3f;
        float rise = t * 0.6f;
        for (int i = 0; i < kFireworkSparkCount; ++i) {
            float angle = (float) i * (6.2831853f / (float) kFireworkSparkCount) + t * 1.5f;
            float sx = fireworkX_ + std::cos(angle) * radius;
            float sy = fireworkY_ + std::sin(angle) * radius + rise;
            float pulse = 0.16f + 0.05f * std::sin(animTime_ * 12.0f + (float) i * 1.7f);
            shader_->setColor(1.0f, 1.0f, 1.0f, fade);
            drawSprite(modelFirework_, sx, sy, pulse, true);
        }
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    }

    // Arrow projectiles in flight (see the Arrow struct/arrows_ in
    // Renderer.h, and the spawn/advance logic in render()). Straight-line
    // interpolation from where the archer stood when it fired to its
    // target, rotated to visibly point the direction it's actually flying
    // -- arrow.png is drawn pointing along +X, so angle 0 there means "due
    // east" and atan2 gives the right angle for any other direction.
    if (modelArrow_ >= 0) {
        for (const auto &arrow : arrows_) {
            float t = arrow.elapsed / kArrowFlightSeconds;
            if (t > 1.0f) t = 1.0f;
            float x = arrow.startX + (arrow.targetX - arrow.startX) * t;
            float y = arrow.startY + (arrow.targetY - arrow.startY) * t;
            // gameToView() is a pure uniform positive scale + offset (see
            // its own comment: "plain top-down square grid", no flip or
            // skew), so a game-space direction's angle carries straight
            // over to view space unchanged -- no sign flip needed here.
            float angle = std::atan2(arrow.targetY - arrow.startY, arrow.targetX - arrow.startX);
            drawSpriteRotated(modelArrow_, x, y, 0.22f, angle);
        }
    }

    // 2026-09-09: the group-select and select-area drag-rectangle overlays
    // that used to be drawn here were removed along with the rest of the
    // Group/Select-Area UI, per the user's request.
}

float Renderer::drawNumber(int value, float x, float y, float digitHalfHeight, float alpha) {
    if (value < 0) value = 0;

    char buffer[12];
    int len = 0;
    // Manually format so we don't need to pull in <sstream>/<cstdio> just for this.
    if (value == 0) {
        buffer[len++] = '0';
    } else {
        char temp[12];
        int tempLen = 0;
        int v = value;
        while (v > 0 && tempLen < (int) sizeof(temp)) {
            temp[tempLen++] = char('0' + (v % 10));
            v /= 10;
        }
        while (tempLen > 0) {
            buffer[len++] = temp[--tempLen];
        }
    }

    float digitHalfWidth = digitHalfHeight * (64.0f / 96.0f); // matches the digit_*.png aspect ratio
    // Each digit is 2*digitHalfWidth wide, so anything less than that between
    // centers makes consecutive digits overlap. The previous 1.5x multiplier
    // did exactly that -- digits overlapped by a quarter of their width and
    // smeared together once a number had 2+ digits (e.g. reading like a
    // garbled/"flipped" character). 2.15x leaves a small, deliberate gap.
    float advance = digitHalfWidth * 2.15f;
    float cursor = x + digitHalfWidth;

    for (int i = 0; i < len; ++i) {
        int digit = buffer[i] - '0';
        if (digit >= 0 && digit <= 9 && modelDigits_[digit] >= 0) {
            float m[16];
            Utility::buildTranslationMatrix(m, cursor, y, 0.0f);
            m[0] *= digitHalfWidth;
            m[5] *= digitHalfHeight;
            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            shader_->drawModel(models_[modelDigits_[digit]], m);
        }
        cursor += advance;
    }

    return cursor - advance + digitHalfWidth - x;
}

void Renderer::drawProgressRing(float viewX, float viewY, float halfSize, float fraction) {
    if (fraction < 0.0f) fraction = 0.0f;
    if (fraction > 1.0f) fraction = 1.0f;
    int frame = (int) std::lround(fraction * (float) (kProgressRingFrameCount - 1));
    if (frame < 0) frame = 0;
    if (frame > kProgressRingFrameCount - 1) frame = kProgressRingFrameCount - 1;
    int modelIndex = modelProgressRing_[frame];
    if (modelIndex < 0) return;
    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    drawUiSprite(modelIndex, viewX, viewY, halfSize, halfSize);
}

bool Renderer::handleUiTap(float viewX, float viewY) {
    if (!game_) return false;

    float aspect = (float) width_ / height_;

    // Top HUD banner stat icons: Wood/Gold/Food (slots 0/1/2) used to each
    // open their own small trade popup on tap -- 2026-09-08: that was
    // replaced by the single unified Market popup, opened from the Market
    // cell in the bottom scrollable menu instead (see
    // kBottomMenuMarketIndex below), so these three slots are still not
    // tappable. Villager/Soldier (slots 3/4) are pure readouts, same as
    // before they moved here -- not tappable either.
    {
        float rowY = statRowY();
        const float hitHalfW = 0.30f;
        const float hitHalfH = kStatIconHalf + 0.05f;

        // 2026-09-11: Home and Exit are back in the banner, per the user's
        // request ("bring back the home button and logout button on the
        // upper banner") -- slots 5/6, right after Soldiers and before
        // Settings (see kNumStatSlots's doc comment above).
        float homeCx = statIconX(5, aspect);
        if (viewX >= homeCx - hitHalfW && viewX <= homeCx + hitHalfW &&
            viewY >= rowY - hitHalfH && viewY <= rowY + hitHalfH) {
            recenterOnPalace();
            return true;
        }
        float exitCx = statIconX(6, aspect);
        if (viewX >= exitCx - hitHalfW && viewX <= exitCx + hitHalfW &&
            viewY >= rowY - hitHalfH && viewY <= rowY + hitHalfH) {
            exitGame();
            return true;
        }

        // Settings, moved into the banner from the right menu (was case 9
        // there) -- 2026-09-09, per the user's request. 2026-09-11: now slot
        // 7 (last of the 8 slots) -- Home/Exit reclaimed slots 5/6 right
        // before it (see kNumStatSlots).
        float settingsCx = statIconX(7, aspect);
        if (viewX >= settingsCx - hitHalfW && viewX <= settingsCx + hitHalfW &&
            viewY >= rowY - hitHalfH && viewY <= rowY + hitHalfH) {
            openSettingsNative();
            return true;
        }

        // 2026-09-11: Achievements, slot 8 (last) -- per the user's request
        // for "an achievements icon in the top banner". Mirrors
        // showMarketPopup_'s open/close-others convention.
        float achievementsCx = statIconX(8, aspect);
        if (viewX >= achievementsCx - hitHalfW && viewX <= achievementsCx + hitHalfW &&
            viewY >= rowY - hitHalfH && viewY <= rowY + hitHalfH) {
            // 2026-10-17: per the user's "redesign the entire achievements
            // section, it's not user friendly and not visible" -- the
            // trophy screen is now a native Android overlay with real,
            // scrollable text, progress bars and the Fallen Heroes list
            // (MainActivity.showAchievementsOverlay()), opened through
            // openAchievementsNative(). The old OpenGL popup
            // (showAchievementsPopup_ and its draw/hit-test blocks) is no
            // longer opened from anywhere; it's left in place, unused, for
            // a later cleanup pass.
            showAchievementsPopup_ = false;
            showMarketPopup_ = false;
            showPersonPopup_ = false;
            showBuildPopup_ = false;
            showArmyPopup_ = false;
            openAchievementsNative();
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

    // Bottom scrollable menu (2026-09-11, replacing the old left/right
    // vertical columns per the user's request for one single left-to-right
    // strip); Market and Summon Bell (see kBottomMenuMarketIndex/
    // BellIndex) folded in from their own separately-positioned round
    // corner buttons per a later request. Every cell here is directly
    // tappable. Checked first, like the old columns it replaced, so a tap
    // on the menu never also falls through to the game world. Geometry
    // must stay in sync with renderHud()'s "Bottom scrollable menu" draw
    // block and handleInput()'s isPointInBottomMenu()-gated scroll
    // handling.
    //
    // 2026-09-12: House, Farm, Foot Soldier, Archer, and Cavalier no longer
    // have their own cells here -- per the user's request, they collapsed
    // into two new cells, "Build" (opens showBuildPopup_ with House/Farm)
    // and "Army" (opens showArmyPopup_ with Foot/Archer/Cavalier), leaving
    // 10 cells total: Build, Army, Hire Villager, Teamwork, Select
    // Peasants, Select Soldiers, Eiffel Tower, Challenge, Market, Summon
    // Bell (see kBottomMenuItemCount's doc comment in Renderer.h for the
    // index shift this caused).
    {
        float leftEdge = -kProjectionHalfHeight * aspect + 0.14f;
        const float halfCol = kBottomMenuColStride * 0.5f;

        for (int i = 0; i < kBottomMenuItemCount; ++i) {
            float colX = leftEdge + kBottomMenuColStartOffset + (float) i * kBottomMenuColStride +
                         bottomMenuScrollX_;
            // Skip cells scrolled out of view entirely -- not tappable while hidden.
            if (colX + halfCol < leftEdge || colX - halfCol > kProjectionHalfHeight * aspect - 0.14f) {
                continue;
            }
            if (viewX < colX - halfCol || viewX > colX + halfCol ||
                viewY < kBottomMenuY - kBottomMenuHalfHeight || viewY > kBottomMenuY + kBottomMenuHalfHeight) {
                continue;
            }

            switch (i) {
                case 0: // Build -- opens showBuildPopup_ with House/Farm
                        // (see its doc comment in Renderer.h). Mutually
                        // exclusive with every other popup, same convention
                        // as Market/Achievements.
                    showBuildPopup_ = !showBuildPopup_;
                    if (showBuildPopup_) {
                        showArmyPopup_ = false;
                        showMarketPopup_ = false;
                        showPersonPopup_ = false;
                        showAchievementsPopup_ = false;
                    }
                    break;
                case 1: // Army -- opens showArmyPopup_ with Foot/Archer/
                        // Cavalier (see its doc comment in Renderer.h).
                    showArmyPopup_ = !showArmyPopup_;
                    if (showArmyPopup_) {
                        showBuildPopup_ = false;
                        showMarketPopup_ = false;
                        showPersonPopup_ = false;
                        showAchievementsPopup_ = false;
                    }
                    break;
                case 2: // Hire Villager
                    if (game_->canHireWorker()) {
                        game_->tryHireWorker();
                    } else if (!game_->hasCompletedHouse()) {
                        showAndroidMessage("Build a House first before hiring villagers.");
                    } else if (game_->getGold() < game_->getGoldCostWorker()) {
                        char msg[96];
                        std::snprintf(msg, sizeof(msg),
                                      "Not enough resources. %d gold needed to hire a villager.",
                                      game_->getGoldCostWorker());
                        showAndroidMessage(msg);
                    } else {
                        showAndroidMessage("Villager limit reached.");
                    }
                    break;
                case 3: { // Teamwork toggle
                    bool nowEnabled = !game_->isTeamworkEnabled();
                    game_->setTeamworkEnabled(nowEnabled);
                    showAndroidMessage(nowEnabled ? "Teamwork engaged -- idle villagers will "
                                                     "head to work on their own."
                                                   : "Teamwork disengaged.");
                    break;
                }
                case 4: { // Select Peasants
                    int n = game_->selectAllVillagers();
                    char msg[64];
                    std::snprintf(msg, sizeof(msg),
                                  "%d peasant%s selected -- tap a resource to send them all.",
                                  n, n == 1 ? "" : "s");
                    showAndroidMessage(msg);
                    break;
                }
                case 5: { // Select Soldiers
                    int n = game_->selectAllSoldiers();
                    char msg[64];
                    std::snprintf(msg, sizeof(msg),
                                  "%d soldier%s selected -- tap a target to attack.",
                                  n, n == 1 ? "" : "s");
                    showAndroidMessage(msg);
                    break;
                }
                case 6: { // Eiffel Tower -- the only Wonder left after the
                          // user's request to remove Taj Mahal, Burj
                          // Khalifa, Car, Park, and Healing Fountain.
                    MonumentType type = MonumentType::EIFFEL_TOWER;
                    if (buildMode_ == BuildMode::MONUMENT && selectedMonumentType_ == type) {
                        buildMode_ = BuildMode::NONE;
                    } else if (game_->canAffordMonument(type)) {
                        buildMode_ = BuildMode::MONUMENT;
                        selectedMonumentType_ = type;
                    } else if (game_->isMonumentUnderway()) {
                        showAndroidMessage("A Wind Tower is already rising -- it has to be paid off before you start another.");
                    } else {
                        char msg[200];
                        std::snprintf(msg, sizeof(msg),
                                      "To lay a Wind Tower's foundations you need %d wood, %d gold and %d food. "
                                      "The rest is paid in instalments as it rises.",
                                      game_->getMonumentDepositWood(type), game_->getMonumentDepositGold(type),
                                      game_->getMonumentDepositFood(type));
                        showAndroidMessage(msg);
                    }
                    break;
                }
                case 7: // Challenge -- send the army at the nearest camp.
                    issueChallenge();
                    break;
                case kBottomMenuMarketIndex: // Market -- opens the unified
                    // Market popup covering all four trades (sell wood/food
                    // for gold, buy wood/food with gold). Moved in from its
                    // own round bottom-left corner button, 2026-09-11.
                    showMarketPopup_ = !showMarketPopup_;
                    if (showMarketPopup_) {
                        showPersonPopup_ = false;
                        showAchievementsPopup_ = false;
                        showBuildPopup_ = false;
                        showArmyPopup_ = false;
                    }
                    break;
                case kBottomMenuBellIndex: // Summon Bell -- calls every
                    // peasant/soldier back to the palace. Moved in from its
                    // own round bottom-right corner button, 2026-09-11.
                    game_->summonAll();
                    break;
                default:
                    break;
            }
            return true;
        }
    }

    // 2026-09-09: the group tabs (red/blue/green) that used to be
    // tap-handled here were removed along with the rest of the Group UI,
    // per the user's request.

    // Person popup: tapping the upgrade button spends gold on the currently
    // selected unit; tapping anywhere else on screen just dismisses the
    // popup (rather than also carrying out whatever a plain map tap would
    // normally do), since accidentally issuing a move order while dismissing
    // a popup would be surprising.
    if (showPersonPopup_) {
        // 2026-09-26: grown from 0.62/0.60 per the user's request to make
        // this popup bigger overall -- see renderGame()'s matching
        // panelHalfW/panelHalfH, which must stay in sync with these.
        const float panelHalfW = 0.78f;
        const float panelHalfH = 0.84f;
        const float panelCx = 0.0f;
        const float panelCy = 0.0f;
        const float portraitY = panelCy + panelHalfH - 0.32f;
        const float rowGapPerson = 0.24f;
        const float upgradeRowY = portraitY - 0.36f - rowGapPerson * 2.0f;
        // 2026-09-09: Delete row, one rowGapPerson below the upgrade row --
        // see renderGame()'s showPersonPopup_ draw block for the matching
        // geometry these two floats must stay in sync with.
        const float deleteRowY = portraitY - 0.36f - rowGapPerson * 3.0f;
        const float rowX = panelCx - panelHalfW + 0.24f;
        // 2026-09-26: the upgrade row is now a full-width button pill (see
        // renderGame()'s matching draw block), so its tap target now covers
        // the whole row width rather than just the icon+cost on the left.
        const float upgradeRowHalfW = panelHalfW - 0.06f;

        bool insidePanel = viewX >= panelCx - panelHalfW && viewX <= panelCx + panelHalfW &&
                            viewY >= panelCy - panelHalfH && viewY <= panelCy + panelHalfH;
        if (insidePanel) {
            if (viewX >= rowX - 0.14f && viewX <= rowX + 0.55f &&
                viewY >= deleteRowY - 0.12f && viewY <= deleteRowY + 0.12f) {
                auto person = game_->getSelectedEntity();
                if (person && game_->tryDeleteEntity(person->id)) {
                    showPersonPopup_ = false;
                }
                return true;
            }
            if (viewX >= panelCx - upgradeRowHalfW && viewX <= panelCx + upgradeRowHalfW &&
                viewY >= upgradeRowY - 0.14f && viewY <= upgradeRowY + 0.14f) {
                auto person = game_->getSelectedEntity();
                // 2026-09-09: no upgrade row is drawn for a MONUMENT (see the
                // matching guard in the draw block), so a tap landing in
                // this row's screen area for one does nothing rather than
                // producing a nonsense "not enough resources" message.
                if (person && person->type != EntityType::MONUMENT) {
                    if (!game_->tryUpgradeEntity(person->id)) {
                        int cost = game_->getUpgradeCost(person->level);
                        const char *label;
                        switch (person->type) {
                            case EntityType::SOLDIER: label = "soldier"; break;
                            case EntityType::HOUSE: label = "house"; break;
                            case EntityType::FARM: label = "farm"; break;
                            case EntityType::TOWN_CENTER: label = "palace"; break;
                            case EntityType::VILLAGER:
                            default: label = "villager"; break;
                        }
                        // 2026-09-09: matches GameLogic::tryUpgradeEntity's
                        // new evolution behavior -- a VILLAGER or SOLDIER at
                        // level 5 isn't actually done (it evolves into the
                        // next tier on the next successful tap), so "already
                        // at max level" now only applies to a House/Farm/
                        // TOWN_CENTER (no evolution chain -- 2026-09-11:
                        // TOWN_CENTER added here alongside House/Farm, per
                        // the user's request to make the palace upgradable
                        // too) or an already-King-Kong soldier (the final
                        // tier).
                        bool trulyMaxed = (person->type == EntityType::HOUSE ||
                                            person->type == EntityType::FARM ||
                                            person->type == EntityType::TOWN_CENTER)
                                                  ? person->level >= 5
                                                  : (person->type == EntityType::SOLDIER &&
                                                     person->soldierType == SoldierType::KING_KONG &&
                                                     person->level >= 5);
                        if (trulyMaxed) {
                            char msg[96];
                            std::snprintf(msg, sizeof(msg), "This %s is already at max level.", label);
                            showAndroidMessage(msg);
                        } else if (person->type == EntityType::VILLAGER && person->level >= 5 &&
                                   game_->getSoldierCount() >= game_->getMaxSoldiers()) {
                            // Blocked not by gold but by the army being full
                            // -- see GameLogic::tryUpgradeEntity's soldier-
                            // cap guard on villager->soldier evolution.
                            showAndroidMessage(
                                    "Your army is full -- can't turn any more villagers into soldiers.");
                        } else {
                            char msg[96];
                            std::snprintf(msg, sizeof(msg),
                                          "Not enough resources. %d gold needed to upgrade.", cost);
                            showAndroidMessage(msg);
                        }
                    }
                }
            }
            return true;
        }
        showPersonPopup_ = false;
        return true;
    }

    // Market popup: opened from the Market cell in the bottom scrollable
    // menu. All four trades live in one panel now -- Sell Wood, Sell Food,
    // Buy Wood, Buy Food, one per row -- rather than the old per-resource
    // popups that each only showed the row(s) relevant to whichever banner
    // icon was tapped. Tapping a row executes that trade and the popup
    // deliberately stays open afterward so the player can trade several
    // batches in a row without re-opening it each time; tapping anywhere
    // outside the panel dismisses it, same convention as the person popup
    // above. Row geometry here must stay in sync with renderHud()'s
    // matching draw block.
    //
    // 2026-09-11: enlarged per the user's request ("make the market place
    // popup bigger and easy to understand with a proper sell and buy
    // button and a title 'Market'") -- panel/row sizes grew and firstRowY's
    // formula now reserves room above the rows for the new title icon+text
    // (see renderHud()'s draw block for the title's own geometry, which
    // this offset must stay consistent with).
    //
    // 2026-09-11: grown again and each row made two-line, per the user's
    // follow-up request for "clear details" per row ("Sell Trees to buy
    // Gold... a button Sell. Next Sell fruits for gold... Buy Trees for Gold
    // and Buy food for Gold") -- see renderHud()'s draw block doc comment
    // for the row's full layout; the hit box here is unchanged in shape
    // (one tap target per row, matching the taller pill) even though the
    // row's own content is now spread across two lines.
    if (showMarketPopup_) {
        // 2026-09-26: grown from 0.90/0.95 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // see renderHud()'s matching draw block, which must stay in sync.
        const float panelHalfW = 1.01f;
        const float panelHalfH = 1.06f;
        const float panelCx = 0.0f;
        const float panelCy = 0.0f;
        const float rowGapTrade = 0.38f;
        const float firstRowY = panelCy + panelHalfH - 0.74f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        bool insidePanel = viewX >= panelCx - panelHalfW && viewX <= panelCx + panelHalfW &&
                            viewY >= panelCy - panelHalfH && viewY <= panelCy + panelHalfH;
        if (insidePanel) {
            // Hit box matches the drawn pill button exactly (same
            // rowBtnHalfW/rowBtnHalfH renderHud() draws it at), so the
            // tappable area is the visible button, not a hand-tuned strip
            // that could drift out of sync with it.
            auto onRow = [&](int rowIndex) {
                float rowY = firstRowY - (float) rowIndex * rowGapTrade;
                return viewX >= panelCx - rowBtnHalfW && viewX <= panelCx + rowBtnHalfW &&
                       viewY >= rowY - rowBtnHalfH && viewY <= rowY + rowBtnHalfH;
            };
            if (onRow(0) && !game_->trySellWood()) {
                showAndroidMessage("Not enough wood to sell.");
            } else if (onRow(1) && !game_->trySellFood()) {
                showAndroidMessage("Not enough food to sell.");
            } else if (onRow(2) && !game_->tryBuyWood()) {
                showAndroidMessage("Not enough gold to buy wood.");
            } else if (onRow(3) && !game_->tryBuyFood()) {
                showAndroidMessage("Not enough gold to buy food.");
            }
            return true;
        }
        showMarketPopup_ = false;
        return true;
    }

    // 2026-09-11: Achievements popup -- read-only (no buttons to press, just
    // a trophy grid), so any tap inside just consumes the touch and any tap
    // outside dismisses it, same convention as the Market/person popups
    // above. Panel geometry here must stay in sync with renderHud()'s
    // matching draw block.
    if (showAchievementsPopup_) {
        // 2026-09-26: grown from 0.90/1.05 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // must stay in sync with renderHud()'s matching draw block.
        // 2026-09-27: grown again, 1.18 -> 1.55, for two new trophies (12
        // now, 6 rows) plus a description line under every locked trophy's
        // title -- see renderHud()'s matching draw block for the full
        // explanation. Must stay numerically identical to that block.
        // 2026-09-27 (follow-up): per the user's "still not looking good,
        // things are not visible" -- widened 1.01 -> 1.65 to use the
        // landscape screen's abundant spare horizontal room (this popup was
        // only using ~28% of the available screen width) and switched the
        // grid from 2 columns x 6 rows to 3 columns x 4 rows, letting every
        // icon/label/digit grow noticeably (see the draw block's full
        // explanation). Must stay numerically identical to that block.
        const float panelHalfW = 1.65f;
        const float panelHalfH = 1.55f;
        const float panelCx = 0.0f;
        const float panelCy = 0.0f;

        // 2026-09-12: Call to the Ancestors -- tapping a fallen hero's slot
        // in the memorial strip invokes that hero's blessing (see
        // GameLogic::tryInvokeAncestorBlessing()'s doc comment). Geometry
        // here mirrors renderHud()'s Fallen Heroes draw block exactly (same
        // sectionTitleY/slotXs formula) so the tap target always lines up
        // with what's drawn. Checked before the generic inside/outside
        // dismiss logic below, same as the Market popup's per-row hit test.
        int fallenCount = game_->getFallenHeroCount();
        if (fallenCount > 0) {
            float sectionTitleY = panelCy - panelHalfH + 0.31f;
            float iconY = sectionTitleY - 0.17f;
            float nameY = iconY - 0.067f;
            const float slotXs[5] = {panelCx - 0.81f, panelCx - 0.40f, panelCx, panelCx + 0.40f,
                                      panelCx + 0.81f};
            const float slotHalfW = 0.19f;
            const float slotHalfH = 0.112f;
            float slotMidY = (iconY + nameY) * 0.5f;
            int shown = std::min(fallenCount, 5);
            for (int j = 0; j < shown; ++j) {
                if (viewX >= slotXs[j] - slotHalfW && viewX <= slotXs[j] + slotHalfW &&
                    viewY >= slotMidY - slotHalfH && viewY <= slotMidY + slotHalfH) {
                    if (!game_->tryInvokeAncestorBlessing(j)) {
                        showAndroidMessage("You have already called upon the ancestors today.");
                    }
                    return true;
                }
            }
        }

        bool insidePanel = viewX >= panelCx - panelHalfW && viewX <= panelCx + panelHalfW &&
                            viewY >= panelCy - panelHalfH && viewY <= panelCy + panelHalfH;
        if (!insidePanel) {
            showAchievementsPopup_ = false;
        }
        return true;
    }

    // 2026-09-12: Build popup -- opened from the bottom menu's Build cell,
    // replacing House/Farm's old individual cells (see showBuildPopup_'s
    // doc comment in Renderer.h). Each row toggles buildMode_ the same way
    // the removed cells used to, then closes the popup immediately so the
    // map is free to tap for placement right away. Panel geometry here
    // must stay in sync with renderHud()'s matching draw block.
    //
    // 2026-09-13: per the user's request to "keep like a context window of
    // the build and army button", this is no longer a centered modal --
    // it's anchored just above the Build cell itself (like a dropdown/
    // context menu), clamped so it never runs off either screen edge, and
    // grown (wider panel, bigger row gap) per the user's "make more space"
    // request.
    if (showBuildPopup_) {
        const float leftEdgeBM = -kProjectionHalfHeight * aspect + 0.14f;
        const float rightEdgeBM = kProjectionHalfHeight * aspect - 0.14f;
        const float anchorX = leftEdgeBM + kBottomMenuColStartOffset + 0.0f * kBottomMenuColStride +
                               bottomMenuScrollX_;
        // 2026-09-26: grown from 0.62/0.52 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // see renderGame()'s matching draw block, which must stay in sync.
        const float panelHalfW = 0.72f;
        const float panelHalfH = 0.60f;
        const float panelCx = std::max(leftEdgeBM + panelHalfW,
                                        std::min(anchorX, rightEdgeBM - panelHalfW));
        const float panelCy = kBottomMenuY + kBottomMenuHalfHeight + panelHalfH + 0.05f;
        const float rowGapBuild = 0.44f;
        const float firstRowY = panelCy + panelHalfH - 0.46f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        bool insidePanel = viewX >= panelCx - panelHalfW && viewX <= panelCx + panelHalfW &&
                            viewY >= panelCy - panelHalfH && viewY <= panelCy + panelHalfH;
        if (insidePanel) {
            auto onRow = [&](int rowIndex) {
                float rowY = firstRowY - (float) rowIndex * rowGapBuild;
                return viewX >= panelCx - rowBtnHalfW && viewX <= panelCx + rowBtnHalfW &&
                       viewY >= rowY - rowBtnHalfH && viewY <= rowY + rowBtnHalfH;
            };
            if (onRow(0)) { // House
                if (buildMode_ == BuildMode::HOUSE) {
                    buildMode_ = BuildMode::NONE;
                } else if (game_->canAffordHouse()) {
                    buildMode_ = BuildMode::HOUSE;
                } else {
                    char msg[96];
                    std::snprintf(msg, sizeof(msg),
                                  "Not enough resources. %d wood needed for a house.",
                                  game_->getWoodCostHouse());
                    showAndroidMessage(msg);
                }
                showBuildPopup_ = false;
            } else if (onRow(1)) { // Farm
                if (buildMode_ == BuildMode::FARM) {
                    buildMode_ = BuildMode::NONE;
                } else if (game_->canAffordFarm()) {
                    buildMode_ = BuildMode::FARM;
                } else {
                    char msg[128];
                    std::snprintf(msg, sizeof(msg),
                                  "Not enough resources. %d wood and %d gold needed for a farm.",
                                  game_->getWoodCostFarm(), game_->getGoldCostFarm());
                    showAndroidMessage(msg);
                }
                showBuildPopup_ = false;
            }
            return true;
        }
        showBuildPopup_ = false;
        return true;
    }

    // 2026-09-12: Army popup -- opened from the bottom menu's Army cell,
    // replacing Foot/Archer/Cavalier's old individual cells (see
    // showArmyPopup_'s doc comment in Renderer.h). Each row hires that
    // soldier type the same way the removed cells used to, then closes the
    // popup immediately (kept consistent with the Build popup above even
    // though hiring doesn't strictly require the map to be free).
    //
    // 2026-09-13: anchored above the Army cell the same way the Build
    // popup above is (see its 2026-09-13 comment), clamped to stay
    // on-screen, and grown for more breathing room between rows.
    if (showArmyPopup_) {
        const float leftEdgeBM = -kProjectionHalfHeight * aspect + 0.14f;
        const float rightEdgeBM = kProjectionHalfHeight * aspect - 0.14f;
        const float anchorX = leftEdgeBM + kBottomMenuColStartOffset + 1.0f * kBottomMenuColStride +
                               bottomMenuScrollX_;
        // 2026-09-26: grown from 0.62/0.72 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // see renderGame()'s matching draw block, which must stay in sync.
        const float panelHalfW = 0.72f;
        const float panelHalfH = 0.84f;
        const float panelCx = std::max(leftEdgeBM + panelHalfW,
                                        std::min(anchorX, rightEdgeBM - panelHalfW));
        const float panelCy = kBottomMenuY + kBottomMenuHalfHeight + panelHalfH + 0.05f;
        const float rowGapArmy = 0.44f;
        const float firstRowY = panelCy + panelHalfH - 0.46f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        bool insidePanel = viewX >= panelCx - panelHalfW && viewX <= panelCx + panelHalfW &&
                            viewY >= panelCy - panelHalfH && viewY <= panelCy + panelHalfH;
        if (insidePanel) {
            auto onRow = [&](int rowIndex) {
                float rowY = firstRowY - (float) rowIndex * rowGapArmy;
                return viewX >= panelCx - rowBtnHalfW && viewX <= panelCx + rowBtnHalfW &&
                       viewY >= rowY - rowBtnHalfH && viewY <= rowY + rowBtnHalfH;
            };
            auto tryHire = [&](SoldierType type, const char *name) {
                if (game_->tryHireSoldier(type)) {
                    // Success -- the Army button's own progress ring (see
                    // renderHud()'s bottom-menu draw block) shows it
                    // training now that there's no dedicated per-type cell.
                } else if (!game_->hasCompletedHouse()) {
                    showAndroidMessage("Build a House first before hiring soldiers.");
                } else if (game_->isHiringSoldier()) {
                    showAndroidMessage("A soldier is already training.");
                } else if (game_->getGold() < game_->getSoldierGoldCost(type) ||
                           game_->getWood() < game_->getSoldierWoodCost(type)) {
                    char msg[128];
                    std::snprintf(msg, sizeof(msg),
                                  "Not enough resources. %d wood and %d gold needed for a %s.",
                                  game_->getSoldierWoodCost(type), game_->getSoldierGoldCost(type), name);
                    showAndroidMessage(msg);
                } else {
                    char msg[64];
                    std::snprintf(msg, sizeof(msg), "Soldier limit reached (%d max).",
                                  game_->getMaxSoldiers());
                    showAndroidMessage(msg);
                }
            };
            if (onRow(0)) {
                tryHire(SoldierType::FOOT, "foot soldier");
                showArmyPopup_ = false;
            } else if (onRow(1)) {
                tryHire(SoldierType::ARCHER, "archer");
                showArmyPopup_ = false;
            } else if (onRow(2)) {
                tryHire(SoldierType::CAVALIER, "cavalier");
                showArmyPopup_ = false;
            }
            return true;
        }
        showArmyPopup_ = false;
        return true;
    }

    (void) aspect;
    return false;
}

float Renderer::statRowY() const {
    float top = kProjectionHalfHeight - 0.20f;
    return top - kStatIconHalf - 0.05f;
}

float Renderer::statIconX(int index, float aspect) const {
    float left = -kProjectionHalfHeight * aspect + 0.14f;
    float rightEdge = kProjectionHalfHeight * aspect - 0.14f;
    float statSpan = rightEdge - left;
    return left + statSpan * ((float) index + 0.5f) / (float) kNumStatSlots;
}

void Renderer::renderNightOverlay() {
    if (!game_ || modelNightOverlay_ < 0) return;

    // A smooth 0..1..0 wave peaking at phase 0.5 (midnight), zero at phase
    // 0/1 (dawn/dusk) -- cosine rather than a linear ramp so the transition
    // eases in/out instead of visibly kinking at the peak/troughs.
    float phase = game_->getDayNightPhase();
    float wave = 0.5f - 0.5f * std::cos(phase * 2.0f * 3.14159265f);

    // Capped well short of 1.0 -- this is meant to read as "nighttime
    // atmosphere", not black out the map; the player still needs to be able
    // to see and tap everything at midnight.
    constexpr float kMaxNightAlpha = 0.42f;
    float alpha = wave * kMaxNightAlpha;
    if (alpha <= 0.002f) return; // skip the draw call entirely near full daylight

    float aspect = (float) width_ / height_;
    float halfW = kProjectionHalfHeight * aspect + 0.1f; // a hair past the edges, no seam
    float halfH = kProjectionHalfHeight + 0.1f;
    shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
    drawUiSprite(modelNightOverlay_, 0.0f, 0.0f, halfW, halfH);
    shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void Renderer::renderHud() {
    if (!game_ || models_.empty() || modelUiBar_ < 0) return;

    float aspect = (float) width_ / height_;
    float left = -kProjectionHalfHeight * aspect + 0.14f;
    float rightEdge = kProjectionHalfHeight * aspect - 0.14f;
    // A bit more headroom than before: with the action bar removed (see
    // MainActivity's fullscreen theme) the whole screen is now the game
    // surface, but we still want a small safety margin so nothing sits
    // flush against the very top edge / any camera notch.
    float top = kProjectionHalfHeight - 0.20f;

    int farmCount = 0, houseCount = 0, villagerCount = 0, soldierCount = 0;
    for (const auto& e : game_->getEntities()) {
        switch (e->type) {
            case EntityType::FARM: if (!e->isUnderConstruction) farmCount++; break;
            case EntityType::HOUSE: if (!e->isUnderConstruction) houseCount++; break;
            case EntityType::VILLAGER: villagerCount++; break;
            case EntityType::SOLDIER: soldierCount++; break;
            default: break;
        }
    }

    // --- Header: a single dedicated stats strip across the very top of the
    // screen -- wood (trees), gold, food (fruits & vegetables from farms),
    // then the Settings button. Forcing landscape (see the manifest) gives
    // this row plenty of width to lay all four out evenly without crowding.
    //
    // 2026-09-07: sits on a dedicated banner plaque now (was floating
    // directly over the map, hard to read against light terrain) and the
    // icons/digits themselves were bumped up for legibility.
    //
    // 2026-09-08: the XP counter was dropped from this row entirely (XP
    // still accrues under the hood -- getXp() is just no longer surfaced
    // here) and Home/Exit moved here from the right scrollable menu (see
    // kRightMenuItemCount shrinking from 13 to 11) so both are reachable in
    // one tap without opening/scrolling that menu -- freeing up the XP slot
    // is what made room for them without crowding the row.
    //
    // 2026-09-09: Settings moved here too from the right menu (see
    // kRightMenuItemCount shrinking again, from 11 to 10), taking the last
    // slot.
    //
    // 2026-09-10: per the user's request, the Villager count, Soldier count,
    // Home, and Exit icons were removed from this row entirely -- only Wood,
    // Gold, Food, and Settings remained (kNumStatSlots dropped to 4).
    //
    // 2026-09-11: Villager and Soldier counts moved back in, per the user's
    // request ("move the count icon of soldier and farmer to the top banner
    // before settings icon") -- they'd landed on the bottom scrollable
    // menu's own trailing cells earlier that same day, but move up here
    // instead now, as slots 3/4, with Settings shifting to the new last slot
    // (5). kNumStatSlots is back up to 6. See statIconX()/handleUiTap()'s
    // matching "top banner stat icons" hit-test block for the shared
    // geometry.
    const float iconHalf = kStatIconHalf;
    // 2026-09-08: shrunk from 0.12 -- with several stat slots sharing the
    // banner width, a wide score (late-game gold/wood can run 7-8 digits)
    // at the old size would run into the next icon. This size keeps up to 8
    // digits comfortably inside one slot; drawNumber()'s advance is
    // proportional to digitHalfHeight, so this scales both digit glyphs and
    // their spacing.
    const float digitHalfHeight = 0.065f;
    float row1Y = statRowY();

    // Banner backdrop, spanning the full stat row with a little breathing
    // room on every side.
    if (modelHudBanner_ >= 0) {
        float bannerCenterX = (left + rightEdge) * 0.5f;
        float bannerHalfWidth = (rightEdge - left) * 0.5f + 0.05f;
        float bannerHalfHeight = iconHalf + 0.10f;
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelHudBanner_, bannerCenterX, row1Y, bannerHalfWidth, bannerHalfHeight);
    }

    auto drawStat = [&](int iconModel, int value, float centerX) {
        if (iconModel < 0) return;
        drawUiSprite(iconModel, centerX - iconHalf - 0.03f, row1Y, iconHalf, iconHalf);
        drawNumber(value, centerX + 0.03f, row1Y, digitHalfHeight);
    };

    // Six evenly-spaced slots between the left/right safety margins -- see
    // statIconX() for the shared formula (also used by handleUiTap()'s
    // stat-icon tap hit-test).
    auto statX = [&](int index) { return statIconX(index, aspect); };

    drawStat(modelWood_, game_->getWood(), statX(0));
    drawStat(modelGold_, game_->getGold(), statX(1));
    if (modelResourceFood_ >= 0) drawStat(modelResourceFood_, game_->getFood(), statX(2));

    // Villager/Soldier counts (2026-09-11, back on this row -- see this
    // block's doc comment above): slots 3/4, same drawStat() treatment as
    // Wood/Gold/Food, just counting live entities instead of a resource
    // total. villagerCount/soldierCount are computed once near the top of
    // this function (see the per-entity tally loop above) and reused here.
    //
    // 2026-09-11: per the user's request, these two slots (and only these
    // two -- Wood/Gold/Food are unchanged) get a plain white backing badge
    // behind the icon+digits, reusing modelButtonBg_ (the same rounded-rect
    // sprite the bottom menu tints per-cell) tinted plain white here so it
    // reads as a clean, undecorated badge rather than a tappable button --
    // these two slots are still not tappable, same as before.
    const float statBgHalfW = 0.26f;
    const float statBgHalfH = iconHalf + 0.07f;
    auto drawStatBg = [&](float centerX) {
        if (modelButtonBg_ < 0) return;
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelButtonBg_, centerX, row1Y, statBgHalfW, statBgHalfH);
    };
    if (modelVillagerIdle_ >= 0) {
        drawStatBg(statX(3));
        drawStat(modelVillagerIdle_, villagerCount, statX(3));
    }
    if (modelSoldierIdle_ >= 0) {
        drawStatBg(statX(4));
        drawStat(modelSoldierIdle_, soldierCount, statX(4));
    }

    // 2026-09-11: Home and Exit are back, per the user's request ("bring
    // back the home button and logout button on the upper banner"), as
    // slots 5/6 -- each on its own plain white icon-only badge (same
    // modelButtonBg_ treatment as the Villager/Soldier badges above, just
    // sized for a bare icon with no digits next to it), per the user's
    // follow-up request ("make the home button icon and exit button icon in
    // white background"). Unlike the Villager/Soldier badges these two ARE
    // tappable -- see handleUiTap()'s matching slots-5/6 hit-test.
    const float iconBgHalf = iconHalf + 0.05f;
    auto drawIconBg = [&](float centerX) {
        if (modelButtonBg_ < 0) return;
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelButtonBg_, centerX, row1Y, iconBgHalf, iconBgHalf);
    };
    if (modelBtnHome_ >= 0) {
        drawIconBg(statX(5));
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelBtnHome_, statX(5), row1Y, iconHalf, iconHalf);
    }
    if (modelBtnExit_ >= 0) {
        drawIconBg(statX(6));
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelBtnExit_, statX(6), row1Y, iconHalf, iconHalf);
    }

    // Settings: same treatment as before, moved in from the right menu's
    // Settings row (2026-09-09, per the user's request) -- now banner slot 7,
    // the last of the 8 slots (2026-09-11: shifted from slot 3 to 5 when the
    // Villager/Soldier counts moved back into slots 3/4, then to 7 when
    // Home/Exit reclaimed slots 5/6 -- see kNumStatSlots's doc comment).
    if (modelBtnSettings_ >= 0) drawUiSprite(modelBtnSettings_, statX(7), row1Y, iconHalf, iconHalf);

    // 2026-09-11: Achievements, the new last slot (8) -- per the user's
    // request for "an achievements icon in the top banner". Reuses
    // modelGoalComplete_ (see showAchievementsPopup_'s doc comment in
    // Renderer.h for why) on the same white icon-only badge treatment as
    // Home/Exit, since it's tappable the same way they are.
    if (modelGoalComplete_ >= 0) {
        drawIconBg(statX(8));
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(modelGoalComplete_, statX(8), row1Y, iconHalf, iconHalf);
    }

    // --- Level banner, second row, centered (2026-09-26, replacing the old
    // single "done" badge): per the user's request to give the sandbox a
    // 25-level ending, this always shows which of the 25 levels the player
    // is currently on, an icon for what that level's task is, and a
    // progress/target readout for it -- answering "what do I still need to
    // do for this level" without any new font rendering (same icon+digit
    // language every other popup in this file already uses). Once every
    // level is done (stage >= getGoalStageCount()), this collapses back to
    // the original single trophy badge. See GameLogic::getGoalStage()'s doc
    // comment in GameLogic.h for the full 25-level table this mirrors --
    // the task icon below is chosen purely by stage number, reusing icons
    // already loaded for other purposes (no new art needed for any of it
    // except the "LEVEL" caption itself).
    float row2Y = row1Y - 0.22f;
    {
        int stage = game_->getGoalStage();
        int stageCount = game_->getGoalStageCount();
        if (stage >= stageCount) {
            if (modelGoalComplete_ >= 0) {
                drawUiSprite(modelGoalComplete_, 0.0f, row2Y, 0.14f, 0.14f);
            }
        } else {
            // Task icon per stage -- see GameLogic.h's getGoalStage() doc
            // comment for what each level actually requires; this switch
            // only picks which already-loaded icon represents it visually.
            int taskIcon = -1;
            switch (stage) {
                case 0: taskIcon = modelWood_; break;
                case 1: taskIcon = modelHouse_; break;
                case 2: taskIcon = modelGold_; break;
                case 3: taskIcon = modelFarm_; break;
                case 4: taskIcon = modelResourceFood_; break;
                case 5: taskIcon = modelSoldierIdle_; break;
                case 6: case 7: case 12: taskIcon = modelWolf_; break;
                case 8: taskIcon = modelVillagerIdle_; break;
                case 9: taskIcon = modelIconUpgrade_; break;
                case 10: taskIcon = modelGold_; break;
                case 11: case 18: taskIcon = modelTownCenter_; break;
                case 13: taskIcon = modelIconXp_; break;
                case 14: taskIcon = modelSoldierIdle_; break;
                case 15: taskIcon = modelArcher_; break;
                case 16: taskIcon = modelSoldierIdle_; break;
                case 17: case 20: case 23: taskIcon = modelApeBossIdle_; break;
                case 19: case 22: taskIcon = modelMonumentEiffel_; break;
                case 21: taskIcon = modelElephant_; break;
                case 24: taskIcon = modelGoalComplete_; break;
                default: taskIcon = modelGoalComplete_; break;
            }

            int level = stage + 1;
            int progress = game_->getGoalProgress();
            int target = game_->getGoalTarget();
            const float levelDigitH = 0.075f;
            const float taskIconHalf = 0.095f;
            const float progressDigitH = 0.075f;
            const float arrowHalf = 0.045f;

            // Backdrop strip behind the whole row so the dark label/digits
            // stay legible over any terrain -- same plain-white treatment
            // as the top banner's own backdrop (modelHudBanner_).
            if (modelPanelBg_ >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                drawUiSprite(modelPanelBg_, 0.0f, row2Y, 0.62f, 0.13f);
            }

            float cursor = -0.58f;
            if (modelLabelLevel_ >= 0) {
                float labelHalfW = 0.11f;
                float labelHalfH = labelHalfW * (56.0f / 200.0f);
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                drawUiSprite(modelLabelLevel_, cursor + labelHalfW, row2Y, labelHalfW, labelHalfH);
                cursor += labelHalfW * 2.0f + 0.03f;
            }
            cursor += drawNumber(level, cursor, row2Y, levelDigitH) + 0.10f;

            if (taskIcon >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                drawUiSprite(taskIcon, cursor + taskIconHalf, row2Y, taskIconHalf, taskIconHalf);
                cursor += taskIconHalf * 2.0f + 0.03f;
            }
            cursor += drawNumber(progress, cursor, row2Y, progressDigitH) + 0.05f;
            if (modelIconArrow_ >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                drawUiSprite(modelIconArrow_, cursor + arrowHalf, row2Y, arrowHalf, arrowHalf);
                cursor += arrowHalf * 2.0f + 0.05f;
            }
            drawNumber(target, cursor, row2Y, progressDigitH);
        }
    }

    // 2026-09-11: per the user's request ("remove any other counters",
    // after the Villager/Soldier badges above got their white backing),
    // three other HUD counters were removed outright: the hire-in-progress
    // countdown that used to sit here on the second row at the right (the
    // Hire Villager cell's own progress ring in the bottom menu already
    // shows that progress visually, so nothing is lost), and the third
    // row's kill-streak and session-goal counters entirely (that whole row
    // is gone). The underlying GameLogic state (getKillStreak(),
    // getSessionGoalIndex/Current/Target(), isHiringWorker()/
    // getHireTimeRemaining()) is untouched -- kill streaks and session
    // goals still track and still trigger their milestone-celebration
    // firework/Toast on completion, they just no longer have a numeric
    // readout anywhere in the HUD. modelFirework_/modelIconXp_/
    // modelIconArrow_ all stay loaded and are all still used elsewhere
    // (modelFirework_ by the celebration effects, modelIconXp_ by the same
    // celebration effect and the person-popup XP row, modelIconArrow_ by
    // the Market popup's trade-row arrows), so nothing there needed
    // touching.
    //
    // The Villager/Soldier count badges that used to sit on this second
    // row moved into the top banner instead (slots 3/4, see the header
    // block above) earlier the same day.

    // --- Bottom scrollable menu (2026-09-11, replacing the earlier
    // left/right vertical columns per the user's explicit request to "keep
    // just one menu down stretching from left to right with all the icons,
    // including the number of soldiers and farmers"): every action -- House,
    // Farm, Hire Villager, Teamwork, Select Peasants, Select Soldiers, Foot
    // Soldier, Archer, Cavalier, Eiffel Tower, Challenge -- is its own
    // directly-tappable icon+caption cell in one horizontally-scrollable row
    // along the bottom of the screen. The Villager/Soldier counts that
    // briefly lived here as trailing non-tappable cells moved up to the top
    // banner the same day (see the header block above); Market and Summon
    // Bell took their old trailing slots instead (indices 11/12), per the
    // user's later request ("move the marketplace icon and the bell icon to
    // the down banner") -- both are ordinary tappable cells here now, no
    // longer separately-positioned round corner buttons.
    // Cells scrolled out of the visible screen width are skipped (cheap
    // clipping, no GL scissor needed). The hit-test in handleUiTap() and
    // the scroll-drag handling in handleInput() (gated on
    // isPointInBottomMenu()) must mirror this exact geometry. ---
    const float iconHalfBM = kBottomMenuIconHalf;
    const float labelHalfW = kBottomMenuLabelHalfW;
    const float labelHalfH = kBottomMenuLabelHalfH;
    const float halfColBM = kBottomMenuColStride * 0.5f;

    {
        float leftEdgeBM = -kProjectionHalfHeight * aspect + 0.14f;
        float rightEdgeBM = kProjectionHalfHeight * aspect - 0.14f;

        // Backdrop strip behind the whole scrollable row so icons read
        // clearly over any terrain -- cells scroll "inside" this fixed
        // panel, which spans the visible screen width.
        if (modelPanelBg_ >= 0) {
            float panelHalfW = (rightEdgeBM - leftEdgeBM) * 0.5f + 0.06f;
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            drawUiSprite(modelPanelBg_, 0.0f, kBottomMenuY, panelHalfW, kBottomMenuHalfHeight);
        }

        SoldierType pendingSoldier = game_->isHiringSoldier() ? game_->getPendingSoldierType()
                                                               : SoldierType::FOOT;

        // 2026-09-12: House/Farm and Foot/Archer/Cavalier no longer have
        // their own cells -- they collapsed into "Build" (index 0, opens
        // showBuildPopup_) and "Army" (index 1, opens showArmyPopup_) per
        // the user's request. modelBtnBuildMenu_/modelLabelBuild_ and
        // modelBtnBarracks_ are reused leftover assets from an older UI
        // design (see their doc comments in Renderer.h); modelLabelArmy_ is
        // the one newly generated label.
        int icons[kBottomMenuItemCount] = {
                modelBtnBuildMenu_, modelBtnBarracks_, modelVillagerIdle_,
                modelBtnTeamwork_, modelBtnSelectPeasants_, modelBtnSelectSoldiers_,
                modelMonumentEiffel_, modelBtnChallenge_,
                modelBtnMarket_, modelBtnBell_};
        int labels[kBottomMenuItemCount] = {
                modelLabelBuild_, modelLabelArmy_, modelLabelHire_,
                modelLabelTeamwork_, modelLabelSelectPeasants_, modelLabelSelectSoldiers_,
                modelLabelEiffel_, modelLabelChallenge_,
                modelLabelMarket_, modelLabelAllHands_}; // 2026-09-11: Market
                // and Summon Bell got captions too, per the user's request
                // ("give a title name for the market and bell icon. bell
                // icon can be named 'All hands'") -- neither had one while
                // they were standalone round corner buttons.
        bool active[kBottomMenuItemCount] = {
                showBuildPopup_, showArmyPopup_,
                game_->isHiringWorker(), game_->isTeamworkEnabled(), false, false,
                buildMode_ == BuildMode::MONUMENT && selectedMonumentType_ == MonumentType::EIFFEL_TOWER,
                false,
                showMarketPopup_, false};
        bool afford[kBottomMenuItemCount] = {
                true, true, game_->canHireWorker(),
                true, true, true,
                game_->canAffordMonument(MonumentType::EIFFEL_TOWER), true,
                true, true};

        // Hire Villager (index 2) shows its own progress ring; while a
        // soldier is training, the Army button (index 1) shows it instead,
        // since Foot/Archer/Cavalier no longer have their own cells.
        float progress[kBottomMenuItemCount] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f,
                                                  -1.0f, -1.0f, -1.0f, -1.0f};
        if (game_->isHiringWorker() && game_->getHireDuration() > 0.0f) {
            progress[2] = 1.0f - (game_->getHireTimeRemaining() / game_->getHireDuration());
        }
        if (game_->isHiringSoldier() && game_->getSoldierHireDuration() > 0.0f) {
            progress[1] = 1.0f - (game_->getSoldierHireTimeRemaining() / game_->getSoldierHireDuration());
        }
        (void) pendingSoldier;

        for (int i = 0; i < kBottomMenuItemCount; ++i) {
            float colX = leftEdgeBM + kBottomMenuColStartOffset + (float) i * kBottomMenuColStride +
                         bottomMenuScrollX_;
            if (colX + halfColBM < leftEdgeBM || colX - halfColBM > rightEdgeBM) continue;

            float iconY = kBottomMenuY + 0.11f;
            float labelY = kBottomMenuY - 0.15f;

            if (modelButtonBg_ >= 0) {
                shader_->setColor(active[i] ? 0.6f : 1.0f, active[i] ? 0.9f : 1.0f,
                                   active[i] ? 0.6f : 1.0f,
                                   (afford[i] || active[i]) ? 1.0f : 0.5f);
                drawUiSprite(modelButtonBg_, colX, iconY, iconHalfBM + 0.02f, iconHalfBM + 0.02f);
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            }
            if (!afford[i] && !active[i]) shader_->setColor(1.0f, 1.0f, 1.0f, 0.5f);
            if (icons[i] >= 0) {
                // Summon Bell (2026-09-11, moved in from its own round
                // corner button): keeps its gentle pulse -- scale, not
                // position, same as before -- hinting that units are still
                // gathered at the palace and awaiting orders while toggled
                // on. Every other cell, including Market, draws at the
                // ordinary fixed icon size.
                float thisIconHalf = iconHalfBM;
                if (i == kBottomMenuBellIndex && game_->isPeasantsSummoned()) {
                    thisIconHalf = iconHalfBM * (1.0f + 0.10f * std::sin(animTime_ * 4.0f));
                }
                drawUiSprite(icons[i], colX, iconY, thisIconHalf, thisIconHalf);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            if (labels[i] >= 0) drawUiSprite(labels[i], colX, labelY, labelHalfW, labelHalfH);

            // Round progress ring (2026-09-07): overlaid on top of a cell
            // that's actively hiring/training, so the player can see at a
            // glance how far along it is without opening anything -- see
            // drawProgressRing(). progress[i] < 0 means "not applicable"
            // (most cells, most of the time).
            if (progress[i] >= 0.0f) {
                drawProgressRing(colX, iconY, iconHalfBM + 0.05f, progress[i]);
            }
        }
    }

    // 2026-09-09: the Group tabs (red/blue/green) that used to be drawn
    // here were removed along with the rest of the Group UI, per the
    // user's request.

    // --- Entity info popup: opened automatically when a villager, soldier,
    // house, or farm becomes the sole selection (see handleInput's ACTION_UP
    // case and handleLongPress()). Shows the entity's portrait, level
    // ("strength"), how many jobs are queued up (people only), and an
    // upgrade button costing gold. As with the build menu, there's no letter
    // font here, so "labelling" is icon+number pairs rather than English
    // words -- a portrait next to a star/level number, etc. ---
    if (showPersonPopup_ && modelPanelBg_ >= 0) {
        auto person = game_->getSelectedEntity();
        // 2026-09-11: TOWN_CENTER (the palace) added, per the user's request
        // ("add option to upgrade the palace too") -- see
        // GameLogic::tryUpgradeEntity()'s doc comment for what a palace
        // level actually does (widens/speeds up its heal aura).
        bool isUpgradable = person && (person->type == EntityType::VILLAGER ||
                                        person->type == EntityType::SOLDIER ||
                                        person->type == EntityType::HOUSE ||
                                        person->type == EntityType::FARM ||
                                        person->type == EntityType::TOWN_CENTER);
        // 2026-09-09: MONUMENT can open this popup too now (for its Delete
        // row), even though it's not "isUpgradable" -- the upgrade-row draw
        // block below is separately guarded to skip it for a monument.
        bool canOpenPersonPopup = isUpgradable || (person && person->type == EntityType::MONUMENT);
        if (!canOpenPersonPopup) {
            showPersonPopup_ = false;
        } else {
            bool isPerson = (person->type == EntityType::VILLAGER || person->type == EntityType::SOLDIER);

            // 2026-09-26: grown from 0.62/0.60 per the user's request to make
            // this popup bigger overall (bigger portrait, more visible
            // upgrade button, nothing crowded against the panel edges). Both
            // copies (here and handleUiTap()'s matching hit-test block) must
            // stay in sync -- see that comment's history above for why this
            // can't just be a shared constant (the two are in different
            // functions).
            const float panelHalfW = 0.78f;
            const float panelHalfH = 0.84f;
            const float panelCx = 0.0f;
            const float panelCy = 0.0f;

            shader_->setColor(1.0f, 1.0f, 1.0f, 0.97f);
            drawUiSprite(modelPanelBg_, panelCx, panelCy, panelHalfW, panelHalfH);
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

            int portraitModel;
            switch (person->type) {
                case EntityType::SOLDIER:
                    // 2026-09-09: shows the actual soldier tier now (was
                    // always the plain Foot idle sprite regardless of
                    // soldierType) -- mainly so evolving into an Archer/
                    // Cavalier/King Kong (see GameLogic::tryUpgradeEntity)
                    // is visibly confirmed right here in the same panel.
                    // 2026-09-26: FOOT and ARCHER now show the user-supplied
                    // "upgrade page" character art instead of the plain
                    // in-game idle sprite, per the user's request for "a
                    // proper image" here -- Cavalier/King Kong keep their
                    // existing in-game sprite since no new art was provided
                    // for those tiers.
                    switch (person->soldierType) {
                        case SoldierType::ARCHER: portraitModel = modelPortraitArcher_; break;
                        case SoldierType::CAVALIER: portraitModel = modelCavalierIdle_[0]; break;
                        case SoldierType::KING_KONG: portraitModel = modelApeBossIdle_; break;
                        case SoldierType::FOOT:
                        default: portraitModel = modelPortraitFootSoldier_; break;
                    }
                    break;
                case EntityType::HOUSE: portraitModel = modelHouse_; break;
                case EntityType::FARM: portraitModel = modelFarm_; break;
                case EntityType::TOWN_CENTER: portraitModel = modelTownCenter_; break;
                case EntityType::MONUMENT:
                    portraitModel = modelMonumentEiffel_;
                    break;
                case EntityType::VILLAGER:
                default:
                    // 2026-09-26: real "Farmer" character art, same reasoning
                    // as the Foot Soldier/Archer swap above.
                    portraitModel = modelPortraitFarmer_;
                    break;
            }
            // 2026-09-26: per the user's request to enlarge this popup and
            // give the portrait "a proper image" -- grown from 0.16 to
            // 0.24 half-size (a visibly bigger picture) now that the panel
            // itself has grown to fit it (panelHalfW/panelHalfH above), and
            // the top margin widened from 0.22 to 0.32 to match. Every row
            // position below is derived from portraitY/rowGapPerson so they
            // all shift consistently with this panel's new size -- see
            // handleUiTap()'s matching block, which must stay in sync.
            const float portraitHalf = 0.24f;
            float portraitY = panelCy + panelHalfH - 0.32f;
            if (portraitModel >= 0) drawUiSprite(portraitModel, panelCx, portraitY, portraitHalf, portraitHalf);

            float rowY = portraitY - 0.36f;
            const float rowGapPerson = 0.24f;
            float rowX = panelCx - panelHalfW + 0.24f;

            // Level ("strength") -- for a villager/soldier, a higher level
            // also means faster movement/attack and (for villagers) a
            // longer job queue; for a house it raises how many villagers it
            // supports, and for a farm it raises its food yield. Meaningless
            // for a MONUMENT (2026-09-09: no level/upgrade chain for those),
            // so this row is left blank for it, same treatment as the jobs
            // row below already gets for a non-person type.
            if (person->type != EntityType::MONUMENT) {
                if (modelIconXp_ >= 0) drawUiSprite(modelIconXp_, rowX, rowY, 0.10f, 0.10f);
                drawNumber(person->level, rowX + 0.18f, rowY, 0.10f);
            }
            rowY -= rowGapPerson;

            // Jobs currently queued, out of this unit's level-based capacity
            // -- only meaningful for a villager/soldier; a house/farm has no
            // job queue, so this row is left blank for them (the row's
            // vertical slot is still reserved so the upgrade row below lines
            // up in the same place regardless of entity type).
            if (isPerson) {
                if (modelSelectionRing_ >= 0) drawUiSprite(modelSelectionRing_, rowX, rowY, 0.10f, 0.10f);
                drawNumber((int) person->jobQueue.size(), rowX + 0.18f, rowY, 0.10f);
            }
            rowY -= rowGapPerson;

            // Upgrade button: gold icon + cost, tinted like the build-menu
            // rows (dim if unaffordable, green-ish once tappable at max).
            //
            // 2026-09-09: "at max" no longer just means level >= 5 for a
            // VILLAGER/SOLDIER -- reaching level 5 there instead unlocks one
            // more tap that evolves it into the next tier of the chain (see
            // GameLogic::tryUpgradeEntity's doc comment), so the button
            // should keep showing a cost/afford state through that tap. Only
            // a House/Farm (no chain) or an already-King-Kong soldier (the
            // final tier) is truly done upgrading.
            // 2026-09-09: no upgrade row at all for a MONUMENT -- it has no
            // level/upgrade chain (see GameLogic::tryUpgradeEntity, which
            // never lists MONUMENT as upgradable), so this whole block is
            // skipped for it; handleUiTap()'s matching hit-test is likewise
            // guarded so a stray tap there can't produce a nonsense "not
            // enough resources to upgrade" message for a wonder.
            //
            // 2026-09-26: per the user's request for "proper visibility of
            // the upgrade button" -- this used to be a bare icon+number
            // floating on the panel background, unlike every other
            // actionable row in the game (Build/Army/Market all draw a real
            // button pill behind their icon+label+cost). Now draws that same
            // pill (pale green when affordable, dim gray otherwise) plus a
            // real "Upgrade" text caption, so it reads as an actual button.
            if (person->type != EntityType::MONUMENT) {
                bool atMax = (person->type == EntityType::HOUSE || person->type == EntityType::FARM ||
                              person->type == EntityType::TOWN_CENTER)
                                     ? person->level >= 5
                                     : (person->type == EntityType::SOLDIER &&
                                        person->soldierType == SoldierType::KING_KONG && person->level >= 5);
                int cost = game_->getUpgradeCost(person->level);
                bool afford = !atMax && game_->getGold() >= cost;
                if (atMax) {
                    shader_->setColor(0.85f, 0.85f, 0.85f, 0.6f);
                } else if (afford) {
                    shader_->setColor(0.62f, 0.92f, 0.62f, 1.0f);
                } else {
                    shader_->setColor(0.85f, 0.85f, 0.85f, 0.55f);
                }
                if (modelMarketRowBtn_ >= 0) {
                    drawUiSprite(modelMarketRowBtn_, panelCx, rowY, panelHalfW - 0.06f, 0.16f);
                }
                shader_->setColor(1.0f, 1.0f, 1.0f, afford || atMax ? 1.0f : 0.6f);
                if (modelIconUpgrade_ >= 0) drawUiSprite(modelIconUpgrade_, rowX, rowY, 0.12f, 0.12f);
                if (modelLabelUpgrade_ >= 0) {
                    drawUiSprite(modelLabelUpgrade_, rowX + 0.34f, rowY, 0.19f, 0.06f);
                }
                if (!atMax) {
                    drawUiSprite(modelGold_, rowX + 0.64f, rowY, 0.10f, 0.10f);
                    drawNumber(cost, rowX + 0.78f, rowY, 0.10f);
                }
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            }
            rowY -= rowGapPerson;

            // 2026-09-09: Delete button -- demolishes a HOUSE/FARM/MONUMENT
            // outright (see GameLogic::tryDeleteEntity's doc comment for why
            // it's scoped to just those three types). Not shown at all for a
            // VILLAGER/SOLDIER, matching handleUiTap()'s matching hit-test
            // below, which only calls tryDeleteEntity() for a demolishable
            // type anyway -- this just keeps the button from appearing where
            // it would silently do nothing.
            bool demolishable = person->type == EntityType::HOUSE || person->type == EntityType::FARM ||
                                 person->type == EntityType::MONUMENT;
            if (demolishable && modelIconDelete_ >= 0) {
                drawUiSprite(modelIconDelete_, rowX, rowY, 0.12f, 0.12f);
            }

            // 2026-09-11: Veteran/Elite badge -- per the user's request for
            // soldiers that build their own reputation (see Entity::kills/
            // veteranRank/nameIndex's doc comment in GameLogic.h). Shares
            // this same row slot with the Delete button above -- the two
            // never both apply (Delete is HOUSE/FARM/MONUMENT-only, this is
            // SOLDIER-only), so there's no conflict reusing it rather than
            // growing the panel. Rank badge (a tinted trophy icon -- bronze/
            // gold for Veteran, brighter gold for Elite, reusing
            // modelGoalComplete_ same as the Achievements popup, since
            // there's no dedicated rank-insignia asset) plus a rank caption
            // and this soldier's own name label.
            if (person->type == EntityType::SOLDIER && person->veteranRank > 0) {
                // 2026-10-10: the rank caption and soldier name are dark-brown
                // text (same generator/colour as every other in-popup label)
                // and used to sit straight on this popup's dark-wood panel,
                // where they were close to unreadable -- the same problem the
                // Achievements popup had. Rather than restyle the whole popup,
                // they now sit on a small white card (modelButtonBg_, the same
                // white rounded card used for the Achievements background and
                // the top-banner badges). The whole badge also moved down
                // 0.04 so the card's top edge clears the Upgrade pill above
                // (upgrade pill bottom = rowY + rowGapPerson - 0.16 =
                // rowY + 0.08; card top = rowY - 0.04 + 0.11 = rowY + 0.07),
                // and the card starts just right of the trophy icon (icon
                // right edge rowX + 0.10, card left edge rowX + 0.11).
                const float badgeY = rowY - 0.04f;
                const float cardX = rowX + 0.32f;
                if (person->veteranRank >= 2) {
                    shader_->setColor(1.0f, 0.85f, 0.3f, 1.0f); // Elite: brighter gold
                } else {
                    shader_->setColor(0.85f, 0.65f, 0.25f, 1.0f); // Veteran: bronze/gold
                }
                if (modelGoalComplete_ >= 0) drawUiSprite(modelGoalComplete_, rowX, badgeY, 0.10f, 0.10f);
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                if (modelButtonBg_ >= 0) drawUiSprite(modelButtonBg_, cardX, badgeY, 0.21f, 0.11f);
                int rankLabel = person->veteranRank >= 2 ? modelLabelRankElite_ : modelLabelRankVeteran_;
                if (rankLabel >= 0) drawUiSprite(rankLabel, cardX, badgeY + 0.05f, 0.14f, 0.037f);
                int ni = person->nameIndex;
                if (ni >= 0 && ni < GameLogic::kVeteranNameCount && modelLabelVeteranName_[ni] >= 0) {
                    drawUiSprite(modelLabelVeteranName_[ni], cardX, badgeY - 0.05f, 0.19f, 0.044f);
                }
            }
        }
    }

    // 2026-09-11: the round Market (bottom-left) and Summon Bell
    // (bottom-right) corner buttons that used to draw here were folded into
    // the bottom scrollable menu as ordinary tappable cells, per the user's
    // request ("move the marketplace icon and the bell icon to the down
    // banner") -- see the "Bottom scrollable menu" block above, indices
    // kBottomMenuMarketIndex/kBottomMenuBellIndex. The bell's summon-pulse
    // animation moved into that same block's draw loop.

    // Market popup draw: mirrors the person popup's panel style (same
    // modelPanelBg_ background -- there's no live text rendering in this
    // renderer, only pre-made label sprites). 2026-09-08: redesigned from 4
    // bare icon+number rows (which read as cumbersome -- no visible button
    // shape, no clear sell-vs-buy distinction) into 4 clearly separate
    // pill-shaped buttons, tinted pale green for the two Sell rows and pale
    // blue for the two Buy rows, each with a small arrow between the
    // resource you give up and the one you get.
    //
    // 2026-09-11: enlarged and clarified further, per the user's request
    // ("make the market place popup bigger and easy to understand with a
    // proper sell and buy button and a title 'Market'") -- the panel and
    // every row grew, the panel gained real title text (modelLabelMarket_,
    // "Market") next to its icon instead of just the icon alone.
    //
    // 2026-09-11: grown again and each row split into two lines, per the
    // user's follow-up request for "clear details" per row ("Sell Trees to
    // buy Gold... a button Sell. Next Sell fruits for gold... Buy Trees for
    // Gold and Buy food for Gold"). The top line of each row is now that
    // row's own full descriptive caption (modelLabelSellTrees_/
    // SellFruits_/BuyTrees_/BuyFood_ -- one dedicated asset per row, instead
    // of the 4 rows sharing just two generic "Sell"/"Buy" chips), and the
    // bottom line keeps the concrete give-icon+amount -> get-icon+amount
    // detail from before, now with a small pinned "Sell"/"Buy" button chip
    // (the original modelLabelSell_/modelLabelBuy_ assets, reused here as a
    // literal button rather than a caption) at the row's right edge so
    // there's a visible button to tap, not just a tinted strip. The whole
    // row is still one tap target (see handleUiTap()'s matching block,
    // which this geometry must stay in sync with) -- the button chip is a
    // visual affordance, not a separate hit box.
    if (showMarketPopup_ && modelPanelBg_ >= 0) {
        // 2026-09-26: grown from 0.90/0.95 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // must stay in sync with handleUiTap()'s matching hit-test block.
        const float panelHalfW = 1.01f;
        const float panelHalfH = 1.06f;
        const float panelCx = 0.0f;
        const float panelCy = 0.0f;
        const float rowGapTrade = 0.38f;
        const float firstRowY = panelCy + panelHalfH - 0.74f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        shader_->setColor(1.0f, 1.0f, 1.0f, 0.97f);
        drawUiSprite(modelPanelBg_, panelCx, panelCy, panelHalfW, panelHalfH);
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

        // Title: the Market icon plus real "Market" caption text below it
        // (mirrors the person popup's portrait spot, but now with a name to
        // go with the picture) -- there's no single resource this panel
        // belongs to any more.
        float titleIconY = panelCy + panelHalfH - 0.18f;
        float titleLabelY = titleIconY - 0.22f;
        if (modelBtnMarket_ >= 0) drawUiSprite(modelBtnMarket_, panelCx, titleIconY, 0.18f, 0.18f);
        if (modelLabelMarket_ >= 0) drawUiSprite(modelLabelMarket_, panelCx, titleLabelY, 0.31f, 0.084f);

        // Each row is its own button: a tinted pill background, that row's
        // own full descriptive caption across the top, then "give
        // icon+amount -> get icon+amount" plus a small Sell/Buy button chip
        // across the bottom. Dimmed to 50% alpha (the pill, caption, and
        // contents together) when the player can't currently afford that
        // trade.
        auto drawTradeRow = [&](int rowIndex, int captionModel, int giveIcon, int giveAmount, int getIcon,
                                 int getAmount, bool afford, bool isSell) {
            float rowY = firstRowY - (float) rowIndex * rowGapTrade;
            float captionY = rowY + 0.084f;
            float contentY = rowY - 0.05f;
            float alpha = afford ? 1.0f : 0.5f;
            // Pale green for Sell, pale blue for Buy -- same alpha dimming
            // applied to the button itself as to its contents below, so an
            // unaffordable row reads as one dimmed unit, not a bright
            // button with faded icons on top.
            if (isSell) {
                shader_->setColor(0.72f, 0.95f, 0.72f, alpha);
            } else {
                shader_->setColor(0.72f, 0.85f, 1.0f, alpha);
            }
            if (modelMarketRowBtn_ >= 0) {
                drawUiSprite(modelMarketRowBtn_, panelCx, rowY, rowBtnHalfW, rowBtnHalfH);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            if (captionModel >= 0) drawUiSprite(captionModel, panelCx, captionY, 0.47f, 0.067f);
            if (giveIcon >= 0) drawUiSprite(giveIcon, panelCx - 0.58f, contentY, 0.10f, 0.10f);
            drawNumber(giveAmount, panelCx - 0.43f, contentY, 0.084f);
            if (modelIconArrow_ >= 0) drawUiSprite(modelIconArrow_, panelCx - 0.18f, contentY, 0.056f, 0.056f);
            if (getIcon >= 0) drawUiSprite(getIcon, panelCx, contentY, 0.10f, 0.10f);
            drawNumber(getAmount, panelCx + 0.16f, contentY, 0.084f);
            // Small pinned Sell/Buy button chip at the row's right edge --
            // its own little white pill background so it reads as a real
            // button sitting on top of the row, not just more label text.
            int buttonLabel = isSell ? modelLabelSell_ : modelLabelBuy_;
            float buttonX = panelCx + 0.76f;
            if (modelButtonBg_ >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
                drawUiSprite(modelButtonBg_, buttonX, contentY, 0.145f, 0.062f);
            }
            if (buttonLabel >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
                drawUiSprite(buttonLabel, buttonX, contentY, 0.11f, 0.039f);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        };

        drawTradeRow(0, modelLabelSellTrees_, modelWood_, GameLogic::kSellWoodAmount, modelGold_,
                     game_->getSellWoodGoldYield(), game_->getWood() >= GameLogic::kSellWoodAmount, true);
        drawTradeRow(1, modelLabelSellFruits_, modelResourceFood_, GameLogic::kSellFoodAmount, modelGold_,
                     game_->getSellFoodGoldYield(), game_->getFood() >= GameLogic::kSellFoodAmount, true);
        bool affordBuy = game_->getGold() >= GameLogic::kBuyGoldCost;
        drawTradeRow(2, modelLabelBuyTrees_, modelGold_, GameLogic::kBuyGoldCost, modelWood_,
                     game_->getBuyWoodYield(), affordBuy, false);
        drawTradeRow(3, modelLabelBuyFood_, modelGold_, GameLogic::kBuyGoldCost, modelResourceFood_,
                     game_->getBuyFoodYield(), affordBuy, false);
    }

    // 2026-09-12: Build popup draw -- House and Farm rows, replacing their
    // old individual bottom-menu cells (see showBuildPopup_'s doc comment
    // in Renderer.h). Same row-button visual treatment as the Market
    // popup's trade rows above, simplified to icon+label+cost since there's
    // no "give -> get" conversion here. Geometry must stay in sync with
    // handleUiTap()'s matching hit-test block.
    //
    // 2026-09-13: anchored above the Build cell as a context-menu-style
    // dropdown, clamped on-screen, and grown for more space -- see the
    // matching hit-test block's 2026-09-13 comment for the reasoning.
    if (showBuildPopup_ && modelPanelBg_ >= 0) {
        const float leftEdgeBuild = -kProjectionHalfHeight * aspect + 0.14f;
        const float rightEdgeBuild = kProjectionHalfHeight * aspect - 0.14f;
        const float anchorXBuild = leftEdgeBuild + kBottomMenuColStartOffset +
                                    0.0f * kBottomMenuColStride + bottomMenuScrollX_;
        // 2026-09-26: grown from 0.62/0.52 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // must stay in sync with handleUiTap()'s matching hit-test block.
        const float panelHalfW = 0.72f;
        const float panelHalfH = 0.60f;
        const float panelCx = std::max(leftEdgeBuild + panelHalfW,
                                        std::min(anchorXBuild, rightEdgeBuild - panelHalfW));
        const float panelCy = kBottomMenuY + kBottomMenuHalfHeight + panelHalfH + 0.05f;
        const float rowGapBuild = 0.44f;
        const float firstRowY = panelCy + panelHalfH - 0.46f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        shader_->setColor(1.0f, 1.0f, 1.0f, 0.97f);
        drawUiSprite(modelPanelBg_, panelCx, panelCy, panelHalfW, panelHalfH);
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

        float titleIconY = panelCy + panelHalfH - 0.18f;
        float titleLabelY = titleIconY - 0.22f;
        if (modelBtnBuildMenu_ >= 0) drawUiSprite(modelBtnBuildMenu_, panelCx, titleIconY, 0.18f, 0.18f);
        if (modelLabelBuild_ >= 0) drawUiSprite(modelLabelBuild_, panelCx, titleLabelY, 0.32f, 0.085f);

        auto drawBuildRow = [&](int rowIndex, int icon, int label, bool active, bool afford,
                                 int costIconA, int costAmountA, int costIconB, int costAmountB) {
            float rowY = firstRowY - (float) rowIndex * rowGapBuild;
            float alpha = (afford || active) ? 1.0f : 0.5f;
            shader_->setColor(active ? 0.6f : 1.0f, active ? 0.9f : 1.0f, active ? 0.6f : 1.0f, alpha);
            if (modelMarketRowBtn_ >= 0) {
                drawUiSprite(modelMarketRowBtn_, panelCx, rowY, rowBtnHalfW, rowBtnHalfH);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            if (icon >= 0) drawUiSprite(icon, panelCx - panelHalfW + 0.18f, rowY, 0.10f, 0.10f);
            if (label >= 0) drawUiSprite(label, panelCx - panelHalfW + 0.48f, rowY, 0.23f, 0.063f);
            float costX = panelCx + 0.12f;
            if (costIconA >= 0) {
                drawUiSprite(costIconA, costX, rowY, 0.08f, 0.08f);
                drawNumber(costAmountA, costX + 0.16f, rowY, 0.07f);
            }
            if (costIconB >= 0) {
                drawUiSprite(costIconB, costX + 0.34f, rowY, 0.08f, 0.08f);
                drawNumber(costAmountB, costX + 0.50f, rowY, 0.07f);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        };

        drawBuildRow(0, modelHouse_, modelLabelHouse_, buildMode_ == BuildMode::HOUSE,
                     game_->canAffordHouse(), modelWood_, game_->getWoodCostHouse(), -1, 0);
        drawBuildRow(1, modelFarm_, modelLabelFarm_, buildMode_ == BuildMode::FARM,
                     game_->canAffordFarm(), modelWood_, game_->getWoodCostFarm(), modelGold_,
                     game_->getGoldCostFarm());
    }

    // 2026-09-12: Army popup draw -- Foot/Archer/Cavalier rows, replacing
    // their old individual bottom-menu cells (see showArmyPopup_'s doc
    // comment in Renderer.h). Same row treatment as the Build popup above.
    // Geometry must stay in sync with handleUiTap()'s matching hit-test
    // block.
    //
    // 2026-09-13: anchored above the Army cell, clamped on-screen, and
    // grown for more space -- see the Build popup draw block's matching
    // 2026-09-13 comment above.
    if (showArmyPopup_ && modelPanelBg_ >= 0) {
        const float leftEdgeArmy = -kProjectionHalfHeight * aspect + 0.14f;
        const float rightEdgeArmy = kProjectionHalfHeight * aspect - 0.14f;
        const float anchorXArmy = leftEdgeArmy + kBottomMenuColStartOffset +
                                   1.0f * kBottomMenuColStride + bottomMenuScrollX_;
        // 2026-09-26: grown from 0.62/0.72 per the user's request to make
        // every popup bigger so its contents never crowd the panel edges --
        // must stay in sync with handleUiTap()'s matching hit-test block.
        const float panelHalfW = 0.72f;
        const float panelHalfH = 0.84f;
        const float panelCx = std::max(leftEdgeArmy + panelHalfW,
                                        std::min(anchorXArmy, rightEdgeArmy - panelHalfW));
        const float panelCy = kBottomMenuY + kBottomMenuHalfHeight + panelHalfH + 0.05f;
        const float rowGapArmy = 0.44f;
        const float firstRowY = panelCy + panelHalfH - 0.46f;
        const float rowBtnHalfW = panelHalfW - 0.07f;
        const float rowBtnHalfH = 0.17f;

        shader_->setColor(1.0f, 1.0f, 1.0f, 0.97f);
        drawUiSprite(modelPanelBg_, panelCx, panelCy, panelHalfW, panelHalfH);
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

        float titleIconY = panelCy + panelHalfH - 0.18f;
        float titleLabelY = titleIconY - 0.22f;
        if (modelBtnBarracks_ >= 0) drawUiSprite(modelBtnBarracks_, panelCx, titleIconY, 0.18f, 0.18f);
        if (modelLabelArmy_ >= 0) drawUiSprite(modelLabelArmy_, panelCx, titleLabelY, 0.32f, 0.085f);

        SoldierType pendingSoldierArmy = game_->isHiringSoldier() ? game_->getPendingSoldierType()
                                                                   : SoldierType::FOOT;

        auto drawArmyRow = [&](int rowIndex, int icon, int label, bool active, bool afford,
                                int woodCost, int goldCost) {
            float rowY = firstRowY - (float) rowIndex * rowGapArmy;
            float alpha = (afford || active) ? 1.0f : 0.5f;
            shader_->setColor(active ? 0.6f : 1.0f, active ? 0.9f : 1.0f, active ? 0.6f : 1.0f, alpha);
            if (modelMarketRowBtn_ >= 0) {
                drawUiSprite(modelMarketRowBtn_, panelCx, rowY, rowBtnHalfW, rowBtnHalfH);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            if (icon >= 0) drawUiSprite(icon, panelCx - panelHalfW + 0.18f, rowY, 0.10f, 0.10f);
            if (label >= 0) drawUiSprite(label, panelCx - panelHalfW + 0.48f, rowY, 0.23f, 0.063f);
            float costX = panelCx + 0.12f;
            if (modelWood_ >= 0) {
                drawUiSprite(modelWood_, costX, rowY, 0.08f, 0.08f);
                drawNumber(woodCost, costX + 0.16f, rowY, 0.07f);
            }
            if (modelGold_ >= 0) {
                drawUiSprite(modelGold_, costX + 0.34f, rowY, 0.08f, 0.08f);
                drawNumber(goldCost, costX + 0.50f, rowY, 0.07f);
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        };

        drawArmyRow(0, modelSoldierIdle_, modelLabelFoot_,
                    game_->isHiringSoldier() && pendingSoldierArmy == SoldierType::FOOT,
                    game_->canHireSoldier(SoldierType::FOOT),
                    game_->getSoldierWoodCost(SoldierType::FOOT),
                    game_->getSoldierGoldCost(SoldierType::FOOT));
        drawArmyRow(1, modelArcher_, modelLabelArcher_,
                    game_->isHiringSoldier() && pendingSoldierArmy == SoldierType::ARCHER,
                    game_->canHireSoldier(SoldierType::ARCHER),
                    game_->getSoldierWoodCost(SoldierType::ARCHER),
                    game_->getSoldierGoldCost(SoldierType::ARCHER));
        drawArmyRow(2, modelCavalierIdle_[0], modelLabelCavalier_,
                    game_->isHiringSoldier() && pendingSoldierArmy == SoldierType::CAVALIER,
                    game_->canHireSoldier(SoldierType::CAVALIER),
                    game_->getSoldierWoodCost(SoldierType::CAVALIER),
                    game_->getSoldierGoldCost(SoldierType::CAVALIER));
    }

    // 2026-09-11: Achievements popup draw -- per the user's request for "an
    // achievements icon in the top banner, where the user can see all the
    // trophies for achievement in a popup screen". Same panel style as the
    // Market/person popups above; a simple 2-column grid rather than
    // one-row-per-item since there are 10 trophies and each only needs an
    // icon + short title (no per-row action button, unlike Market's rows).
    if (showAchievementsPopup_ && modelPanelBg_ >= 0) {
        // 2026-09-26: grown from 0.90/1.05 (see the matching hit-test in
        // handleUiTap(), which must stay in sync) per the user's request to
        // make every popup bigger so its contents never crowd the edges.
        // 2026-09-27: height grown again, from 1.18 to 1.55 -- two new
        // trophies (12 now, 6 rows instead of 5) plus a description line
        // under every locked trophy's title needed more room; hand-checked
        // against the Fallen Heroes strip below so nothing overlaps (see
        // the grid loop's rowGap/sub-offsets and the Fallen Heroes block
        // further down, both of which shift down automatically with this).
        // 2026-09-27 (follow-up): per the user's "still not looking good,
        // things are not visible" -- the popup was only using ~28% of the
        // screen's width (this game is forced-landscape, so there's a lot
        // of spare width either side of a narrow panel) while every icon/
        // label/digit inside had been squeezed down repeatedly to fit 6
        // cramped rows. Widened panelHalfW 1.01 -> 1.65 and switched the
        // grid from 2 columns x 6 rows to 3 columns x 4 rows (see below),
        // which frees up enough room to grow every element noticeably
        // instead of shrinking them further. Must stay numerically
        // identical to the matching hit-test block in handleUiTap().
        const float panelHalfW = 1.65f;
        const float panelHalfH = 1.55f;
        const float panelCx = 0.0f;
        const float panelCy = 0.0f;

        // 2026-09-27 (follow-up): background switched from modelPanelBg_
        // (the dark-wood texture every other popup uses) to modelButtonBg_
        // (the plain white rounded card already used for the icon backdrop
        // chips just below, and for the Villager/Soldier/Home/Exit badges
        // in the top banner) -- per the user's "texts that is not
        // readable... make the background white." Checked every label this
        // popup draws (title, Fallen Heroes section header, rank labels,
        // and every achievement title/description) and all of them use the
        // same dark-brown (30,24,18) text color, generated for a light
        // background -- so they were unreadable against the dark wood panel
        // this whole time, not just the two new achievement labels added
        // this session. A plain white panel fixes all of them at once with
        // no risk of breaking anything that was actually relying on the
        // dark background (nothing was). Falls back to modelPanelBg_ if
        // modelButtonBg_ somehow hasn't finished loading yet, same as
        // before, rather than drawing no background at all.
        int achievementsBg = modelButtonBg_ >= 0 ? modelButtonBg_ : modelPanelBg_;
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        drawUiSprite(achievementsBg, panelCx, panelCy, panelHalfW, panelHalfH);

        // Title: same icon+caption arrangement as the Market popup's title.
        float titleIconY = panelCy + panelHalfH - 0.18f;
        float titleLabelY = titleIconY - 0.22f;
        if (modelGoalComplete_ >= 0) drawUiSprite(modelGoalComplete_, panelCx, titleIconY, 0.18f, 0.18f);
        if (modelLabelAchievements_ >= 0) {
            drawUiSprite(modelLabelAchievements_, panelCx, titleLabelY, 0.34f, 0.084f);
        }

        // 2026-09-27 (follow-up): 3 columns x 4 rows (was 2x6, and 2x5
        // before that), one cell per trophy in AchievementId's declared
        // order (see GameLogic.h). Every cell shares the same base layout;
        // full color once earned and dimmed to 35% alpha while still locked
        // -- a touch darker than the usual 50%-alpha "can't afford right
        // now" dimming used elsewhere in this file, since a locked trophy
        // means "not yet earned", a stronger statement than "not
        // affordable this moment".
        // 2026-09-27 (follow-up): 3 columns now (was 2) -- colGap of 0.85
        // between centers comfortably clears each column's content width
        // (icon left edge at colX-0.11, label right edge at colX+0.34+0.24
        // = colX+0.58, so adjacent columns need >0.69 apart; 0.85 leaves a
        // 0.16 margin) while panelHalfW=1.65 leaves a further 0.22 margin
        // past the rightmost column's content (0.85+0.58=1.43).
        const float colX[3] = {panelCx - 0.85f, panelCx, panelCx + 0.85f};
        // 2026-09-27 (follow-up): offset grown 0.56 -> 0.70 (was 0.66 for one
        // round) so the new white icon-backdrop chip below (bgHalf =
        // trophyHalf + 0.035) doesn't crowd the title label above -- title
        // label's bottom edge sits at panelHalfH-0.484 (see the title block
        // above); row 0's chip top edge is gridTopY+trophyHalf+0.035, and
        // this offset keeps a ~0.07 gap between the two.
        const float gridTopY = panelCy + panelHalfH - 0.70f;
        // 2026-09-27 (follow-up): grown 0.36 -> 0.55 now that there are only
        // 4 rows (was 6) -- gives every row noticeably more breathing room.
        // Hand-checked: a row's content now spans cellY+trophyHalf+0.035
        // (the backdrop chip's top edge) down to cellY-0.35 (progress
        // readout's bottom edge), so adjacent rows need rowGap > 0.495 to
        // clear; 0.55 leaves a ~0.055 margin, and the last row's bottom edge
        // still clears the Fallen Heroes strip below by ~0.09 (see that
        // block's sectionTitleY, unchanged since panelHalfH didn't move).
        const float rowGap = 0.55f;
        // 2026-09-27 (follow-up): grown 0.078 -> 0.11 now that 3 columns x 4
        // rows leaves enough room per cell to make every trophy icon bigger
        // and easier to read at a glance.
        const float trophyHalf = 0.11f;
        int count = game_->getAchievementCount();
        for (int i = 0; i < count; ++i) {
            int col = i % 3;
            int row = i / 3;
            float cellX = colX[col];
            float cellY = gridTopY - (float) row * rowGap;
            auto id = (AchievementId) i;
            bool unlocked = game_->isAchievementUnlocked(id);
            float alpha = unlocked ? 1.0f : 0.35f;
            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);

            // 2026-09-27: per the user's request to rethink this popup --
            // every trophy used to share modelGoalComplete_'s one generic
            // icon (just dimmed/bright), which made all 10 look the same at
            // a glance. Each achievement now gets an icon that already
            // exists elsewhere in this file and actually matches its theme
            // (no new art needed) -- KINGDOM_COMPLETE keeps the trophy
            // itself, since it's the one achievement that really is "the
            // whole game."
            int icon = modelGoalComplete_;
            switch (id) {
                case AchievementId::FIRST_HOUSE: icon = modelHouse_; break;
                case AchievementId::FIRST_FARM: icon = modelFarm_; break;
                case AchievementId::KINGDOM_COMPLETE: icon = modelGoalComplete_; break;
                case AchievementId::MONSTER_HUNTER: icon = modelWolf_; break;
                case AchievementId::WARLORD: icon = modelBear_; break;
                case AchievementId::RISING_HERO: icon = modelIconXp_; break;
                case AchievementId::GRAND_WONDER: icon = modelMonumentEiffel_; break;
                case AchievementId::ELITE_WARRIOR: icon = modelApeBossIdle_; break;
                case AchievementId::GRAND_PALACE: icon = modelTownCenter_; break;
                case AchievementId::FULL_ARMY: icon = modelSoldierIdle_; break;
                // 2026-09-27: two more, tied to the 25-level ladder --
                // modelIconUpgrade_ for the progression theme (Level 10),
                // modelElephant_ as a distinct "tougher milestone" icon for
                // Level 20 since modelBear_ is already Warlord's.
                case AchievementId::LEVEL_10: icon = modelIconUpgrade_; break;
                case AchievementId::LEVEL_20: icon = modelElephant_; break;
                default: break;
            }
            // 2026-09-27 (follow-up): per the user's "the icons are not
            // visible... may be a white background to the icons will be
            // good" -- checked, and they were right: most of these icons
            // (house/farm/wolf/bear/elephant/monument/town-center/soldier)
            // are earthy browns and dark grays averaging close to
            // panel_bg.png's own dark-brown tone, so a dimmed (35% alpha)
            // locked icon was nearly blending into the panel entirely. Fixed
            // with the same "plain white backing badge behind the icon"
            // treatment already used for the Villager/Soldier/Home/Exit
            // slots in the top banner above (see drawStatBg/drawIconBg's
            // doc comments) -- reuses modelButtonBg_ tinted plain white,
            // drawn at full opacity regardless of locked/unlocked (the
            // "locked" dimming still reads through the icon drawn on top of
            // it, but the chip itself stays a constant, reliable anchor
            // point so even a 35%-alpha icon has a bright, consistent
            // backdrop to show up against instead of the dark panel).
            if (modelButtonBg_ >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
                drawUiSprite(modelButtonBg_, cellX, cellY, trophyHalf + 0.035f, trophyHalf + 0.035f);
                shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            }
            if (icon >= 0) {
                drawUiSprite(icon, cellX, cellY, trophyHalf, trophyHalf);
            }
            // 2026-09-27 (follow-up): title label grown 0.19/0.05 ->
            // 0.24/0.065 and its offset from the icon widened 0.30 -> 0.34
            // (matches colX's new 0.85 column spacing) now that 3 columns x
            // 4 rows leaves room to make it bigger and easier to read.
            if (modelLabelAchievement_[i] >= 0) {
                drawUiSprite(modelLabelAchievement_[i], cellX + 0.34f, cellY, 0.24f, 0.065f);
            }

            // 2026-09-27: per the user's request to also show the fuller
            // description text (getAchievementDescription() already has it)
            // instead of just the short title -- shown for locked trophies
            // only, same "unlocked icon already says done" reasoning as the
            // progress readout below.
            // 2026-09-27 (follow-up): grown 0.19/0.038 -> 0.22/0.055 and
            // moved to cellY - 0.16 (was cellY - 0.11) alongside the bigger
            // title above it -- title's bottom edge is now cellY - 0.065,
            // this label's top edge cellY - 0.105, a 0.04 gap.
            if (!unlocked && modelLabelAchievementDesc_[i] >= 0) {
                drawUiSprite(modelLabelAchievementDesc_[i], cellX + 0.34f, cellY - 0.16f, 0.22f, 0.055f);
            }

            // 2026-09-27: per the user's other piece of feedback -- a
            // locked trophy used to give no sense of how close it was.
            // Shows "progress -> target" in small digits under the title,
            // same icon+arrow+number language as the King-info HUD readout
            // (see renderHud()'s "Level banner" block) -- skipped once
            // unlocked, since the full-brightness icon above already says
            // "done" and repeating e.g. "50 -> 50" adds nothing.
            // 2026-09-27 (follow-up): moved down (0.21 -> 0.30) and grown
            // (digit height 0.036 -> 0.05) alongside the bigger description
            // label above it -- description's bottom edge is now cellY -
            // 0.215, this readout's top edge cellY - 0.25, a 0.035 gap; its
            // own bottom edge (cellY - 0.35) still clears the next row's
            // icon (top edge cellY - rowGap + trophyHalf = cellY - 0.44
            // with rowGap=0.55) by a wide margin.
            if (!unlocked) {
                int progress = game_->getAchievementProgress(id);
                int target = game_->getAchievementTarget(id);
                float progY = cellY - 0.30f;
                float progDigitH = 0.05f;
                float cursor = cellX + 0.16f;
                cursor += drawNumber(progress, cursor, progY, progDigitH) + 0.04f;
                if (modelIconArrow_ >= 0) {
                    float arrowHalf = 0.036f;
                    drawUiSprite(modelIconArrow_, cursor + arrowHalf, progY, arrowHalf, arrowHalf);
                    cursor += arrowHalf * 2.0f + 0.04f;
                }
                drawNumber(target, cursor, progY, progDigitH);
            }
        }
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);

        // 2026-09-11: Fallen Heroes memorial -- the last few Veteran/Elite
        // soldiers who died in battle (see GameLogic::fallenHeroes_'s doc
        // comment), in the strip of panel this popup grew to fit. Only
        // drawn once at least one hero has fallen -- an empty strip below
        // the trophy grid reads fine as "nothing here yet" without a label
        // explicitly saying so.
        //
        // 2026-09-12: each slot is now tappable -- see handleUiTap()'s
        // matching Achievements-popup block (same sectionTitleY/slotXs
        // geometry, kept in sync) -- to invoke that hero's Call to the
        // Ancestors blessing (see GameLogic::tryInvokeAncestorBlessing()'s
        // doc comment). The whole strip dims to 55% alpha once the daily
        // blessing has already been used today, same "dim = can't right
        // now" convention as everywhere else in this file, so the player
        // can tell at a glance without having to tap first and get a
        // rejection message.
        int fallenCount = game_->getFallenHeroCount();
        if (fallenCount > 0) {
            bool canInvoke = game_->canInvokeAncestorBlessing();
            float stripAlpha = canInvoke ? 1.0f : 0.55f;
            float sectionTitleY = panelCy - panelHalfH + 0.31f;
            if (modelLabelFallenHeroes_ >= 0) {
                shader_->setColor(1.0f, 1.0f, 1.0f, stripAlpha);
                drawUiSprite(modelLabelFallenHeroes_, panelCx, sectionTitleY, 0.27f, 0.067f);
            }
            // Up to 5 side-by-side slots, most recent fall first (see
            // fallenHeroes_'s insertion order) -- each a small rank-tinted
            // trophy icon over that soldier's own name label. Same bronze/
            // gold tint distinction as the person-info popup's rank badge
            // (see the showPersonPopup_ draw block above) so Veteran vs.
            // Elite reads consistently in both places.
            const float slotXs[5] = {panelCx - 0.81f, panelCx - 0.40f, panelCx, panelCx + 0.40f,
                                      panelCx + 0.81f};
            float iconY = sectionTitleY - 0.17f;
            float nameY = iconY - 0.067f;
            int shown = std::min(fallenCount, 5);
            for (int j = 0; j < shown; ++j) {
                int rank = game_->getFallenHeroRank(j);
                if (rank >= 2) {
                    shader_->setColor(1.0f, 0.85f, 0.3f, stripAlpha); // Elite: brighter gold
                } else {
                    shader_->setColor(0.85f, 0.65f, 0.25f, stripAlpha); // Veteran: bronze/gold
                }
                if (modelGoalComplete_ >= 0) {
                    drawUiSprite(modelGoalComplete_, slotXs[j], iconY, 0.05f, 0.05f);
                }
                shader_->setColor(1.0f, 1.0f, 1.0f, stripAlpha);
                int ni = game_->getFallenHeroNameIndex(j);
                if (ni >= 0 && ni < GameLogic::kVeteranNameCount && modelLabelVeteranName_[ni] >= 0) {
                    drawUiSprite(modelLabelVeteranName_[ni], slotXs[j], nameY, 0.17f, 0.034f);
                }
            }
            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        }
    }

    (void) houseCount;
    (void) farmCount;
}

void Renderer::initRenderer() {
    // Choose your render attributes. Ask for 4x MSAA first -- this is the
    // single biggest visual-quality win for a sprite-based game since it
    // smooths out the jagged edges on every quad/tile boundary. Not every
    // device/driver combination can satisfy this, so if no matching config
    // comes back we fall back to the same attributes without multisampling
    // rather than failing to launch.
    constexpr EGLint attribsMsaa[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_BLUE_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_RED_SIZE, 8,
            EGL_DEPTH_SIZE, 24,
            EGL_SAMPLE_BUFFERS, 1,
            EGL_SAMPLES, 4,
            EGL_NONE
    };
    constexpr EGLint attribsNoMsaa[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_BLUE_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_RED_SIZE, 8,
            EGL_DEPTH_SIZE, 24,
            EGL_NONE
    };

    // The default display is probably what you want on Android
    auto display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(display, nullptr, nullptr);

    // figure out how many configs there are, preferring the MSAA attribute
    // set but falling back if the driver has nothing that matches it.
    const EGLint *attribs = attribsMsaa;
    EGLint numConfigs;
    eglChooseConfig(display, attribs, nullptr, 0, &numConfigs);
    if (numConfigs <= 0) {
        aout << "No MSAA-capable EGL config found, falling back without antialiasing"
             << std::endl;
        attribs = attribsNoMsaa;
        eglChooseConfig(display, attribs, nullptr, 0, &numConfigs);
    }

    // get the list of configurations
    std::unique_ptr<EGLConfig[]> supportedConfigs(new EGLConfig[numConfigs]);
    eglChooseConfig(display, attribs, supportedConfigs.get(), numConfigs, &numConfigs);

    // Find a config we like.
    // Could likely just grab the first if we don't care about anything else in the config.
    // Otherwise hook in your own heuristic
    auto config = *std::find_if(
            supportedConfigs.get(),
            supportedConfigs.get() + numConfigs,
            [&display](const EGLConfig &config) {
                EGLint red, green, blue, depth;
                if (eglGetConfigAttrib(display, config, EGL_RED_SIZE, &red)
                    && eglGetConfigAttrib(display, config, EGL_GREEN_SIZE, &green)
                    && eglGetConfigAttrib(display, config, EGL_BLUE_SIZE, &blue)
                    && eglGetConfigAttrib(display, config, EGL_DEPTH_SIZE, &depth)) {

                    aout << "Found config with " << red << ", " << green << ", " << blue << ", "
                         << depth << std::endl;
                    return red == 8 && green == 8 && blue == 8 && depth == 24;
                }
                return false;
            });

    aout << "Found " << numConfigs << " configs" << std::endl;
    aout << "Chose " << config << std::endl;

    // create the proper window surface
    EGLint format;
    eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &format);
    EGLSurface surface = eglCreateWindowSurface(display, config, app_->window, nullptr);

    // Create a GLES 3 context
    EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, nullptr, contextAttribs);

    // get some window metrics
    auto madeCurrent = eglMakeCurrent(display, surface, surface, context);
    assert(madeCurrent);

    display_ = display;
    surface_ = surface;
    context_ = context;

    // make width and height invalid so it gets updated the first frame in @a updateRenderArea()
    width_ = -1;
    height_ = -1;

    PRINT_GL_STRING(GL_VENDOR);
    PRINT_GL_STRING(GL_RENDERER);
    PRINT_GL_STRING(GL_VERSION);
    PRINT_GL_STRING_AS_LIST(GL_EXTENSIONS);

    shader_ = std::unique_ptr<Shader>(
            Shader::loadShader(vertex, fragment, "inPosition", "inUV", "uProjection", "uModel", "uColor"));
    assert(shader_);

    // game_ is not created here -- it's a long-lived instance owned by
    // main.cpp/android_main and injected via the constructor, so it survives
    // this Renderer being destroyed/recreated on minimize/restore. See
    // Renderer.h and main.cpp.

    // Note: there's only one shader in this demo, so I'll activate it here. For a more complex game
    // you'll want to track the active shader and activate/deactivate it as necessary
    shader_->activate();

    // setup any other gl related global states
    glClearColor(CORNFLOWER_BLUE);

    // enable alpha globally for now, you probably don't want to do this in a game
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // get some demo models into memory
    createModels();

    // Pick up whatever music volume the player last set (persisted on the
    // Kotlin side), so a freshly-created Renderer's icon/readout matches it
    // instead of always starting back at the MediaPlayer's 50% default.
    musicVolume_ = queryMusicVolumeNative();
}

void Renderer::updateRenderArea() {
    EGLint width;
    eglQuerySurface(display_, surface_, EGL_WIDTH, &width);

    EGLint height;
    eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);

    if (width != width_ || height != height_) {
        width_ = width;
        height_ = height;
        glViewport(0, 0, width, height);

        // make sure that we lazily recreate the projection matrix before we render
        shaderNeedsNewProjectionMatrix_ = true;
    }
}

/**
 * @brief Actually decodes and GL-uploads one sprite -- see this method's doc
 * comment in Renderer.h for when it's called eagerly vs. from the deferred
 * queue.
 */
int Renderer::loadSpriteNow(const char *assetName) {
    /*
     * This is a square:
     * 0 --- 1
     * | \   |
     * |  \  |
     * |   \ |
     * 3 --- 2
     */
    // NOTE: the original sample's UV assignment here (U=0 on the +X/right
    // vertices, U=1 on the -X/left ones) mirrors every texture horizontally.
    // That went unnoticed for symmetric art (grass, ore, circular icons),
    // but it's exactly why the HUD digits kept reading as "flipped"/garbled
    // even after the digit-spacing fix -- every glyph was being drawn as its
    // own mirror image. Swapping U so +X maps to U=1 fixes glyphs (and any
    // other asymmetric art, like a villager's held axe) to their true,
    // un-mirrored orientation.
    //
    // 2026-09-09: this geometry used to be built once per createModels() call
    // and shared by reference across every addSprite() call in that one
    // function. Now that sprite loading is spread across many separate
    // loadSpriteNow() calls (most from processSpriteLoadQueue(), one per
    // frame), it's simplest and cheap enough (4 vertices, 6 indices) to just
    // rebuild it fresh each call rather than threading a shared copy through
    // every call site.
    std::vector<Vertex> vertices = {
            Vertex(Vector3{1, 1, 0}, Vector2{1, 0}), // 0
            Vertex(Vector3{-1, 1, 0}, Vector2{0, 0}), // 1
            Vertex(Vector3{-1, -1, 0}, Vector2{0, 1}), // 2
            Vertex(Vector3{1, -1, 0}, Vector2{1, 1}) // 3
    };
    std::vector<Index> indices = {
            0, 1, 2, 0, 2, 3
    };

    auto assetManager = app_->activity->assetManager;

    // Every model shares the same quad geometry; only the texture differs.
    // TextureAsset::loadAsset gives us a shared_ptr, so each call below loads
    // its own independent texture (no reuse needed since each icon is unique).
    //
    // 2026-09-08: a missing/misnamed asset used to crash the whole renderer
    // (Model::getTexture() dereferences its texture unconditionally, and a
    // null one from a failed load made every draw of that icon undefined
    // behavior) with no visible symptom before that other than a black
    // screen from the moment the app launched. TextureAsset::loadAsset now
    // returns nullptr instead of crashing on a bad load, so this skips
    // storing a broken model entirely and returns -1 (the same "not loaded"
    // sentinel every model____ field already starts at and every draw call
    // already checks for) -- one bad icon is now a missing icon, not a dead
    // app.
    auto texture = TextureAsset::loadAsset(assetManager, assetName);
    if (!texture) return -1;
    models_.emplace_back(vertices, indices, texture);
    return (int) models_.size() - 1;
}

/**
 * @brief Builds one sprite model per tile/entity/UI type from the game's icon
 * assets, so each thing on screen has its own distinct look instead of a
 * single tinted placeholder texture.
 *
 * 2026-09-09: see this method's doc comment in Renderer.h -- this no longer
 * loads anything itself (bar the handful of loading-screen essentials below);
 * every other sprite is queued for processSpriteLoadQueue() to load
 * incrementally, one small batch per frame, while render() shows a progress
 * bar in the meantime.
 */
void Renderer::createModels() {
    // The loading screen needs to actually draw something before the rest of
    // the game's sprites exist, so these few are loaded for real right here,
    // synchronously -- they're tiny (a plain bar + 10 single-digit glyphs +
    // the popup panel background, all already-existing UI assets, not new
    // ones) so this adds no perceptible delay of its own.
    modelPanelBg_ = loadSpriteNow("panel_bg.png");
    modelUiBar_ = loadSpriteNow("ui_bar.png");
    {
        const char *digitAssets[10] = {
                "digit_0.png", "digit_1.png", "digit_2.png", "digit_3.png", "digit_4.png",
                "digit_5.png", "digit_6.png", "digit_7.png", "digit_8.png", "digit_9.png"};
        for (int i = 0; i < 10; ++i) {
            modelDigits_[i] = loadSpriteNow(digitAssets[i]);
        }
    }
    // 2026-09-26: the rotating loading-screen flavor text (see
    // renderLoadingScreen()'s doc comment) -- also loaded eagerly, same
    // reasoning as the digits above: it needs to be on screen from this
    // loading screen's very first frame, both during sprite loading and
    // (if there's offline time to fast-forward) the catch-up phase right
    // after it.
    {
        const char *loadingMsgAssets[5] = {
                "label_loading_farmers.png", "label_loading_army.png",
                "label_loading_villages.png", "label_loading_resources.png",
                "label_loading_kingdom.png"};
        for (int i = 0; i < 5; ++i) {
            modelLoadingMessages_[i] = loadSpriteNow(loadingMsgAssets[i]);
        }
    }

    // Everything else just gets queued -- see loadSpriteNow()/
    // processSpriteLoadQueue() for where the actual loading happens. Each
    // target int stays at its default -1 ("not loaded") until
    // processSpriteLoadQueue() reaches this task and writes the real index
    // in, so nothing reads a stale/uninitialized value in the meantime --
    // every draw call already treats a negative model index as "skip this".
    auto queueSprite = [&](const char *assetName, int *target) {
        spriteLoadQueue_.push_back(SpriteLoadTask{std::string(assetName), target});
    };

    queueSprite("tile_grass.png", &modelGrass_);
    queueSprite("tile_wood.png", &modelWood_);
    queueSprite("tile_gold.png", &modelGold_);
    // UAE map terrain, in TerrainType order: SEA, DESERT, COAST, MOUNTAIN, OASIS, MANGROVE, BORDER, SABKHA
    queueSprite("tile_sea.png", &modelTerrain_[0]);
    queueSprite("tile_sand.png", &modelTerrain_[1]);
    queueSprite("tile_coast.png", &modelTerrain_[2]);
    queueSprite("tile_mountain.png", &modelTerrain_[3]);
    queueSprite("tile_oasis.png", &modelTerrain_[4]);
    queueSprite("tile_mangrove.png", &modelTerrain_[5]);
    queueSprite("tile_border.png", &modelTerrain_[6]);
    queueSprite("tile_sabkha.png", &modelTerrain_[7]);
    queueSprite("res_palm.png", &modelResPalm_);
    queueSprite("res_ghaf.png", &modelResGhaf_);
    queueSprite("res_mangrove.png", &modelResMangrove_);
    queueSprite("res_pearl.png", &modelResPearl_);
    queueSprite("res_copper.png", &modelResCopper_);
    queueSprite("shore_edge.png", &modelShoreEdge_);
    queueSprite("shore_edge_foam.png", &modelShoreEdgeFoam_);
    queueSprite("land_cut.png", &modelLandCut_);
    queueSprite("land_cut_foam.png", &modelLandCutFoam_);
    queueSprite("sea_fill.png", &modelSeaFill_);
    queueSprite("sea_fill_foam.png", &modelSeaFillFoam_);
    queueSprite("sea_glint.png", &modelSeaGlint_);
    queueSprite("digit_plus.png", &modelDigitPlus_);
    queueSprite("fx_wood.png", &modelFxWood_);
    queueSprite("fx_gold.png", &modelFxGold_);
    queueSprite("fx_dot.png", &modelFxDot_);
    queueSprite("fx_spark.png", &modelFxSpark_);
    queueSprite("fx_puff.png", &modelFxPuff_);
    queueSprite("outpost.png", &modelOutpost_);
    queueSprite("villager_idle.png", &modelVillagerIdle_);
    // 2026-09-09: villager's full multi-frame walk/run/chop cycles, cut from
    // the user's own detailed reference sprite sheet -- see
    // modelVillagerWalk_[]/modelVillagerRun_[]/modelVillagerChop_[]'s doc
    // comment in Renderer.h.
    for (int i = 0; i < kVillagerWalkFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "villager_walk_%d.png", i + 1);
        queueSprite(path, &modelVillagerWalk_[i]);
    }
    for (int i = 0; i < kVillagerRunFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "villager_run_%d.png", i + 1);
        queueSprite(path, &modelVillagerRun_[i]);
    }
    for (int i = 0; i < kVillagerChopFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "villager_chop_%d.png", i + 1);
        queueSprite(path, &modelVillagerChop_[i]);
    }
    queueSprite("soldier_idle.png", &modelSoldierIdle_);
    queueSprite("building_towncenter.png", &modelTownCenter_);
    queueSprite("building_house.png", &modelHouse_);
    queueSprite("farm.png", &modelFarm_);
    queueSprite("selection_ring.png", &modelSelectionRing_);

    queueSprite("resource_food.png", &modelResourceFood_);
    queueSprite("crop_wheat.png", &modelCropWheat_);
    queueSprite("crop_corn.png", &modelCropCorn_);
    queueSprite("crop_pumpkin.png", &modelCropPumpkin_);
    queueSprite("btn_build_house.png", &modelBtnBuildHouse_);
    queueSprite("btn_build_farm.png", &modelBtnBuildFarm_);
    queueSprite("btn_train_villager.png", &modelBtnHireWorker_);
    // Replaces the three separate build buttons in the bottom bar with one
    // "Build" button that opens the House/Farm/Hire submenu (see renderHud).
    queueSprite("btn_build_menu.png", &modelBtnBuildMenu_);
    queueSprite("btn_teamwork.png", &modelBtnTeamwork_);
    queueSprite("button_bg.png", &modelButtonBg_);
    queueSprite("goal_complete.png", &modelGoalComplete_);
    queueSprite("icon_xp.png", &modelIconXp_);
    queueSprite("icon_upgrade.png", &modelIconUpgrade_);
    queueSprite("label_upgrade.png", &modelLabelUpgrade_);
    queueSprite("label_level.png", &modelLabelLevel_);
    queueSprite("portrait_foot_soldier.png", &modelPortraitFootSoldier_);
    queueSprite("portrait_archer.png", &modelPortraitArcher_);
    queueSprite("portrait_farmer.png", &modelPortraitFarmer_);
    queueSprite("icon_delete.png", &modelIconDelete_);
    queueSprite("heal_plus.png", &modelHealPlus_);

    // Phase 2: wildlife/hostile sprites and the Barracks button/panel icons.
    queueSprite("wolf.png", &modelWolf_);
    queueSprite("sheep.png", &modelSheep_);
    queueSprite("enemy_camp.png", &modelEnemyCamp_);
    queueSprite("raider_idle.png", &modelRaiderIdle_);
    queueSprite("raider_walk_1.png", &modelRaiderWalk1_);
    queueSprite("raider_walk_2.png", &modelRaiderWalk2_);
    queueSprite("ape_boss_idle.png", &modelApeBossIdle_);
    // 2026-09-09: full multi-frame walk/attack cycles, cut from the user's
    // own horned-demon reference sheet -- see modelApeBossWalk_[]/
    // modelApeBossAttack_[]'s doc comment in Renderer.h.
    for (int i = 0; i < kApeBossWalkFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "ape_boss_walk_%d.png", i + 1);
        queueSprite(path, &modelApeBossWalk_[i]);
    }
    for (int i = 0; i < kApeBossAttackFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "ape_boss_attack_%d.png", i + 1);
        queueSprite(path, &modelApeBossAttack_[i]);
    }

    // Phase 3: decorative rocks + elephant/bear rare hostile wildlife.
    queueSprite("rock.png", &modelRock_);
    queueSprite("elephant.png", &modelElephant_);
    queueSprite("bear.png", &modelBear_);
    queueSprite("rabbit.png", &modelRabbit_);
    queueSprite("chicken.png", &modelChicken_);
    queueSprite("merchant.png", &modelMerchant_);
    queueSprite("overlay_night.png", &modelNightOverlay_);
    queueSprite("hit_flash.png", &modelHitFlash_);

    queueSprite("archer.png", &modelArcher_);
    queueSprite("btn_barracks.png", &modelBtnBarracks_);
    // 2026-09-09: TAJ_MAHAL/BURJ_KHALIFA/CAR/PARK/HEALING_FOUNTAIN sprite
    // and label loading removed entirely per the user's request -- only
    // EIFFEL_TOWER remains. modelBtnMonuments_/modelLabelMonuments_ were
    // already-dead UI from an older submenu design and were removed too.
    queueSprite("monument_eiffel_tower.png", &modelMonumentEiffel_);
    queueSprite("label_house.png", &modelLabelHouse_);
    queueSprite("label_farm.png", &modelLabelFarm_);
    queueSprite("label_hire.png", &modelLabelHire_);
    queueSprite("label_foot.png", &modelLabelFoot_);
    queueSprite("label_archer.png", &modelLabelArcher_);
    queueSprite("label_cavalier.png", &modelLabelCavalier_);
    queueSprite("label_eiffel.png", &modelLabelEiffel_);
    queueSprite("label_volume.png", &modelLabelVolume_);
    queueSprite("label_settings.png", &modelLabelSettings_);

    // 2026-09-09: CAVALIER's own full idle/walk/run/attack animation, cut
    // from the samurai reference sheet -- see modelCavalierIdle_[]'s doc
    // comment in Renderer.h. Replaces the old single cavalier.png pose +
    // 2-frame cavalier_attack_1/2.png alternation.
    for (int i = 0; i < kCavalierIdleFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "samurai_idle_%d.png", i + 1);
        queueSprite(path, &modelCavalierIdle_[i]);
    }
    for (int i = 0; i < kCavalierWalkFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "samurai_walk_%d.png", i + 1);
        queueSprite(path, &modelCavalierWalk_[i]);
    }
    for (int i = 0; i < kCavalierRunFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "samurai_run_%d.png", i + 1);
        queueSprite(path, &modelCavalierRun_[i]);
    }
    for (int i = 0; i < kCavalierAttackFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "samurai_attack_%d.png", i + 1);
        queueSprite(path, &modelCavalierAttack_[i]);
    }

    // The flying-arrow projectile sprite.
    queueSprite("arrow.png", &modelArrow_);

    // 2026-09-09: ARCHER's own full walk/attack animation, cut from the
    // archer's own reference sprite sheet -- see
    // modelArcherWalk_[]/modelArcherAttack_[]'s doc comment in Renderer.h.
    for (int i = 0; i < kArcherWalkFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "archer_walk_%d.png", i + 1);
        queueSprite(path, &modelArcherWalk_[i]);
    }
    for (int i = 0; i < kArcherAttackFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "archer_attack_%d.png", i + 1);
        queueSprite(path, &modelArcherAttack_[i]);
    }

    // 2026-09-09: FOOT soldier's full multi-frame walk/run/attack cycles,
    // cut from the user's own detailed reference sprite sheet -- see
    // modelSoldierWalk_[]/modelSoldierRun_[]/modelSoldierAttack_[]'s doc
    // comment in Renderer.h.
    for (int i = 0; i < kSoldierWalkFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "soldier_walk_%d.png", i + 1);
        queueSprite(path, &modelSoldierWalk_[i]);
    }
    for (int i = 0; i < kSoldierRunFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "soldier_run_%d.png", i + 1);
        queueSprite(path, &modelSoldierRun_[i]);
    }
    for (int i = 0; i < kSoldierAttackFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "soldier_attack_%d.png", i + 1);
        queueSprite(path, &modelSoldierAttack_[i]);
    }

    // Bottom bar: Inventory's button was replaced with these two summon
    // buttons.
    // 2026-09-09: btn_group.png/btn_select_area.png (and their labels
    // below) no longer loaded -- the Group and Select Area UI was removed
    // entirely per the user's request.
    queueSprite("btn_bell.png", &modelBtnBell_);
    queueSprite("btn_market.png", &modelBtnMarket_);
    queueSprite("label_market.png", &modelLabelMarket_);
    queueSprite("label_sell.png", &modelLabelSell_);
    queueSprite("label_buy.png", &modelLabelBuy_);
    queueSprite("label_all_hands.png", &modelLabelAllHands_);
    // 2026-09-11: per-row descriptive Market captions -- see
    // modelLabelSellTrees_'s doc comment in Renderer.h.
    queueSprite("label_sell_trees.png", &modelLabelSellTrees_);
    queueSprite("label_sell_fruits.png", &modelLabelSellFruits_);
    queueSprite("label_buy_trees.png", &modelLabelBuyTrees_);
    queueSprite("label_buy_food.png", &modelLabelBuyFood_);
    queueSprite("market_row_btn.png", &modelMarketRowBtn_);
    queueSprite("icon_arrow.png", &modelIconArrow_);

    // 2026-09-11: Achievements popup -- see showAchievementsPopup_'s doc
    // comment in Renderer.h. No dedicated trophy icon exists in the asset
    // pack, so this reuses modelGoalComplete_ (queued above) rather than a
    // separate modelBtnAchievements_/model for each grid cell's icon;
    // locked vs. unlocked is conveyed by tint alone (see the popup's draw
    // block), the same "dim = can't/not yet" convention used everywhere
    // else in this file.
    // 2026-10-17: the old OpenGL Achievements popup is no longer opened (the
    // screen is now MainActivity.showAchievementsOverlay()), so its 27 text-label
    // images (label_achievements.png, label_ach_*.png, label_ach_desc_*.png) are
    // no longer loaded and were deleted from assets/. Their model slots stay -1,
    // which every draw call in that (unreachable) popup already guards against.
    // 2026-09-27: two new trophies tied to the 25-level ladder (see
    // AchievementId's doc comment in GameLogic.h).

    // 2026-09-27: one-line description caption per trophy (see
    // modelLabelAchievementDesc_'s doc comment in Renderer.h) -- text taken
    // straight from GameLogic::getAchievementDescription(), baked into a
    // sprite the same way every other label in this file is, since the
    // renderer has no font rendering of its own.

    // 2026-09-11: Veterans & Fallen Heroes -- see modelLabelVeteranName_'s
    // doc comment in Renderer.h. One label per name in
    // GameLogic::kVeteranNames' order (GameLogic.cpp), generated
    // "label_vet_00.png".."label_vet_29.png".
    for (int i = 0; i < GameLogic::kVeteranNameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "label_vet_%02d.png", i);
        queueSprite(path, &modelLabelVeteranName_[i]);
    }
    queueSprite("label_rank_veteran.png", &modelLabelRankVeteran_);
    queueSprite("label_rank_elite.png", &modelLabelRankElite_);
    queueSprite("label_fallen_heroes.png", &modelLabelFallenHeroes_);
    queueSprite("btn_group_peasants.png", &modelBtnSelectPeasants_);
    queueSprite("btn_group_soldiers.png", &modelBtnSelectSoldiers_);

    // Pre-rendered text labels drawn under each bottom-bar button (see
    // renderHud) -- there's no live font rendering in this renderer.
    queueSprite("label_build.png", &modelLabelBuild_);
    queueSprite("label_peasants.png", &modelLabelPeasants_);
    queueSprite("label_soldiers.png", &modelLabelSoldiers_);
    queueSprite("label_teamwork.png", &modelLabelTeamwork_);
    queueSprite("label_barracks.png", &modelLabelBarracks_);
    // 2026-09-12: "Army" popup title -- see modelLabelArmy_'s doc comment in
    // Renderer.h.
    queueSprite("label_army.png", &modelLabelArmy_);
    queueSprite("label_select_peasants.png", &modelLabelSelectPeasants_);
    queueSprite("label_select_soldiers.png", &modelLabelSelectSoldiers_);

    // Top-corner Volume/Home/Exit buttons.
    queueSprite("btn_volume.png", &modelBtnVolume_);
    queueSprite("btn_volume_muted.png", &modelBtnVolumeMuted_);
    queueSprite("btn_settings.png", &modelBtnSettings_);
    queueSprite("btn_home.png", &modelBtnHome_);
    queueSprite("btn_exit.png", &modelBtnExit_);
    queueSprite("label_home.png", &modelLabelHome_);
    queueSprite("label_exit.png", &modelLabelExit_);
    queueSprite("btn_challenge.png", &modelBtnChallenge_);
    queueSprite("label_challenge.png", &modelLabelChallenge_);
    queueSprite("firework_spark.png", &modelFirework_);

    // Backdrop plaque for the top stats row.
    queueSprite("hud_banner.png", &modelHudBanner_);


    // Round progress ring frames (see modelProgressRing_/drawProgressRing()).
    for (int i = 0; i < kProgressRingFrameCount; ++i) {
        char path[32];
        std::snprintf(path, sizeof(path), "progress_ring_%02d.png", i);
        queueSprite(path, &modelProgressRing_[i]);
    }
}

void Renderer::processSpriteLoadQueue(int maxToLoad) {
    int loadedThisCall = 0;
    while (loadedThisCall < maxToLoad && spriteLoadIndex_ < spriteLoadQueue_.size()) {
        const SpriteLoadTask &task = spriteLoadQueue_[spriteLoadIndex_];
        *task.target = loadSpriteNow(task.assetName.c_str());
        ++spriteLoadIndex_;
        ++loadedThisCall;
    }
}

int Renderer::nextLoadingMessageModel() {
    auto nowMs = (uint64_t) std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (loadingMessageLastSwitchMs_ == 0) {
        loadingMessageLastSwitchMs_ = nowMs;
    } else if (nowMs - loadingMessageLastSwitchMs_ >= kLoadingMessageIntervalMs) {
        loadingMessageIndex_ = (loadingMessageIndex_ + 1) % 5;
        loadingMessageLastSwitchMs_ = nowMs;
    }
    return modelLoadingMessages_[loadingMessageIndex_];
}

void Renderer::renderLoadingScreen(float fraction) {
    if (fraction < 0.0f) fraction = 0.0f;
    if (fraction > 1.0f) fraction = 1.0f;

    // Backdrop card, same panel art the person/market popups use, just to
    // give the bar something to sit on rather than floating on bare
    // CORNFLOWER_BLUE -- purely cosmetic, skipped gracefully if it somehow
    // failed to load (modelPanelBg_ is one of the handful loaded eagerly in
    // createModels(), so in practice this is always available by the time
    // this is ever called).
    if (modelPanelBg_ >= 0) {
        shader_->setColor(1.0f, 1.0f, 1.0f, 0.97f);
        drawUiSprite(modelPanelBg_, 0.0f, 0.0f, 0.5f, 0.22f);
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    }

    // 2026-09-26: rotating flavor-text message ("Loading Farmers",
    // "Mustering Army", ...) above the bar, per the user's request for
    // "some messages like loading the farmers, army, villages, etc" during
    // the loading delay -- see nextLoadingMessageModel()'s doc comment.
    int messageModel = nextLoadingMessageModel();
    if (messageModel >= 0) drawUiSprite(messageModel, 0.0f, 0.11f, 0.28f, 0.075f);

    // The bar itself: a dark track the full bar width, plus a green fill
    // scaled to the current fraction, both drawn from modelUiBar_ (the same
    // plain rectangle sprite construction-progress/health bars already use
    // elsewhere -- see renderGame()'s matching health-bar block) tinted via
    // setColor rather than needing dedicated bar art.
    if (modelUiBar_ >= 0) {
        const float barHalfWidth = 0.42f;
        const float barHalfHeight = 0.035f;
        const float barY = -0.02f;

        float bg[16];
        Utility::buildTranslationMatrix(bg, 0.0f, barY, 0.0f);
        bg[0] *= barHalfWidth;
        bg[5] *= barHalfHeight;
        shader_->setColor(0.15f, 0.15f, 0.15f, 0.85f);
        shader_->drawModel(models_[modelUiBar_], bg);

        if (fraction > 0.0f) {
            float fillHalfWidth = barHalfWidth * fraction;
            float fg[16];
            Utility::buildTranslationMatrix(fg, -barHalfWidth + fillHalfWidth, barY, 0.0f);
            fg[0] *= fillHalfWidth;
            fg[5] *= barHalfHeight * 0.75f;
            shader_->setColor(0.35f, 0.8f, 0.35f, 1.0f);
            shader_->drawModel(models_[modelUiBar_], fg);
        }
        shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    }

    // Percentage readout below the bar -- this engine has no letter font
    // (see this method's doc comment in Renderer.h), so besides the message
    // label above, a live "NN" digit readout is the closest thing to a
    // literal "Loading... 42%" this can show.
    int percent = (int) (fraction * 100.0f + 0.5f);
    if (percent > 100) percent = 100;
    drawNumber(percent, -0.05f, -0.14f, 0.07f);
}

void Renderer::handleInput() {
    // handle all queued inputs
    auto *inputBuffer = android_app_swap_input_buffers(app_);
    if (!inputBuffer) {
        // no inputs yet.
        return;
    }

    // handle motion events (motionEventsCounts can be 0).
    for (auto i = 0; i < inputBuffer->motionEventsCount; i++) {
        auto &motionEvent = inputBuffer->motionEvents[i];
        auto action = motionEvent.action;

        // Find the pointer index, mask and bitshift to turn it into a readable value.
        auto pointerIndex = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;

        // get the x and y position of this event if it is not ACTION_MOVE.
        auto &pointer = motionEvent.pointers[pointerIndex];
        auto x = GameActivityPointerAxes_getX(&pointer);
        auto y = GameActivityPointerAxes_getY(&pointer);

        // determine the action type and process the event accordingly.
        //
        // Interaction model: a single finger drags to pan the camera (or, if
        // it never moves past a small pixel threshold, is treated as a tap
        // for UI/select/move/build/crop-cycle purposes); a second finger
        // joining turns the gesture into a pinch-to-zoom instead of a pan.
        switch (action & AMOTION_EVENT_ACTION_MASK) {
            case AMOTION_EVENT_ACTION_DOWN: {
                pointerDown_ = true;
                isDragging_ = false;
                pointerDownScreenX_ = x;
                pointerDownScreenY_ = y;
                pointerLastScreenX_ = x;
                pointerLastScreenY_ = y;
                pinchActive_ = false;
                // Fresh touch-down: arm the long-press ("right click")
                // detector again (see render(), which accumulates hold time
                // and calls handleLongPress() once it crosses the threshold).
                pressHeldSeconds_ = 0.0f;
                longPressTriggered_ = false;
                // Remember whether this touch-down landed on the bottom menu
                // -- if so, the ACTION_MOVE case below scrolls the row
                // horizontally instead of panning the camera for the rest of
                // this gesture.
                {
                    float viewX, viewY;
                    screenToView(x, y, viewX, viewY);
                    touchStartedOnBottomMenu_ = isPointInBottomMenu(viewX, viewY);
                }
                break;
            }

            case AMOTION_EVENT_ACTION_POINTER_DOWN: {
                // A second finger just touched down: start a pinch instead of
                // a pan. Remember these two pointers by ID (not index) --
                // indices into motionEvent.pointers can be reassigned by the
                // platform on later events, which was the main cause of the
                // zoom feeling jumpy.
                if (motionEvent.pointerCount >= 2 && height_ > 0) {
                    auto &p0 = motionEvent.pointers[0];
                    auto &p1 = motionEvent.pointers[1];
                    pinchPointerId0_ = p0.id;
                    pinchPointerId1_ = p1.id;
                    float x0 = GameActivityPointerAxes_getX(&p0);
                    float y0 = GameActivityPointerAxes_getY(&p0);
                    float x1 = GameActivityPointerAxes_getX(&p1);
                    float y1 = GameActivityPointerAxes_getY(&p1);
                    float dx = x1 - x0;
                    float dy = y1 - y0;
                    pinchStartDistance_ = std::sqrt(dx * dx + dy * dy);
                    zoomAtPinchStart_ = zoomTarget_;
                    pinchActive_ = pinchStartDistance_ > 1.0f;
                    isDragging_ = true; // suppress a tap when fingers lift
                }
                break;
            }

            case AMOTION_EVENT_ACTION_CANCEL:
                // treat the CANCEL as an UP event: doing nothing in the app, except
                // removing the pointer from the cache if pointers are locally saved.
                // code pass through on purpose.
            case AMOTION_EVENT_ACTION_UP:
                if (game_ && pointerDown_ && !isDragging_ && !longPressTriggered_) {
                    // The finger never moved far enough to count as a drag,
                    // and this touch-down wasn't already consumed by a long
                    // press: treat this as a plain tap ("left click"). UI
                    // (buttons/panel) gets first refusal; otherwise it's a
                    // tap on the game world, which either places a building
                    // (if a build mode is active) or falls through to normal
                    // select/move/crop-cycle.
                    float viewX, viewY;
                    screenToView(x, y, viewX, viewY);
                    if (!handleUiTap(viewX, viewY)) {
                        float gameX, gameY;
                        screenToGame(x, y, gameX, gameY);
                        if (buildMode_ == BuildMode::HOUSE) {
                            if (game_->tryBuildHouse(gameX, gameY)) {
                                buildMode_ = BuildMode::NONE;
                            } else if (!game_->canAffordHouse()) {
                                char msg[96];
                                std::snprintf(msg, sizeof(msg),
                                              "Not enough resources. %d wood needed for a House.",
                                              game_->getWoodCostHouse());
                                showAndroidMessage(msg);
                            } else {
                                showAndroidMessage("Can't build there -- pick open sand, clear of water, mountains and trees.");
                            }
                        } else if (buildMode_ == BuildMode::FARM) {
                            if (game_->tryBuildFarm(gameX, gameY)) {
                                buildMode_ = BuildMode::NONE;
                            } else if (!game_->canAffordFarm()) {
                                char msg[128];
                                std::snprintf(msg, sizeof(msg),
                                              "Not enough resources. %d wood and %d gold needed for a Farm.",
                                              game_->getWoodCostFarm(), game_->getGoldCostFarm());
                                showAndroidMessage(msg);
                            } else {
                                showAndroidMessage("Can't build there -- pick open sand, clear of water, mountains and trees.");
                            }
                        } else if (buildMode_ == BuildMode::MONUMENT) {
                            if (game_->tryBuildMonument(selectedMonumentType_, gameX, gameY)) {
                                buildMode_ = BuildMode::NONE;
                            } else if (game_->isMonumentUnderway()) {
                                buildMode_ = BuildMode::NONE;
                                showAndroidMessage("A Wind Tower is already rising -- it has to be paid off before you start another.");
                            } else if (!game_->canAffordMonument(selectedMonumentType_)) {
                                char msg[200];
                        std::snprintf(msg, sizeof(msg),
                                      "To lay a Wind Tower's foundations you need %d wood, %d gold and %d food. "
                                      "The rest is paid in instalments as it rises.",
                                      game_->getMonumentDepositWood(selectedMonumentType_), game_->getMonumentDepositGold(selectedMonumentType_),
                                      game_->getMonumentDepositFood(selectedMonumentType_));
                        showAndroidMessage(msg);
                            } else {
                                showAndroidMessage("Can't build there -- pick open sand, clear of water, mountains and trees.");
                            }
                        } else {
                            game_->handleTap(gameX, gameY);

                            // A plain left-click tap only ever selects/moves/
                            // cycles-crop -- it never opens the person-info
                            // popup any more (that's a long-press/"right
                            // click", see handleLongPress()). Houses and
                            // farms have no popup, so the only feedback this
                            // renderer can give for "you selected a House" is
                            // a one-shot Toast the first time a tap makes one
                            // the selection (not on every repeat tap, e.g.
                            // cycling a farm's crop) -- there's no letter
                            // font to draw a label with otherwise.
                            auto selected = game_->getSelectedEntity();
                            int newSelectedId = selected ? selected->id : -1;
                            if (selected && newSelectedId != lastSelectedEntityId_) {
                                if (selected->type == EntityType::HOUSE) {
                                    showAndroidMessage("House");
                                } else if (selected->type == EntityType::FARM) {
                                    showAndroidMessage("Farm");
                                } else if (selected->type == EntityType::TOWN_CENTER) {
                                    showAndroidMessage("Palace");
                                } else if (selected->type == EntityType::WOLF) {
                                    showAndroidMessage("Wolf");
                                } else if (selected->type == EntityType::SHEEP) {
                                    showAndroidMessage("Sheep");
                                } else if (selected->type == EntityType::ROCK) {
                                    showAndroidMessage("Rock");
                                } else if (selected->type == EntityType::RABBIT) {
                                    showAndroidMessage("Rabbit");
                                } else if (selected->type == EntityType::CHICKEN) {
                                    showAndroidMessage("Chicken");
                                }
                            }
                            lastSelectedEntityId_ = newSelectedId;
                            if (!selected) showPersonPopup_ = false;
                        }
                    }
                }
                // 2026-09-09: the Group-select-mode and Select-Area drag-end
                // handling that used to be here were removed along with the
                // rest of that UI, per the user's request.
                pointerDown_ = false;
                isDragging_ = false;
                pinchActive_ = false;
                pressHeldSeconds_ = 0.0f;
                longPressTriggered_ = false;
                touchStartedOnBottomMenu_ = false;
                break;

            case AMOTION_EVENT_ACTION_POINTER_UP:
                // Dropping back to one finger ends the pinch; the remaining
                // finger continuing to move will not re-trigger a pan this
                // gesture (isDragging_ stays true until full release).
                pinchActive_ = false;
                break;

            case AMOTION_EVENT_ACTION_MOVE:
                // There is no pointer index for ACTION_MOVE, only a snapshot of
                // all active pointers. This case fires very frequently during a
                // drag/pinch gesture -- deliberately no per-event logging here,
                // since writing to logcat on every touch-move sample was the
                // actual cause of zoom/pan feeling slow and laggy.
                if (game_ && height_ > 0 && motionEvent.pointerCount >= 2 && pinchActive_) {
                    // Look up our two tracked pointers *by ID*, wherever they
                    // currently sit in this event's pointer array -- the
                    // platform doesn't guarantee index stability across
                    // events, so indexing blindly by 0/1 was the source of
                    // the occasional zoom "jump".
                    bool found0 = false, found1 = false;
                    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                    for (auto idx = 0; idx < motionEvent.pointerCount; idx++) {
                        auto &p = motionEvent.pointers[idx];
                        if (p.id == pinchPointerId0_) {
                            x0 = GameActivityPointerAxes_getX(&p);
                            y0 = GameActivityPointerAxes_getY(&p);
                            found0 = true;
                        } else if (p.id == pinchPointerId1_) {
                            x1 = GameActivityPointerAxes_getX(&p);
                            y1 = GameActivityPointerAxes_getY(&p);
                            found1 = true;
                        }
                    }

                    if (found0 && found1 && pinchStartDistance_ > 1.0f) {
                        float dx = x1 - x0;
                        float dy = y1 - y0;
                        float distance = std::sqrt(dx * dx + dy * dy);
                        float newZoom = zoomAtPinchStart_ * (distance / pinchStartDistance_);
                        zoomTarget_ = std::max(kMinZoom, std::min(kMaxZoom, newZoom));
                    }
                } else if (game_ && pointerDown_ && motionEvent.pointerCount == 1 && height_ > 0 &&
                           touchStartedOnBottomMenu_) {
                    // Bottom-menu scroll drag (2026-09-11, replacing the old
                    // left/right vertical-scroll branches above): this
                    // touch-down landed on the bottom menu (see
                    // ACTION_DOWN/isPointInBottomMenu()), so horizontal
                    // finger movement scrolls the row instead of panning the
                    // camera. Unlike the old vertical drags, screenToView()'s
                    // X conversion is same-sign as screen X (no flip), so the
                    // delta here is not negated the way deltaViewY was.
                    auto &primary = motionEvent.pointers[0];
                    float px = GameActivityPointerAxes_getX(&primary);
                    float py = GameActivityPointerAxes_getY(&primary);

                    float totalDx = px - pointerDownScreenX_;
                    float totalDy = py - pointerDownScreenY_;
                    if (!isDragging_ &&
                        std::sqrt(totalDx * totalDx + totalDy * totalDy) > kDragThresholdPx) {
                        isDragging_ = true;
                    }

                    if (isDragging_) {
                        float aspect = (height_ > 0) ? (float) width_ / height_ : 1.0f;
                        float deltaScreenX = px - pointerLastScreenX_;
                        float deltaViewX = deltaScreenX * 2.0f * kProjectionHalfHeight * aspect / width_;
                        bottomMenuScrollX_ += deltaViewX;
                        float contentWidth = (float) kBottomMenuItemCount * kBottomMenuColStride;
                        float visibleWidth = (kProjectionHalfHeight * aspect - 0.14f) -
                                              (-kProjectionHalfHeight * aspect + 0.14f);
                        float maxScroll = std::max(0.0f, contentWidth - visibleWidth);
                        bottomMenuScrollX_ = std::max(-maxScroll, std::min(0.0f, bottomMenuScrollX_));
                    }

                    pointerLastScreenX_ = px;
                    pointerLastScreenY_ = py;
                    // 2026-09-09: the Group-select-mode and Select-Area-mode
                    // drag branches that used to be here were removed along
                    // with the rest of that UI, per the user's request.
                } else if (game_ && pointerDown_ && motionEvent.pointerCount == 1 && height_ > 0) {
                    // Single-finger camera pan.
                    auto &primary = motionEvent.pointers[0];
                    float px = GameActivityPointerAxes_getX(&primary);
                    float py = GameActivityPointerAxes_getY(&primary);

                    float totalDx = px - pointerDownScreenX_;
                    float totalDy = py - pointerDownScreenY_;
                    if (!isDragging_ &&
                        std::sqrt(totalDx * totalDx + totalDy * totalDy) > kDragThresholdPx) {
                        isDragging_ = true;
                    }

                    if (isDragging_) {
                        float aspect = (float) width_ / height_;
                        float deltaScreenX = px - pointerLastScreenX_;
                        float deltaScreenY = py - pointerLastScreenY_;

                        // Convert screen-pixel deltas into the same view-space
                        // units used by the projection matrix, so panning
                        // tracks the finger 1:1 regardless of resolution.
                        float deltaViewX = deltaScreenX * 2.0f * kProjectionHalfHeight * aspect / width_;
                        float deltaViewY = -deltaScreenY * 2.0f * kProjectionHalfHeight / height_;

                        cameraX_ += deltaViewX;
                        cameraY_ += deltaViewY;
                    }

                    pointerLastScreenX_ = px;
                    pointerLastScreenY_ = py;
                }
                break;
            default:
                aout << "Unknown MotionEvent Action: " << action << std::endl;
        }
    }
    // clear the motion input count in this buffer for main thread to re-use.
    android_app_clear_motion_events(inputBuffer);

    // handle input key events.
    for (auto i = 0; i < inputBuffer->keyEventsCount; i++) {
        auto &keyEvent = inputBuffer->keyEvents[i];
        aout << "Key: " << keyEvent.keyCode <<" ";
        switch (keyEvent.action) {
            case AKEY_EVENT_ACTION_DOWN:
                aout << "Key Down";
                break;
            case AKEY_EVENT_ACTION_UP:
                aout << "Key Up";
                break;
            case AKEY_EVENT_ACTION_MULTIPLE:
                // Deprecated since Android API level 29.
                aout << "Multiple Key Actions";
                break;
            default:
                aout << "Unknown KeyEvent Action: " << keyEvent.action;
        }
        aout << std::endl;
    }
    // clear the key input count too.
    android_app_clear_key_events(inputBuffer);
}

void Renderer::handleLongPress() {
    if (!game_) return;

    // While a modal panel is open, leave it to handleUiTap()'s own dismiss
    // logic rather than also reacting to a long-press underneath it. Also
    // bail if the touch-down landed on the bottom menu -- long-pressing a
    // world entity that happens to sit underneath that persistent UI panel
    // would be surprising.
    if (showPersonPopup_ || showMarketPopup_ || showAchievementsPopup_ || showBuildPopup_ ||
        showArmyPopup_ || touchStartedOnBottomMenu_) {
        return;
    }

    float gameX, gameY;
    screenToGame(pointerDownScreenX_, pointerDownScreenY_, gameX, gameY);

    // Read-only hit test first: a long-press anywhere that isn't a villager,
    // soldier, house, farm, or the palace (empty ground, a camp, wildlife)
    // does nothing at all -- it deliberately never selects, moves, or
    // cycles anything, since "right click" here is reserved purely for
    // entity info/upgrade. Houses, farms, and the palace show the same info
    // popup as people (level + upgrade cost), just without a job-queue row.
    // 2026-09-09: MONUMENT added to the long-press hit types so a wonder can
    // be selected and demolished via the popup's new Delete button (see
    // GameLogic::tryDeleteEntity) -- it still never gets a job-queue or
    // upgrade row, both of which are meaningless for a monument, but it does
    // get the same Delete row a House/Farm gets.
    // 2026-09-11: TOWN_CENTER added, per the user's request ("add option to
    // upgrade the palace too") -- unlike MONUMENT it DOES get the upgrade
    // row (see isUpgradable in the draw block above), just never a Delete
    // row (tryDeleteEntity() still never lists TOWN_CENTER as demolishable
    // -- the palace is the one building the whole game depends on).
    auto hit = game_->findEntityNear(gameX, gameY, 0.5f);
    if (!hit || (hit->type != EntityType::VILLAGER && hit->type != EntityType::SOLDIER &&
                 hit->type != EntityType::HOUSE && hit->type != EntityType::FARM &&
                 hit->type != EntityType::MONUMENT && hit->type != EntityType::TOWN_CENTER)) {
        return;
    }

    game_->selectEntity(gameX, gameY);
    showPersonPopup_ = true;
    showMarketPopup_ = false;
    showAchievementsPopup_ = false;
    showBuildPopup_ = false;
    showArmyPopup_ = false;
    lastSelectedEntityId_ = hit->id;
}

void Renderer::showAndroidMessage(const std::string &message) {
    if (!app_ || !app_->activity || !app_->activity->vm || !app_->activity->javaGameActivity) {
        return;
    }

    JavaVM *vm = app_->activity->vm;
    JNIEnv *env = nullptr;
    // handleInput()/render() run on the native game-activity thread, not the
    // JVM main thread, so there's no JNIEnv already attached here (unlike
    // app_->activity->env, which is main-thread-only) -- attach for this one
    // call and detach right after, since these messages are rare (failed
    // build/hire attempts only), not a per-frame cost.
    jint attachResult = vm->AttachCurrentThread(&env, nullptr);
    if (attachResult != JNI_OK || env == nullptr) {
        return;
    }

    jobject activityObj = app_->activity->javaGameActivity;
    // GetObjectClass on an already-valid object handle works even from a
    // freshly-attached native thread; FindClass by name would not, since it
    // resolves against the bootstrap classloader on such threads and can't
    // see app classes like com.koh.myapplication.MainActivity.
    jclass activityClass = env->GetObjectClass(activityObj);
    if (activityClass) {
        jmethodID method = env->GetMethodID(activityClass, "showGameMessage",
                                             "(Ljava/lang/String;)V");
        if (method) {
            jstring jmsg = env->NewStringUTF(message.c_str());
            env->CallVoidMethod(activityObj, method, jmsg);
            env->DeleteLocalRef(jmsg);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

float Renderer::queryMusicVolumeNative() {
    const float kDefault = 0.5f;
    if (!app_ || !app_->activity || !app_->activity->vm || !app_->activity->javaGameActivity) {
        return kDefault;
    }

    JavaVM *vm = app_->activity->vm;
    JNIEnv *env = nullptr;
    jint attachResult = vm->AttachCurrentThread(&env, nullptr);
    if (attachResult != JNI_OK || env == nullptr) {
        return kDefault;
    }

    float result = kDefault;
    jobject activityObj = app_->activity->javaGameActivity;
    jclass activityClass = env->GetObjectClass(activityObj);
    if (activityClass) {
        jmethodID method = env->GetMethodID(activityClass, "getMusicVolume", "()F");
        if (method) {
            result = env->CallFloatMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
    return result;
}

void Renderer::setMusicVolumeNative(float volume) {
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
        jmethodID method = env->GetMethodID(activityClass, "setMusicVolume", "(F)V");
        if (method) {
            env->CallVoidMethod(activityObj, method, volume);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::startChopSoundLoopNative() {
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
        jmethodID method = env->GetMethodID(activityClass, "startChopSoundLoop", "()V");
        if (method) {
            env->CallVoidMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::stopChopSoundLoopNative() {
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
        jmethodID method = env->GetMethodID(activityClass, "stopChopSoundLoop", "()V");
        if (method) {
            env->CallVoidMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::playBuildSoundNative() {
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
        jmethodID method = env->GetMethodID(activityClass, "playBuildSound", "()V");
        if (method) {
            env->CallVoidMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::playGameSoundNative(int soundId) {
    // 2026-10-17: same attach/call/detach pattern as playBuildSoundNative()
    // above, passing which sound to play (see MainActivity.playGameSound()).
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
        jmethodID method = env->GetMethodID(activityClass, "playGameSound", "(I)V");
        if (method) {
            env->CallVoidMethod(activityObj, method, (jint) soundId);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::openSettingsNative() {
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
        jmethodID method = env->GetMethodID(activityClass, "openSettings", "()V");
        if (method) {
            env->CallVoidMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

bool Renderer::isAnyPopupOpen() const {
    // 2026-10-17: see its doc comment in Renderer.h.
    return showPersonPopup_ || showMarketPopup_ || showBuildPopup_ || showArmyPopup_ ||
           showAchievementsPopup_ || buildMode_ != BuildMode::NONE;
}

void Renderer::closeAllPopups() {
    // 2026-10-17: see its doc comment in Renderer.h -- the same flags
    // resetUiStateForFactoryReset() clears, minus the camera/scroll/touch
    // state, which Back shouldn't touch.
    showPersonPopup_ = false;
    showMarketPopup_ = false;
    showBuildPopup_ = false;
    showArmyPopup_ = false;
    showAchievementsPopup_ = false;
    buildMode_ = BuildMode::NONE;
}

void Renderer::openChronicleNative(int stage, int unlockedStage, bool isNew) {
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

void Renderer::openAchievementsNative() {
    // 2026-10-17: see its doc comment in Renderer.h -- identical to
    // openSettingsNative() above apart from the Kotlin method name.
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
        jmethodID method = env->GetMethodID(activityClass, "openAchievements", "()V");
        if (method) {
            env->CallVoidMethod(activityObj, method);
        }
        env->DeleteLocalRef(activityClass);
    }

    vm->DetachCurrentThread();
}

void Renderer::resetUiStateForFactoryReset() {
    showPersonPopup_ = false;
    lastSelectedEntityId_ = -1;
    showMarketPopup_ = false;
    showAchievementsPopup_ = false;
    showBuildPopup_ = false;
    showArmyPopup_ = false;
    buildMode_ = BuildMode::NONE;
    selectedMonumentType_ = MonumentType::EIFFEL_TOWER;
    bottomMenuScrollX_ = 0.0f;
    touchStartedOnBottomMenu_ = false;
    pointerDown_ = false;
    isDragging_ = false;
    pinchActive_ = false;
    longPressTriggered_ = false;
    pressHeldSeconds_ = 0.0f;
    // Re-center the camera on the (brand-new) town center so the player
    // isn't left looking at wherever the old camera happened to be panned,
    // over what's now empty unexplored terrain.
    recenterOnPalace();
}

void Renderer::recenterOnPalace() {
    // The world origin (see GameLogic::getOriginX/Y) is fixed at the spot
    // the town center was first placed, and gameToView() folds cameraX_/Y_
    // in on top of that anchor -- so "recenter on the palace" is just
    // zeroing the pan offset and easing zoom back to its default, not
    // looking up the town center's entity position directly.
    cameraX_ = 0.0f;
    cameraY_ = 0.0f;
    zoomTarget_ = 1.0f;
}

void Renderer::focusCameraOn(float gameX, float gameY) {
    // Same "solve gameToView() for cameraX_/Y_ that puts this point at
    // view-space (0,0)" as recenterOnPalace() -- that function is just this
    // one with (gameX,gameY) fixed to the origin (the town center's spot).
    // zoomTarget_ resets to 1.0 for the same reason recenterOnPalace() does:
    // computing the offset at any other target zoom would drift as
    // zoomLevel_ eases toward it (see the smoothing in render()).
    zoomTarget_ = 1.0f;
    float tileSize = kTileSize * zoomTarget_;
    cameraX_ = (game_->getOriginX() - gameX) * tileSize;
    cameraY_ = (game_->getOriginY() - gameY) * tileSize;
}

void Renderer::issueChallenge() {
    float campX, campY;
    if (game_->startChallenge(campX, campY)) {
        focusCameraOn(campX, campY);
    }
    // On failure GameLogic already queued an explanatory Toast (no soldiers,
    // or no camps left) -- nothing else to do here.
}

void Renderer::exitGame() {
    if (!app_ || !app_->activity) return;
    GameActivity_finish(app_->activity);
}
