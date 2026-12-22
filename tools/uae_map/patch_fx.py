"""Soft coastline, animated water, and 'juice' (floating numbers, particles, screen shake).
Usage: patch_fx.py <app/src/main/cpp dir>. Atomic: nothing written unless every edit matches."""
import sys, os, re

base = sys.argv[1]
def load(p):
    raw = open(p, newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)
def sub(t, old, new, where):
    n = t.count(old)
    if n != 1:
        raise SystemExit(f'{where}: expected 1 match, found {n}:\n{old[:200]}')
    return t.replace(old, new)
def add_after_line(t, needle, new_line, where):
    """Insert new_line (same indentation) after the single line containing needle."""
    lines = t.split('\n')
    hits = [i for i, l in enumerate(lines) if needle in l]
    if len(hits) != 1:
        raise SystemExit(f'{where}: expected 1 line with {needle!r}, found {len(hits)}')
    i = hits[0]
    indent = re.match(r'\s*', lines[i]).group(0)
    lines.insert(i + 1, indent + new_line)
    return '\n'.join(lines)

out = {}
def edit(name, fn):
    p = os.path.join(base, name)
    t, crlf = out.get(p) or load(p)
    out[p] = (fn(t), crlf)

# ============================================================ GameLogic.h
def gl_h(h):
    h = sub(h, 'struct Vector2f {\n    float x, y;\n};\n', '''struct Vector2f {
    float x, y;
};

// 2026-11-28 ("juice"): small visual-effect events the game logic emits for
// the renderer to animate -- floating "+5" numbers, particles, screen shake.
// Purely cosmetic; never saved; suppressed during offline catch-up.
enum class FxType : unsigned char {
    WOOD,       // a villager gathered wood (amount = yield)
    GOLD,       // a villager gathered gold -- pearls / copper (amount = yield)
    FOOD,       // a farm harvest or a hunt (amount = yield)
    HIT,        // a light blow in combat
    HEAVY_HIT,  // a big blow (Desert Ghoul, camel bull, hyena) -- shakes the screen
    BUILT,      // a building finished
    REWARD      // gold reward for a victory (amount = gold)
};
struct FxEvent {
    FxType type;
    float x, y;
    int amount;
};
''', 'GameLogic.h')
    h = sub(h, '    bool consumeStoryPending(int &outStage);', '''    bool consumeStoryPending(int &outStage);
    // 2026-11-28 ("juice"): hands the renderer every effect event since the last call.
    void takeFxEvents(std::vector<FxEvent> &out) {
        out.swap(fxEvents_);
        fxEvents_.clear();
    }''', 'GameLogic.h')
    h = sub(h, '    int storyShownStage_ = -1;', '''    int storyShownStage_ = -1;
    std::vector<FxEvent> fxEvents_; // see takeFxEvents()
    void pushFx(FxType type, float x, float y, int amount) {
        if (catchingUpSilently_ || fxEvents_.size() >= 256) return;
        fxEvents_.push_back({type, x, y, amount});
    }''', 'GameLogic.h')
    return h
edit('GameLogic.h', gl_h)

# ============================================================ GameLogic.cpp
def gl_c(c):
    W = 'GameLogic.cpp'
    c = add_after_line(c, 'wood_ += kGatherYield;', 'pushFx(FxType::WOOD, entity->position.x, entity->position.y, kGatherYield);', W)
    c = add_after_line(c, 'gold_ += kGatherYield;', 'pushFx(FxType::GOLD, entity->position.x, entity->position.y, kGatherYield);', W)
    c = add_after_line(c, 'food_ += kFarmFoodYield * entity->level;', 'pushFx(FxType::FOOD, entity->position.x, entity->position.y, kFarmFoodYield * entity->level);', W)
    c = add_after_line(c, 'food_ += kChickenHuntFoodYield;', 'pushFx(FxType::FOOD, entity->position.x, entity->position.y, kChickenHuntFoodYield);', W)
    c = add_after_line(c, 'food_ += kHuntFoodYield;', 'pushFx(FxType::FOOD, entity->position.x, entity->position.y, kHuntFoodYield);', W)
    c = add_after_line(c, 'food_ += kRabbitHuntFoodYield;', 'pushFx(FxType::FOOD, entity->position.x, entity->position.y, kRabbitHuntFoodYield);', W)
    c = add_after_line(c, 'target->health -= attackAmount;', 'pushFx(FxType::HIT, target->position.x, target->position.y, attackAmount);', W)
    c = add_after_line(c, 'entity->health -= hostileAttack;', 'if (hostileAttack >= 20) pushFx(FxType::HEAVY_HIT, entity->position.x, entity->position.y, hostileAttack);', W)
    c = add_after_line(c, 'victim->health -= kApeBossAttack;', 'pushFx(FxType::HEAVY_HIT, victim->position.x, victim->position.y, kApeBossAttack);', W)
    c = add_after_line(c, 'victim->health -= attack;', 'pushFx(attack >= 20 ? FxType::HEAVY_HIT : FxType::HIT, victim->position.x, victim->position.y, attack);', W)
    c = add_after_line(c, 'gold_ += kApeBossGoldReward;', 'pushFx(FxType::REWARD, target->position.x, target->position.y, kApeBossGoldReward);', W)
    c = add_after_line(c, 'gold_ += kElephantBearGoldReward;', 'pushFx(FxType::REWARD, target->position.x, target->position.y, kElephantBearGoldReward);', W)
    c = add_after_line(c, 'gold_ += campGoldPayout;', 'pushFx(FxType::REWARD, target->position.x, target->position.y, campGoldPayout);', W)
    c = add_after_line(c, '                entity->isUnderConstruction = false;', 'pushFx(FxType::BUILT, entity->position.x, entity->position.y, 0);', W)
    c = add_after_line(c, '        m.isUnderConstruction = false;', 'pushFx(FxType::BUILT, m.position.x, m.position.y, 0);', W)
    return c
