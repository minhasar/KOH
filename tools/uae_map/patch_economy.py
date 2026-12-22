"""Economy fix (2026-11-28): Wind Towers paid in instalments, gentler theft and wealth attacks.
Usage: patch_economy.py <app/src/main dir> [<extra ChronicleStory.kt copy>]. Atomic."""
import sys, os

base = sys.argv[1]
extra = sys.argv[2:]

def load(p):
    raw = open(p, newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)

def sub(text, old, new, where):
    n = text.count(old)
    if n != 1:
        raise SystemExit(f'{where}: expected 1 match, found {n}:\n{old[:200]}')
    return text.replace(old, new)

out = {}
def edit(rel, fn, path=None):
    p = path or os.path.join(base, rel)
    t, crlf = out.get(p) or load(p)
    out[p] = (fn(t, p), crlf)

# ------------------------------------------------------------------ GameLogic.h
def gl_h(h, p):
    h = sub(h, '''    // 2026-11-28 (UAE map): terrain-aware routing.''', '''    // 2026-11-28 (economy fix): a Monument is paid in instalments while it
    // rises (see GameLogic::payIntoMonument()). What is still owed, the total
    // owed after the deposit, sub-unit payment carry, and the last 25% step
    // announced. All zero for a fully paid monument (and for old saves).
    int monumentDueWood = 0;
    int monumentDueGold = 0;
    int monumentDueFood = 0;
    int monumentDueTotal = 0;
    float monumentPayCarry = 0.0f;
    int monumentMilestone = 0;

    // 2026-11-28 (UAE map): terrain-aware routing.''', p)
    h = sub(h, '    bool canAffordMonument(MonumentType type) const;', '''    // 2026-11-28 (economy fix): true when the *deposit* can be paid and no other
    // Monument is still being paid off -- the rest is paid in instalments.
    bool canAffordMonument(MonumentType type) const;
    bool isMonumentUnderway() const;
    int getMonumentDepositWood(MonumentType type) const;
    int getMonumentDepositGold(MonumentType type) const;
    int getMonumentDepositFood(MonumentType type) const;''', p)
    h = sub(h, '    static constexpr float kMonumentBuildSeconds = 30.0f;', '''    static constexpr float kMonumentBuildSeconds = 30.0f;
    // 2026-11-28 (economy fix): instead of banking 10,000 of everything (which
    // raids made nearly impossible), a Monument starts with a deposit and is
    // paid off from the stockpile as resources come in. Paid-in resources
    // can't be stolen.
    static constexpr float kMonumentDepositFrac = 0.10f;   // 10% up front
    static constexpr float kMonumentPayPerSecond = 40.0f;  // most of EACH resource paid in per second
    static constexpr int kMonumentPayReserve = 500;        // never drains a stock below this (leaves gold to hire soldiers)''', p)
    h = sub(h, '    static constexpr float kRaidStealFraction = 0.40f; // 40% of current food/gold/wood',
               '    static constexpr float kRaidStealFraction = 0.20f; // 20% of current food/gold/wood (was 40%; economy fix 2026-11-28)', p)
    h = sub(h, '    static constexpr float kApeBossStealFraction = 0.65f; // 65% of current food/gold/wood',
               '    static constexpr float kApeBossStealFraction = 0.30f; // 30% of current food/gold/wood (was 65%; economy fix 2026-11-28)', p)
    h = sub(h, '    static constexpr float kWealthAttackThreshold = 2000.0f; // gold/wood/food level considered "very large"',
               '    static constexpr float kWealthAttackThreshold = 5000.0f; // gold/wood/food level considered "very large" (was 2000; economy fix)', p)
    h = sub(h, '    static constexpr float kWealthAttackCooldownSeconds = 5.0f * 60.0f; // 5 min between wealth-triggered attacks',
               '    static constexpr float kWealthAttackCooldownSeconds = 8.0f * 60.0f; // 8 min between wealth-triggered attacks (was 5)', p)
    # Camel bull (ELEPHANT) / striped hyena (BEAR): every soldier fighting one took its full
    # counter-attack each tick and retreats at 40% health, so 70/45-damage beasts could never be
    # beaten (Level 22 was a hard wall). Brought in line with the Desert Ghoul (400 hp / 20).
    h = sub(h, '    static constexpr int kElephantHealth = 550;', '    static constexpr int kElephantHealth = 420; // camel bull (was 550; economy fix 2026-11-28)', p)
    h = sub(h, '    static constexpr int kElephantAttack = 45;', '    static constexpr int kElephantAttack = 20;  // (was 45)', p)
    h = sub(h, '    static constexpr int kBearHealth = 450;', '    static constexpr int kBearHealth = 320;     // striped hyena (was 450)', p)
    h = sub(h, '    static constexpr int kBearAttack = 70;', '    static constexpr int kBearAttack = 24;      // (was 70)', p)
    h = sub(h, '    void moveRespectingTerrain(Entity &e, float stepX, float stepY);',
               '    void moveRespectingTerrain(Entity &e, float stepX, float stepY);\n    void payIntoMonument(Entity &m, float deltaTime);', p)
    return h
