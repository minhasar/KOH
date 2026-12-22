#ifndef KOH_GAMELOGIC_H
#define KOH_GAMELOGIC_H

#include <vector>
#include <string>
#include <memory>
#include <unordered_map>
#include <cstdint>

enum class TileType {
    GRASS,
    WOOD,
    GOLD
    // 2026-09-08: FISH removed -- fishing was pulled out entirely per the
    // user's request. TileType is not persisted (see saveToFile()'s
    // comment), so removing a value here carries none of the save-format
    // risk an EntityType/SoldierType/etc. removal would.
};

struct Vector2f {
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

// 2026-11-28: the world is now a fixed map of the UAE (UaeMapData.h, generated
// from Natural Earth boundaries by make_map.py), 1 tile = 1 km, starting on Abu
// Dhabi island. Terrain is the ground layer; TileType (below) stays the
// resource layer on top of it (GRASS = "no resource here"). Values must match
// the codes written by make_map.py.
enum class TerrainType : unsigned char {
    SEA = 0,       // not walkable
    DESERT = 1,    // open sand: walkable, buildable
    COAST = 2,     // beach: walkable, buildable; pearl beds offshore
    MOUNTAIN = 3,  // Hajar range / Jebel Hafeet: walkable, not buildable; copper
    OASIS = 4,     // date-palm groves (Liwa, Al Ain, Dhaid, Hatta): walkable, buildable
    MANGROVE = 5,  // mangrove shore: walkable, not buildable; wood
    BORDER = 6,    // neighbouring country: not walkable
    SABKHA = 7     // salt flat: walkable, not buildable, barren
};

// Appended to in this order as features were added -- never reordered, since
// an entity's type is persisted as a raw int in the save file (see
// GameLogic::saveToFile/loadFromFile) and reordering would silently
// misinterpret every existing player's save.
enum class EntityType {
    VILLAGER,
    SOLDIER,
    TOWN_CENTER,
    HOUSE,      // unlocked once 200 wood has been gathered; required before hiring workers
    FARM,       // bought with gold; once built, can be assigned a crop to produce food
    ENEMY_CAMP, // hostile, stationary; a soldier standing next to one fights it over time
    WOLF,       // hostile wildlife; threatens nearby villagers' food if left unchecked
    SHEEP,      // passive wildlife; a soldier can hunt one for food
    RAIDER,     // hostile, mobile; marches on a House/Farm to destroy it and steal resources
    GIANT_APE,  // rare hostile mini-boss; far tougher than a wolf/camp, big reward on defeat
    MONUMENT,   // purely decorative "wonder" -- see MonumentType; costly, no gameplay effect
    ROCK,       // purely decorative map clutter -- selectable, instantly clearable by a tap, no combat
    ELEPHANT,   // rare hostile wildlife -- roughly as strong as 5 foot soldiers combined, tanky
    BEAR,       // rare hostile wildlife -- roughly as strong as 5 foot soldiers combined, aggressive
    RABBIT,     // passive wildlife like SHEEP, but wanders on its own and is quicker/lower-value to catch
    CHICKEN,    // 2026-09-09: passive, stationary, spawns near the player's own Farms rather than
                // randomly across the map -- a VILLAGER (not a soldier) catches one for a small,
                // quick food reward, see the CHICKEN branch in handleTap() and the VILLAGER branch
                // in update()
    MERCHANT,
    OUTPOST,    // 2026-11-28: a claimed emirate's fort (see GameLogic::claimRegion())   // 2026-09-10: a rare, harmless wandering-event spawn -- appears at random on the
                // map every so often and sits there until tapped, at which point it hands over a
                // one-time bonus of gold/food/wood and disappears. See kMerchantSpawnIntervalSeconds,
                // trySpawnMerchant(), and the MERCHANT branch in handleTap().
    // 2026-09-08 bugfix: sentinel, always kept last. loadFromFile()'s
    // corruption-range check used to hard-code "the last real value" as its
    // upper bound and silently forgot to move that bound the last four times
    // this enum grew -- which meant a save containing even one entity of a
    // newly-added type (e.g. a rock or rabbit) failed the check and the
    // *entire* save was discarded on next load. Bounding against _COUNT
    // instead means a future append here can never cause that regression
    // again, since _COUNT always tracks the true end of the enum
    // automatically. Never given an explicit persisted meaning of its own.
    _COUNT
};

enum class CropType {
    NONE,
    WHEAT,
    CORN,
    PUMPKIN
};

// Which decorative wonder a MONUMENT entity is (see Entity::monumentType and
// GameLogic::tryBuildMonument).
//
// 2026-09-09: per the user's request, TAJ_MAHAL/BURJ_KHALIFA/CAR/PARK/
// HEALING_FOUNTAIN were removed entirely, leaving only EIFFEL_TOWER. This is
// NOT append-only like the rest of the file's save-persisted enums --
// removing entries renumbers everything after them, which would silently
// reinterpret an old save's monumentType int as the wrong wonder. Since
// EIFFEL_TOWER already happened to sit before every removed value except
// TAJ_MAHAL/BURJ_KHALIFA, its persisted int changed from 2 to 0; see
// loadFromFile()'s MONUMENT handling, which now drops (rather than
// misinterprets, or rejects the whole save over) any entity whose saved
// monumentTypeInt doesn't match this trimmed enum -- an old save's Taj
// Mahal/Burj Khalifa/Car/Park/Healing Fountain simply won't reappear.
// _COUNT is a sentinel, always kept last, same convention as EntityType/
// SoldierType's own _COUNT (see EntityType's doc comment for why).
enum class MonumentType {
    EIFFEL_TOWER,
    _COUNT
};

// Which unit art/stats a SOLDIER entity uses (see GameLogic::getSoldierAttack/
// getSoldierGoldCost/getSoldierWoodCost). Also persisted as a raw int in the
// save file, so likewise append-only.
//
// 2026-09-09: KING_KONG appended per the user's request for an evolution
// chain -- never hired directly (see GameLogic::tryHireSoldier/canHireSoldier,
// which only ever offer FOOT/ARCHER/CAVALIER), only reached by repeatedly
// upgrading a Cavalier to max level and upgrading once more (see
// GameLogic::tryUpgradeEntity). Reuses the Giant Ape's own art/theme --
// see Renderer.cpp's SOLDIER sprite-selection switch.
//
// _COUNT is a sentinel, always kept last, exactly like EntityType::_COUNT
// (see its own doc comment for why) -- loadFromFile()'s corruption-range
// check bounds soldierTypeInt against this instead of a hard-coded "last
// real value", so appending KING_KONG here didn't repeat the exact bug that
// sentinel was added to EntityType to prevent.
enum class SoldierType {
    FOOT,
    ARCHER,
    CAVALIER,
    KING_KONG,
    _COUNT
};

// 2026-09-11: a fixed, one-time list of milestone trophies, per the user's
// request for "an achievements icon in the top banner, where the user can
// see all the trophies for achievement in a popup screen" -- see
// GameLogic::updateAchievements()/isAchievementUnlocked() and the
// Achievements popup in Renderer.cpp. Each is persisted as a single bit in
// the save file's optional trailing "AC <bits>" field (see
// saveToFile()/loadFromFile()), so exactly like EntityType/SoldierType
// above this is append-only -- a new trophy always goes at the end, never
// inserted or reordered, or an existing player's already-earned trophies
// would silently reshuffle onto the wrong badge. _COUNT is the same
// sentinel convention as EntityType::_COUNT (see its doc comment for why),
// and also caps this list at a hard 32 so it always fits the uint32_t
// bitmask used for persistence.
enum class AchievementId {
    FIRST_HOUSE,      // Build your first House
    FIRST_FARM,       // Build your first Farm
    KINGDOM_COMPLETE, // Reach the final stage of the goal ladder
    MONSTER_HUNTER,   // Defeat 10 enemies (lifetime total)
    WARLORD,          // Defeat 50 enemies (lifetime total)
    RISING_HERO,      // Reach 1000 XP
    GRAND_WONDER,     // Build a Monument
    ELITE_WARRIOR,    // Evolve a soldier all the way to King Kong tier
    GRAND_PALACE,     // Upgrade the Palace to its max level
    FULL_ARMY,        // Reach the maximum soldier count
    // 2026-09-27: two more, tied to the 25-level ladder added the same day
    // (see getGoalStage()'s doc comment) -- per the user's request for an
    // achievement trail through the new levels rather than just the one
    // renumbered KINGDOM_COMPLETE at the very end. Appended here (append-
    // only, same rule as every entry above), not inserted near
    // KINGDOM_COMPLETE, so no existing player's already-earned trophy bits
    // shift onto the wrong badge.
    LEVEL_10,         // Reach Level 10 of the 25-level ladder
    LEVEL_20,         // Reach Level 20 of the 25-level ladder
    _COUNT
};

struct Entity {
    int id;
    EntityType type;
    Vector2f position;
    Vector2f targetPosition;
    bool isMoving = false;
    float speed = 2.5f; // tiles per second
    int health = 100;
    bool isSelected = false;

    // VILLAGER/SOLDIER-only: true for as long as this unit is currently
    // benefiting from the passive palace-proximity health regen this frame
    // (see update()'s kPalaceHealRadius block) -- i.e. it's wounded, not
    // actively fighting, and standing near the town center. The renderer
    // polls this every frame (not a one-shot event) to draw a small looping
    // "healing" animation above the unit for as long as it stays true, and
    // stop the moment it either finishes healing or leaves palace range.
    bool isHealing = false;

    // 2026-09-08 bugfix: fractional carry-over for the passive palace heal
    // above -- kHealthRegenPerSecond (4.0) times a typical ~0.016s frame
    // delta is ~0.067, which std::lround() to a plain int rounds down to 0
    // on essentially every single frame at a normal framerate, so health
    // was silently never actually increasing in practice (only an unusually
    // long/lagged frame could ever push a single tick's delta up to the
    // 0.5 rounding threshold). This accumulates the fractional amount frame
    // to frame and only applies whole points of health once enough has
    // built up, so the regen rate is correct on average regardless of
    // framerate. Reset to 0 whenever this unit isn't actively healing this
    // frame (see update()) so a stale leftover can't cause a delayed jump
    // once healing resumes later. Deliberately not persisted -- same
    // reasoning as the other transient per-frame combat fields.
    float healRegenAccumulator = 0.0f;

    float gatherTimer = 0.0f; // seconds accumulated toward the next resource tick

    // Set each frame by GameLogic::update() so the renderer can show a
    // chopping/mining/attack/hunt animation instead of a static idle pose.
    // Doubles as a generic "busy" flag for a SOLDIER mid-combat or mid-hunt.
    bool isGathering = false;
    TileType gatheringType = TileType::GRASS;

    // Construction: buildings (HOUSE, FARM) start under construction and
    // become usable once constructionTimeRemaining reaches zero.
    bool isUnderConstruction = false;
    float constructionTimeRemaining = 0.0f;
    float constructionDuration = 0.0f;

    // Farm-only state.
    CropType plantedCrop = CropType::NONE;
    float farmGrowTimer = 0.0f;

    // Villager/soldier/building upgrade level (1-based) and, for a villager,
    // the queue of extra tree/gold tiles it's been told to work after
    // whatever it's doing right now -- tapping a resource tile while this
    // unit is already busy appends here instead of interrupting it.
    // GameLogic::update() pops the front once the unit goes idle. Capacity
    // grows with level (see GameLogic::getMaxQueueForLevel), so upgrading a
    // villager isn't just "faster", it can also be handed a longer work list
    // up front.
    int level = 1;
    std::vector<Vector2f> jobQueue;

    // SOLDIER-only: which unit art/stats this soldier uses (see
    // GameLogic::getSoldierAttack/getSoldierGoldCost/getSoldierWoodCost).
    SoldierType soldierType = SoldierType::FOOT;

    // MONUMENT-only: which decorative wonder this is (see GameLogic::
    // tryBuildMonument). Meaningless for every other entity type.
    MonumentType monumentType = MonumentType::EIFFEL_TOWER;

    // Generic per-entity action timer, reused for two unrelated purposes
    // depending on type: a SOLDIER standing next to a hostile/huntable
    // target uses it to pace combat/hunt ticks (see update()); a WOLF uses
    // it to pace its own periodic "threaten nearby villagers" check. Kept
    // separate from gatherTimer (villager-specific) for clarity.
    float actionTimer = 0.0f;

    // VILLAGER-only: which of up to 3 player-defined work groups this
    // villager belongs to (0 = ungrouped). Set by GameLogic::assignGroup()
    // from the renderer's rectangle-select gesture. When teamwork mode is
    // engaged, a grouped villager only auto-works its group's assigned
    // resource (see GameLogic::getGroupTask/cycleGroupTask) instead of the
    // ungrouped "nearest wood or gold" behavior -- an ungrouped villager
    // (groupId 0) is unaffected by any of this.
    int groupId = 0;

    // VILLAGER/SOLDIER-only: true once this specific unit has been given a
    // direct player order (a move, a gather/job-queue tile, or a soldier
    // attack/move-to-target order) while teamwork mode was engaged -- see
    // GameLogic::issueCommand()/handleTap() for where this gets set, and the
    // teamwork auto-work blocks in update() (villager idle-work search,
    // soldier idle-hostile search), which both skip an entity with this set
    // instead of overriding wherever the player just sent it. Cleared for
    // every entity the moment teamwork mode is turned back on (see
    // setTeamworkEnabled()), which is the only thing that re-engages a
    // disengaged unit -- toggling this single unit's selection again does
    // not.
    bool teamworkDisengaged = false;

    // Movement realism: which way this unit is currently facing (true =
    // facing/moving toward -X/"left" on screen), so the renderer can mirror
    // its sprite horizontally instead of every unit always facing the same
    // fixed direction regardless of where it's actually walking. Updated
    // in-stride whenever the unit is moving (see update()); holds its last
    // value while stationary so an idle unit keeps facing the way it was
    // last walking rather than snapping back to a default orientation.
    bool facingLeft = false;

    // Movement realism: 0.0-1.0 fraction of this unit's full speed it's
    // currently allowed to move at. Ramps up from 0 toward 1 over roughly a
    // third of a second after a move starts (see kMoveAccelerationPerSecond
    // in update()) instead of snapping instantly to full speed, and eases
    // back down as the unit nears its destination instead of stopping dead
    // -- together these read as a believable start/stop rather than a
    // teleport-speed walk cycle. Reset to 0 whenever the unit isn't moving,
    // so the next move always ramps up from a standstill.
    float currentSpeedFrac = 0.0f;