edit('GameLogic.cpp', gl_c)

# ============================================================ Renderer.h
def r_h(h):
    W = 'Renderer.h'
    h = sub(h, '    float drawNumber(int value, float x, float y, float digitHalfHeight);',
               '    float drawNumber(int value, float x, float y, float digitHalfHeight, float alpha = 1.0f);', W)
    h = sub(h, '    int modelResCopper_ = -1;', '''    int modelResCopper_ = -1;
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
    void fxFloater(float x, float y, int amount, int icon, float scale);''', W)
    return h
edit('Renderer.h', r_h)

# ============================================================ Renderer.cpp
SHORE = '''    // 2026-11-28: soft coastline and moving water (art: tools/uae_map/make_shore.py).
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

'''

RENDER_FX = '''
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

void Renderer::renderGame() {'''

def r_c(c):
    W = 'Renderer.cpp'
    c = sub(c, '    queueSprite("res_copper.png", &modelResCopper_);\n', '''    queueSprite("res_copper.png", &modelResCopper_);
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
''', W)
    c = sub(c, '''    for (int y = drawMaxY; y >= drawMinY; --y) {
        for (int x = drawMinX; x <= drawMaxX; ++x) {
            TileType resource = game_->getTileType(x, y);''', SHORE + '''    for (int y = drawMaxY; y >= drawMinY; --y) {
        for (int x = drawMinX; x <= drawMaxX; ++x) {
            TileType resource = game_->getTileType(x, y);''', W)
    c = sub(c, '    animTime_ += deltaTime;\n', '''    animTime_ += deltaTime;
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
''', W)
    c = sub(c, '''    float offsetX = -game_->getOriginX() * tileSize + (useCamera ? cameraX_ : 0.0f);
    float offsetY = -game_->getOriginY() * tileSize + (useCamera ? cameraY_ : 0.0f);''',
               '''    float offsetX = -game_->getOriginX() * tileSize + (useCamera ? cameraX_ + shakeX_ : 0.0f);
    float offsetY = -game_->getOriginY() * tileSize + (useCamera ? cameraY_ + shakeY_ : 0.0f);''', W)
    c = sub(c, '    renderNightOverlay();\n', '    renderNightOverlay();\n\n    // 2026-11-28: floating numbers, particles (see renderFx()).\n    renderFx();\n', W)
    c = sub(c, 'float Renderer::drawNumber(int value, float x, float y, float digitHalfHeight) {',
               'float Renderer::drawNumber(int value, float x, float y, float digitHalfHeight, float alpha) {', W)
    c = sub(c, '''            shader_->setColor(1.0f, 1.0f, 1.0f, 1.0f);
            shader_->drawModel(models_[modelDigits_[digit]], m);''', '''            shader_->setColor(1.0f, 1.0f, 1.0f, alpha);
            shader_->drawModel(models_[modelDigits_[digit]], m);''', W)
    c = sub(c, '\nvoid Renderer::renderGame() {', RENDER_FX, W)
    return c
edit('Renderer.cpp', r_c)

for p, (t, crlf) in out.items():
    open(p, 'w', newline='').write(t.replace('\n', '\r\n') if crlf else t)
print('fx patch OK:', len(out), 'files')