edit('cpp/GameLogic.h', gl_h)

# ------------------------------------------------------------------ GameLogic.cpp
def gl_c(c, p):
    c = sub(c, '''bool GameLogic::canAffordMonument(MonumentType type) const {
    int woodCost, goldCost, foodCost;
    getMonumentCost(type, woodCost, goldCost, foodCost);
    return wood_ >= woodCost && gold_ >= goldCost && food_ >= foodCost;
}''', '''bool GameLogic::canAffordMonument(MonumentType type) const {
    // 2026-11-28 (economy fix): only the deposit is needed to start, and one
    // Monument at a time is paid off.
    if (isMonumentUnderway()) return false;
    return wood_ >= getMonumentDepositWood(type) && gold_ >= getMonumentDepositGold(type) &&
           food_ >= getMonumentDepositFood(type);
}

bool GameLogic::isMonumentUnderway() const {
    for (const auto &e : entities_) {
        if (e->type == EntityType::MONUMENT && e->isUnderConstruction) return true;
    }
    return false;
}

int GameLogic::getMonumentDepositWood(MonumentType type) const {
    return (int) std::lround(getMonumentWoodCost(type) * kMonumentDepositFrac);
}

int GameLogic::getMonumentDepositGold(MonumentType type) const {
    return (int) std::lround(getMonumentGoldCost(type) * kMonumentDepositFrac);
}

int GameLogic::getMonumentDepositFood(MonumentType type) const {
    return (int) std::lround(getMonumentFoodCost(type) * kMonumentDepositFrac);
}

void GameLogic::payIntoMonument(Entity &m, float deltaTime) {
    // Pays up to kMonumentPayPerSecond of each resource per second into the
    // monument, never taking a stock below kMonumentPayReserve, and shows the
    // payment as the construction progress bar.
    m.monumentPayCarry += kMonumentPayPerSecond * deltaTime;
    int allowance = (int) m.monumentPayCarry;
    if (allowance > 0) {
        m.monumentPayCarry -= (float) allowance;
        auto pay = [&](int &stock, int &due) {
            int spare = std::max(0, stock - kMonumentPayReserve);
            int amount = std::min(std::min(allowance, spare), due);
            stock -= amount;
            due -= amount;
        };
        pay(wood_, m.monumentDueWood);
        pay(gold_, m.monumentDueGold);
        pay(food_, m.monumentDueFood);
    }
    int remaining = m.monumentDueWood + m.monumentDueGold + m.monumentDueFood;
    float paidFrac = m.monumentDueTotal > 0 ? 1.0f - (float) remaining / (float) m.monumentDueTotal : 1.0f;
    m.constructionDuration = kMonumentBuildSeconds;
    m.constructionTimeRemaining = kMonumentBuildSeconds * (1.0f - paidFrac);
    int step = (int) (paidFrac * 4.0f);
    if (remaining > 0 && step > m.monumentMilestone && step < 4) {
        m.monumentMilestone = step;
        char msg[96];
        std::snprintf(msg, sizeof(msg), "The Wind Tower is %d%% paid for and rising.", step * 25);
        pushMessage(msg);
    }
    if (remaining <= 0) {
        m.monumentDueTotal = 0;
        m.monumentMilestone = 4;
        m.isUnderConstruction = false;
        m.constructionTimeRemaining = 0.0f;
        xp_ += 25;
        pushMessage("The Wind Tower is complete! It will stand for generations.");
        if (!catchingUpSilently_) buildSoundPending_ = true;
    }
}''', p)
    c = sub(c, '''    int woodCost, goldCost, foodCost;
    getMonumentCost(type, woodCost, goldCost, foodCost);
    wood_ -= woodCost;
    gold_ -= goldCost;
    food_ -= foodCost;
    spawnEntity(EntityType::MONUMENT, (float) tx, (float) ty);
    auto &monument = entities_.back();
    monument->monumentType = type;
    monument->isUnderConstruction = true;
    monument->constructionDuration = kMonumentBuildSeconds;
    monument->constructionTimeRemaining = kMonumentBuildSeconds;''', '''    int woodCost, goldCost, foodCost;
    getMonumentCost(type, woodCost, goldCost, foodCost);
    // 2026-11-28 (economy fix): pay the deposit now, the rest in instalments.
    int depositWood = getMonumentDepositWood(type);
    int depositGold = getMonumentDepositGold(type);
    int depositFood = getMonumentDepositFood(type);
    wood_ -= depositWood;
    gold_ -= depositGold;
    food_ -= depositFood;
    spawnEntity(EntityType::MONUMENT, (float) tx, (float) ty);
    auto &monument = entities_.back();
    monument->monumentType = type;
    monument->isUnderConstruction = true;
    monument->constructionDuration = kMonumentBuildSeconds;
    monument->constructionTimeRemaining = kMonumentBuildSeconds;
    monument->monumentDueWood = std::max(0, woodCost - depositWood);
    monument->monumentDueGold = std::max(0, goldCost - depositGold);
    monument->monumentDueFood = std::max(0, foodCost - depositFood);
    monument->monumentDueTotal = monument->monumentDueWood + monument->monumentDueGold + monument->monumentDueFood;
    pushMessage("Foundations laid! The rest is paid in instalments as your stores fill, and the tower rises as it's paid.");''', p)
    c = sub(c, '''        if (entity->isUnderConstruction) {
            entity->constructionTimeRemaining -= deltaTime;''', '''        if (entity->isUnderConstruction) {
            if (entity->type == EntityType::MONUMENT && entity->monumentDueTotal > 0) {
                payIntoMonument(*entity, deltaTime); // economy fix: rises as it's paid
                continue;
            }
            entity->constructionTimeRemaining -= deltaTime;''', p)
    # save / load the instalment state
    c = sub(c, '''    out << "STY " << storyShownStage_ << '\\n';
''', '''    out << "STY " << storyShownStage_ << '\\n';
    // 2026-11-28 (economy fix): instalment state of unfinished monuments --
    // "MDU <count>" then, per monument, id dueWood dueGold dueFood dueTotal milestone.
    {
        int unfinished = 0;
        for (const auto &e : entities_) {
            if (e->type == EntityType::MONUMENT && e->monumentDueTotal > 0) unfinished++;
        }
        out << "MDU " << unfinished;
        for (const auto &e : entities_) {
            if (e->type != EntityType::MONUMENT || e->monumentDueTotal <= 0) continue;
            out << ' ' << e->id << ' ' << e->monumentDueWood << ' ' << e->monumentDueGold << ' '
                << e->monumentDueFood << ' ' << e->monumentDueTotal << ' ' << e->monumentMilestone;
        }
        out << '\\n';
    }
''', p)
    c = sub(c, '''    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
''', '''    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
    struct MonumentDues { int id, wood, gold, food, total, milestone; };
    std::vector<MonumentDues> loadedMonumentDues;
''', p)
    c = sub(c, '''        } else if (trailingTag == "STY") {''', '''        } else if (trailingTag == "MDU") {
            int count = 0;
            in >> count;
            if (!in || count < 0 || count > 1000) break;
            bool ok = true;
            for (int i = 0; i < count; ++i) {
                MonumentDues d{};
                in >> d.id >> d.wood >> d.gold >> d.food >> d.total >> d.milestone;
                if (!in) { ok = false; break; }
                loadedMonumentDues.push_back(d);
            }
            if (!ok) { loadedMonumentDues.clear(); break; }
        } else if (trailingTag == "STY") {''', p)
    c = sub(c, '''    storyShownStage_ = haveStoryShown ? loadedStoryShownStage : goalStage_ - 1;
''', '''    storyShownStage_ = haveStoryShown ? loadedStoryShownStage : goalStage_ - 1;

    // 2026-11-28 (economy fix): restore what unfinished monuments still owe.
    for (const auto &d : loadedMonumentDues) {
        auto m = findEntity(d.id);
        if (!m || m->type != EntityType::MONUMENT || !m->isUnderConstruction) continue;
        m->monumentDueWood = std::max(0, d.wood);
        m->monumentDueGold = std::max(0, d.gold);
        m->monumentDueFood = std::max(0, d.food);
        m->monumentDueTotal = std::max(0, d.total);
        m->monumentMilestone = d.milestone;
    }
''', p)
    c = sub(c, '''        bool isWealthy = gold_ >= kWealthAttackThreshold || wood_ >= kWealthAttackThreshold ||
                          food_ >= kWealthAttackThreshold;''', '''        // 2026-11-28 (economy fix): wood is plentiful and regrows, so it needs a
        // much bigger pile (3x) before it counts as "riches" worth raiding.
        bool isWealthy = gold_ >= kWealthAttackThreshold || wood_ >= kWealthAttackThreshold * 3.0f ||
                          food_ >= kWealthAttackThreshold;''', p)
    # camel bull / hyena: one kill, then they withdraw (like the Desert Ghoul) instead of
    # camping by the town and killing every villager the player hires.
    c = sub(c, '''                        std::snprintf(msg, sizeof(msg), "A %s killed %s! Keep soldiers near your workers.", name,
                                      victim->type == EntityType::SOLDIER ? "a soldier" : "an undefended villager");
                        pushMessage(msg);
                        entity->alertMessageSent = false;''', '''                        if (victim->type == EntityType::SOLDIER) {
                            // Stays and fights -- otherwise it could never be beaten by an army
                            // arriving a few soldiers at a time (Level 22).
                            std::snprintf(msg, sizeof(msg), "A %s killed a soldier! Send your soldiers in together.", name);
                        } else {
                            std::snprintf(msg, sizeof(msg),
                                          "A %s killed an undefended villager and ran back into the desert. "
                                          "Keep soldiers near your workers.", name);
                            idsToRemove.push_back(entity->id); // economy fix 2026-11-28: withdraws after killing a worker
                        }
                        pushMessage(msg);
                        entity->alertMessageSent = false;''', p)
    # Desert Ghoul: same rule -- it flees after killing a worker, but stays to fight soldiers,
    # so an army arriving a few at a time can still beat it (Level 21 no longer down to luck).
    c = sub(c, '''                        idsToRemove.push_back(entity->id);
                        raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                        char msg[192];
                        std::snprintf(msg, sizeof(msg),
                                      "The desert ghoul crushed %s and withdrew back into the dunes.",
                                      victim->type == EntityType::SOLDIER ? "a soldier" : "an undefended villager");
                        pushMessage(msg);''', '''                        char msg[192];
                        if (victim->type == EntityType::SOLDIER) {
                            // economy fix 2026-11-28: stays and fights the army
                            std::snprintf(msg, sizeof(msg), "The desert ghoul crushed a soldier! Send your soldiers in together.");
                        } else {
                            idsToRemove.push_back(entity->id);
                            raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                            std::snprintf(msg, sizeof(msg),
                                          "The desert ghoul crushed an undefended villager and withdrew back into the dunes.");
                        }
                        pushMessage(msg);''', p)
    return c