    // Generic one-shot "already warned the player about this ongoing
    // situation" latch -- currently used by a WOLF mid-attack on a
    // villager so the "a wolf is attacking a villager" Toast fires once per
    // engagement instead of every combat tick (kCombatTickSeconds) for as
    // long as the fight lasts, which used to spam a new message every
    // second. Reset to false whenever the situation it was guarding ends
    // (see the WOLF branch in update()).
    bool alertMessageSent = false;

    // SOLDIER-only, 2026-09-08: true while this soldier has broken off
    // fighting/hunting and is heading to (or resting at) the palace to heal
    // up, because its health dropped below kSoldierRetreatHealthFraction of
    // max -- see the SOLDIER branch in update(). Cleared automatically once
    // health reaches max again, or immediately if the player gives this
    // soldier a direct order (mirrors teamworkDisengaged's "player command
    // wins" behavior -- see issueCommand()/handleTap()). Deliberately not
    // persisted, same reasoning as teamworkDisengaged/alertMessageSent not
    // being persisted -- it's transient in-session combat state, not
    // meaningful to restore across a save/reload.
    bool retreatingToHeal = false;

    // 2026-09-11 bugfix ("still getting stuck at some obstacles and they
    // don't stand idle -- they keep continuing in the running motion"):
    // periodic progress tracking used by update()'s stuck-detection check
    // (see kStuckCheckIntervalSeconds/kStuckMinProgress/kStuckStrikesLimit
    // in GameLogic.cpp). stuckCheckDistance holds the distance-to-target
    // recorded at the last check (-1 means "not currently tracking", which
    // is how it sits whenever the unit isn't moving); stuckTimer counts up
    // to the next check; stuckStrikes counts consecutive checks with no
    // meaningful progress. All three reset to their defaults the instant
    // the unit stops moving (arrival, a fresh order, or giving up), so
    // every new move starts tracking from scratch.
    float stuckCheckDistance = -1.0f;
    float stuckTimer = 0.0f;
    int stuckStrikes = 0;

    // SOLDIER-only, 2026-09-11: individual battle record, per the user's
    // request for units that build their own reputation instead of being
    // fully interchangeable (most RTS games treat every soldier as an
    // anonymous, disposable number). kills counts this specific soldier's
    // own kills (separate from GameLogic::totalKills_, which is a running
    // total across every soldier). veteranRank is 0 (ordinary) until kills
    // crosses kVeteranKillsThreshold (1 = Veteran), then
    // kEliteKillsThreshold (2 = Elite) -- see the promotion check in
    // update()'s combat block, which is also where the attack/max-health
    // bonus these ranks grant is applied (see GameLogic::getVeteranBonusFrac).
    // nameIndex is -1 until this soldier first reaches Veteran rank, then a
    // fixed index into the kVeteranNameCount-name pool (see
    // GameLogic::getVeteranName), assigned once and kept for the rest of
    // this soldier's life -- and remembered afterward too, if it falls (see
    // GameLogic::fallenHeroes_). Persisted via the save file's optional
    // trailing "VET" tag (see saveToFile()/loadFromFile()) rather than
    // added to this struct's fixed-position save line, so adding this
    // feature never required a save-format version bump (which would have
    // discarded every existing player's save -- see kSaveFormatVersion's
    // own doc comment for why that matters).
    int kills = 0;
    int veteranRank = 0;
    int nameIndex = -1;

    // 2026-11-28 (emirates): an ENEMY_CAMP guarding one of the eight regions
    // (GameLogic::kRegionCount) -- excluded from the normal camp cap and growth.
    // -1 for everything else. Restored from the "RGN" save tag.
    int regionId = -1;

    // 2026-11-28 (economy fix): a Monument is paid in instalments while it
    // rises (see GameLogic::payIntoMonument()). What is still owed, the total
    // owed after the deposit, sub-unit payment carry, and the last 25% step
    // announced. All zero for a fully paid monument (and for old saves).
    int monumentDueWood = 0;
    int monumentDueGold = 0;
    int monumentDueFood = 0;
    int monumentDueTotal = 0;
    float monumentPayCarry = 0.0f;
    int monumentMilestone = 0;

    // 2026-11-28 (UAE map): terrain-aware routing. When the straight line to
    // targetPosition crosses water or a border, update() plans a tile path (A*)
    // and walks these waypoints first; empty means "walk straight". Planned
    // for routeTarget; re-planned when the target moves more than a tile.
    std::vector<Vector2f> route;
    Vector2f routeTarget{0.0f, 0.0f};
    bool routePlanned = false;
    int routeForcedReplans = 0;
    // Last position on walkable ground -- anything that shoves a unit into the
    // sea (overlap pushes) is undone back to here at the end of update().
    Vector2f lastLandPosition{0.0f, 0.0f};
    bool hasLastLand = false;

    Entity(int id, EntityType type, float x, float y)
        : id(id), type(type), position({x, y}), targetPosition({x, y}) {}
};

class GameLogic {
public:
    GameLogic(int width, int height);

    /*!
     * 2026-09-09: factory reset, per the user's request -- wipes every
     * entity (villagers, soldiers, houses, farms, the Eiffel Tower, wolves,
     * raiders, everything) and resets wood/gold/food/xp ("the scores") back
     * to zero, leaving the player with a fresh town center and a single
     * starting villager, exactly like a brand-new game. Implemented by
     * move-assigning a freshly constructed GameLogic over *this, so every
     * member (including ones added later) is reset without this function
     * needing to know about each one individually -- the same 20x20 map
     * size main.cpp's ensureGameCreated() constructs with. Does NOT touch
     * the save file on disk itself; the caller (see main.cpp's
     * gFactoryResetRequested handling) is responsible for immediately
     * saving this fresh state so a reset survives the next launch, and the
     * hero name (a separate, Kotlin-side SharedPreferences concept -- see
     * MainActivity's KEY_HERO_NAME) is reset by the caller too.
     */
    void resetToDefaults() { *this = GameLogic(20, 20); }

    void update(float deltaTime);

    /*!
     * Handles a single tap/click at the given game-space coordinate.
     * If the tap lands on a FARM, it cycles that farm's planted crop
     * (once construction is finished). If it lands on another entity,
     * that entity becomes the sole selection. Otherwise, if something is
     * already selected, the selection is issued a move command to the
     * tapped location. Tapping empty space with nothing selected does
     * nothing.
     */
    void handleTap(float x, float y);

    void selectEntity(float x, float y);
    void issueCommand(float x, float y);
    bool hasSelection() const;
    std::shared_ptr<Entity> getSelectedEntity() const; // the sole selected entity, or nullptr

    /*!
     * Selects every living villager (and deselects everything else), so the
     * very next handleTap() -- on a resource tile or open ground -- sends
     * the whole workforce there at once. Returns the count selected, for the
     * caller's confirmation Toast.
     *
     * 2026-09-09: also immediately walks the whole selected group into a
     * tidy, non-overlapping grid formation centered on wherever they
     * currently are (see arrangeInGrid()'s doc comment), per the user's
     * request -- previously "Select Peasants"/"Select Soldiers" only
     * selected, leaving the whole crowd exactly where it already was,
     * however overlapped. A player tap right after still overrides this
     * (same "last order wins" behavior as any other move command), so this
     * doesn't get in the way of the existing "select then send them
     * somewhere" flow -- it just gives the player a clean, readable lineup
     * to look at if they pause before their next tap.
     */
    int selectAllVillagers();

    /*! Same as selectAllVillagers(), but for every living soldier. */
    int selectAllSoldiers();

    /*!
     * Box/"marquee" select: selects every living villager and soldier whose
     * position falls within the given game-space rectangle (and deselects
     * everything else), so the player can drag a box around a mixed knot of
     * units on the battlefield instead of only "everyone" (selectAll*) or a
     * single tap. Mirrors assignGroup()'s rectangle-membership test, but
     * covers both unit types and actually selects (issueCommand-able)
     * rather than assigning a work group. Returns the number selected.
     */
    int selectInRect(float minX, float minY, float maxX, float maxY);

    /*!
     * Finds the closest entity to (x, y) within maxDist, or nullptr if none
     * is that close. Used by the renderer for tap-adjacent lookups that
     * don't go through the selection/command flow (e.g. the group rectangle-
     * select gesture's live preview).
     */
    std::shared_ptr<Entity> findEntityNear(float x, float y, float maxDist) const;

    /*!
     * Attempts to spend gold upgrading the given entity (a villager,
     * soldier, house, farm, or the town center/palace) one level. Cost is
     * getUpgradeCost(entity->level) gold. A higher level moves/gathers/
     * attacks faster (villager/soldier), yields more (house capacity, farm
     * food), or -- 2026-09-11, per the user's request to "add option to
     * upgrade the palace too" -- widens and speeds up the palace's own
     * passive heal-radius aura (see kPalaceHealRadiusBonusPerLevel/
     * kPalaceHealRateBonusPerLevel and the heal-regen block in update()).
     * Returns true if the upgrade happened.
     *
     * 2026-09-09: a VILLAGER or SOLDIER upgraded once more at max level
     * (kMaxUpgradeLevel) doesn't just cap out -- it evolves into the next
     * tier of the chain instead, resetting to level 1 so the new tier can
     * itself be upgraded all the way up again: VILLAGER -> Foot Soldier ->
     * Archer -> Cavalier -> King Kong, per the user's request. A House/Farm/
     * TOWN_CENTER still simply caps out at max level (no evolution chain for
     * those).
     * Blocked (returns false, spends nothing) if evolving a villager into a
     * soldier would push the army past kMaxSoldiers -- see getSoldierCount()/
     * getMaxSoldiers().
     */
    bool tryUpgradeEntity(int entityId);
    int getUpgradeCost(int currentLevel) const;
    int getMaxQueueForLevel(int level) const;

    /*!
     * 2026-09-11: the town center/palace's own upgrade level (see
     * tryUpgradeEntity() above) -- 1 if no TOWN_CENTER exists yet (shouldn't
     * normally happen; every game starts with one). Used by the heal-regen
     * block in update() to scale kPalaceHealRadius/kHealthRegenPerSecond,
     * and by the renderer's person-info popup to show the palace's level
     * like any other upgradable entity.
     */
    int getTownCenterLevel() const;
    std::shared_ptr<Entity> findEntity(int entityId) const;

    /*!
     * 2026-09-09: demolishes a player-built structure -- a HOUSE, FARM, or
     * MONUMENT -- per the user's request for a way to delete/destruct an
     * asset instead of being stuck with a bad placement forever. Deliberately
     * scoped to structures only: a VILLAGER/SOLDIER is a unit, not an asset,
     * and TOWN_CENTER is the one building the whole game depends on, so
     * neither is demolishable through this. No resource refund (matches
     * ROCK-clearing's own "no partial credit" precedent) and no confirmation
     * step here -- the renderer's person popup is expected to gate this
     * behind its own explicit Delete button tap, same as the upgrade button.
     * Clears selection on success. Returns true if something was removed.
     */
    bool tryDeleteEntity(int entityId);

    /*!
     * 2026-09-10: attempts to repair a damaged House/Farm (see
     * kBuildingRepairGoldCost's doc comment) -- called from the HOUSE/FARM
     * branches in handleTap() when the tapped building's health is below
     * kBuildingMaxHealth. Deducts the flat gold cost, restores health to
     * full, and pushes a confirmation Toast; a no-op (returns false) if
     * gold_ is short, so the caller can fall through to that building's
     * normal tap behavior (selecting it / cycling a farm's crop) instead.
     */
    bool tryRepairBuilding(const std::shared_ptr<Entity> &building);

    // True once, the first time food_ runs low relative to the number of
    // mouths to feed since the last time this was checked -- the renderer
    // polls this once per frame and shows a native Toast when it fires,
    // then it resets. See update()'s food-alert timer.
    bool consumeFoodAlertPending();

    /*!
     * True once, the moment a build-placement (House/Farm) sound effect
     * should play -- the renderer polls this once per frame (see Renderer::
     * render()) and fires the native build sound, then it resets.
     */
    bool consumeBuildSoundPending();

    /*!
     * 2026-10-17: one-shot "a special sound should play" signals, polled
     * by the renderer once per frame like consumeBuildSoundPending() --
     * a short fanfare when the kingdom reaches a new level, and a chime when
     * an achievement is earned (which previously reused the build sound).
     * Not raised during offline catch-up, so reopening the app doesn't
     * start with a burst of sounds for things that happened while away.
     */
    bool consumeLevelUpSoundPending();
    // 2026-11-28 (UAE story): true once per newly reached level (and once for
    // level 1 in a fresh game) -- outStage is the 0-based goal stage whose
    // Chronicle chapter should be shown. Never fires during offline catch-up.
    bool consumeStoryPending(int &outStage);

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
    int getBuyFoodYield() const { return regionHeld_[0] ? kBuyFoodYield * 3 / 2 : kBuyFoodYield; }
    // 2026-11-28 ("juice"): hands the renderer every effect event since the last call.
    void takeFxEvents(std::vector<FxEvent> &out) {
        out.swap(fxEvents_);
        fxEvents_.clear();
    }
    bool consumeAchievementSoundPending();

    /*!
     * True for as long as at least one villager is actively chopping wood
     * right now -- unlike consumeBuildSoundPending()'s one-shot pending
     * flag, this is a live query the renderer polls every frame to start/
     * stop a looping chop sound exactly in sync with the actual chopping
     * (see Renderer::render()'s edge-detection block).
     */
    bool isAnyoneChoppingWood() const;

    /*!
     * Pops and returns the oldest queued native-Toast message (camp/wolf
     * combat results, hunt results, teamwork mode toggles, etc.), if any.
     * The renderer polls this once per frame and shows whatever comes back.
     */
    bool consumePendingMessage(std::string &outMessage);

    /*!
     * True once, the moment an enemy camp falls -- the renderer polls this
     * once per frame to trigger its brief celebration visual effect at the
     * camp's former position.
     */
    bool consumeCampConquestCelebration(float &outX, float &outY);

    /*!
     * True once, the moment the specific enemy camp targeted by
     * startChallenge() falls -- distinct from consumeCampConquestCelebration
     * (which fires for *any* camp kill) so the renderer can play a bigger,
     * separate fireworks/cheering effect only for a challenge win, layered
     * on top of the ordinary camp-conquest burst rather than replacing it.
     */
    bool consumeChallengeVictory(float &outX, float &outY);

