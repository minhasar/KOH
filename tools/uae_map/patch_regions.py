"""Step 3 (2026-11-28): uniting the emirates.
Eight regions (Dubai, Sharjah, Ajman, Umm Al Quwain, Ras Al Khaimah, Fujairah + Al Ain, Liwa)
each start with a raider guard camp at the real location. Destroying it claims the region:
an OUTPOST appears and a bonus switches on. Level 25 becomes "unite all seven emirates"
(Abu Dhabi + the six). New Emirates screen (Android) lists them with Show / Send army.
Usage: patch_regions.py <app/src/main dir> [extra ChronicleStory.kt]. Atomic."""
import sys, os, re

base = sys.argv[1]
extra = sys.argv[2:]
def load(p):
    raw = open(p, newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)
def sub(t, old, new, where, count=1):
    n = t.count(old)
    if n != count:
        raise SystemExit(f'{where}: expected {count} match(es), found {n}:\n{old[:220]}')
    return t.replace(old, new)
out = {}
def edit(path, fn):
    t, crlf = out.get(path) or load(path)
    out[path] = (fn(t), crlf)
C = lambda n: os.path.join(base, 'cpp', n)
K = os.path.join(base, 'java/com/koh/myapplication/MainActivity.kt')
S = os.path.join(base, 'java/com/koh/myapplication/ChronicleStory.kt')

# =================================================================== GameLogic.h
def gl_h(h):
    W = 'GameLogic.h'
    h = sub(h, '    MERCHANT,', '''    MERCHANT,
    OUTPOST,    // 2026-11-28: a claimed emirate's fort (see GameLogic::claimRegion())''', W)
    h = sub(h, '    // 2026-11-28 (economy fix): a Monument is paid in instalments while it', '''    // 2026-11-28 (emirates): an ENEMY_CAMP guarding one of the eight regions
    // (GameLogic::kRegionCount) -- excluded from the normal camp cap and growth.
    // -1 for everything else. Restored from the "RGN" save tag.
    int regionId = -1;

    // 2026-11-28 (economy fix): a Monument is paid in instalments while it''', W)
    h = sub(h, '    int getMaxVillagers() const { return kMaxVillagers; }',
               '    // 2026-11-28: Sharjah and Ajman each add 5 (see claimRegion()).\n'
               '    int getMaxVillagers() const { return kMaxVillagers + (regionHeld_[1] ? 5 : 0) + (regionHeld_[2] ? 5 : 0); }', W)
    h = sub(h, '    bool consumeStoryPending(int &outStage);', '''    bool consumeStoryPending(int &outStage);

    // ---- 2026-11-28: uniting the emirates --------------------------------
    // Region ids: 0 Dubai, 1 Sharjah, 2 Ajman, 3 Umm Al Quwain, 4 Ras Al
    // Khaimah, 5 Fujairah (the six emirates besides Abu Dhabi), 6 Al Ain,
    // 7 Liwa (inland regions of Abu Dhabi). Each starts guarded by a raider
    // camp at its real location; destroying the camp claims it.
    static constexpr int kRegionCount = 8;
    static constexpr int kEmirateRegionCount = 6;
    bool isRegionHeld(int region) const {
        return region >= 0 && region < kRegionCount && regionHeld_[region];
    }
    int getEmiratesHeld() const; // Abu Dhabi + claimed emirates, 1..7
    std::string getRegionsSnapshot() const;
    void sendArmyToRegion(int region);
    // Dubai: 50% better market trades.
    int getSellWoodGoldYield() const { return regionHeld_[0] ? kSellWoodGoldYield * 3 / 2 : kSellWoodGoldYield; }
    int getSellFoodGoldYield() const { return regionHeld_[0] ? kSellFoodGoldYield * 3 / 2 : kSellFoodGoldYield; }
    int getBuyWoodYield() const { return regionHeld_[0] ? kBuyWoodYield * 3 / 2 : kBuyWoodYield; }
    int getBuyFoodYield() const { return regionHeld_[0] ? kBuyFoodYield * 3 / 2 : kBuyFoodYield; }''', W)
    h = sub(h, '    void payIntoMonument(Entity &m, float deltaTime);', '''    void payIntoMonument(Entity &m, float deltaTime);
    void initRegions();
    void updateRegions();
    void spawnRegionCamp(int region);
    void claimRegion(int region);
    int regionGoldBonus(int tx, int ty) const;''', W)
    h = sub(h, '    int storyShownStage_ = -1;', '''    int storyShownStage_ = -1;
    // 2026-11-28 (emirates): see kRegionCount. Saved as the "RGN" tag.
    bool regionHeld_[kRegionCount] = {false, false, false, false, false, false, false, false};
    int regionCampId_[kRegionCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float regionX_[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    float regionY_[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<int> pendingRegionClaims_;''', W)
    return h