edit('cpp/GameLogic.cpp', gl_c)

# ------------------------------------------------------------------ Renderer.cpp
UNDERWAY = 'A Wind Tower is already rising -- it has to be paid off before you start another.'
def deposit_msg(var):
    return (f'''char msg[200];
                        std::snprintf(msg, sizeof(msg),
                                      "To lay a Wind Tower's foundations you need %d wood, %d gold and %d food. "
                                      "The rest is paid in instalments as it rises.",
                                      game_->getMonumentDepositWood({var}), game_->getMonumentDepositGold({var}),
                                      game_->getMonumentDepositFood({var}));
                        showAndroidMessage(msg);''')
def r_c(c, p):
    c = sub(c, '''                    } else {
                        char msg[128];
                        std::snprintf(msg, sizeof(msg),
                                      "Not enough resources. %d wood, %d gold, and %d food needed.",
                                      game_->getMonumentWoodCost(type), game_->getMonumentGoldCost(type),
                                      game_->getMonumentFoodCost(type));
                        showAndroidMessage(msg);
                    }''', f'''                    }} else if (game_->isMonumentUnderway()) {{
                        showAndroidMessage("{UNDERWAY}");
                    }} else {{
                        {deposit_msg('type')}
                    }}''', p)
    c = sub(c, '''                            } else if (!game_->canAffordMonument(selectedMonumentType_)) {
                                char msg[128];
                                std::snprintf(msg, sizeof(msg),
                                              "Not enough resources. %d wood, %d gold, and %d food needed.",
                                              game_->getMonumentWoodCost(selectedMonumentType_),
                                              game_->getMonumentGoldCost(selectedMonumentType_),
                                              game_->getMonumentFoodCost(selectedMonumentType_));
                                showAndroidMessage(msg);''', f'''                            }} else if (game_->isMonumentUnderway()) {{
                                buildMode_ = BuildMode::NONE;
                                showAndroidMessage("{UNDERWAY}");
                            }} else if (!game_->canAffordMonument(selectedMonumentType_)) {{
                                {deposit_msg('selectedMonumentType_')}''', p)
    return c
edit('cpp/Renderer.cpp', r_c)

# ------------------------------------------------------------------ ChronicleStory.kt
def story(k, p):
    k = sub(k, '"Build a Monument.",', '"Build a Wind Tower: lay its foundations, then it is paid off in instalments as it rises.",', p)
    k = sub(k, '"Have 2 Monuments standing.",', '"Have 2 Wind Towers standing.",', p)
    k = sub(k, '"The finale: 3 Monuments, the Palace at level 5, 20 soldiers and 100 victories.",',
               '"The finale: 3 Wind Towers, the Palace at level 5, 20 soldiers and 100 victories.",', p)
    return k
edit('java/com/koh/myapplication/ChronicleStory.kt', story)
for e in extra:
    edit(None, story, path=e)

for path, (text, crlf) in out.items():
    open(path, 'w', newline='').write(text.replace('\n', '\r\n') if crlf else text)
print('economy patch OK:', len(out), 'files')