    // --- Construction & economy actions, driven by the UI buttons ---

    /*!
     * Attempts to place a House at the given tile (rounded to the nearest
     * integer coordinate). Costs kWoodCostHouse wood, requires the tile to
     * be empty grass. Returns true if construction started.
     */
    bool tryBuildHouse(float x, float y);

    /*!
     * Attempts to place a Farm at the given tile. Costs kWoodCostFarm wood
     * and kGoldCostFarm gold, requires the tile to be empty grass. Returns
     * true if construction started.
     */
    bool tryBuildFarm(float x, float y);

    /*!
     * Attempts to place a decorative "wonder" Monument at the given tile --
     * purely cosmetic, no gameplay effect beyond showing off that the
     * player can afford it. Costs getMonumentWoodCost/GoldCost/FoodCost(type)
     * -- see those for the per-MonumentType price (2026-09-08: no longer a
     * single flat price across every type). Requires the tile to be empty
     * grass. Returns true if construction started.
     */
    bool tryBuildMonument(MonumentType type, float x, float y);

    /*!
     * Attempts to hire a new villager. Requires a completed House, enough
     * gold, and being under the villager cap. Starts a hiring timer rather
     * than spawning immediately. Returns true if hiring started.
     */
    bool tryHireWorker();

    bool canAffordHouse() const;
    bool canAffordFarm() const;
    // 2026-11-28 (economy fix): true when the *deposit* can be paid and no other
    // Monument is still being paid off -- the rest is paid in instalments.
    bool canAffordMonument(MonumentType type) const;
    bool isMonumentUnderway() const;
    int getMonumentDepositWood(MonumentType type) const;
    int getMonumentDepositGold(MonumentType type) const;
    int getMonumentDepositFood(MonumentType type) const;
    bool canHireWorker() const; // has a completed house, enough gold, and room

    bool isHiringWorker() const { return hireTimeRemaining_ > 0.0f; }
    float getHireTimeRemaining() const { return hireTimeRemaining_; }
    float getHireDuration() const { return hireDuration_; }

    int getWoodCostHouse() const { return kWoodCostHouse; }
    int getWoodCostFarm() const { return kWoodCostFarm; }
    int getGoldCostFarm() const { return kGoldCostFarm; }
    int getGoldCostWorker() const { return kGoldCostWorker; }

    // 2026-09-08: per-MonumentType pricing (was one flat 10000/10000/10000
    // price for every wonder) -- see getMonumentCost()'s doc comment in
    // GameLogic.cpp for the exact table.
    int getMonumentWoodCost(MonumentType type) const;
    int getMonumentGoldCost(MonumentType type) const;
    int getMonumentFoodCost(MonumentType type) const;
    // 2026-11-28: Sharjah and Ajman each add 5 (see claimRegion()).
    int getMaxVillagers() const { return kMaxVillagers + (regionHeld_[1] ? 5 : 0) + (regionHeld_[2] ? 5 : 0); }
    bool hasCompletedHouse() const { return hasCompletedBuildingOfType(EntityType::HOUSE); }
    int getCompletedHouseCount() const;

    /*!
     * Total villager capacity currently provided by all completed houses --
     * a house supports more villagers (see getVillagerCapacity); a farm
     * doesn't factor in here. Each level-1 (un-upgraded) house houses 2
     * villagers; each upgrade level adds one more.
     */
    int getVillagerCapacity() const;

    int getMaxQueuedJobs() const { return kMaxQueuedJobs; }
    int getVillagerCount() const;
    int getSoldierCount() const;
    int getMaxSoldiers() const { return kMaxSoldiers; } // used by the renderer to explain a blocked villager->soldier evolution

    // --- Soldier hiring (Barracks), mirrors the villager-hiring API above ---

    int getSoldierAttack(SoldierType type) const;
    int getSoldierGoldCost(SoldierType type) const;
    int getSoldierWoodCost(SoldierType type) const;
    bool canHireSoldier(SoldierType type) const;
    bool tryHireSoldier(SoldierType type);
    bool isHiringSoldier() const { return soldierHireTimeRemaining_ > 0.0f; }
    float getSoldierHireTimeRemaining() const { return soldierHireTimeRemaining_; }
    float getSoldierHireDuration() const { return soldierHireDuration_; }
    SoldierType getPendingSoldierType() const { return pendingSoldierType_; }

    /*!
     * 2026-09-09: gained a `soldierType` parameter (default FOOT, harmless
     * for every non-SOLDIER caller) so a King Kong-tier soldier can have a
     * bigger health pool than an ordinary one -- every other SOLDIER type
     * still shares the flat default regardless of level, same as before.
     */
    // 2026-09-11: veteranRank param added (default 0, i.e. every pre-existing
    // call site that hasn't been updated to pass a soldier's actual rank
    // keeps behaving exactly as before) -- see Entity::veteranRank's doc
    // comment and getVeteranBonusFrac().
    int getMaxHealthForType(EntityType type, SoldierType soldierType = SoldierType::FOOT,
                             int veteranRank = 0) const;

    // --- Teamwork mode & work groups ---

    bool isTeamworkEnabled() const { return teamworkEnabled_; }

    /*!
     * Turns teamwork mode on/off. Turning it ON (specifically a false ->
     * true transition) clears Entity::teamworkDisengaged on every villager
     * and soldier -- this is the only way a unit that was individually
     * disengaged by a direct player order (see issueCommand()/handleTap())
     * gets its auto-work behavior back, per the player-facing rule "re-
     * engaged if teamwork mode is turned off and turned on again."
     */
    void setTeamworkEnabled(bool enabled);
    bool isPeasantsSummoned() const { return peasantsSummoned_; }

    /*!
     * 2026-09-08: combined summon -- one bell icon (drawn above the palace,
     * not a menu button) now fans out every villager AND every soldier
     * around the town center in a single tap, replacing the old separate
     * summonPeasants()/summonSoldiers() buttons. Toggle: a second tap
     * releases everyone it summoned back to work. Still reuses
     * peasantsSummoned_ as the shared on/off flag (kept as-is in the save
     * format for compatibility).
     */
    void summonAll();

    /*!
     * Finds the nearest enemy camp to the town center and sends every living
     * soldier to attack it (same fan-out pattern as summonSoldiers(), just
     * centered on the camp instead of the palace), remembering which camp
     * was targeted so its eventual defeat fires consumeChallengeVictory()
     * instead of just the ordinary camp-conquest celebration. Returns true
     * and fills outCampX/outCampY with the camp's position if a challenge
     * was issued; returns false (no soldiers to send, or no camps left on
     * the map) and queues an explanatory Toast instead.
     */
    bool startChallenge(float &outCampX, float &outCampY);

    /*!
     * Assigns every villager whose position falls within the given
     * game-space rectangle to work group `groupId` (1-3), clearing anyone
     * previously in that group first. Returns the number of villagers
     * assigned.
     */
    int assignGroup(int groupId, float minX, float minY, float maxX, float maxY);
    int getGroupMemberCount(int groupId) const;
    void cycleGroupTask(int groupId); // 0 = idle, 1 = wood only, 2 = gold only
    int getGroupTask(int groupId) const;

    // --- Persistence: scores/state survive the app closing entirely ---

    void saveToFile(const std::string &path) const;
    bool loadFromFile(const std::string &path); // returns true if a valid save was loaded
    int64_t getLastSaveEpochSeconds() const { return lastSaveEpochSeconds_; }

    /*!
     * 2026-09-26: replaces the old catchUpElapsedSeconds() (which ran the
     * entire fast-forward in one uninterrupted blocking loop, before the
     * Renderer even existed to draw a single frame -- on a slow phone,
     * catching up several hours of gathering/combat/construction that way
     * could take minutes, during which the screen was simply black, with no
     * window and nothing on the GPU at all). This just records how much
     * wall-clock time needs to be simulated; the actual work happens in
     * small pieces via processCatchUpChunk() below, called once per
     * rendered frame from Renderer::render() while a "loading" screen with
     * rotating messages stays on screen and the app stays visibly alive --
     * see Renderer::render()'s doc comment on the catch-up phase.
     */
    void beginCatchUp(float seconds);

    // True from beginCatchUp() until processCatchUpChunk() has consumed the
    // full amount -- Renderer::render() checks this the same way it checks
    // spriteLoadIndex_ against spriteLoadQueue_.size() for the sprite-
    // loading phase, to decide whether to show the catch-up loading screen
    // instead of a real game frame.
    bool isCatchingUp() const { return catchUpRemainingSeconds_ > 0.0f; }

    // Simulates up to `maxSecondsThisChunk` of the still-pending catch-up
    // total, in fixed-size update() steps (see kCatchUpStepSeconds in the
    // .cpp), then returns. Called once per rendered frame so each frame's
    // worth of catch-up work stays small and the loading screen keeps
    // refreshing instead of the whole fast-forward blocking in one call.
    void processCatchUpChunk(float maxSecondsThisChunk);

    // 0 at the start of catch-up, 1 once it's finished -- drives the same
    // progress bar the sprite-loading screen uses.
    float getCatchUpProgressFraction() const {
        return catchUpTotalSeconds_ <= 0.0f
                       ? 1.0f
                       : 1.0f - (catchUpRemainingSeconds_ / catchUpTotalSeconds_);
    }

    struct Tile {
        TileType type = TileType::GRASS;
        int charges = 0; // remaining gather ticks before a wood/gold tile depletes to grass

        // 2026-09-08: a WOOD tile that's been chopped down to GRASS counts
        // this timer down (kTreeRespawnSeconds, seconds) and then turns back
        // into a fresh WOOD tile on its own -- keeps wood a renewable
        // resource near the base instead of the player having to keep
        // walking further out as nearby trees are permanently used up.
        // -1 means "not a former tree / not pending respawn". GOLD tiles
        // deliberately do NOT get this treatment (see the depletion code in
        // update()'s villager-gather block) -- it stays scarcer, matching
        // the existing "gold is rarer, so scarcer" design note.
        float treeRespawnTimer = -1.0f;
    };

    // The world is generated lazily as entities explore it (see
    // ensureExploredAround), so there's no longer a single fixed map size.
    // getOriginX/Y() is the fixed anchor the initial town center was placed
    // at -- it never changes, so the camera/render offset stays stable even
    // as the explored region grows. getMin/MaxX/Y() describe the currently
    // generated bounding box, which the renderer iterates to draw terrain.
    float getOriginX() const { return originX_; }
    float getOriginY() const { return originY_; }
    int getMinX() const { return minX_; }
    int getMaxX() const { return maxX_; }
    int getMinY() const { return minY_; }
    int getMaxY() const { return maxY_; }

    TileType getTileType(int x, int y) const;
    // UAE map (2026-11-28). Tiles outside the map are SEA.
    TerrainType getTerrain(int x, int y) const;
    bool isWalkableTile(int x, int y) const;
    bool isBuildableTerrain(int x, int y) const;
    // Connected land area id (islands without a bridge differ); -1 = water/off-map.
    int getLandComponent(int x, int y) const;

    const std::vector<std::shared_ptr<Entity>>& getEntities() const { return entities_; }

    int getWood() const { return wood_; }
    int getGold() const { return gold_; }
    int getFood() const { return food_; }
    int getXp() const { return xp_; }

    /*! How many Monuments/Wonders are currently standing (not mid-construction) -- see countLiveMonuments(). */
    int getMonumentCount() const { return countLiveMonuments(); }

    /*! Total real-world seconds this save has ever been played -- see totalPlayTimeSeconds_'s doc comment. */
    float getTotalPlayTimeSeconds() const { return totalPlayTimeSeconds_; }

    /*!
     * 0-100: the army's total current health as a percentage of its total
     * max health right now (weighted by max health, not a plain average
     * per soldier, so one badly-wounded Foot Soldier doesn't swing the
     * number as much as a badly-wounded King Kong would) -- see
     * getKingdomStatsSummary(). Returns 100 (nothing to worry about) if
     * there's no army at all, rather than 0, which would read as "wiped
     * out" instead of "no soldiers yet."
     */
    int getArmyHealthPercent() const;

    /*!
     * 2026-09-27: one multi-line human-readable report of the kingdom's
     * current stats -- farmers, army (with its health), wealth, level
     * progress, lifetime kills, palace level, wonders built, and time
     * played -- for the King-info popup the user asked for (tap the King's
     * portrait badge to see "his total farmers, his wealth, his army, and
     * his health"). Built here (not in Renderer or the JNI layer) so the
     * formatting logic lives somewhere this session's g++ syntax-check can
     * actually verify compiles, unlike Renderer.cpp/main.cpp which need the
     * full Android NDK toolchain. Read once per popup-open on the native
     * game thread (see main.cpp's android_main() loop) and handed to
     * Kotlin as a plain string snapshot -- never computed on the UI thread,
     * same "don't touch gGame off the native thread" rule as
     * hasNearbyThreat()/isFoodShortage() above.
     */
    std::string getKingdomStatsSummary() const;

    /*!
     * 2026-10-17: everything the redesigned Achievements screen needs, as
     * one plain-text snapshot -- the screen is now a native Android overlay
     * (see MainActivity.showAchievementsOverlay()) with real text, instead
     * of the OpenGL popup the user found hard to read. Built here for the
     * same reason as getKingdomStatsSummary() above (this file is the one
     * the sandbox can compile-check), read on the native game thread and
     * handed to Kotlin through main.cpp. One record per line, fields
     * separated by '|' (no name or description ever contains '|'):
     *   A|id|unlocked(0/1)|progress|target|name|description
     *   H|fallenHeroIndex|name|veteranRank|kills
     *   B|canInvokeAncestorBlessing(0/1)
     */
    std::string getAchievementsSnapshot() const;

    // 2026-09-08 bugfix: moved here from the private section -- Renderer
    // needs this directly now (the palace's Summon bell and its
    // handleUiTap() hit-test both draw/position relative to the town
    // center's exact position, not just the world origin getOriginX/Y()
    // already exposes), and a private method called from outside the class
    // is a build error the syntax-only compile check run during
    // development couldn't catch (it only compiles GameLogic.cpp in
    // isolation -- Renderer.cpp needs the full Android NDK toolchain this
    // environment doesn't have, so a cross-file access-control mistake like
    // this one can only surface in a real on-device build).
    void getTownCenterPosition(float &outX, float &outY) const;