edit(C('GameLogic.h'), gl_h)

# =================================================================== GameLogic.cpp
REGION_CODE = r'''
// ---- 2026-11-28: uniting the emirates ---------------------------------------
namespace {
struct RegionDef {
    const char *name;
    int col, row;      // map tile of the town (UaeMapData.h)
    int campLevel;     // strength of the raider camp guarding it
    const char *bonus;
    int unlockStage;   // goal stage (0-based) from which raiders hold it and it can be claimed
};
const RegionDef kRegionDefs[GameLogic::kRegionCount] = {
    {"Dubai", UaeMap::kDubaiCol, UaeMap::kDubaiRow, 3, "Market trades give 50% more", 15},
    {"Sharjah", UaeMap::kSharjahCol, UaeMap::kSharjahRow, 3, "+5 villager housing", 15},
    {"Ajman", UaeMap::kAjmanCol, UaeMap::kAjmanRow, 3, "+5 villager housing", 15},
    {"Umm Al Quwain", UaeMap::kUmmAlQuwainCol, UaeMap::kUmmAlQuwainRow, 4, "Pearl beds give +2 gold per dive", 15},
    {"Ras Al Khaimah", UaeMap::kRasAlKhaimahCol, UaeMap::kRasAlKhaimahRow, 5, "+1 gold from every pearl or copper tick", 20},
    {"Fujairah", UaeMap::kFujairahCol, UaeMap::kFujairahRow, 5, "+1 gold from every pearl or copper tick", 20},
    {"Al Ain", UaeMap::kAlAinCol, UaeMap::kAlAinRow, 4, "Wounded soldiers heal twice as fast", 10},
    {"Liwa", UaeMap::kLiwaCol, UaeMap::kLiwaRow, 4, "Farms grow 50% more food", 10},
};
}  // namespace

void GameLogic::initRegions() {
    // Find, for each region, the nearest spot to the real town that a camp
    // (3x3 open ground) fits on and that the army can walk to from the palace.
    int home = getLandComponent((int) std::lround(originX_), (int) std::lround(originY_));
    for (int r = 0; r < kRegionCount; ++r) {
        regionHeld_[r] = false;
        int cx = kRegionDefs[r].col - UaeMap::kStartCol + (int) std::lround(originX_);
        int cy = kRegionDefs[r].row - UaeMap::kStartRow + (int) std::lround(originY_);
        bool found = false;
        for (int rad = 0; rad <= 30 && !found; ++rad) {
            for (int dy = -rad; dy <= rad && !found; ++dy) {
                for (int dx = -rad; dx <= rad && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    int tx = cx + dx, ty = cy + dy;
                    if (getLandComponent(tx, ty) != home) continue;
                    if (!isBuildable(tx, ty, EntityType::ENEMY_CAMP)) continue;
                    regionX_[r] = (float) tx;
                    regionY_[r] = (float) ty;
                    found = true;
                }
            }
        }
        if (!found) { // shouldn't happen on the UAE map; fall back to the town tile itself
            regionX_[r] = (float) cx;
            regionY_[r] = (float) cy;
        }
        regionCampId_[r] = -1; // the camp appears when the story reaches it (updateRegions())
    }
}

void GameLogic::updateRegions() {
    // Raiders seize a region when the story reaches its era: Al Ain and Liwa
    // in Part 3 (Level 11), the coastal emirates in Part 4 (Level 16), Ras Al
    // Khaimah and Fujairah in Part 5 (Level 21).
    for (int r = 0; r < kRegionCount; ++r) {
        if (regionHeld_[r] || regionCampId_[r] >= 0 || goalStage_ < kRegionDefs[r].unlockStage) continue;
        spawnRegionCamp(r);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Raiders have seized %s. Win it for your union -- see Emirates on the story card.",
                      kRegionDefs[r].name);
        pushMessage(msg);
    }
}

void GameLogic::spawnRegionCamp(int r) {
    int level = kRegionDefs[r].campLevel;
    spawnEntity(EntityType::ENEMY_CAMP, regionX_[r], regionY_[r]);
    auto &camp = entities_.back();
    camp->regionId = r;
    camp->level = level;
    // A fortified stronghold: 4x a wild camp of the same level, so uniting the
    // emirates is a campaign (several waves for the far ones), not a sweep.
    camp->health = (kCampHealth + kCampHealthPerLevelUp * (level - 1)) * 4;
    regionCampId_[r] = camp->id;
}

void GameLogic::claimRegion(int r) {
    if (r < 0 || r >= kRegionCount || regionHeld_[r]) return;
    regionHeld_[r] = true;
    regionCampId_[r] = -1;
    spawnEntity(EntityType::OUTPOST, regionX_[r], regionY_[r]);
    xp_ += 50;
    pushFx(FxType::BUILT, regionX_[r], regionY_[r], 0);
    char msg[200];
    if (r < kEmirateRegionCount) {
        std::snprintf(msg, sizeof(msg), "%s has joined your union! %s.", kRegionDefs[r].name, kRegionDefs[r].bonus);
    } else {
        std::snprintf(msg, sizeof(msg), "The %s oasis is yours! %s.", kRegionDefs[r].name, kRegionDefs[r].bonus);
    }
    pushMessage(msg);
    if (r < kEmirateRegionCount && getEmiratesHeld() == 1 + kEmirateRegionCount) {
        pushMessage("All seven emirates stand united!");
    }
}

int GameLogic::getEmiratesHeld() const {
    int held = 1; // Abu Dhabi
    for (int r = 0; r < kEmirateRegionCount; ++r) {
        if (regionHeld_[r]) held++;
    }
    return held;
}

int GameLogic::regionGoldBonus(int tx, int ty) const {
    int bonus = 0;
    if (regionHeld_[4]) bonus += 1; // Ras Al Khaimah
    if (regionHeld_[5]) bonus += 1; // Fujairah
    if (regionHeld_[3] && getTerrain(tx, ty) == TerrainType::COAST) bonus += 2; // Umm Al Quwain: pearls
    return bonus;
}

std::string GameLogic::getRegionsSnapshot() const {
    // "U|<emirates held>|7" then one "R|id|held|name|bonus|x|y|campLevel|isEmirate|unlockLevel|campPresent" per region.
    std::string s = "U|" + std::to_string(getEmiratesHeld()) + "|" + std::to_string(1 + kEmirateRegionCount) + "\n";
    char line[256];
    for (int r = 0; r < kRegionCount; ++r) {
        std::snprintf(line, sizeof(line), "R|%d|%d|%s|%s|%.1f|%.1f|%d|%d|%d|%d\n", r, regionHeld_[r] ? 1 : 0,
                      kRegionDefs[r].name, kRegionDefs[r].bonus, regionX_[r], regionY_[r],
                      kRegionDefs[r].campLevel, r < kEmirateRegionCount ? 1 : 0,
                      kRegionDefs[r].unlockStage + 1, regionCampId_[r] >= 0 ? 1 : 0);
        s += line;
    }
    return s;
}

void GameLogic::sendArmyToRegion(int r) {
    if (r < 0 || r >= kRegionCount || regionHeld_[r]) return;
    auto camp = findEntity(regionCampId_[r]);
    if (!camp) return;
    if (selectAllSoldiers() <= 0) {
        pushMessage("You have no soldiers to send. Hire some from the Army menu first.");
        return;
    }
    handleTap(camp->position.x, camp->position.y); // same as tapping the camp with the army selected
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Your army marches on %s!", kRegionDefs[r].name);
    pushMessage(msg);
}
// -----------------------------------------------------------------------------

TileType GameLogic::getTileType(int x, int y) const {'''

def gl_c(c):
    W = 'GameLogic.cpp'
    c = sub(c, '\nTileType GameLogic::getTileType(int x, int y) const {', REGION_CODE, W)
    c = sub(c, '    ensureExploredAround(originX_, originY_, kInitialExploreRadius);\n}',
               '    ensureExploredAround(originX_, originY_, kInitialExploreRadius);\n'
               '    initRegions(); // 2026-11-28: raider camps guarding the other emirates\n}', W)
    # buildings list: OUTPOST counts as a building everywhere the UAE-map code checks
    c = sub(c, '''    bool isBuilding = placingType == EntityType::TOWN_CENTER || placingType == EntityType::HOUSE ||
                      placingType == EntityType::FARM || placingType == EntityType::MONUMENT ||
                      placingType == EntityType::ENEMY_CAMP;''', '''    bool isBuilding = placingType == EntityType::TOWN_CENTER || placingType == EntityType::HOUSE ||
                      placingType == EntityType::FARM || placingType == EntityType::MONUMENT ||
                      placingType == EntityType::ENEMY_CAMP || placingType == EntityType::OUTPOST;''', W)
    c = sub(c, '''            e->type != EntityType::FARM && e->type != EntityType::MONUMENT &&
            e->type != EntityType::ENEMY_CAMP) {''', '''            e->type != EntityType::FARM && e->type != EntityType::MONUMENT &&
            e->type != EntityType::ENEMY_CAMP && e->type != EntityType::OUTPOST) {''', W)
    c = sub(c, '''                          e->type == EntityType::FARM || e->type == EntityType::MONUMENT ||
                          e->type == EntityType::ENEMY_CAMP;''', '''                          e->type == EntityType::FARM || e->type == EntityType::MONUMENT ||
                          e->type == EntityType::ENEMY_CAMP || e->type == EntityType::OUTPOST;''', W)
    c = sub(c, '        case EntityType::MONUMENT: return 1.1f;', '        case EntityType::MONUMENT: return 1.1f;\n        case EntityType::OUTPOST: return 1.0f;', W)
    # spawns only on land the army can reach (a Ghoul on an islet off Abu Dhabi
    # left defenders milling on the shore)
    c = sub(c, '''        if (!isBuildable(tx, ty, type)) continue;
        spawnEntity(type, (float) tx, (float) ty);''', '''        if (!isBuildable(tx, ty, type)) continue;
        if (getLandComponent(tx, ty) != getLandComponent((int) std::lround(originX_), (int) std::lround(originY_))) continue;
        spawnEntity(type, (float) tx, (float) ty);''', W)
    # region camps: not counted against the normal camp cap, never grow
    c = sub(c, '            case EntityType::ENEMY_CAMP: campCount++; break;',
               '            case EntityType::ENEMY_CAMP: if (entity->regionId < 0) campCount++; break; // region camps are separate', W)
    c = sub(c, '''        if (entity->type != EntityType::ENEMY_CAMP) continue;
        if (entity->level >= kCampMaxLevel) continue;''', '''        if (entity->type != EntityType::ENEMY_CAMP) continue;
        if (entity->regionId >= 0) continue; // emirate guard camps keep their strength
        if (entity->level >= kCampMaxLevel) continue;''', W)
    # claiming: a destroyed region camp queues its region (spawning mid-loop isn't safe)
    c = sub(c, '''                            gold_ += campGoldPayout;''', '''                            gold_ += campGoldPayout;
                            if (target->regionId >= 0) pendingRegionClaims_.push_back(target->regionId);''', W)
    c = sub(c, '''    resolveUnitSeparation();
    // UAE map: undo any overlap push''', '''    for (int r : pendingRegionClaims_) claimRegion(r); // 2026-11-28: emirates
    pendingRegionClaims_.clear();
    updateRegions();

    resolveUnitSeparation();
    // UAE map: undo any overlap push''', W)
    # bonuses
    c = sub(c, '    if (villagerCount >= kMaxVillagers) return false;', '    if (villagerCount >= getMaxVillagers()) return false;', W)
    c = sub(c, '                            if (villagerCount < kMaxVillagers) {', '                            if (villagerCount < getMaxVillagers()) {', W)
    c = sub(c, '    gold_ += kSellWoodGoldYield;', '    gold_ += getSellWoodGoldYield();', W)
    c = sub(c, '    gold_ += kSellFoodGoldYield;', '    gold_ += getSellFoodGoldYield();', W)
    c = sub(c, '    wood_ += kBuyWoodYield;', '    wood_ += getBuyWoodYield();', W)
    c = sub(c, '    food_ += kBuyFoodYield;', '    food_ += getBuyFoodYield();', W)
    # Liwa: farms +50%
    m = re.search(r'\n(\s*)food_ \+= kFarmFoodYield \* entity->level;\n\s*pushFx\(FxType::FOOD, entity->position.x, entity->position.y, kFarmFoodYield \* entity->level\);', c)
    if not m:
        raise SystemExit('farm harvest lines not found')
    ind = m.group(1)
    c = c[:m.start()] + (f'\n{ind}int harvest = kFarmFoodYield * entity->level;'
                          f'\n{ind}if (regionHeld_[7]) harvest = harvest * 3 / 2; // Liwa'
                          f'\n{ind}food_ += harvest;'
                          f'\n{ind}pushFx(FxType::FOOD, entity->position.x, entity->position.y, harvest);') + c[m.end():]
    # gold bonuses (RAK, Fujairah, UAQ pearls)
    m = re.search(r'\n(\s*)gold_ \+= kGatherYield;\n\s*pushFx\(FxType::GOLD, entity->position.x, entity->position.y, kGatherYield\);', c)
    if not m:
        raise SystemExit('gold gather lines not found')
    ind = m.group(1)
    c = c[:m.start()] + (f'\n{ind}int goldTick = kGatherYield + regionGoldBonus(tx, ty); // emirate bonuses'
                          f'\n{ind}gold_ += goldTick;'
                          f'\n{ind}pushFx(FxType::GOLD, entity->position.x, entity->position.y, goldTick);') + c[m.end():]
    # Al Ain: double healing
    c = sub(c, '''                float regenRate = nearPalace ? kHealthRegenPerSecond *
                                                        (1.0f + kPalaceHealRateBonusPerLevel *
                                                                        (float) (palaceLevel - 1))
                                              : 0.0f;''', '''                float regenRate = nearPalace ? kHealthRegenPerSecond *
                                                        (1.0f + kPalaceHealRateBonusPerLevel *
                                                                        (float) (palaceLevel - 1))
                                              : 0.0f;
                if (regionHeld_[6]) regenRate *= 2.0f; // Al Ain''', W)
    # Level 25: unite all seven emirates
    m = re.search(r'\n        case 24: \{\n.*?return components;\n        \}', c, re.S)
    if not m:
        raise SystemExit('Level 25 progress block not found')
    c = c[:m.start()] + '\n        case 24: return getEmiratesHeld(); // 2026-11-28: the Union -- all seven emirates' + c[m.end():]
    c = sub(c, '        case 24: return 4; // the 4 finale components tallied in getGoalProgress()\'s case 24',
               '        case 24: return 1 + kEmirateRegionCount; // Abu Dhabi + the six other emirates', W)
    # save / load
    c = sub(c, '''    out << "STY " << storyShownStage_ << '\\n';
''', '''    out << "STY " << storyShownStage_ << '\\n';
    // 2026-11-28 (emirates): "RGN <count>" then per region: held campId x y.
    out << "RGN " << kRegionCount;
    for (int r = 0; r < kRegionCount; ++r) {
        out << ' ' << (regionHeld_[r] ? 1 : 0) << ' ' << regionCampId_[r] << ' ' << regionX_[r] << ' ' << regionY_[r];
    }
    out << '\\n';
''', W)
    c = sub(c, '''    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
''', '''    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
    bool haveRegions = false;
    int loadedRegionHeld[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    int loadedRegionCamp[kRegionCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float loadedRegionX[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    float loadedRegionY[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
''', W)
    c = sub(c, '''        } else if (trailingTag == "STY") {''', '''        } else if (trailingTag == "RGN") {
            int count = 0;
            in >> count;
            if (!in || count != kRegionCount) break;
            bool ok = true;
            for (int r = 0; r < kRegionCount && ok; ++r) {
                in >> loadedRegionHeld[r] >> loadedRegionCamp[r] >> loadedRegionX[r] >> loadedRegionY[r];
                if (!in) ok = false;
            }
            if (!ok) break;
            haveRegions = true;
        } else if (trailingTag == "STY") {''', W)
    c = sub(c, '''    relocateEntitiesOntoLand(); // saves made before the UAE map
''', '''    relocateEntitiesOntoLand(); // saves made before the UAE map

    // 2026-11-28 (emirates): restore the regions, or set them up for a save
    // from before this feature (or one that lost the tag).
    if (haveRegions) {
        for (int r = 0; r < kRegionCount; ++r) {
            regionHeld_[r] = loadedRegionHeld[r] != 0;
            regionX_[r] = loadedRegionX[r];
            regionY_[r] = loadedRegionY[r];
            regionCampId_[r] = -1;
            if (regionHeld_[r]) continue;
            auto camp = findEntity(loadedRegionCamp[r]);
            if (camp && camp->type == EntityType::ENEMY_CAMP) {
                camp->regionId = r;
                regionCampId_[r] = camp->id;
            } // else: updateRegions() re-creates it once its era is reached
        }
    } else {
        initRegions();
    }
''', W)
    return c