    // 2026-09-27: drives the King portrait's happy/sad expression (see
    // Renderer::renderHud()'s king-badge block) -- a simple "kingdom health
    // snapshot" rather than tracking discrete events: sad whenever either
    // condition holds right now, happy otherwise. Deliberately cheap (a
    // short entity scan, no new persisted state) since it's evaluated every
    // frame.
    bool hasNearbyThreat() const;

    /*!
     * 2026-09-27: per the user's request -- when the King is sad because of
     * an attack (as opposed to a food shortage, the other thing that makes
     * him sad, see hasNearbyThreat()/isFoodShortage() above), the King-info
     * popup should say what's wrong and offer a way to see where it's
     * happening. Finds the single nearest hostile within the same
     * kThreatRadius hasNearbyThreat() checks (so this and that function
     * always agree on whether there's a threat at all) and reports a short
     * human-readable description plus its world position. Returns false
     * (outDescription/outX/outY untouched) if nothing hostile is currently
     * in range -- the popup falls back to the plain King-info report in
     * that case, same as if the King were happy or sad only over food.
     */
    bool getNearbyThreatInfo(std::string &outDescription, float &outX, float &outY) const;

    // True right now if stored food can't cover one round of upkeep for the
    // current population -- the same shortage condition updateFoodAlert()
    // periodically raises a one-shot Toast about, just read live here
    // instead of on that alert's own timer/one-shot cadence.
    bool isFoodShortage() const {
        int mouths = 0;
        for (const auto &entity : entities_) {
            if (entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER) {
                mouths++;
            }
        }
        return mouths > 0 && food_ < mouths * kFoodPerMouth;
    }

    // --- Market: trade one resource for another, tapped from the top HUD
    // banner's Wood/Gold/Food icons (see Renderer::handleUiTap()'s new
    // "stat icon" hit-test and the small trade popup it opens). Every trade
    // is a fixed-size batch (there's no text/number entry in this renderer,
    // only pre-rendered digit sprites) rather than an arbitrary amount, and
    // deliberately a worse rate to buy back than to sell -- selling 20 wood
    // yields 10 gold (2 wood/gold) but buying wood only gives 15 wood for
    // that same 10 gold (1.5 wood/gold), so a sell-then-buy-back round trip
    // is always a net loss instead of a free undo/exploit loop. Food is
    // priced dearer than wood in both directions (it's the thing soldiers/
    // villagers actually consume), same spread logic.
    static constexpr int kSellWoodAmount = 20;
    static constexpr int kSellWoodGoldYield = 10;
    static constexpr int kSellFoodAmount = 15;
    static constexpr int kSellFoodGoldYield = 10;
    static constexpr int kBuyGoldCost = 10;
    static constexpr int kBuyWoodYield = 15;
    static constexpr int kBuyFoodYield = 10;

    bool trySellWood(); // kSellWoodAmount wood -> kSellWoodGoldYield gold
    bool trySellFood(); // kSellFoodAmount food -> kSellFoodGoldYield gold
    bool tryBuyWood();  // kBuyGoldCost gold -> kBuyWoodYield wood
    bool tryBuyFood();  // kBuyGoldCost gold -> kBuyFoodYield food

    // --- Goal ladder / 25-level progression (2026-09-26 extension), purely
    // for the HUD banner -- see getGoalProgress()/getGoalTarget()'s switch
    // in GameLogic.cpp for the authoritative per-stage condition. This was
    // originally a 5-stage opening tutorial (stages 0-4 below, unchanged);
    // per the user's request for "an ending" with 25 unlockable levels of
    // increasing complexity, it now continues through stage 24, each stage
    // reusing an already-existing counter/system rather than adding new
    // ones (soldier counts/upgrades/evolution, kill totals, XP, Town
    // Center level, Monuments, and the Giant Ape/Elephant/Bear fights) --
    // see the roadmap doc's "25-level Kingdom progression plan" section for
    // the full level-by-level table this implements. One level = one
    // stage; the HUD shows "Level (goalStage_+1)".
    // Stage 0: cut kGoalWoodTarget wood                     (Level 1)
    // Stage 1: build a house                                (Level 2)
    // Stage 2: gather kGoalGoldTarget gold                   (Level 3)
    // Stage 3: build a farm                                  (Level 4)
    // Stage 4: harvest kGoalFoodTarget food                   (Level 5)
    // Stage 5: hire 3 soldiers                                (Level 6)
    // Stage 6: defeat 5 hostiles (lifetime)                   (Level 7)
    // Stage 7: defeat 10 hostiles (lifetime)                  (Level 8)
    // Stage 8: reach 8 villagers at once                      (Level 9)
    // Stage 9: upgrade 3 soldiers to level 2+                 (Level 10)
    // Stage 10: bank 500 gold at once                         (Level 11)
    // Stage 11: Town Center/Palace to level 3                 (Level 12)
    // Stage 12: defeat 50 hostiles (lifetime)                 (Level 13)
    // Stage 13: reach 1000 XP                                 (Level 14)
    // Stage 14: reach the max soldier count                   (Level 15)
    // Stage 15: evolve a soldier past Foot tier               (Level 16)
    // Stage 16: 3 soldiers at Veteran rank or above            (Level 17)
    // Stage 17: evolve a soldier to King Kong tier             (Level 18)
    // Stage 18: Town Center/Palace to max level                (Level 19)
    // Stage 19: complete your first Monument                   (Level 20)
    // Stage 20: defeat the Giant Ape boss                      (Level 21)
    // Stage 21: defeat both an Elephant and a Bear              (Level 22)
    // Stage 22: have 2 Monuments standing at once                (Level 23)
    // Stage 23: 5 soldiers at King Kong tier                     (Level 24)
    // Stage 24: capstone -- 3 Monuments standing, Town Center at
    //           max level, a full army, and 100 lifetime kills, all
    //           at once                                          (Level 25)
    // Stage 25 (== kGoalStageCount): everything complete.
    int getGoalStage() const { return goalStage_; }
    int getGoalProgress() const;
    int getGoalTarget() const;

    /*! Total number of levels in the ladder above (25) -- the HUD reads this instead of a hard-coded 25 so the two can never drift apart. */
    int getGoalStageCount() const { return kGoalStageCount; }

    // --- Day/night cycle, kill streak, and session goals (2026-09-10), per
    // the user's request for "simpler things to make the game more
    // interesting" -- see update()'s doc comments for how each is driven. ---

    /*!
     * [0, 1): how far through the current day/night cycle the game is right
     * now -- 0 is dawn, 0.5 is midnight, wrapping back to 0 at the next
     * dawn. The renderer uses this to fade a soft screen tint in and out
     * (see Renderer::renderNightOverlay()); isNight() below is the same
     * information as a simple boolean for gameplay checks.
     */
    float getDayNightPhase() const { return dayTimeSeconds_ / kDayNightCycleSeconds; }

    /*! True for the back half of the day/night cycle -- see kRaidChancePercent's night-doubling in updateSpawns(). */
    bool isNight() const { return getDayNightPhase() >= 0.5f; }

    /*!
     * True once, the moment an XP-tier threshold is crossed or the goal
     * ladder advances a stage -- the renderer polls this once per frame
     * (mirrors consumeChallengeVictory()) and reuses the existing
     * challenge-victory firework burst at the returned position (the town
     * center) as the visual payoff, on top of the Toast pushMessage()
     * already queues and the build-placement chime buildSoundPending_
     * already triggers.
     */
    bool consumeMilestoneCelebration(float &outX, float &outY);

    // --- Achievements (2026-09-11) -- see AchievementId's doc comment. ---

    /*! Total number of trophies -- the renderer loops [0, getAchievementCount()) to draw the popup grid. */
    int getAchievementCount() const { return (int) AchievementId::_COUNT; }

    /*! True once a trophy has ever been earned -- sticky forever, even if the live condition that first triggered it later regresses (e.g. that soldier dies). */
    bool isAchievementUnlocked(AchievementId id) const { return achievementUnlocked_[(size_t) id]; }

    /*! Short title for a trophy's label, e.g. "First House" -- used both for the popup grid and the unlock Toast. */
    static const char *getAchievementName(AchievementId id);

    /*! One-line description of what earns a trophy, e.g. "Build your first House" -- shown under its title in the popup. */
    static const char *getAchievementDescription(AchievementId id);

    // 2026-09-27: per the user's request to rethink the Achievements popup
    // (it previously showed every trophy dimmed/bright with no sense of how
    // close a locked one is) -- these mirror getGoalProgress()/
    // getGoalTarget()'s pattern exactly (same idea, just per-achievement
    // instead of per-ladder-stage), reusing the same live counters/helpers
    // rather than tracking anything new. getAchievementProgress() is always
    // clamped to [0, target], so the Renderer can safely draw it as a
    // "progress/target" pair (or a filled bar) without its own clamping.
    // For the handful of achievements that are inherently one-shot rather
    // than a running count (build your first House/Farm/Monument, evolve a
    // soldier to King Kong), target is 1 and progress is just 0 or 1 --
    // still meaningful to show (locked vs. unlocked), just not a "how close"
    // number the way Warlord's kill count is.
    int getAchievementProgress(AchievementId id) const;
    int getAchievementTarget(AchievementId id) const;

    // --- Veterans & Fallen Heroes (2026-09-11) -- see Entity::kills/
    // veteranRank/nameIndex's doc comment. ---

    /*! Fixed name pool a soldier's nameIndex draws from once it reaches Veteran rank -- see getVeteranName(). */
    static constexpr int kVeteranNameCount = 30;

    /*! The name for a given nameIndex (0..kVeteranNameCount), for building a Toast message; index must be valid (never -1) -- callers already guard on veteranRank > 0 / nameIndex >= 0. */
    static const char *getVeteranName(int index);

    /*! Attack/max-health bonus a veteranRank (0/1/2) grants, e.g. 0.15 for Veteran, 0.35 for Elite -- shared by the combat attack calc and getMaxHealthForType so the two can never drift apart. */
    float getVeteranBonusFrac(int veteranRank) const;

    /*!
     * Up to the last kMaxFallenHeroes Veteran/Elite soldiers who died in
     * battle, most recent first -- an ordinary (never-promoted)
     * soldier's death isn't recorded here, same as it never gets its own
     * Toast beyond the generic "a soldier was defeated" message. Renderer
     * polls getFallenHeroCount()/getFallenHero*(i) to draw the memorial
     * list in the Achievements popup (see Renderer.cpp).
     */
    int getFallenHeroCount() const { return (int) fallenHeroes_.size(); }
    int getFallenHeroNameIndex(int i) const { return fallenHeroes_[i].nameIndex; }
    int getFallenHeroRank(int i) const { return fallenHeroes_[i].veteranRank; }
    int getFallenHeroKills(int i) const { return fallenHeroes_[i].kills; }

    // --- Call to the Ancestors (2026-09-12) -- per the user's follow-up
    // request to give the Fallen Heroes memorial an active use rather than
    // pure flavor. Tapping a fallen hero in the memorial (see Renderer.cpp's
    // Achievements popup tap handler) invokes tryInvokeAncestorBlessing()
    // for that hero, once per real calendar day (see
    // lastAncestorBlessingEpochDay_'s doc comment) -- a temporary army-wide
    // attack boost plus an immediate gold reward, both bigger for an Elite
    // than a Veteran. ---

    /*! Whether any fallen hero can be invoked right now -- false if the memorial is empty, or a blessing was already invoked today. Renderer dims the memorial row when this is false. */
    bool canInvokeAncestorBlessing() const;

    /*!
     * Invokes the blessing of fallenHeroes_[fallenHeroIndex]: an immediate
     * gold reward plus a temporary army-wide attack bonus (see
     * ancestorBlessingAttackBonusFrac_), sized by that hero's rank, and
     * pushes a Toast naming them. Returns false (nothing changed) if the
     * index is out of range or canInvokeAncestorBlessing() is false --
     * callers should show a "already called on the ancestors today"
     * message of their own in that case, same as any other rejected action
     * in this file (see e.g. trySellWood()'s callers).
     */
    bool tryInvokeAncestorBlessing(int fallenHeroIndex);

    /*! How many WOLF/RAIDER/GIANT_APE/ELEPHANT/BEAR/camp kills in a row without a kKillStreakResetSeconds gap -- resets to 0 after that long without another. */
    int getKillStreak() const { return killStreak_; }

    /*! Running lifetime total of the same kills above -- never resets, used by the "Defeat N enemies" session goal. */
    int getTotalKills() const { return totalKills_; }

    // The current session goal, shown on the HUD's third row: an icon for
    // which of a small rotating list it is (see updateSessionGoal()'s
    // switch for the full list) plus a current/target readout.
    int getSessionGoalIndex() const { return sessionGoalIndex_; }
    int getSessionGoalCurrent() const { return sessionGoalCurrent_; }
    int getSessionGoalTarget() const { return sessionGoalTarget_; }

private:
    float originX_;
    float originY_;
    int minX_ = 0;
    int maxX_ = 0;
    int minY_ = 0;
    int maxY_ = 0;

    std::unordered_map<int64_t, Tile> tiles_;
    std::vector<std::shared_ptr<Entity>> entities_;

    int wood_ = 0;
    int gold_ = 0;
    int food_ = 0;
    int xp_ = 0; // simple running score: ticks up with gathering, building, hiring, farming
    int nextEntityId_ = 0;
    int goalStage_ = 0;

    // --- Day/night cycle (2026-09-10) -- see getDayNightPhase()'s doc
    // comment. Session-only, deliberately not persisted to the save file. ---
    float dayTimeSeconds_ = 0.0f;
    static constexpr float kDayNightCycleSeconds = 480.0f; // 8 minutes, a full day+night

    // --- Milestone celebrations (2026-09-10) -- see
    // consumeMilestoneCelebration()'s doc comment. ---
    static constexpr int kXpMilestoneStep = 200;
    int lastMilestoneXpTier_ = 0;
    int lastCelebratedGoalStage_ = 0;
    bool milestoneCelebrationPending_ = false;