edit(C('GameLogic.cpp'), gl_c)

# =================================================================== Renderer.h / .cpp
def r_h(h):
    return sub(h, '    int modelFxPuff_ = -1;', '    int modelFxPuff_ = -1;\n    int modelOutpost_ = -1; // 2026-11-28: claimed emirate fort', 'Renderer.h')
edit(C('Renderer.h'), r_h)

def r_c(c):
    W = 'Renderer.cpp'
    c = sub(c, '    queueSprite("fx_puff.png", &modelFxPuff_);\n', '    queueSprite("fx_puff.png", &modelFxPuff_);\n    queueSprite("outpost.png", &modelOutpost_);\n', W)
    c = sub(c, '            case EntityType::MERCHANT: modelIndex = modelMerchant_; break;',
               '            case EntityType::MERCHANT: modelIndex = modelMerchant_; break;\n'
               '            case EntityType::OUTPOST: modelIndex = modelOutpost_; break;', W)
    c = sub(c, '''                           entity->type == EntityType::ENEMY_CAMP ||
                           entity->type == EntityType::MONUMENT);''', '''                           entity->type == EntityType::ENEMY_CAMP ||
                           entity->type == EntityType::MONUMENT ||
                           entity->type == EntityType::OUTPOST);''', W)
    c = sub(c, '        if (entity->type == EntityType::ENEMY_CAMP) baseScale *= 2.25f;',
               '        if (entity->type == EntityType::ENEMY_CAMP) baseScale *= 2.25f;\n'
               '        if (entity->type == EntityType::OUTPOST) baseScale *= 2.6f;', W)
    # market popup shows the real (Dubai-boosted) yields
    c = sub(c, 'GameLogic::kSellWoodGoldYield, game_->getWood()', 'game_->getSellWoodGoldYield(), game_->getWood()', W)
    c = sub(c, 'GameLogic::kSellFoodGoldYield, game_->getFood()', 'game_->getSellFoodGoldYield(), game_->getFood()', W)
    c = sub(c, 'GameLogic::kBuyWoodYield, affordBuy, false);', 'game_->getBuyWoodYield(), affordBuy, false);', W)
    c = sub(c, 'GameLogic::kBuyFoodYield, affordBuy, false);', 'game_->getBuyFoodYield(), affordBuy, false);', W)
    return c
edit(C('Renderer.cpp'), r_c)

# =================================================================== main.cpp (JNI bridge)
def m_c(c):
    W = 'main.cpp'
    c = sub(c, 'static std::atomic<int> gBlessingRequestIndex{-1};', '''static std::atomic<int> gBlessingRequestIndex{-1};

// 2026-11-28 (emirates): Emirates screen data (GameLogic::getRegionsSnapshot(),
// refreshed on the game thread like gAchievementsSnapshot) and its
// "Send army" request (region id, -1 = none), consumed on the game thread.
static std::mutex gRegionsMutex;
static std::string gRegionsSnapshot;
static std::atomic<int> gSendArmyRegion{-1};''', W)
    c = sub(c, '''static void invokeAncestorBlessingIfRequested() {''', '''static void sendArmyToRegionIfRequested() {
    int region = gSendArmyRegion.exchange(-1);
    if (region < 0 || !gGame) return;
    gGame->sendArmyToRegion(region);
}

static void invokeAncestorBlessingIfRequested() {''', W)
    c = sub(c, '        invokeAncestorBlessingIfRequested();\n', '        invokeAncestorBlessingIfRequested();\n        sendArmyToRegionIfRequested();\n', W)
    c = sub(c, '''                gAchievementsSnapshot = std::move(achievementsSnapshot);
            }''', '''                gAchievementsSnapshot = std::move(achievementsSnapshot);
            }
            std::string regionsSnapshot = gGame->getRegionsSnapshot();
            {
                std::lock_guard<std::mutex> lock(gRegionsMutex);
                gRegionsSnapshot = std::move(regionsSnapshot);
            }''', W)
    c = sub(c, '''JNIEXPORT void JNICALL
Java_com_koh_myapplication_MainActivity_nativeInvokeAncestorBlessing(JNIEnv *env, jobject activity,
                                                                      jint fallenHeroIndex) {
    gBlessingRequestIndex.store((int) fallenHeroIndex);
}''', '''JNIEXPORT void JNICALL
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
}''', W)
    return c