    // --- Achievements (2026-09-11) -- see AchievementId's doc comment and
    // isAchievementUnlocked(). One bool per trophy, checked once per tick in
    // updateAchievements() (mirrors updateSessionGoal()'s cadence) and OR'd
    // in permanently the moment each condition is first true -- this is
    // what makes a trophy "sticky" even if e.g. the soldier count that
    // earned FULL_ARMY later drops. Persisted as a bitmask (see
    // saveToFile()/loadFromFile()'s "AC" trailing tag); a save written
    // before this feature existed has no such tag, so loadFromFile() runs
    // checkAchievementCondition() once, silently (no Toast/firework), to
    // backfill trophies an already-established player has clearly already
    // earned -- see bootstrapAchievementsFromLegacySave().
    bool achievementUnlocked_[(size_t) AchievementId::_COUNT] = {};
    void updateAchievements();
    bool checkAchievementCondition(AchievementId id) const;
    void bootstrapAchievementsFromLegacySave();

    // --- Kill streak (2026-09-10) -- see getKillStreak()'s doc comment. ---
    int killStreak_ = 0;
    int totalKills_ = 0;
    float killStreakIdleTimer_ = 0.0f;
    static constexpr float kKillStreakResetSeconds = 300.0f; // 5 minutes with no kill drops the streak