edit(C('main.cpp'), m_c)

# =================================================================== MainActivity.kt
EMIRATES_KT = r'''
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
'''

def kt(k):
    W = 'MainActivity.kt'
    k = sub(k, '\n    // --- Achievements screen (2026-10-17) -----------------------------------\n',
            EMIRATES_KT + '\n    // --- Achievements screen (2026-10-17) -----------------------------------\n', W)
    # an "Emirates n/7" pill in the Chronicle header, left of the level counter
    k = sub(k, '''        header.addView(TextView(this).apply {
            text = if (isEpilogue) "Epilogue" else "Level ${index + 1} of ${lastIndex}"''', '''        header.addView(TextView(this).apply {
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
            text = if (isEpilogue) "Epilogue" else "Level ${index + 1} of ${lastIndex}"''', W)
    k = sub(k, '''            "Tap the Level strip under the top banner to read your chapter of the story.",''',
               '''            "Tap the Level strip under the top banner to read your chapter of the story.",
            "From the story card, open Emirates to find the other emirates. Clear each one's raider camp to unite it with yours.",''', W)
    return k
edit(K, kt)

# =================================================================== ChronicleStory.kt
def story(k):
    W = 'ChronicleStory.kt'
    k = sub(k, '"The finale: 3 Wind Towers, the Palace at level 5, 20 soldiers and 100 victories.",',
               '"Unite all seven emirates: clear the raider camps guarding Dubai, Sharjah, Ajman, Umm Al Quwain, Ras Al Khaimah and Fujairah (open Emirates above).",', W)
    k = sub(k, '"Camel caravans link the coast to the date oases of Liwa and the springs of Al Ain. Keeping those routes safe brings trade, friendship and loyalty.",',
               '"Camel caravans link the coast to the date oases of Liwa and the springs of Al Ain. Keeping those routes safe brings trade, friendship and loyalty. Raiders hold both oases for now -- open Emirates on this card to see them.",', W)
    return k
edit(S, story)
for e in extra:
    edit(e, story)

for p, (t, crlf) in out.items():
    open(p, 'w', newline='').write(t.replace('\n', '\r\n') if crlf else t)
print('regions patch OK:', len(out), 'files')