    // --- 25-level progression (2026-09-26): sticky "ever defeated" flags
    // for the Giant Ape/Elephant/Bear, needed for goal levels 21/22 (see
    // getGoalStage()'s doc comment) because those entities are removed from
    // entities_ on death, so a live entity-list scan can't tell whether one
    // was ever beaten. Set true in update()'s combat-resolution block
    // (GIANT_APE/ELEPHANT/BEAR defeat branches) the instant each is
    // defeated; only read by getGoalProgress()'s stage-20/21 cases, and only
    // for the single tick before updateGoalProgress() advances goalStage_
    // past that stage for good -- so, unlike achievementUnlocked_, these
    // don't strictly need to survive a save/reload for the ladder itself to
    // work, but are persisted anyway (optional "BST" trailing save tag, see
    // saveToFile()/loadFromFile()) so a player who beats one, then closes
    // the app before beating the other two, doesn't have to re-fight an
    // already-won boss.
    // 2026-11-28 (UAE story): highest goal stage whose Chronicle chapter has
    // been shown; -1 = none yet. Persisted as the optional "STY" save tag.
    int storyShownStage_ = -1;
    // 2026-11-28 (emirates): see kRegionCount. Saved as the "RGN" tag.
    bool regionHeld_[kRegionCount] = {false, false, false, false, false, false, false, false};
    int regionCampId_[kRegionCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float regionX_[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    float regionY_[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<int> pendingRegionClaims_;
    std::vector<FxEvent> fxEvents_; // see takeFxEvents()
    void pushFx(FxType type, float x, float y, int amount) {
        if (catchingUpSilently_ || fxEvents_.size() >= 256) return;
        fxEvents_.push_back({type, x, y, amount});
    }
    bool hasDefeatedGiantApe_ = false;
    bool hasDefeatedElephant_ = false;
    bool hasDefeatedBear_ = false;

    // --- Veterans & Fallen Heroes (2026-09-11) -- see Entity::kills/
    // veteranRank/nameIndex and getFallenHeroCount()'s doc comments. ---
    static constexpr int kVeteranKillsThreshold = 5;  // individual kills to become a Veteran
    static constexpr int kEliteKillsThreshold = 15;   // individual kills to become an Elite
    static constexpr float kVeteranStatBonusFrac = 0.15f;
    static constexpr float kEliteStatBonusFrac = 0.35f;
    // Round-robins through the name pool (0, 1, 2, ..., wrapping) rather
    // than picking randomly -- deterministic, so two veterans promoted back
    // to back never collide before the whole pool has been used once, and
    // it needs no RNG plumbed in here. Persisted (see saveToFile()'s "VET"
    // tag) so reloading a save doesn't restart the cycle from 0 and start
    // handing out names already in use by a living veteran.
    int nextVeteranNameIndex_ = 0;
    struct FallenHero {
        int nameIndex;
        int veteranRank;
        int kills;
    };
    static constexpr int kMaxFallenHeroes = 5;
    std::vector<FallenHero> fallenHeroes_; // most recent death first, capped at kMaxFallenHeroes

    // --- Call to the Ancestors (2026-09-12) -- see
    // tryInvokeAncestorBlessing()'s doc comment. ---
    static constexpr int kAncestorBlessingVeteranGold = 200;
    static constexpr int kAncestorBlessingEliteGold = 400;
    static constexpr float kAncestorBlessingVeteranAttackBonus = 0.20f;
    static constexpr float kAncestorBlessingEliteAttackBonus = 0.35f;
    static constexpr float kAncestorBlessingVeteranDurationSeconds = 60.0f;
    static constexpr float kAncestorBlessingEliteDurationSeconds = 90.0f;
    // Calendar-day number (epoch seconds / 86400, UTC) the blessing was last
    // invoked on -- compared against "now" the same way, so it resets once
    // per real day regardless of session length, like a daily login bonus,
    // rather than a fixed in-game timer. -1 means "never invoked". Persisted
    // via the save file's optional trailing "ANC" tag (same pattern as "PT"/
    // "AC"/"VET" -- see saveToFile()/loadFromFile()) so quitting and
    // relaunching the same day doesn't reset it.
    int64_t lastAncestorBlessingEpochDay_ = -1;
    // Session-only countdown for the temporary attack bonus itself (ticked
    // down in update()) -- deliberately NOT persisted, same reasoning as
    // other transient per-session combat state elsewhere in this file
    // (e.g. Entity::retreatingToHeal): losing at most a minute or two of an
    // active buff on app close is an acceptable, unnoticeable trade-off
    // against adding more save-format surface for it.
    float ancestorBlessingTimeRemaining_ = 0.0f;
    float ancestorBlessingAttackBonusFrac_ = 0.0f;

    // --- Session goals (2026-09-10) -- see updateSessionGoal(). ---
    static constexpr int kSessionGoalCount = 5;
    int sessionGoalIndex_ = 0;
    int sessionGoalCurrent_ = 0;
    int sessionGoalTarget_ = 1;
    // Guards against completing several goals in one burst of ticks right
    // after loading a save that already exceeds a goal's target (e.g. a
    // veteran save already has 300 XP the instant "Reach 200 XP" comes up
    // in rotation) -- without this, each newly-rotated-in goal that's
    // already satisfied would complete again on literally the very next
    // tick, chaining through the whole list in a fraction of a second and
    // spamming a Toast/firework/chime for each. Sixty ticks (~1 second at a
    // typical frame rate) between completions is plenty to read as five
    // distinct, separate celebrations instead of one blur.
    float sessionGoalCooldown_ = 0.0f;
    static constexpr float kSessionGoalCooldownSeconds = 1.0f;

    float hireTimeRemaining_ = 0.0f;
    float hireDuration_ = 0.0f;

    // Costs. House and Farm are both wood+gold mixes rather than one
    // resource each, so a player who has plenty of one but none of the
    // other still has to go gather -- and the "not enough resources"
    // message (see Renderer::handleUiTap) can name the exact shortfall.
    static constexpr int kWoodCostHouse = 100;
    static constexpr int kWoodCostFarm = 50;
    static constexpr int kGoldCostFarm = 50;
    static constexpr int kGoldCostWorker = 100;

    // How long a chopped-down tree (a WOOD tile depleted to GRASS) takes to
    // grow back -- see Tile::treeRespawnTimer and updateTreeRespawns().
    static constexpr float kTreeRespawnSeconds = 90.0f;

    // Decorative "wonder" monuments -- these exist purely to give an
    // end-game player with resources to spare something expensive and showy
    // to spend them on, not to be affordable early.
    //
    // 2026-09-08: originally a single flat 10000 wood + 10000 gold + 10000
    // food price across every MonumentType; the user then asked for
    // per-monument prices for four of the six (Car, Burj Khalifa, Taj
    // Mahal, Healing Fountain), each specifying only the resources that
    // monument should actually cost -- see getMonumentCost() in
    // GameLogic.cpp for the exact table. Eiffel Tower and Park weren't
    // mentioned, so they keep the original flat 10000/10000/10000 price
    // (kMonumentWoodCostDefault/GoldCostDefault/FoodCostDefault below).
    static constexpr int kMonumentWoodCostDefault = 10000;
    static constexpr int kMonumentGoldCostDefault = 10000;
    static constexpr int kMonumentFoodCostDefault = 10000;
    static constexpr float kMonumentBuildSeconds = 30.0f;
    // 2026-11-28 (economy fix): instead of banking 10,000 of everything (which
    // raids made nearly impossible), a Monument starts with a deposit and is
    // paid off from the stockpile as resources come in. Paid-in resources
    // can't be stolen.
    static constexpr float kMonumentDepositFrac = 0.10f;   // 10% up front
    static constexpr float kMonumentPayPerSecond = 40.0f;  // most of EACH resource paid in per second
    static constexpr int kMonumentPayReserve = 500;        // never drains a stock below this (leaves gold to hire soldiers)

    // Looks up the wood/gold/food price for a given MonumentType -- see the
    // doc comment on its definition in GameLogic.cpp for the exact table.
    static void getMonumentCost(MonumentType type, int &outWood, int &outGold, int &outFood);
    static constexpr int kMaxVillagers = 30;
    static constexpr int kGoalGoldTarget = 100;
    static constexpr int kGoalFoodTarget = 300;
    static constexpr int kGoalWoodTarget = 200;

    // --- 25-level progression thresholds (2026-09-26) -- levels 6-25 (goal
    // stages 5-24), each reusing an existing counter/system. See
    // getGoalStage()'s doc comment in this header for the full per-level
    // table; these constants are only the numbers that don't already exist
    // as some other named constant elsewhere in this file (kGoalWoodTarget
    // above, kMaxSoldiers, kMaxUpgradeLevel, etc. are reused as-is). ---
    static constexpr int kGoalStageCount = 25; // total levels; goalStage_ reaches this when everything's done
    static constexpr int kLevel6MilitiaSoldiers = 3;
    static constexpr int kLevel7KillsTarget = 5;
    static constexpr int kLevel8KillsTarget = 10; // matches AchievementId::MONSTER_HUNTER
    static constexpr int kLevel9VillagerTarget = 8;
    static constexpr int kLevel10UpgradedSoldiers = 3;
    static constexpr int kLevel10UpgradeLevelMin = 2;
    static constexpr int kLevel11BankedGold = 500;
    static constexpr int kLevel12PalaceLevel = 3;
    static constexpr int kLevel13KillsTarget = 50; // matches AchievementId::WARLORD
    static constexpr int kLevel14XpTarget = 1000; // matches AchievementId::RISING_HERO
    static constexpr int kLevel17VeteranSoldiers = 3;
    static constexpr int kLevel23SecondMonuments = 2;
    static constexpr int kLevel24KingKongSoldiers = 5;
    static constexpr int kLevel25FinaleMonuments = 3;
    static constexpr int kLevel25FinaleKills = 100;

    // Each villager can be queued up to 5 tree/gold jobs at level 1; an
    // upgraded villager can hold a couple more (see getMaxQueueForLevel).
    static constexpr int kMaxQueuedJobs = 5;
    static constexpr int kMaxUpgradeLevel = 5;
    static constexpr int kBaseUpgradeCost = 50; // level 1 -> 2 costs this; each level after costs more

    // Every kFoodAlertIntervalSeconds of play, if stored food can't cover
    // kFoodAlertBufferTurns more ticks' worth of upkeep for the current
    // population, pendingFoodAlert_ is raised for the renderer to show once.
    static constexpr float kFoodAlertIntervalSeconds = 45.0f;
    static constexpr int kFoodPerMouth = 2; // rough food "reserve" every mouth should be covered by

    float foodAlertTimer_ = 0.0f;
    bool pendingFoodAlert_ = false;

    // Passive health regen: a villager/soldier not actively fighting, and
    // within kPalaceHealRadius tiles of the palace/town center, heals back
    // toward full health at this rate (see update()) -- like resting at
    // home base. Out of range of the palace, a wounded unit holds its
    // current health instead of slowly healing everywhere on the map.
    static constexpr float kHealthRegenPerSecond = 4.0f;
    static constexpr float kPalaceHealRadius = 6.0f;

    // 2026-09-11 feature, per the user's request ("add option to upgrade
    // the palace too"): the town center/palace is now upgradable like a
    // House/Farm (see tryUpgradeEntity(), capped at kMaxUpgradeLevel, no
    // evolution chain). Each level beyond 1 widens the heal-radius aura
    // above and speeds up healing within it -- a tangible, always-useful
    // payoff (every soldier/villager already benefits from standing near
    // the palace) without needing any new building stat that didn't already
    // exist. getTownCenterLevel() reads the palace's own Entity::level (1 if
    // somehow no TOWN_CENTER exists) and the heal-regen block in update()
    // applies these two bonuses; palace level itself doesn't affect
    // anything else (garrison capacity, resource costs, etc. are untouched).
    static constexpr float kPalaceHealRadiusBonusPerLevel = 1.0f; // +1 tile of radius per level above 1
    static constexpr float kPalaceHealRateBonusPerLevel = 0.25f;  // +25% heal rate per level above 1

    // --- Soldiers (Barracks) ---
    static constexpr int kMaxSoldiers = 20;
    static constexpr float kSoldierHireSeconds = 5.0f;

    // 2026-09-09: the old flat kSoldierSeparationDist (0.55, soldier-vs-
    // soldier only) was folded into getFootprintRadius()'s per-type sums
    // when resolveUnitSeparation() widened to also cover villagers and
    // buildings -- see that function's doc comment.

    static constexpr int kFootSoldierAttack = 10;
    static constexpr int kArcherAttack = 8;
    static constexpr int kCavalierAttack = 14;

    // 2026-09-09: King Kong is the final tier of the villager->soldier
    // evolution chain (see SoldierType::KING_KONG and tryUpgradeEntity) --
    // never hired directly, so it has no gold/wood hire cost, but it hits
    // noticeably harder than even a maxed-out Cavalier and (see
    // getMaxHealthForType) carries a much bigger health pool than any other
    // soldier tier, matching the Giant Ape boss it borrows its art from.
    static constexpr int kKingKongAttack = 35;
    static constexpr int kKingKongHealth = 300;

    static constexpr int kFootSoldierGoldCost = 60;
    static constexpr int kFootSoldierWoodCost = 20;
    static constexpr int kArcherGoldCost = 80;
    static constexpr int kArcherWoodCost = 30;
    static constexpr int kCavalierGoldCost = 120;
    static constexpr int kCavalierWoodCost = 40;

    float soldierHireDuration_ = 0.0f;
    float soldierHireTimeRemaining_ = 0.0f;
    SoldierType pendingSoldierType_ = SoldierType::FOOT;

    // --- Combat, hunting, and wildlife/camp spawning ---
    static constexpr float kCombatRange = 3.0f;        // tiles a stationary soldier will engage within
    static constexpr float kCombatTickSeconds = 1.0f;  // one attack exchange per this many seconds
    static constexpr float kHuntSeconds = 2.0f;        // time to hunt a sheep once in range
    static constexpr int kHuntFoodYield = 15;

    // 2026-09-10: per the user's request that "archers and shooters attack
    // from a small distance instead of overlapping with the target" -- FOOT
    // (a rifleman since its 2026-09-09 reskin -- see Renderer.h's
    // aim->fire->muzzle-flash->smoke cycle) and ARCHER (bow, the existing
    // flying-arrow visual) now stop this many tiles short of a hostile/
    // huntable target when ordered to attack it, instead of walking all the
    // way onto its tile like CAVALIER/KING_KONG (melee) still do. Comfortably
    // under kCombatRange above, so a soldier stopped here is still within
    // range for update()'s stationary-soldier auto-engage search to pick up
    // and start the actual combat/hunt tick. See computeSoldierEngagePosition().
    static constexpr float kRangedEngageDistance = 1.6f;

    // 2026-09-08: a teamwork soldier below this fraction of its max health
    // breaks off and retreats to heal at the palace instead of fighting on
    // (see Entity::retreatingToHeal and the SOLDIER branch in update()).
    static constexpr float kSoldierRetreatHealthFraction = 0.4f;
    // How often the "your troops need healing" Toast is allowed to fire --
    // several soldiers can drop below the retreat threshold in the same
    // fight/frame, and without a cooldown each one would queue its own
    // near-identical message.
    static constexpr float kHealMessageCooldownSeconds = 20.0f;
    // 2026-09-08: how many teamwork soldiers will pile onto the same
    // hostile before a newly-idle soldier looks elsewhere instead -- see the
    // "hunt in groups" idle-soldier target search in update(). Keeps a
    // whole army from dogpiling one wolf while a camp sits untouched.
    static constexpr int kSoldierSquadSize = 3;

    static constexpr int kWolfHealth = 40;
    static constexpr int kWolfAttack = 5;
    static constexpr int kWolfDefeatFoodReward = 20;
    static constexpr int kWolfDefeatXp = 10;
    static constexpr float kWolfThreatIntervalSeconds = 20.0f;
    static constexpr float kWolfThreatRadius = 4.0f;
    static constexpr int kWolfFoodDrain = 10;

    // A wolf that isn't already in melee range of a villager rolls, every
    // kWolfThreatIntervalSeconds, whether to actively stalk over and attack
    // the nearest villager/soldier within kWolfHuntRadius instead of just
    // raiding food passively -- "once in a while" rather than every single
    // interval a target happens to be nearby.
    static constexpr int kWolfHuntChancePercent = 35;
    static constexpr float kWolfHuntRadius = 8.0f;

    static constexpr int kCampHealth = 150;
    static constexpr int kCampAttack = 8;
    static constexpr int kCampGoldReward = 50;
    static constexpr int kCampWoodReward = 50;
    static constexpr int kCampDefeatXp = 30;

    // 2026-09-10: a camp left uncleared grows stronger the longer it sits
    // there, per the user's request -- "a rival camp that grows over time",
    // giving a reason to deal with a threat promptly instead of ignoring it
    // indefinitely. Reuses Entity::level (already generically saved/loaded
    // for every entity type -- see saveToFile()/loadFromFile() -- so this
    // needs no save-format change) as the camp's age-in-levels, and reuses
    // Entity::actionTimer as its own "seconds since last level-up" clock --
    // see updateCampGrowth()'s doc comment for why that field is safe to
    // repurpose for a camp specifically. See the ENEMY_CAMP branch in
    // Renderer::renderGame() for the matching size/tint visual cue.
    static constexpr float kCampLevelUpIntervalSeconds = 4.0f * 60.0f; // one level every 4 min left alone
    static constexpr int kCampMaxLevel = 5;                            // caps out, same ceiling as every other upgrade
    static constexpr int kCampHealthPerLevelUp = 45;                   // added to current health at each level-up
    static constexpr float kCampAttackPerLevelFrac = 0.25f;            // +25% attack per level above 1
    static constexpr float kCampRewardPerLevelFrac = 0.2f;             // +20% gold/wood reward per level above 1
    static constexpr int kCampGuardLevel1 = 3;  // an extra raider guard spawns near the camp at this level
    static constexpr int kCampGuardLevel2 = 5;  // and a second one at max level
    static constexpr float kCampGuardMinDist = 1.5f;
    static constexpr float kCampGuardMaxDist = 3.5f;

    // A raider marches on the nearest House/Farm and destroys it on arrival,
    // stealing a cut of current stockpiles -- unlike a wolf/camp, it doesn't
    // just sit and wait to be attacked, so a soldier has to actually catch
    // it first (see the SOLDIER branch's hostile-target search in update(),
    // which now also considers RAIDER).
    static constexpr int kRaiderHealth = 60;
    static constexpr int kRaiderAttack = 10;
    static constexpr int kRaiderDefeatXp = 20;
    // 2026-09-11: raised from 15% to 40%, per the user's request ("take 40%
    // of gold wood and food").
    static constexpr float kRaidStealFraction = 0.20f; // 20% of current food/gold/wood (was 40%; economy fix 2026-11-28)

    // 2026-09-10: "building repair instead of only rebuild", per the user's
    // request -- a raider reaching a House/Farm used to destroy it outright
    // in one hit; it now just damages it (see the RAIDER branch in
    // update()), reusing Entity::health (already generically saved/loaded,
    // and never previously read/written for a building -- it just sat at
    // its unused default of 100) as the building's own hit points rather
    // than adding a new field. A building only actually falls once a second
    // raid finishes it off while still damaged. Tapping a damaged House/
    // Farm (see the HOUSE/FARM branches in handleTap()) repairs it back to
    // full for a flat gold cost, regardless of how damaged it currently is
    // -- simpler than a per-point cost, and cheap enough next to a full
    // rebuild to be worth doing instead of losing the building outright.
    static constexpr int kBuildingMaxHealth = 100; // matches Entity::health's existing default
    static constexpr int kRaidBuildingDamage = 55; // a bit over half -- two unanswered raids destroy it
    static constexpr int kBuildingRepairGoldCost = 15;
    static constexpr float kRaidCheckIntervalSeconds = 120.0f; // how often a raid chance is rolled
    static constexpr int kRaidChancePercent = 30; // odds a raid actually launches on each check
    static constexpr int kMaxRaiders = 2; // simultaneous raiding parties on the map

    // 2026-09-09: per the user's request, a RAIDER or GIANT_APE now always
    // withdraws (despawns) once its own attack is actually over -- a raider
    // that just destroyed a House/Farm, or a giant ape that just crushed a
    // villager/soldier, no longer lingers to immediately pick a new target;
    // see the RAIDER/GIANT_APE branches in update(). On top of that, this
    // shared cooldown enforces a minimum real-time gap between *any* two
    // raider/monster attacks -- set to kRaiderMonsterMinGapSeconds every time
    // either one's attack concludes (by finishing a raid/kill, by giving up
    // with nothing left to raid, or by being defeated by a soldier), and
    // checked (see updateSpawns()) alongside each type's own existing spawn-
    // interval/chance roll -- both gates must pass, not just one.
    static constexpr float kRaiderMonsterMinGapSeconds = 30.0f * 60.0f; // 30 minutes

    // A rare, far tougher mini-boss -- roams and occasionally stalks the
    // nearest villager/soldier the same way a wolf does (see the GIANT_APE
    // branch in update(), which mirrors the WOLF branch's hunt logic at a
    // longer interval/radius), but hits much harder and only one is ever on
    // the map at once. Defeating it pays out a boss-sized reward and
    // triggers the same big fireworks/cheer as a Challenge victory (see
    // pendingChallengeVictory_) rather than the smaller routine celebration.
    static constexpr int kApeBossHealth = 400;
    static constexpr int kApeBossAttack = 20;
    // 2026-09-09: bumped from 150/100 (and food added) per the user's
    // request -- killing the giant ape is meant to feel like a genuine
    // jackpot, not just a slightly-better camp raid.
    static constexpr int kApeBossGoldReward = 1000;
    static constexpr int kApeBossWoodReward = 1000;
    static constexpr int kApeBossFoodReward = 1000;
    static constexpr int kApeBossDefeatXp = 100;
    static constexpr float kApeBossSpawnIntervalSeconds = 240.0f;
    static constexpr int kApeBossSpawnChancePercent = 25;
    static constexpr int kMaxApeBosses = 1;
    static constexpr float kApeBossThreatIntervalSeconds = 15.0f;
    static constexpr int kApeBossHuntChancePercent = 50;
    static constexpr float kApeBossHuntRadius = 10.0f;

    // 2026-09-11 feature, per the user's request ("let the giant ape...
    // take 65% of gold food and wood"): on top of its existing "stalk and
    // maul the nearest villager/soldier" behavior, an ape with no victim in
    // reach now also marches on the nearest House/Farm the same way a
    // RAIDER does, and steals this (steeper than a raider's
    // kRaidStealFraction) cut of current stockpiles when it gets there --
    // see the GIANT_APE branch in update(). It reuses kRaidBuildingDamage
    // for the building-damage amount (the user only asked for a different
    // steal percentage, not different building damage) and the same shared
    // kRaiderMonsterMinGapSeconds cooldown/withdraw-on-conclusion treatment
    // as every other way an ape's attack can end.
    static constexpr float kApeBossStealFraction = 0.30f; // 30% of current food/gold/wood (was 65%; economy fix 2026-11-28)

    // Elephant and bear: rare hostile wildlife, each roughly "as strong as
    // 5 foot soldiers combined" per the user's request -- a foot soldier is
    // 100 health / kFootAttack (see getSoldierAttack) attack, so 5 of them
    // is ~500 health and ~5x attack worth of combined threat. Split
    // unevenly between the two rather than identical stat blocks so they
    // read as different animals, not palette swaps: the elephant is the
    // tankier one (more health, hits a bit softer), the bear is the
    // aggressive one (less health, hits harder) -- both land close to that
    // same "5 soldiers" total threat budget. Gated behind a completed House
    // like wolves/camps (not available from the very start), and spawn far
    // rarer than either -- this is meant to be a serious, occasional
    // threat, not a routine encounter. Combat integration mirrors
    // GIANT_APE exactly (see the SOLDIER branch's hostile-target search and
    // reward handling in update()), just without the Challenge-victory
    // fireworks -- that stays reserved for an actual startChallenge() camp.
    static constexpr int kElephantHealth = 420; // camel bull (was 550; economy fix 2026-11-28)
    static constexpr int kElephantAttack = 20;  // (was 45)
    static constexpr int kBearHealth = 320;     // striped hyena (was 450)
    static constexpr int kBearAttack = 24;      // (was 70)
    static constexpr int kElephantBearGoldReward = 120;
    static constexpr int kElephantBearWoodReward = 80;
    static constexpr int kElephantBearDefeatXp = 80;
    static constexpr float kElephantBearSpawnIntervalSeconds = 200.0f;
    static constexpr int kElephantBearSpawnChancePercent = 20;
    static constexpr int kMaxElephants = 1;
    static constexpr int kMaxBears = 1;
    // 2026-10-10: elephants and bears now actually go on the attack (see
    // update()'s ELEPHANT/BEAR branch) instead of standing still until a
    // soldier walks up to them -- the gap flagged in the 2026-09-08 code
    // audit. Same "every N seconds, roll a chance to stalk the nearest
    // villager/soldier within a radius" shape as the WOLF/GIANT_APE
    // branches. The bear is the aggressive one (higher hunt chance, matching
    // its higher attack); the elephant is more placid but still dangerous
    // if you wander too close. Neither raids buildings or steals resources
    // -- that stays the raider's and Giant Ape's job, so these remain a
    // "don't send workers out alone" threat rather than a base-raid one.
    static constexpr float kElephantBearThreatIntervalSeconds = 25.0f;
    static constexpr int kElephantHuntChancePercent = 25;
    static constexpr int kBearHuntChancePercent = 45;
    static constexpr float kElephantBearHuntRadius = 9.0f;

    // Rock/stone clutter: purely decorative map dressing ("just for fun" --
    // no gameplay effect beyond being visually there and clearable). Not
    // hostile, never attacks, has no health/combat -- a selected villager
    // or soldier tapping one instantly clears it (see the ROCK branch in
    // handleTap()) rather than requiring a multi-tick fight like every
    // other removable entity on the map.
    static constexpr float kRockSpawnIntervalSeconds = 25.0f;
    static constexpr int kMaxRocks = 10;
    static constexpr float kRockMinDist = 3.0f;
    static constexpr float kRockMaxDist = 16.0f;
    static constexpr int kRockClearWoodYield = 5; // small token reward for clearing one

    // Traveling merchant: a rare, harmless random-event spawn, per the
    // user's request for "simpler things to make the game more interesting".
    // Unlike sheep/rocks (which spawn on a short timer, near-guaranteed),
    // this rolls a chance on a much longer interval, capped at one on the
    // map at a time -- meant to read as an occasional surprise, not routine
    // scenery. See the MERCHANT branch in handleTap() for the actual gift.
    static constexpr float kMerchantSpawnIntervalSeconds = 5.0f * 60.0f; // check every 5 min
    static constexpr int kMerchantSpawnChancePercent = 40;               // ~40% per check
    static constexpr int kMaxMerchants = 1;
    static constexpr float kMerchantMinDist = 4.0f;
    static constexpr float kMerchantMaxDist = 14.0f;
    static constexpr int kMerchantGiftMinAmount = 15;
    static constexpr int kMerchantGiftMaxAmount = 40;

    static constexpr float kSheepSpawnIntervalSeconds = 30.0f;
    static constexpr int kMaxSheep = 6;

    // Rabbits: the other from-the-start passive wildlife, alongside sheep --
    // smaller/faster/lower-value, and the only wildlife that actively
    // wanders on its own (see the RABBIT branch in update()), so hunting one
    // is a bit of a chase rather than a stationary kill. Spawns a little
    // closer in and more plentifully than sheep, matching a small-critter
    // feel.
    static constexpr float kRabbitSpawnIntervalSeconds = 22.0f;
    static constexpr int kMaxRabbits = 8;
    static constexpr float kRabbitMinDist = 4.0f;
    static constexpr float kRabbitMaxDist = 12.0f;
    static constexpr float kRabbitSpeed = 3.2f;             // faster than a soldier's implicit 2.5 tiles/sec
    static constexpr float kRabbitWanderIntervalSeconds = 3.0f;
    static constexpr float kRabbitWanderMinDist = 1.5f;
    static constexpr float kRabbitWanderMaxDist = 4.0f;
    static constexpr float kRabbitHuntSeconds = 1.0f;       // quick kill once actually cornered
    static constexpr int kRabbitHuntFoodYield = 8;          // smaller than a sheep's kHuntFoodYield (15)

    // Chickens: unlike every other wildlife type, these don't spawn out in
    // the open at all -- see trySpawnChickenNearFarm() -- they only appear
    // near a completed Farm the player has actually built, reading as "the
    // farm's own livestock" rather than generic map wildlife. Caught by a
    // VILLAGER (not a soldier -- see the CHICKEN branch in handleTap() and
    // the VILLAGER branch in update()), for a smaller/quicker reward than
    // even a rabbit, matching how minor a chicken should feel to catch.
    static constexpr float kChickenSpawnIntervalSeconds = 26.0f;
    static constexpr int kMaxChickens = 6;
    static constexpr float kChickenNearFarmMinDist = 1.2f;
    static constexpr float kChickenNearFarmMaxDist = 3.2f;
    static constexpr float kChickenHuntSeconds = 0.8f;      // quicker than even a rabbit (1.0)
    static constexpr int kChickenHuntFoodYield = 6;         // smaller than a rabbit's kRabbitHuntFoodYield (8)
    static constexpr float kChickenHuntRange = 1.4f;        // a villager must be standing right next to it

    static constexpr float kWolfSpawnIntervalSeconds = 45.0f;
    static constexpr int kMaxWolves = 4;
    static constexpr float kCampSpawnIntervalSeconds = 90.0f;
    static constexpr int kMaxCamps = 3;

    static constexpr float kWildlifeMinDist = 6.0f;
    static constexpr float kWildlifeMaxDist = 14.0f;
    static constexpr float kCampMinDist = 10.0f;
    static constexpr float kCampMaxDist = 18.0f;
    static constexpr float kApeBossMinDist = 14.0f;
    static constexpr float kApeBossMaxDist = 22.0f;
    static constexpr float kElephantBearMinDist = 14.0f;
    static constexpr float kElephantBearMaxDist = 24.0f;

    // 2026-09-08: elapsed-playtime gating for the tougher hostile spawns, per
    // the user's request -- raiders/wolves/elephants+bears/the giant ape
    // shouldn't be able to show up the instant a House finishes, only after
    // the player has actually been at it a while. Each threshold is checked
    // alongside the existing dangerUnlocked (House-built) gate in
    // updateSpawns(), not instead of it -- both still have to be true.
    // ENEMY_CAMP is intentionally left ungated (not mentioned by the user).
    // Thresholds follow the order the user listed the four threats in,
    // matched against the three explicit minute options plus "or more":
    //
    // 2026-09-11: RAIDER/GIANT_APE moved much earlier, per the user's
    // request ("let the raiders initially start coming after 10 minutes...
    // Let the giant ape start coming after 20 minutes") -- Wolf/Elephant/
    // Bear were left alone since the user didn't mention them this time.
    static constexpr float kRaiderUnlockSeconds = 10.0f * 60.0f;              // 10 min
    static constexpr float kWolfUnlockSeconds = 45.0f * 60.0f;                // 45 min
    static constexpr float kElephantBearUnlockSeconds = 60.0f * 60.0f;        // 60 min
    static constexpr float kApeBossUnlockSeconds = 20.0f * 60.0f;             // 20 min

    // Search radii for teamwork-mode auto-work: how far a fully idle
    // villager/soldier will look for a resource tile / hostile target to
    // occupy itself with.
    static constexpr int kTeamworkSearchRadius = 15;
    static constexpr float kSoldierTeamworkSearchRadius = 12.0f;

    float sheepSpawnTimer_ = 0.0f;
    float wolfSpawnTimer_ = 0.0f;
    float campSpawnTimer_ = 0.0f;
    float raidSpawnTimer_ = 0.0f;
    float apeBossSpawnTimer_ = 0.0f;
    // 2026-09-09: counts down from kRaiderMonsterMinGapSeconds every time a
    // raider/giant-ape attack concludes -- see that constant's doc comment.
    // Blocks new RAIDER/GIANT_APE spawns entirely while positive, regardless
    // of either type's own timer/chance roll.
    float raiderMonsterCooldownRemaining_ = 0.0f;

    // 2026-09-11 feature, per the user's request ("repeat them... whenever
    // the gold, wood or food goes very large"): hoarding a big stockpile
    // now forces an EXTRA raider/ape attack on top of the normal timer/
    // chance/kRaiderMonsterMinGapSeconds gating -- see the "wealth-triggered
    // attack" block in updateSpawns(). Each has its own short cooldown
    // (kWealthAttackCooldownSeconds) purely to stop it firing every single
    // frame while gold/wood/food sits above kWealthAttackThreshold; unlike
    // raiderMonsterCooldownRemaining_ this does NOT block the normal
    // timer-based checks, and the normal checks don't block this either --
    // the two systems are independent, so a wealthy player can face both a
    // scheduled raid and a wealth-triggered one in the same stretch of
    // time. Not persisted (same reasoning as idleSoldierGridTimer_ above --
    // a pacing knob, harmless to restart at 0 after a load).
    float wealthRaiderCooldownRemaining_ = 0.0f;
    float wealthApeCooldownRemaining_ = 0.0f;
    static constexpr float kWealthAttackThreshold = 5000.0f; // gold/wood/food level considered "very large" (was 2000; economy fix)
    static constexpr float kWealthAttackCooldownSeconds = 8.0f * 60.0f; // 8 min between wealth-triggered attacks (was 5)

    // 2026-09-10: counts down to zero, then fires
    // arrangeIdleSoldiersIfClustered() and resets -- see that function's
    // doc comment. Deliberately infrequent (every kIdleSoldierGridIntervalSeconds,
    // not every frame): recomputing a cluster's centroid from live positions
    // every single frame while its members are still mid-walk would keep
    // shifting their target out from under them (a moving centroid chasing
    // its own members), reading as a wobble instead of a clean snap into
    // formation. Not persisted in the save file -- it's purely a pacing
    // knob, harmless to restart at 0 (fires on the very next tick) after a
    // load.
    float idleSoldierGridTimer_ = 0.0f;
    static constexpr float kIdleSoldierGridIntervalSeconds = 1.0f;

    float elephantSpawnTimer_ = 0.0f;
    float bearSpawnTimer_ = 0.0f;
    float rockSpawnTimer_ = 0.0f;
    float merchantSpawnTimer_ = 0.0f;
    float rabbitSpawnTimer_ = 0.0f;
    float chickenSpawnTimer_ = 0.0f;

    // 2026-09-08: total elapsed play time across the whole save, in seconds
    // -- incremented unconditionally in update(), gates the tougher hostile
    // spawns (see kRaiderUnlockSeconds etc. above and updateSpawns()).
    // Persisted as an OPTIONAL trailing field at the very end of the save
    // file (see saveToFile()/loadFromFile()) rather than bumping
    // kSaveFormatVersion, so older saves keep loading fine -- a save written
    // before this feature existed just gets treated as already past every
    // threshold (see loadFromFile()) instead of being rejected outright.
    float totalPlayTimeSeconds_ = 0.0f;

    // 2026-09-08: counts down after each "your troops need healing" Toast
    // (see kHealMessageCooldownSeconds / the SOLDIER retreat-to-heal branch
    // in update()) so several soldiers dropping below the retreat threshold
    // in the same fight only produce one message, not one per soldier.
    float healMessageCooldown_ = 0.0f;

    // --- Teamwork mode / work groups ---
    bool teamworkEnabled_ = false;
    bool peasantsSummoned_ = false;
    int groupTasks_[3] = {0, 0, 0}; // per-group task: 0 = idle, 1 = wood, 2 = gold

    // 2026-09-08: cycles 0/1 (-> wood/gold) across successive ungrouped
    // idle-villager auto-work assignments in update(), so the workforce ends
    // up roughly evenly split across both gatherable resources over time
    // instead of everyone piling onto whichever tile happens to be nearest
    // (see the VILLAGER auto-work block in update()).
    // Deliberately not persisted -- it's just an in-session rotation
    // counter, not meaningful game state, so it simply restarts at 0 after
    // a reload rather than needing a save-format entry of its own.
    int autoWorkRotation_ = 0;

    // --- Native-Toast message queue & one-shot UI event flags ---
    std::vector<std::string> pendingMessages_;

    // 2026-09-08: true only while beginCatchUp()/processCatchUpChunk() is
    // fast-forwarding update() through however much real time passed since
    // the app was last open -- see pushMessage() below. Without this,
    // reopening the app after even a short absence could silently simulate
    // several wolf/camp/raider spawn-and-defeat cycles worth of update()
    // ticks in one burst before the very first frame ever renders, each
    // queuing its own Toast (see Renderer::onDrawFrame's `while
    // (consumePendingMessage(...))` drain loop) -- so the player would be
    // hit with a dozen-plus messages all at once the instant the game
    // opened, none of which happened while they were actually watching.
    // Suppressing messages queued during catch-up entirely (rather than
    // trying to summarize them) is the simplest fix; messages from ordinary
    // in-session play are completely unaffected.
    bool catchingUpSilently_ = false;

    // 2026-09-26: how much simulated wall-clock time processCatchUpChunk()
    // still has left to run through (catchUpRemainingSeconds_) out of the
    // original total (catchUpTotalSeconds_, used only to compute
    // getCatchUpProgressFraction() -- never decremented itself). Both are
    // deliberately not persisted: catch-up is a one-time thing that happens
    // once per cold start/resume, computed fresh from
    // getLastSaveEpochSeconds() vs. "now" each time, not state that needs to
    // survive its own interruption.
    float catchUpRemainingSeconds_ = 0.0f;
    float catchUpTotalSeconds_ = 0.0f;

    // 2026-09-09: per the user's request to cut down on message spam --
    // counts down from kLoginMessageGraceSeconds once real (non-catch-up)
    // gameplay begins each session, and pushMessage() drops every message
    // outright while it's still positive. Deliberately not persisted (like
    // every other spawn/session timer above) -- it's meant to gate the start
    // of *this* session, so it always starts fresh at kLoginMessageGraceSeconds
    // on a new GameLogic instance rather than carrying over from a save.
    // Only decremented by genuine per-frame deltaTime (see update()'s guard
    // against catchingUpSilently_), so a large offline catch-up burst can't
    // burn through the grace period in one go and leave 0 seconds of real
    // post-login quiet time.
    static constexpr float kLoginMessageGraceSeconds = 20.0f;
    float loginMessageGraceRemaining_ = kLoginMessageGraceSeconds;

    bool buildSoundPending_ = false;
    bool levelUpSoundPending_ = false;      // see consumeLevelUpSoundPending()
    bool achievementSoundPending_ = false;  // see consumeAchievementSoundPending()
    bool pendingCampConquest_ = false;
    float pendingCampX_ = 0.0f;
    float pendingCampY_ = 0.0f;
    bool pendingChallengeVictory_ = false;
    float pendingChallengeX_ = 0.0f;
    float pendingChallengeY_ = 0.0f;
    // Id of the enemy camp startChallenge() last sent the army after, or -1
    // if no challenge is currently in flight. Checked when a camp dies (see
    // the SOLDIER branch's ENEMY_CAMP defeat handling in update()) to tell a
    // challenge win apart from an incidental camp kill.
    int challengeCampId_ = -1;

    // --- Persistence ---
    int64_t lastSaveEpochSeconds_ = 0;

    // Queues a native-Toast message for the renderer to show on its next
    // consumePendingMessage() poll. Defined inline here (rather than in
    // GameLogic.cpp) since every call site is a one-line "queue this
    // string" with no other logic attached.
    //
    // 2026-09-09: `relevant` defaults to true (unchanged behavior for every
    // call site that doesn't pass it explicitly) -- per the user's "reduce
    // the number of message alerts... only show very relevant messages"
    // request, call sites for routine/minor flavor events (a sheep/rabbit/
    // chicken caught, a rock cleared, a wolf defeated, a tile-name Toast,
    // etc.) now explicitly pass false so they're dropped for good past the
    // login grace period, while anything left at the default (threats
    // appearing, deaths, evolutions, raid/monster outcomes, troops needing
    // healing, direct results of a player command) keeps showing.
    void pushMessage(const std::string &message, bool relevant = true) {
        if (catchingUpSilently_) return; // see catchingUpSilently_'s doc comment above
        if (loginMessageGraceRemaining_ > 0.0f) return; // see its own doc comment above
        if (!relevant) return;
        pendingMessages_.push_back(message);
    }

    void spawnEntity(EntityType type, float x, float y);

    /*!
     * 2026-09-09: walks every currently-selected entity of `type` into a
     * centered, evenly-spaced grid formation (roughly square: ceil(sqrt(n))
     * columns) around the group's own current average position, spaced
     * `cellSize` tiles apart -- enough to clear each other without
     * overlapping (see kGridFormationSpacingVillager/kGridFormationSpacingSoldier's
     * doc comment for how that spacing was picked). Just issues a normal
     * move order per entity (clears its jobQueue, sets isMoving/
     * targetPosition) -- the usual movement/separation code in update()
     * does the actual walking and keeps them from clipping through each
     * other or a building along the way, and a player tap immediately after
     * still overrides it like any other move order. A no-op if fewer than 2
     * entities of `type` are currently selected (nothing to arrange).
     * 2026-09-10: now just builds the group and hands off to
     * arrangeGroupInGrid() below, which does the actual math -- shared with
     * arrangeIdleSoldiersIfClustered()'s automatic version of the same idea.
     */
    void arrangeSelectedInGrid(EntityType type, float cellSize);

    /*!
     * 2026-09-10: the actual grid-formation math, factored out of
     * arrangeSelectedInGrid() so it can be reused for any group of
     * entities, not just an explicitly player-selected one -- see
     * arrangeIdleSoldiersIfClustered() below. Skips any entity already
     * sitting within kGridAlreadySettledTolerance of its computed slot
     * (rather than unconditionally reissuing a move order to everyone every
     * time), so calling this repeatedly on a group that's already settled
     * into formation is a cheap no-op instead of a constant, pointless
     * re-walk -- important since arrangeIdleSoldiersIfClustered() calls this
     * periodically, not just once.
     */
    void arrangeGroupInGrid(const std::vector<std::shared_ptr<Entity>> &group, float cellSize);

    /*!
     * 2026-09-10: per the user's request that idle soldiers "group in a
     * square grid with distance between each soldier" -- unlike
     * arrangeSelectedInGrid() above (only runs when the player explicitly
     * taps Select Soldiers), this runs on its own, periodically (see
     * idleSoldierGridTimer_/kIdleSoldierGridIntervalSeconds), and tidies up
     * ONLY soldiers that are both idle (no task, not moving, not retreating
     * to heal) AND already standing near each other -- a simple
     * radius-based flood-fill groups idle soldiers into clusters, and any
     * cluster of 2+ gets arranged into its own grid via arrangeGroupInGrid().
     * A lone idle soldier (e.g. left standing guard somewhere on its own)
     * is never touched, since a cluster of 1 has nothing to arrange against
     * -- this only ever tidies soldiers that were already bunched together,
     * never teleports scattered ones into one spot.
     */
    void arrangeIdleSoldiersIfClustered();

    /*!
     * Checks the current session goal (see getSessionGoalIndex()) against
     * live counts, advancing to the next goal in the rotation and firing a
     * milestone celebration the moment its target is met. A small rotating
     * list -- Build 2 Houses, Hire 5 Villagers, Train 3 Soldiers, Reach 200
     * XP, Defeat 5 enemies -- wrapping back to the start once all five have
     * been cycled through. Called once per update() tick.
     */
    void updateSessionGoal();

    /*!
     * Attempts to spawn `type` at a random point between minDist and maxDist
     * tiles from the town center, retrying a handful of times if it lands on
     * non-buildable ground. Used for sheep/wolf/camp spawning. Silently does
     * nothing if every attempt fails. `speedOverride`, if >= 0, replaces the
     * new entity's default speed (used by rabbits, which wander/flee faster
     * than the default -- see kRabbitSpeed); left at -1 by every other
     * caller, which keeps the Entity constructor's default speed.
     */
    // 2026-09-09: unlike every other trySpawnAt() caller, a chicken's spawn
    // point is relative to a randomly chosen completed Farm entity, not the
    // town center -- picks one at random from all non-under-construction
    // FARMs and attempts a placement within
    // kChickenNearFarmMinDist..kChickenNearFarmMaxDist tiles of it. A no-op
    // (skips this spawn cycle) if the player has no completed Farm yet.
    void trySpawnChickenNearFarm();

    void trySpawnAt(EntityType type, float minDist, float maxDist, int startingHealth,
                     float speedOverride = -1.0f);
    void updateSpawns(float deltaTime);

    /*!
     * 2026-09-10: "rival camps that grow over time" -- every ENEMY_CAMP
     * still standing (i.e. not already destroyed) ages up one level every
     * kCampLevelUpIntervalSeconds, up to kCampMaxLevel, getting tougher
     * (more health, stronger attack -- see the combat tick's target->level
     * scaling) and paying out a bigger reward on eventual defeat, plus
     * spawning an extra RAIDER guard nearby at kCampGuardLevel1/2. Reuses
     * Entity::actionTimer as this timer -- safe because a camp is always
     * the *target*, never the attacker, in the combat tick that's the only
     * other place actionTimer gets touched for entities in general (that
     * code advances the attacking SOLDIER's actionTimer, never the camp
     * target's), so a camp's own actionTimer is otherwise permanently 0/
     * unused. Called once per update() tick.
     */
    void updateCampGrowth(float deltaTime);

    /*!
     * Spawns one RAIDER near `camp`'s position (kCampGuardMinDist..
     * kCampGuardMaxDist tiles away) as reinforcement -- see
     * updateCampGrowth()'s doc comment for when this fires. Mirrors
     * trySpawnChickenNearFarm()'s "spawn relative to an existing entity,
     * not the town center" pattern, just for a hostile instead.
     */
    void trySpawnCampGuard(const std::shared_ptr<Entity> &camp);

    /*!
     * Counts down Tile::treeRespawnTimer for every tile currently pending a
     * respawn (a WOOD tile chopped down to GRASS), turning it back into a
     * fresh WOOD tile once the timer elapses. See Tile::treeRespawnTimer's
     * doc comment for why only trees (not gold) get this.
     */
    void updateTreeRespawns(float deltaTime);

    bool hasCompletedBuildingOfType(EntityType type) const;

    // --- 25-level progression helpers (2026-09-26) -- small entity-scan
    // counters used only by getGoalProgress()'s switch, following the exact
    // same loop-over-entities_ pattern as hasCompletedBuildingOfType()/
    // getCompletedHouseCount() just above/below. Kept private since nothing
    // outside GameLogic needs these directly (the Renderer only reads the
    // already-public getGoalProgress()/getGoalTarget()/getGoalStage()). ---
    int countSoldiersAtLevelAtLeast(int minLevel) const;
    int countSoldiersEvolvedPastFoot() const;
    int countSoldiersAtVeteranRankOrAbove() const;
    int countSoldiersAtTier(SoldierType tier) const;
    int countLiveMonuments() const;

    /*!
     * Gently pushes apart any two VILLAGER/SOLDIER units standing closer
     * together than their combined getFootprintRadius() (several soldiers
     * converging on the same combat target, or a fresh summon/challenge
     * fan-out landing tighter than intended, otherwise reads as one
     * overlapping blob instead of visibly separate people), and pushes a
     * unit fully clear of a player-built structure (Town Center, House,
     * Farm, Monument) it's ended up standing inside of. Purely a cosmetic
     * position nudge (no effect on combat/targeting/gathering), run once
     * per frame after movement/combat for every living unit.
     *
     * 2026-09-09: was soldier-vs-soldier only (see kSoldierSeparationDist,
     * now folded into getFootprintRadius()'s per-type sums) -- widened to
     * also cover villagers and buildings per the user's request that units
     * not overlap each other or stand inside a building. Deliberately still
     * does NOT push hostile entities (camps, wildlife, raiders, the ape) --
     * several of them rely on a soldier/raider being able to walk exactly
     * onto their tile to trigger combat/raid logic elsewhere in update(),
     * and pushing them off that tile here would break it.
     */
    void resolveUnitSeparation();

    /*!
     * 2026-09-10: per the user's request that villagers/soldiers "don't
     * bump into buildings, stop before that" -- checks whether moving to
     * (proposedX, proposedY) this frame would cross into a Town Center/
     * House/Farm/Monument's footprint, the same clearance
     * resolveUnitSeparation()'s building pass enforces after the fact. The
     * building the unit is actually walking TO (targetX, targetY sitting on
     * or very near that building -- e.g. a soldier retreating to heal at
     * the palace, or a villager whose job genuinely ends at a building) is
     * always exempt, so this only ever blocks incidentally walking through
     * some OTHER building on the way somewhere else. Called only for
     * VILLAGER/SOLDIER movement (see update()'s isMoving block) -- hostile
     * entities still walk straight at buildings on purpose (a raider must
     * be able to reach the house/farm it's raiding).
     *
     * 2026-09-11 bugfix: this used to just report yes/no, and the caller's
     * only response to "yes" was to stop dead and never move again --
     * exactly the "soldiers get stuck on buildings" bug the user reported.
     * Now returns the actual blocking building (nearest one, if more than
     * one straight-line candidate exists) so the caller can steer AROUND it
     * instead of just halting -- see the isMoving block's use of this and
     * of the new steerAroundBuilding() helper below.
     */
    std::shared_ptr<Entity> findBlockingBuilding(EntityType movingType, float proposedX, float proposedY,
                                                  float targetX, float targetY) const;

    /*!
     * 2026-09-11: companion to findBlockingBuilding() above, added per the
     * user's report that "soldiers are still bumping into each other and
     * then not able to move" -- findBlockingBuilding() only ever steered a
     * unit around a BUILDING in its path; another VILLAGER/SOLDIER standing
     * in the way had no such handling, so a moving unit would just walk
     * straight at it and rely entirely on resolveUnitSeparation() to shove
     * the two apart after the fact. When the other unit was itself
     * stationary (idle, fighting, or another unit converging on a nearby
     * formation slot), that push-then-walk-straight-back-in cycle could
     * repeat every single frame with no net progress -- a standoff that
     * looked exactly like being stuck. This checks whether moving to
     * (proposedX, proposedY) this frame would cross into another living
     * VILLAGER/SOLDIER's own clearance radius (the same distance
     * resolveUnitSeparation()'s unit-unit pass enforces), excluding `self`.
     * Unlike findBlockingBuilding(), there's no "this IS my destination"
     * exemption to check -- a move order's target is always a position or a
     * hostile/huntable entity, never another villager or soldier, so any
     * nearby one is always fair game to steer around. Returns the nearest
     * blocking unit, or nullptr if the path is clear.
     */
    std::shared_ptr<Entity> findBlockingUnit(const std::shared_ptr<Entity> &self, float proposedX,
                                              float proposedY) const;

    /*!
     * 2026-09-11: given a unit that findBlockingBuilding() or (as of the
     * same day) findBlockingUnit() just reported is about to walk into
     * `blocker`, returns a step direction (not necessarily normalized to
     * speed -- x/y are a unit-length-ish vector, see the isMoving block for
     * how it's scaled) that goes AROUND the blocker's footprint instead of
     * straight at it -- works identically whether `blocker` is a building
     * or another villager/soldier, since it only ever looks at `blocker`'s
     * position, never its type. A tangent direction around the blocker's
     * circle, picked on whichever side keeps the unit
     * heading roughly toward its real target (so it doesn't wastefully
     * detour the "wrong" way around), blended with a small outward push so
     * the unit actually clears the footprint over successive frames rather
     * than skimming its edge indefinitely. No pathfinding/waypoints are
     * stored anywhere -- this is recomputed fresh from the unit's current
     * position every single frame it's still blocked, so it naturally stops
     * being invoked (and the unit just resumes walking straight at its
     * target) the moment the direct line is clear again.
     */
    Vector2f steerAroundBuilding(const Entity &entity, const Entity &blocker,
                                  float targetX, float targetY) const;

    /*!
     * 2026-09-10: per the user's request that "archers and shooters attack
     * from a small distance instead of overlapping with the target" --
     * given a soldier about to be ordered to attack/hunt whatever sits at
     * (targetX, targetY), returns where it should actually walk to. FOOT/
     * ARCHER (ranged -- see kRangedEngageDistance's doc comment) get a
     * point kRangedEngageDistance tiles back from the target, along the
     * line toward the soldier's own current position (or, if the soldier
     * is already closer than that, its own current position unchanged, so
     * it doesn't step any closer at all) -- CAVALIER/KING_KONG (melee) get
     * the target's exact position back unchanged, same as before this
     * feature, since a melee unit is supposed to close all the way in.
     * Called at the moment an attack ORDER is issued (handleTap()'s combat
     * blocks, and the teamwork auto-target search) -- not from the combat
     * tick itself, which only ever reuses targetPosition for the renderer's
     * arrow-aim visual and never actually moves a stationary, already-
     * fighting soldier.
     */
    Vector2f computeSoldierEngagePosition(const Entity &soldier, float targetX, float targetY) const;

    void updateGoalProgress();
    void updateFoodAlert(float deltaTime);

    /*!
     * Finds the nearest wood/gold tile to (fromX, fromY) within maxRadius
     * tiles (ring search, so the first hit is the nearest), optionally
     * filtered to just wood (taskFilter == 1) or just gold (taskFilter ==
     * 2); 0 matches either. Returns false if nothing matched in range.
     */
    bool isTileCoveredByBuilding(int tx, int ty) const;
    bool isLineWalkable(float ax, float ay, float bx, float by) const;
    bool planRoute(Vector2f from, Vector2f to, std::vector<Vector2f> &outRoute) const;
    void updateRouteFor(Entity &e);
    void moveRespectingTerrain(Entity &e, float stepX, float stepY);
    void payIntoMonument(Entity &m, float deltaTime);
    void initRegions();
    void updateRegions();
    void spawnRegionCamp(int region);
    void claimRegion(int region);
    int regionGoldBonus(int tx, int ty) const;
    void relocateEntitiesOntoLand();
    bool mapIndexFor(int x, int y, int &outIndex) const;
    bool findNearestResourceTile(float fromX, float fromY, int maxRadius,
                                  float &outX, float &outY, int taskFilter) const;

    static int64_t tileKey(int x, int y);
    Tile &tileAt(int x, int y); // creates the tile (as grass) if it doesn't exist yet
    void ensureGenerated(int x, int y);

    /*!
     * Guarantees every tile within `radius` (in tiles, square not circular)
     * of (cx, cy) has been generated. Called for every entity each update()
     * tick so fresh terrain appears as units approach the edge of what's
     * been explored so far, rather than the world stopping at a hard wall.
     */
    void ensureExploredAround(float cx, float cy, int radius);

    /*!
     * True if the tile at (x, y) is grass and clear of every other entity,
     * i.e. it's a valid spot to place a new building/spawn. `placingType`
     * decides how much clearance is required: see getFootprintRadius().
     * 2026-09-09: was a single flat kBuildableClearance regardless of what
     * was being placed or what it was near -- far too small for anything
     * bigger than a single tile (a House/Farm/Monument reads as 2-3 tiles
     * wide on screen), which is why buildings could visually overlap each
     * other despite this check technically passing. Now sums both entities'
     * real footprint radii instead, per the user's request.
     */
    bool isBuildable(int x, int y, EntityType placingType) const;

    /*!
     * Approximate solid footprint radius (in tiles) for collision/clearance
     * purposes -- how much space this entity type needs around its center
     * before another entity is considered to be overlapping it. Loosely
     * follows Renderer.cpp's baseScale multipliers (a bigger sprite gets a
     * bigger radius) but deliberately smaller than the full visual
     * half-width, since sprite art carries a lot of transparent padding
     * around the actual silhouette -- using the raw visual size would force
     * far more spacing than the art actually needs. Used by isBuildable()
     * (building/spawn placement) and resolveUnitSeparation() (continuous
     * unit separation).
     */
    float getFootprintRadius(EntityType type) const;
};

#endif //KOH_GAMELOGIC_H
