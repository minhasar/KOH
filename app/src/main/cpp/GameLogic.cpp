#include "GameLogic.h"
#include "UaeMapData.h"
#include <queue>

namespace {
unsigned int tileHash(int x, int y); // UAE map, defined below
}
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <ctime>

namespace {
constexpr float kGatherIntervalSeconds = 1.0f; // how often a stationed villager produces a tick of resource
constexpr int kGatherYield = 5;                // resource gained per tick (wood/gold)
constexpr int kWoodCharges = 6;                // ticks available before a wood tile depletes
constexpr int kGoldCharges = 4;                // ticks available before a gold tile depletes (rarer, so scarcer)
constexpr int kInitialExploreRadius = 10;      // tiles around the town center generated at startup
constexpr int kExploreRadius = 8;              // tiles around each entity kept generated every frame

// Movement realism (see Entity::currentSpeedFrac/facingLeft, applied in
// update()'s isMoving branch): how quickly a unit ramps up to full speed
// after starting a move, and the distance-to-target radius within which it
// starts easing back down instead of stopping dead. kMoveAccelerationPerSecond
// of 3.0 reaches full speed in about a third of a second -- brisk enough to
// still feel responsive to a tap, not a slow wind-up.
constexpr float kMoveAccelerationPerSecond = 3.0f;
constexpr float kMoveDecelerationRadius = 0.35f; // tiles

// Roughly matches the original fixed-map density (10 wood + 5 gold out of a
// 20x20 = 400 tile map): ~2.5% wood, ~1.25% gold, rest grass.
// (Uniform kWoodChancePercent/kGoldChancePercent replaced by per-terrain
// densities in ensureGenerated() for the UAE map, 2026-11-28.)

constexpr float kHouseBuildSeconds = 6.0f;
constexpr float kFarmBuildSeconds = 6.0f;
constexpr float kHireSeconds = 4.0f;
constexpr float kFarmGrowSeconds = 4.0f;
constexpr int kFarmFoodYield = 8;
// 2026-09-09: replaced the old flat kBuildableClearance (0.6, far too small
// for anything bigger than a single tile) with per-type footprint radii --
// see GameLogic::getFootprintRadius()/isBuildable(). These two margins are
// the only tuning left global: a slightly bigger gap when placing a new
// building (so it doesn't just barely clear an existing one) than when a
// walking VILLAGER/SOLDIER is merely nudged clear of one in
// resolveEntityOverlaps() (so units don't get shoved unnecessarily far from
// a building they're working right next to).
constexpr float kBuildPlacementMargin = 0.15f;
constexpr float kUnitBuildingOverlapMargin = 0.1f;
constexpr float kUnitUnitOverlapMargin = 0.03f;

// 2026-09-11 bugfix ("still getting stuck at some obstacles and they don't
// stand idle when there is no work -- they keep continuing in the running
// motion"): findBlockingBuilding()/findBlockingUnit() + steerAroundBuilding()
// keep a unit MOVING around an obstacle, but in a tight deadlock -- e.g. two
// units converging on adjacent formation slots whose paths cross, or a
// standoff where steering one unit clear just walks it into another blocker
// -- that steering can circle or oscillate forever without the straight-line
// distance to the target ever dropping under arrivalThreshold. Since the
// renderer picks the walk/run sprite purely from Entity::isMoving (see
// Renderer.cpp), a unit stuck like that visibly never stops "running" even
// though it's making no real progress. These constants drive a periodic
// progress check (below, in update()'s isMoving branch): every
// kStuckCheckIntervalSeconds, compare the current distance-to-target against
// the distance recorded at the previous check. If it hasn't shrunk by at
// least kStuckMinProgress tiles, that's one "no progress" strike; three in a
// row (kStuckStrikesLimit) means the unit gives up right where it is --
// isMoving is cleared exactly like a normal arrival, so it drops back to its
// idle sprite and stands there instead of animating in place forever. A
// genuinely-unstuck unit resets its strikes back to 0 the moment it makes
// real progress again, so this never cuts short an ordinary detour.
constexpr float kStuckCheckIntervalSeconds = 0.6f;
constexpr float kStuckMinProgress = 0.05f;
constexpr int kStuckStrikesLimit = 3;

// 2026-09-09: grid-cell spacing for arrangeSelectedInGrid() -- how far apart
// (tiles, center to center) "Select Peasants"/"Select Soldiers" space units
// out when lining them up. Each is comfortably more than double that type's
// own getFootprintRadius() (VILLAGER 0.22, SOLDIER 0.24), so neighboring
// cells never overlap even before resolveUnitSeparation() gets a chance to
// nudge anyone. SOLDIER gets a bit more than VILLAGER despite its only
// slightly bigger collision footprint, because a soldier's *visual* size
// (baseScale in Renderer.cpp) is noticeably larger than a villager's --
// footprint-only spacing would look visually cramped even though it's
// technically non-overlapping.
constexpr float kGridFormationSpacingVillager = 0.8f;
constexpr float kGridFormationSpacingSoldier = 0.95f;
}

int64_t GameLogic::tileKey(int x, int y) {
    // Pack two 32-bit tile coordinates into one 64-bit key for the hash map.
    return (static_cast<int64_t>(x) << 32) ^ (static_cast<uint32_t>(y));
}

void GameLogic::ensureGenerated(int x, int y) {
    int64_t key = tileKey(x, y);
    if (tiles_.find(key) != tiles_.end()) {
        return; // already generated
    }

    Tile tile;
    // 2026-11-28 (UAE map): resources follow the land -- date palms in the
    // oases, mangroves on sheltered shores, pearl beds along the coast, copper in
    // the Hajar mountains, the odd ghaf tree or outcrop in open desert, nothing
    // on salt flats or water. Per-mille chances; a hash (not rand()) keeps the
    // same tile the same across reloads.
    int woodPerMille = 0, goldPerMille = 0;
    switch (getTerrain(x, y)) {
        case TerrainType::DESERT:   woodPerMille = 12;  goldPerMille = 4;  break;
        case TerrainType::COAST:    woodPerMille = 15;  goldPerMille = 150; break; // pearls
        case TerrainType::OASIS:    woodPerMille = 330; goldPerMille = 0;  break; // date palms
        case TerrainType::MANGROVE: woodPerMille = 450; goldPerMille = 0;  break;
        case TerrainType::MOUNTAIN: woodPerMille = 0;   goldPerMille = 45; break; // copper
        default: break; // SEA, BORDER, SABKHA: barren
    }
    int roll = (int) (tileHash(x, y) % 1000u);
    if (roll < goldPerMille) {
        tile.type = TileType::GOLD;
        tile.charges = kGoldCharges;
    } else if (roll < goldPerMille + woodPerMille) {
        tile.type = TileType::WOOD;
        tile.charges = kWoodCharges;
    } else {
        tile.type = TileType::GRASS;
        tile.charges = 0;
    }
    tiles_[key] = tile;

    // Grow the known bounding box so the renderer's draw loop picks up the
    // newly generated tile.
    if (tiles_.size() == 1) {
        minX_ = maxX_ = x;
        minY_ = maxY_ = y;
    } else {
        minX_ = std::min(minX_, x);
        maxX_ = std::max(maxX_, x);
        minY_ = std::min(minY_, y);
        maxY_ = std::max(maxY_, y);
    }
}

GameLogic::Tile &GameLogic::tileAt(int x, int y) {
    ensureGenerated(x, y);
    return tiles_[tileKey(x, y)];
}

// ---- UAE map (2026-11-28) ----------------------------------------------------
namespace {
// Decoded once from the RLE table in UaeMapData.h: one TerrainType code per tile,
// row-major from the south-west corner.
const std::vector<unsigned char> &uaeTerrain() {
    static const std::vector<unsigned char> grid = [] {
        std::vector<unsigned char> g;
        g.reserve((size_t) UaeMap::kWidth * UaeMap::kHeight);
        for (int i = 0; i + 1 < UaeMap::kRleLength; i += 2) {
            g.insert(g.end(), UaeMap::kRle[i], UaeMap::kRle[i + 1]);
        }
        g.resize((size_t) UaeMap::kWidth * UaeMap::kHeight, (unsigned char) TerrainType::SEA);
        return g;
    }();
    return grid;
}

bool terrainWalkable(unsigned char t) {
    return t != (unsigned char) TerrainType::SEA && t != (unsigned char) TerrainType::BORDER;
}

// 4-connected land areas, so A* (which never cuts corners) agrees with it.
const std::vector<int> &uaeComponents() {
    static const std::vector<int> comp = [] {
        const auto &g = uaeTerrain();
        const int w = UaeMap::kWidth, h = UaeMap::kHeight;
        std::vector<int> c(g.size(), -1);
        std::vector<int> stack;
        int next = 0;
        for (int i = 0; i < (int) g.size(); ++i) {
            if (c[i] != -1 || !terrainWalkable(g[i])) continue;
            c[i] = next;
            stack.push_back(i);
            while (!stack.empty()) {
                int k = stack.back();
                stack.pop_back();
                int kx = k % w, ky = k / w;
                const int nx[4] = {kx + 1, kx - 1, kx, kx};
                const int ny[4] = {ky, ky, ky + 1, ky - 1};
                for (int n = 0; n < 4; ++n) {
                    if (nx[n] < 0 || ny[n] < 0 || nx[n] >= w || ny[n] >= h) continue;
                    int j = ny[n] * w + nx[n];
                    if (c[j] == -1 && terrainWalkable(g[j])) {
                        c[j] = next;
                        stack.push_back(j);
                    }
                }
            }
            ++next;
        }
        return c;
    }();
    return comp;
}

// Cheap deterministic per-tile hash, so the same tile always gets the same
// resource -- the map looks identical after a reload (tiles aren't saved).
unsigned int tileHash(int x, int y) {
    unsigned int h = (unsigned int) x * 73856093u ^ (unsigned int) y * 19349663u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}
}  // namespace

bool GameLogic::mapIndexFor(int x, int y, int &outIndex) const {
    // The palace starts at (originX_, originY_), which is central Abu Dhabi on the map.
    int col = x - (int) std::lround(originX_) + UaeMap::kStartCol;
    int row = y - (int) std::lround(originY_) + UaeMap::kStartRow;
    if (col < 0 || row < 0 || col >= UaeMap::kWidth || row >= UaeMap::kHeight) return false;
    outIndex = row * UaeMap::kWidth + col;
    return true;
}

TerrainType GameLogic::getTerrain(int x, int y) const {
    int idx;
    if (!mapIndexFor(x, y, idx)) return TerrainType::SEA;
    return (TerrainType) uaeTerrain()[idx];
}

bool GameLogic::isWalkableTile(int x, int y) const {
    return terrainWalkable((unsigned char) getTerrain(x, y));
}

bool GameLogic::isBuildableTerrain(int x, int y) const {
    TerrainType t = getTerrain(x, y);
    return t == TerrainType::DESERT || t == TerrainType::COAST || t == TerrainType::OASIS;
}

int GameLogic::getLandComponent(int x, int y) const {
    int idx;
    if (!mapIndexFor(x, y, idx)) return -1;
    return uaeComponents()[idx];
}

bool GameLogic::isLineWalkable(float ax, float ay, float bx, float by) const {
    float dx = bx - ax, dy = by - ay;
    float dist = std::sqrt(dx * dx + dy * dy);
    int steps = std::max(1, (int) std::ceil(dist / 0.25f));
    for (int i = 0; i <= steps; ++i) {
        float t = (float) i / steps;
        if (!isWalkableTile((int) std::lround(ax + dx * t), (int) std::lround(ay + dy * t))) return false;
    }
    return true;
}

bool GameLogic::planRoute(Vector2f from, Vector2f to, std::vector<Vector2f> &outRoute) const {
    outRoute.clear();
    int sx = (int) std::lround(from.x), sy = (int) std::lround(from.y);
    int gx = (int) std::lround(to.x), gy = (int) std::lround(to.y);
    auto nearestWalkable = [&](int &x, int &y, int comp) {
        if (isWalkableTile(x, y) && (comp < 0 || getLandComponent(x, y) == comp)) return true;
        for (int r = 1; r <= 3; ++r) {
            for (int dy = -r; dy <= r; ++dy) {
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (isWalkableTile(x + dx, y + dy) &&
                        (comp < 0 || getLandComponent(x + dx, y + dy) == comp)) {
                        x += dx;
                        y += dy;
                        return true;
                    }
                }
            }
        }
        return false;
    };
    if (!nearestWalkable(sx, sy, -1)) return false;
    int comp = getLandComponent(sx, sy);
    bool goalMoved = !(isWalkableTile(gx, gy) && getLandComponent(gx, gy) == comp);
    if (!nearestWalkable(gx, gy, comp)) return false; // different island / unreachable

    constexpr int kMargin = 30;
    int minX = std::min(sx, gx) - kMargin, maxX = std::max(sx, gx) + kMargin;
    int minY = std::min(sy, gy) - kMargin, maxY = std::max(sy, gy) + kMargin;
    int w = maxX - minX + 1, hgt = maxY - minY + 1;
    if ((long) w * hgt > 400L * 400L) return false; // too far to plan in one go

    std::vector<float> cost((size_t) w * hgt, 1e30f);
    std::vector<int> parent((size_t) w * hgt, -1);
    std::vector<char> walk((size_t) w * hgt, 0);
    for (int y = 0; y < hgt; ++y)
        for (int x = 0; x < w; ++x)
            walk[(size_t) y * w + x] = isWalkableTile(minX + x, minY + y) ? 1 : 0;

    auto idx = [&](int x, int y) { return (y - minY) * w + (x - minX); };
    auto heur = [&](int x, int y) {
        int ax = std::abs(x - gx), ay = std::abs(y - gy);
        return (float) std::max(ax, ay) + 0.4142f * (float) std::min(ax, ay);
    };
    using Node = std::pair<float, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    int start = idx(sx, sy), goal = idx(gx, gy);
    cost[start] = 0.0f;
    open.push({heur(sx, sy), start});
    int expanded = 0;
    bool found = false;
    while (!open.empty() && expanded < 60000) {
        Node n = open.top();
        open.pop();
        int k = n.second;
        int kx = k % w + minX, ky = k / w + minY;
        if (n.first - heur(kx, ky) > cost[k] + 1e-3f) continue; // stale entry
        if (k == goal) { found = true; break; }
        ++expanded;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy) continue;
                int nx = kx + dx, ny = ky + dy;
                if (nx < minX || ny < minY || nx > maxX || ny > maxY) continue;
                int j = idx(nx, ny);
                if (!walk[j]) continue;
                if (dx && dy && (!walk[idx(kx + dx, ky)] || !walk[idx(kx, ky + dy)])) continue; // no corner cutting
                float nc = cost[k] + ((dx && dy) ? 1.4142f : 1.0f);
                if (nc < cost[j]) {
                    cost[j] = nc;
                    parent[j] = k;
                    open.push({nc + heur(nx, ny), j});
                }
            }
        }
    }
    if (!found) return false;

    std::vector<Vector2f> tilesPath;
    for (int k = goal; k != -1; k = parent[k]) {
        tilesPath.push_back({(float) (k % w + minX), (float) (k / w + minY)});
    }
    std::reverse(tilesPath.begin(), tilesPath.end());

    // String-pull: keep only the waypoints needed to stay on land.
    Vector2f at = from;
    size_t i = 0;
    while (i < tilesPath.size()) {
        size_t far = i;
        for (size_t j = tilesPath.size(); j-- > i;) {
            if (isLineWalkable(at.x, at.y, tilesPath[j].x, tilesPath[j].y)) { far = j; break; }
        }
        at = tilesPath[far];
        outRoute.push_back(at);
        i = far + 1;
    }
    // The last waypoint is the goal tile itself; drop it when the real target is
    // there (the final leg walks to the exact targetPosition), keep it when the
    // goal had to be moved onto land.
    if (!goalMoved && !outRoute.empty()) outRoute.pop_back();
    return true;
}

void GameLogic::updateRouteFor(Entity &e) {
    float dx = e.targetPosition.x - e.routeTarget.x;
    float dy = e.targetPosition.y - e.routeTarget.y;
    bool targetChanged = dx * dx + dy * dy > 1.0f;
    if (e.routePlanned && !targetChanged) return;
    if (targetChanged) e.routeForcedReplans = 0;
    e.routePlanned = true;
    e.routeTarget = e.targetPosition;
    e.route.clear();
    if (isLineWalkable(e.position.x, e.position.y, e.targetPosition.x, e.targetPosition.y)) return;
    planRoute(e.position, e.targetPosition, e.route);
}

void GameLogic::moveRespectingTerrain(Entity &e, float stepX, float stepY) {
    float nx = e.position.x + stepX, ny = e.position.y + stepY;
    if (isWalkableTile((int) std::lround(nx), (int) std::lround(ny))) {
        e.position.x = nx;
        e.position.y = ny;
    } else if (isWalkableTile((int) std::lround(nx), (int) std::lround(e.position.y))) {
        e.position.x = nx; // slide along the shore
    } else if (isWalkableTile((int) std::lround(e.position.x), (int) std::lround(ny))) {
        e.position.y = ny;
    } else if (e.route.empty() && e.routeForcedReplans < 3) {
        // Walked into water with no plan (e.g. a straight line that only just
        // clipped the coast) -- plan one now; capped so an unreachable target
        // can't trigger A* every frame.
        ++e.routeForcedReplans;
        e.routePlanned = false;
    }
}

void GameLogic::relocateEntitiesOntoLand() {
    // Saves from before the UAE map have buildings/units placed on the old
    // random map; anything now standing in the sea or on a border is moved to
    // the nearest valid spot so the game stays playable.
    for (auto &e : entities_) {
        bool isBuilding = e->type == EntityType::TOWN_CENTER || e->type == EntityType::HOUSE ||
                          e->type == EntityType::FARM || e->type == EntityType::MONUMENT ||
                          e->type == EntityType::ENEMY_CAMP || e->type == EntityType::OUTPOST;
        int tx = (int) std::lround(e->position.x), ty = (int) std::lround(e->position.y);
        auto ok = [&](int x, int y) {
            if (!isBuildable(x, y, e->type)) return false;
            return true;
        };
        auto okUnit = [&](int x, int y) { return isWalkableTile(x, y); };
        bool fine = isBuilding ? (isBuildableTerrain(tx, ty) && isBuildableTerrain(tx + 1, ty) &&
                                  isBuildableTerrain(tx - 1, ty) && isBuildableTerrain(tx, ty + 1) &&
                                  isBuildableTerrain(tx, ty - 1))
                               : okUnit(tx, ty);
        if (fine) continue;
        bool moved = false;
        // Search around the entity first, then (for anything that wandered far
        // out over what is now open sea) around the palace.
        float palaceX = originX_, palaceY = originY_;
        getTownCenterPosition(palaceX, palaceY);
        for (int pass = 0; pass < 2 && !moved; ++pass) {
        if (pass == 1) {
            tx = (int) std::lround(palaceX);
            ty = (int) std::lround(palaceY);
        }
        for (int r = 1; r <= 40 && !moved; ++r) {
            for (int dy = -r; dy <= r && !moved; ++dy) {
                for (int dx = -r; dx <= r && !moved; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    int x = tx + dx, y = ty + dy;
                    if (isBuilding ? ok(x, y) : okUnit(x, y)) {
                        e->position = {(float) x, (float) y};
                        e->targetPosition = e->position;
                        e->isMoving = false;
                        moved = true;
                    }
                }
            }
        }
        }
    }
}
// -----------------------------------------------------------------------------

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

TileType GameLogic::getTileType(int x, int y) const {
    auto it = tiles_.find(tileKey(x, y));
    return it != tiles_.end() ? it->second.type : TileType::GRASS;
}

void GameLogic::ensureExploredAround(float cx, float cy, int radius) {
    int ix = (int) std::lround(cx);
    int iy = (int) std::lround(cy);
    for (int y = iy - radius; y <= iy + radius; ++y) {
        for (int x = ix - radius; x <= ix + radius; ++x) {
            ensureGenerated(x, y);
        }
    }
}

float GameLogic::getFootprintRadius(EntityType type) const {
    switch (type) {
        case EntityType::TOWN_CENTER: return 1.4f;
        case EntityType::HOUSE: return 1.0f;
        case EntityType::FARM: return 1.1f;
        case EntityType::MONUMENT: return 1.1f;
        case EntityType::OUTPOST: return 1.0f;
        case EntityType::ENEMY_CAMP: return 0.9f;
        case EntityType::GIANT_APE: return 0.9f;
        case EntityType::ELEPHANT: return 0.75f;
        case EntityType::BEAR: return 0.6f;
        case EntityType::WOLF: return 0.35f;
        case EntityType::RAIDER: return 0.35f;
        case EntityType::SHEEP: return 0.3f;
        case EntityType::ROCK: return 0.2f;
        case EntityType::RABBIT: return 0.2f;
        case EntityType::CHICKEN: return 0.16f;
        case EntityType::VILLAGER: return 0.22f;
        case EntityType::SOLDIER: return 0.24f;
        default: return 0.4f;
    }
}

bool GameLogic::isBuildable(int x, int y, EntityType placingType) const {
    if (getTileType(x, y) != TileType::GRASS) {
        return false;
    }
    // UAE map: buildings need open ground under their whole footprint;
    // anything else (wildlife, raiders, chickens) just needs walkable land.
    bool isBuilding = placingType == EntityType::TOWN_CENTER || placingType == EntityType::HOUSE ||
                      placingType == EntityType::FARM || placingType == EntityType::MONUMENT ||
                      placingType == EntityType::ENEMY_CAMP || placingType == EntityType::OUTPOST;
    if (isBuilding) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (!isBuildableTerrain(x + dx, y + dy)) return false;
    } else if (!isWalkableTile(x, y)) {
        return false;
    }
    float placingRadius = getFootprintRadius(placingType);
    for (const auto &entity : entities_) {
        float dx = entity->position.x - x;
        float dy = entity->position.y - y;
        float minDist = placingRadius + getFootprintRadius(entity->type) + kBuildPlacementMargin;
        if (std::sqrt(dx * dx + dy * dy) < minDist) {
            return false;
        }
    }
    return true;
}

bool GameLogic::hasCompletedBuildingOfType(EntityType type) const {
    for (const auto &entity : entities_) {
        if (entity->type == type && !entity->isUnderConstruction) {
            return true;
        }
    }
    return false;
}

// --- 25-level progression helpers (2026-09-26) -- see their declarations in
// GameLogic.h for what each is for; only getGoalProgress() calls these. ---

int GameLogic::countSoldiersAtLevelAtLeast(int minLevel) const {
    int count = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::SOLDIER && e->level >= minLevel) count++;
    }
    return count;
}

int GameLogic::countSoldiersEvolvedPastFoot() const {
    int count = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::SOLDIER && e->soldierType != SoldierType::FOOT) count++;
    }
    return count;
}

int GameLogic::countSoldiersAtVeteranRankOrAbove() const {
    int count = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::SOLDIER && e->veteranRank >= 1) count++;
    }
    return count;
}

int GameLogic::countSoldiersAtTier(SoldierType tier) const {
    int count = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::SOLDIER && e->soldierType == tier) count++;
    }
    return count;
}

int GameLogic::countLiveMonuments() const {
    int count = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::MONUMENT && !e->isUnderConstruction) count++;
    }
    return count;
}

GameLogic::GameLogic(int width, int height) {
    // The original construction used a fixed width x height grid centered
    // at (width/2, height/2); we keep that same anchor point as a permanent
    // world origin so the camera/render offset never has to shift as the
    // explored area grows beyond it.
    originX_ = width / 2.0f;
    originY_ = height / 2.0f;

    // The player starts with just a town center and a single villager --
    // everything else (a house, hired workers, a farm) is earned by playing.
    spawnEntity(EntityType::TOWN_CENTER, originX_, originY_);
    spawnEntity(EntityType::VILLAGER, originX_ + 1.0f, originY_);

    // Generate the starting neighborhood up front so the view isn't empty
    // the moment the game opens.
    ensureExploredAround(originX_, originY_, kInitialExploreRadius);
    initRegions(); // 2026-11-28: raider camps guarding the other emirates
}

void GameLogic::spawnEntity(EntityType type, float x, float y) {
    entities_.push_back(std::make_shared<Entity>(nextEntityId_++, type, x, y));
}

bool GameLogic::canAffordHouse() const {
    return wood_ >= kWoodCostHouse;
}

bool GameLogic::canAffordFarm() const {
    return wood_ >= kWoodCostFarm && gold_ >= kGoldCostFarm;
}

// 2026-09-08: per-MonumentType pricing. Car, Burj Khalifa, Taj Mahal, and
// Healing Fountain were each given an explicit price by the user -- each
// specifying only the resources that monument should cost, so the others
// are zero for that type rather than inheriting the old flat wood/gold/food
// price.
//
// 2026-09-09: per the user's request, every monument except Eiffel Tower
// (Taj Mahal, Burj Khalifa, Car, Park, Healing Fountain) was removed
// entirely -- see MonumentType's doc comment in GameLogic.h. Eiffel Tower
// was never one of the specially-priced types, so this collapses to just
// its original flat default price; the switch itself is no longer needed; a
// plain 3-line assignment does the same job now that there's only one case.
// Declared private/static in GameLogic.h (needs no instance state, but
// private static constants can only be read from a member function, hence
// not a free function here).
void GameLogic::getMonumentCost(MonumentType /*type*/, int &outWood, int &outGold, int &outFood) {
    outWood = kMonumentWoodCostDefault;
    outGold = kMonumentGoldCostDefault;
    outFood = kMonumentFoodCostDefault;
}

int GameLogic::getMonumentWoodCost(MonumentType type) const {
    int wood, gold, food;
    getMonumentCost(type, wood, gold, food);
    return wood;
}

int GameLogic::getMonumentGoldCost(MonumentType type) const {
    int wood, gold, food;
    getMonumentCost(type, wood, gold, food);
    return gold;
}

int GameLogic::getMonumentFoodCost(MonumentType type) const {
    int wood, gold, food;
    getMonumentCost(type, wood, gold, food);
    return food;
}

bool GameLogic::canAffordMonument(MonumentType type) const {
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
        pushFx(FxType::BUILT, m.position.x, m.position.y, 0);
        m.constructionTimeRemaining = 0.0f;
        xp_ += 25;
        pushMessage("The Wind Tower is complete! It will stand for generations.");
        if (!catchingUpSilently_) buildSoundPending_ = true;
    }
}

bool GameLogic::trySellWood() {
    if (wood_ < kSellWoodAmount) return false;
    wood_ -= kSellWoodAmount;
    gold_ += getSellWoodGoldYield();
    return true;
}

bool GameLogic::trySellFood() {
    if (food_ < kSellFoodAmount) return false;
    food_ -= kSellFoodAmount;
    gold_ += getSellFoodGoldYield();
    return true;
}

bool GameLogic::tryBuyWood() {
    if (gold_ < kBuyGoldCost) return false;
    gold_ -= kBuyGoldCost;
    wood_ += getBuyWoodYield();
    return true;
}

bool GameLogic::tryBuyFood() {
    if (gold_ < kBuyGoldCost) return false;
    gold_ -= kBuyGoldCost;
    food_ += getBuyFoodYield();
    return true;
}

int GameLogic::getCompletedHouseCount() const {
    int count = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::HOUSE && !entity->isUnderConstruction) count++;
    }
    return count;
}

int GameLogic::getVillagerCapacity() const {
    int capacity = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::HOUSE && !entity->isUnderConstruction) {
            capacity += 1 + entity->level; // level 1 (un-upgraded) house -> 2 villagers
        }
    }
    return capacity;
}

bool GameLogic::canHireWorker() const {
    if (!hasCompletedBuildingOfType(EntityType::HOUSE)) return false;
    if (gold_ < kGoldCostWorker) return false;
    int villagerCount = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::VILLAGER) villagerCount++;
    }
    if (villagerCount >= getMaxVillagers()) return false;
    // Each completed House houses villagers based on its own level -- need
    // more room (more houses, or upgraded ones) before hiring past that,
    // not just gold.
    return villagerCount < getVillagerCapacity();
}

bool GameLogic::tryBuildHouse(float x, float y) {
    int tx = (int) std::lround(x);
    int ty = (int) std::lround(y);
    if (!canAffordHouse() || !isBuildable(tx, ty, EntityType::HOUSE)) {
        return false;
    }
    wood_ -= kWoodCostHouse;
    spawnEntity(EntityType::HOUSE, (float) tx, (float) ty);
    auto &house = entities_.back();
    house->isUnderConstruction = true;
    house->constructionDuration = kHouseBuildSeconds;
    house->constructionTimeRemaining = kHouseBuildSeconds;
    buildSoundPending_ = true;
    return true;
}

bool GameLogic::tryBuildFarm(float x, float y) {
    int tx = (int) std::lround(x);
    int ty = (int) std::lround(y);
    if (!canAffordFarm() || !isBuildable(tx, ty, EntityType::FARM)) {
        return false;
    }
    wood_ -= kWoodCostFarm;
    gold_ -= kGoldCostFarm;
    spawnEntity(EntityType::FARM, (float) tx, (float) ty);
    auto &farm = entities_.back();
    farm->isUnderConstruction = true;
    farm->constructionDuration = kFarmBuildSeconds;
    farm->constructionTimeRemaining = kFarmBuildSeconds;
    buildSoundPending_ = true;
    return true;
}

bool GameLogic::tryBuildMonument(MonumentType type, float x, float y) {
    int tx = (int) std::lround(x);
    int ty = (int) std::lround(y);
    if (!canAffordMonument(type) || !isBuildable(tx, ty, EntityType::MONUMENT)) {
        return false;
    }
    int woodCost, goldCost, foodCost;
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
    pushMessage("Foundations laid! The rest is paid in instalments as your stores fill, and the tower rises as it's paid.");
    buildSoundPending_ = true;
    return true;
}

bool GameLogic::tryHireWorker() {
    if (!canHireWorker() || isHiringWorker()) {
        return false;
    }
    gold_ -= kGoldCostWorker;
    hireDuration_ = kHireSeconds;
    hireTimeRemaining_ = kHireSeconds;
    return true;
}

bool GameLogic::consumePendingMessage(std::string &outMessage) {
    if (pendingMessages_.empty()) return false;
    outMessage = pendingMessages_.front();
    pendingMessages_.erase(pendingMessages_.begin());
    return true;
}

bool GameLogic::consumeCampConquestCelebration(float &outX, float &outY) {
    if (!pendingCampConquest_) return false;
    pendingCampConquest_ = false;
    outX = pendingCampX_;
    outY = pendingCampY_;
    return true;
}

bool GameLogic::consumeChallengeVictory(float &outX, float &outY) {
    if (!pendingChallengeVictory_) return false;
    pendingChallengeVictory_ = false;
    outX = pendingChallengeX_;
    outY = pendingChallengeY_;
    return true;
}

bool GameLogic::consumeMilestoneCelebration(float &outX, float &outY) {
    if (!milestoneCelebrationPending_) return false;
    milestoneCelebrationPending_ = false;
    getTownCenterPosition(outX, outY);
    return true;
}

void GameLogic::updateSessionGoal() {
    if (sessionGoalCooldown_ > 0.0f) {
        sessionGoalCooldown_ = std::max(0.0f, sessionGoalCooldown_ - 1.0f / 60.0f);
        // Approximate one tick as ~1/60s for the cooldown countdown rather
        // than threading deltaTime all the way in here -- this only needs
        // to be "about a second", not frame-exact.
        return;
    }

    int current = 0;
    int target = 1;
    switch (sessionGoalIndex_ % kSessionGoalCount) {
        case 0: { // Build 2 Houses
            int houseCount = 0;
            for (const auto &e : entities_) {
                if (e->type == EntityType::HOUSE && !e->isUnderConstruction) houseCount++;
            }
            current = houseCount;
            target = 2;
            break;
        }
        case 1: { // Hire 5 Villagers
            int villagerCount = 0;
            for (const auto &e : entities_) {
                if (e->type == EntityType::VILLAGER) villagerCount++;
            }
            current = villagerCount;
            target = 5;
            break;
        }
        case 2: { // Train 3 Soldiers
            int soldierCount = 0;
            for (const auto &e : entities_) {
                if (e->type == EntityType::SOLDIER) soldierCount++;
            }
            current = soldierCount;
            target = 3;
            break;
        }
        case 3: // Reach 200 XP
            current = xp_;
            target = 200;
            break;
        case 4: // Defeat 5 enemies
        default:
            current = totalKills_;
            target = 5;
            break;
    }
    sessionGoalCurrent_ = current;
    sessionGoalTarget_ = target;

    if (current >= target) {
        pushMessage("Session goal complete! A new one has been assigned.", false);
        milestoneCelebrationPending_ = true;
        buildSoundPending_ = true;
        sessionGoalIndex_ = (sessionGoalIndex_ + 1) % kSessionGoalCount;
        sessionGoalCooldown_ = kSessionGoalCooldownSeconds;
    }
}

// 2026-09-11: achievements -- see AchievementId's doc comment in GameLogic.h.
// One switch, shared by updateAchievements() (per-tick, live) and
// bootstrapAchievementsFromLegacySave() (once, on loading a pre-feature
// save) so the two can never drift out of sync with different definitions
// of what earns a given trophy.
bool GameLogic::checkAchievementCondition(AchievementId id) const {
    switch (id) {
        case AchievementId::FIRST_HOUSE:
            return hasCompletedBuildingOfType(EntityType::HOUSE);
        case AchievementId::FIRST_FARM:
            return hasCompletedBuildingOfType(EntityType::FARM);
        case AchievementId::KINGDOM_COMPLETE:
            return goalStage_ >= kGoalStageCount; // 2026-09-26: was a hard-coded 5, now the full 25-level ladder
        case AchievementId::MONSTER_HUNTER:
            return totalKills_ >= 10;
        case AchievementId::WARLORD:
            return totalKills_ >= 50;
        case AchievementId::RISING_HERO:
            return xp_ >= 1000;
        case AchievementId::GRAND_WONDER:
            for (const auto &e : entities_) {
                if (e->type == EntityType::MONUMENT) return true;
            }
            return false;
        case AchievementId::ELITE_WARRIOR:
            for (const auto &e : entities_) {
                if (e->type == EntityType::SOLDIER && e->soldierType == SoldierType::KING_KONG) return true;
            }
            return false;
        case AchievementId::GRAND_PALACE:
            return getTownCenterLevel() >= kMaxUpgradeLevel;
        case AchievementId::FULL_ARMY:
            return getSoldierCount() >= kMaxSoldiers;
        case AchievementId::LEVEL_10:
            return goalStage_ + 1 >= 10;
        case AchievementId::LEVEL_20:
            return goalStage_ + 1 >= 20;
        default:
            return false;
    }
}

// 2026-09-27: see the doc comment on these two in GameLogic.h. Deliberately
// a separate switch from checkAchievementCondition() above rather than
// deriving progress/target from the bool that switch returns -- the two
// answer different questions ("is it done" vs. "how close"), and a couple
// of achievements (GRAND_WONDER/ELITE_WARRIOR) check existence with a loop
// there but have a cleaner one-line progress equivalent here via the
// counters added for the 25-level ladder.
int GameLogic::getAchievementProgress(AchievementId id) const {
    switch (id) {
        case AchievementId::FIRST_HOUSE:
            return hasCompletedBuildingOfType(EntityType::HOUSE) ? 1 : 0;
        case AchievementId::FIRST_FARM:
            return hasCompletedBuildingOfType(EntityType::FARM) ? 1 : 0;
        case AchievementId::KINGDOM_COMPLETE:
            return std::min(goalStage_, kGoalStageCount);
        case AchievementId::MONSTER_HUNTER:
            return std::min(totalKills_, 10);
        case AchievementId::WARLORD:
            return std::min(totalKills_, 50);
        case AchievementId::RISING_HERO:
            return std::min(xp_, 1000);
        case AchievementId::GRAND_WONDER:
            return countLiveMonuments() > 0 ? 1 : 0;
        case AchievementId::ELITE_WARRIOR:
            return countSoldiersAtTier(SoldierType::KING_KONG) > 0 ? 1 : 0;
        case AchievementId::GRAND_PALACE:
            return std::min(getTownCenterLevel(), kMaxUpgradeLevel);
        case AchievementId::FULL_ARMY:
            return std::min(getSoldierCount(), kMaxSoldiers);
        case AchievementId::LEVEL_10:
            return std::min(goalStage_ + 1, 10);
        case AchievementId::LEVEL_20:
            return std::min(goalStage_ + 1, 20);
        default:
            return 0;
    }
}

int GameLogic::getAchievementTarget(AchievementId id) const {
    switch (id) {
        case AchievementId::FIRST_HOUSE: return 1;
        case AchievementId::FIRST_FARM: return 1;
        case AchievementId::KINGDOM_COMPLETE: return kGoalStageCount;
        case AchievementId::MONSTER_HUNTER: return 10;
        case AchievementId::WARLORD: return 50;
        case AchievementId::RISING_HERO: return 1000;
        case AchievementId::GRAND_WONDER: return 1;
        case AchievementId::ELITE_WARRIOR: return 1;
        case AchievementId::GRAND_PALACE: return kMaxUpgradeLevel;
        case AchievementId::FULL_ARMY: return kMaxSoldiers;
        case AchievementId::LEVEL_10: return 10;
        case AchievementId::LEVEL_20: return 20;
        default: return 1;
    }
}

void GameLogic::updateAchievements() {
    for (int i = 0; i < (int) AchievementId::_COUNT; ++i) {
        if (achievementUnlocked_[i]) continue; // already earned -- sticky forever, nothing left to check
        auto id = (AchievementId) i;
        if (!checkAchievementCondition(id)) continue;
        achievementUnlocked_[i] = true;
        char msg[96];
        std::snprintf(msg, sizeof(msg), "Achievement unlocked: %s!", getAchievementName(id));
        pushMessage(msg);
        milestoneCelebrationPending_ = true;
    }
}

void GameLogic::bootstrapAchievementsFromLegacySave() {
    // Silent -- no pushMessage()/celebration -- see the doc comment on
    // achievementUnlocked_ in GameLogic.h for why: an established player
    // loading their first save after this feature shipped may already
    // satisfy several conditions (already has a House, already maxed the
    // Palace, ...), and firing a Toast+firework barrage for all of them at
    // once on a single load would read as a bug, not a reward.
    for (int i = 0; i < (int) AchievementId::_COUNT; ++i) {
        achievementUnlocked_[i] = checkAchievementCondition((AchievementId) i);
    }
}

const char *GameLogic::getAchievementName(AchievementId id) {
    switch (id) {
        case AchievementId::FIRST_HOUSE: return "First House";
        case AchievementId::FIRST_FARM: return "First Farm";
        case AchievementId::KINGDOM_COMPLETE: return "Kingdom Complete";
        case AchievementId::MONSTER_HUNTER: return "Monster Hunter";
        case AchievementId::WARLORD: return "Warlord";
        case AchievementId::RISING_HERO: return "Rising Hero";
        case AchievementId::GRAND_WONDER: return "Grand Wonder";
        case AchievementId::ELITE_WARRIOR: return "Elite Warrior";
        case AchievementId::GRAND_PALACE: return "Grand Palace";
        case AchievementId::FULL_ARMY: return "Full Army";
        case AchievementId::LEVEL_10: return "Rising Kingdom";
        case AchievementId::LEVEL_20: return "Kingdom Ascendant";
        default: return "";
    }
}

const char *GameLogic::getAchievementDescription(AchievementId id) {
    switch (id) {
        case AchievementId::FIRST_HOUSE: return "Build your first House";
        case AchievementId::FIRST_FARM: return "Build your first Farm";
        // 2026-09-27: reworded from "Complete the kingdom goal ladder" -- that
        // ladder is now the full 25-level system (see getGoalStage()'s doc
        // comment), not the original 5-stage tutorial this description was
        // written for.
        case AchievementId::MONSTER_HUNTER: return "Defeat 10 enemies";
        case AchievementId::WARLORD: return "Defeat 50 enemies";
        case AchievementId::RISING_HERO: return "Reach 1000 XP";
        case AchievementId::GRAND_WONDER: return "Build a Monument";
        case AchievementId::ELITE_WARRIOR: return "Evolve a soldier to Champion";
        case AchievementId::GRAND_PALACE: return "Upgrade the Palace to max level";
        case AchievementId::FULL_ARMY: return "Reach the maximum soldier count";
        case AchievementId::LEVEL_10: return "Reach Level 10 of 25";
        case AchievementId::LEVEL_20: return "Reach Level 20 of 25";
        default: return "";
    }
}

// 2026-09-11: veteran soldier name pool -- see Entity::nameIndex's doc
// comment. Order matters: Renderer.cpp's modelLabelVeteranName_[] holds one
// pre-made label image per name here, in this same order (indexed by the
// same nameIndex), so a soldier's Toast name (built from this array, real
// Android text) and its popup/memorial label (a pre-made image, since this
// renderer can't draw arbitrary text) always agree on who's who.
namespace {
const char *const kVeteranNames[GameLogic::kVeteranNameCount] = {
        "Marcus", "Elena", "Bjorn", "Fiona", "Gareth",
        "Astrid", "Cedric", "Rosalind", "Duncan", "Freya",
        "Alaric", "Beatrix", "Godfrey", "Isolde", "Tristan",
        "Eleanor", "Roland", "Gwendolyn", "Magnus", "Seraphina",
        "Edmund", "Lyra", "Percival", "Rowena", "Leofric",
        "Vivienne", "Aldric", "Cassia", "Hendrick", "Ophelia",
};
}

const char *GameLogic::getVeteranName(int index) {
    if (index < 0 || index >= kVeteranNameCount) return "";
    return kVeteranNames[index];
}

float GameLogic::getVeteranBonusFrac(int veteranRank) const {
    switch (veteranRank) {
        case 1: return kVeteranStatBonusFrac;
        case 2: return kEliteStatBonusFrac;
        default: return 0.0f;
    }
}

// 2026-09-12: Call to the Ancestors -- see tryInvokeAncestorBlessing()'s doc
// comment in GameLogic.h.
bool GameLogic::canInvokeAncestorBlessing() const {
    if (fallenHeroes_.empty()) return false;
    int64_t nowDay = (int64_t) std::time(nullptr) / 86400;
    return nowDay != lastAncestorBlessingEpochDay_;
}

bool GameLogic::tryInvokeAncestorBlessing(int fallenHeroIndex) {
    if (fallenHeroIndex < 0 || fallenHeroIndex >= (int) fallenHeroes_.size()) return false;
    if (!canInvokeAncestorBlessing()) return false;

    const FallenHero &hero = fallenHeroes_[fallenHeroIndex];
    bool isElite = hero.veteranRank >= 2;
    int goldReward = isElite ? kAncestorBlessingEliteGold : kAncestorBlessingVeteranGold;
    float attackBonus = isElite ? kAncestorBlessingEliteAttackBonus : kAncestorBlessingVeteranAttackBonus;
    float duration = isElite ? kAncestorBlessingEliteDurationSeconds : kAncestorBlessingVeteranDurationSeconds;

    gold_ += goldReward;
    ancestorBlessingAttackBonusFrac_ = attackBonus;
    ancestorBlessingTimeRemaining_ = duration;
    lastAncestorBlessingEpochDay_ = (int64_t) std::time(nullptr) / 86400;

    char msg[160];
    std::snprintf(msg, sizeof(msg),
                  "The spirit of %s blesses your kingdom! +%d gold, and your army fights fiercer for a while.",
                  getVeteranName(hero.nameIndex), goldReward);
    pushMessage(msg);
    milestoneCelebrationPending_ = true;
    buildSoundPending_ = true;
    return true;
}

int GameLogic::getSoldierAttack(SoldierType type) const {
    switch (type) {
        case SoldierType::ARCHER: return kArcherAttack;
        case SoldierType::CAVALIER: return kCavalierAttack;
        case SoldierType::KING_KONG: return kKingKongAttack;
        case SoldierType::FOOT:
        default: return kFootSoldierAttack;
    }
}

int GameLogic::getSoldierGoldCost(SoldierType type) const {
    switch (type) {
        case SoldierType::ARCHER: return kArcherGoldCost;
        case SoldierType::CAVALIER: return kCavalierGoldCost;
        case SoldierType::FOOT:
        default: return kFootSoldierGoldCost;
    }
}

int GameLogic::getSoldierWoodCost(SoldierType type) const {
    switch (type) {
        case SoldierType::ARCHER: return kArcherWoodCost;
        case SoldierType::CAVALIER: return kCavalierWoodCost;
        case SoldierType::FOOT:
        default: return kFootSoldierWoodCost;
    }
}

bool GameLogic::canHireSoldier(SoldierType type) const {
    // Soldiers are gated behind the same "you have an economy going" mark as
    // hiring a villager, and behind their own hard cap so an army can't grow
    // without bound off camp rewards.
    if (!hasCompletedBuildingOfType(EntityType::HOUSE)) return false;
    if (isHiringSoldier()) return false;
    if (gold_ < getSoldierGoldCost(type) || wood_ < getSoldierWoodCost(type)) return false;
    int soldierCount = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::SOLDIER) soldierCount++;
    }
    return soldierCount < kMaxSoldiers;
}

bool GameLogic::tryHireSoldier(SoldierType type) {
    if (!canHireSoldier(type)) return false;
    gold_ -= getSoldierGoldCost(type);
    wood_ -= getSoldierWoodCost(type);
    pendingSoldierType_ = type;
    soldierHireDuration_ = kSoldierHireSeconds;
    soldierHireTimeRemaining_ = kSoldierHireSeconds;
    return true;
}

void GameLogic::trySpawnAt(EntityType type, float minDist, float maxDist, int startingHealth,
                            float speedOverride) {
    constexpr int kAttempts = 24; // UAE map: many random spots near Abu Dhabi are sea
    for (int i = 0; i < kAttempts; ++i) {
        float angle = (float) (rand() % 360) * 3.14159265f / 180.0f;
        float dist = minDist + (float) (rand() % 1000) / 1000.0f * (maxDist - minDist);
        int tx = (int) std::lround(originX_ + std::cos(angle) * dist);
        int ty = (int) std::lround(originY_ + std::sin(angle) * dist);
        if (!isBuildable(tx, ty, type)) continue;
        if (getLandComponent(tx, ty) != getLandComponent((int) std::lround(originX_), (int) std::lround(originY_))) continue;
        spawnEntity(type, (float) tx, (float) ty);
        entities_.back()->health = startingHealth;
        if (speedOverride >= 0.0f) entities_.back()->speed = speedOverride;
        return;
    }
    // Every attempt landed on water^H^H^H^H^H occupied/non-grass ground --
    // just skip this spawn cycle rather than forcing a bad placement.
}

void GameLogic::trySpawnChickenNearFarm() {
    std::vector<std::shared_ptr<Entity>> completedFarms;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::FARM && !entity->isUnderConstruction) {
            completedFarms.push_back(entity);
        }
    }
    if (completedFarms.empty()) return; // no farm for a chicken to belong to yet

    const auto &farm = completedFarms[rand() % completedFarms.size()];
    constexpr int kAttempts = 8;
    for (int i = 0; i < kAttempts; ++i) {
        float angle = (float) (rand() % 360) * 3.14159265f / 180.0f;
        float dist = kChickenNearFarmMinDist + (float) (rand() % 1000) / 1000.0f *
                     (kChickenNearFarmMaxDist - kChickenNearFarmMinDist);
        int tx = (int) std::lround(farm->position.x + std::cos(angle) * dist);
        int ty = (int) std::lround(farm->position.y + std::sin(angle) * dist);
        if (!isBuildable(tx, ty, EntityType::CHICKEN)) continue;
        spawnEntity(EntityType::CHICKEN, (float) tx, (float) ty);
        entities_.back()->health = 1;
        return;
    }
    // Every attempt landed somewhere occupied around this farm -- skip this
    // spawn cycle rather than forcing a bad placement.
}

void GameLogic::trySpawnCampGuard(const std::shared_ptr<Entity> &camp) {
    if (!camp) return;

    // Respect the same simultaneous-raider cap the normal raiding-party
    // spawn logic does (see updateSpawns()) -- a camp leveling up shouldn't
    // be able to flood the map with raiders past that ceiling.
    int raiderCount = 0;
    for (const auto &e : entities_) {
        if (e->type == EntityType::RAIDER) raiderCount++;
    }
    if (raiderCount >= kMaxRaiders) return;

    constexpr int kAttempts = 8;
    for (int i = 0; i < kAttempts; ++i) {
        float angle = (float) (rand() % 360) * 3.14159265f / 180.0f;
        float dist = kCampGuardMinDist +
                     (float) (rand() % 1000) / 1000.0f * (kCampGuardMaxDist - kCampGuardMinDist);
        int tx = (int) std::lround(camp->position.x + std::cos(angle) * dist);
        int ty = (int) std::lround(camp->position.y + std::sin(angle) * dist);
        if (!isBuildable(tx, ty, EntityType::RAIDER)) continue;
        spawnEntity(EntityType::RAIDER, (float) tx, (float) ty);
        entities_.back()->health = kRaiderHealth;
        return;
    }
    // Every attempt landed on occupied ground right around the camp -- skip
    // this guard spawn rather than forcing a bad placement.
}

void GameLogic::updateCampGrowth(float deltaTime) {
    for (auto &entity : entities_) {
        if (entity->type != EntityType::ENEMY_CAMP) continue;
        if (entity->regionId >= 0) continue; // emirate guard camps keep their strength
        if (entity->level >= kCampMaxLevel) continue; // fully grown, nothing more to do

        entity->actionTimer += deltaTime;
        if (entity->actionTimer < kCampLevelUpIntervalSeconds) continue;
        entity->actionTimer = 0.0f;
        entity->level += 1;
        entity->health += kCampHealthPerLevelUp;

        pushMessage("A nearby enemy camp has grown stronger -- clear it before it gets even tougher.");

        if (entity->level == kCampGuardLevel1 || entity->level == kCampGuardLevel2) {
            trySpawnCampGuard(entity);
        }
    }
}

void GameLogic::updateTreeRespawns(float deltaTime) {
    for (auto &kv : tiles_) {
        Tile &tile = kv.second;
        if (tile.treeRespawnTimer < 0.0f) continue; // not pending a respawn
        tile.treeRespawnTimer -= deltaTime;
        if (tile.treeRespawnTimer <= 0.0f) {
            tile.type = TileType::WOOD;
            tile.charges = kWoodCharges;
            tile.treeRespawnTimer = -1.0f;
        }
    }
}

void GameLogic::updateSpawns(float deltaTime) {
    sheepSpawnTimer_ += deltaTime;
    wolfSpawnTimer_ += deltaTime;
    campSpawnTimer_ += deltaTime;
    raidSpawnTimer_ += deltaTime;
    apeBossSpawnTimer_ += deltaTime;
    elephantSpawnTimer_ += deltaTime;
    bearSpawnTimer_ += deltaTime;
    rockSpawnTimer_ += deltaTime;
    rabbitSpawnTimer_ += deltaTime;
    chickenSpawnTimer_ += deltaTime;
    merchantSpawnTimer_ += deltaTime;

    int sheepCount = 0, wolfCount = 0, campCount = 0, raiderCount = 0, apeBossCount = 0;
    int elephantCount = 0, bearCount = 0, rockCount = 0, rabbitCount = 0, chickenCount = 0;
    int merchantCount = 0;
    for (const auto &entity : entities_) {
        switch (entity->type) {
            case EntityType::SHEEP: sheepCount++; break;
            case EntityType::WOLF: wolfCount++; break;
            case EntityType::ENEMY_CAMP: if (entity->regionId < 0) campCount++; break; // region camps are separate
            case EntityType::RAIDER: raiderCount++; break;
            case EntityType::GIANT_APE: apeBossCount++; break;
            case EntityType::ELEPHANT: elephantCount++; break;
            case EntityType::BEAR: bearCount++; break;
            case EntityType::ROCK: rockCount++; break;
            case EntityType::RABBIT: rabbitCount++; break;
            case EntityType::CHICKEN: chickenCount++; break;
            case EntityType::MERCHANT: merchantCount++; break;
            default: break;
        }
    }

    // Sheep are harmless wildlife -- they spawn from the very start.
    if (sheepSpawnTimer_ >= kSheepSpawnIntervalSeconds && sheepCount < kMaxSheep) {
        sheepSpawnTimer_ = 0.0f;
        trySpawnAt(EntityType::SHEEP, kWildlifeMinDist, kWildlifeMaxDist, 1);
    }

    // Rabbits are the other harmless-from-the-start wildlife, closer in and
    // more plentiful than sheep (small/quick, so a higher population reads
    // right) -- see kRabbitSpeed for why they're worth the extra chase.
    if (rabbitSpawnTimer_ >= kRabbitSpawnIntervalSeconds && rabbitCount < kMaxRabbits) {
        rabbitSpawnTimer_ = 0.0f;
        trySpawnAt(EntityType::RABBIT, kRabbitMinDist, kRabbitMaxDist, 1, kRabbitSpeed);
    }

    // Chickens only ever appear near a Farm the player has actually built --
    // see trySpawnChickenNearFarm()'s doc comment -- so unlike every other
    // wildlife type above, there's no unconditional "spawn from the start"
    // case; a game with no completed Farm yet simply never gets chickens.
    if (chickenSpawnTimer_ >= kChickenSpawnIntervalSeconds && chickenCount < kMaxChickens) {
        chickenSpawnTimer_ = 0.0f;
        trySpawnChickenNearFarm();
    }

    // Rocks are purely decorative clutter ("just for fun") -- like sheep,
    // they spawn from the very start and aren't gated behind a House.
    if (rockSpawnTimer_ >= kRockSpawnIntervalSeconds && rockCount < kMaxRocks) {
        rockSpawnTimer_ = 0.0f;
        trySpawnAt(EntityType::ROCK, kRockMinDist, kRockMaxDist, 1);
    }

    // 2026-09-10: a random small event, per the user's request for "simpler
    // things to make the game more interesting" -- a traveling merchant, a
    // harmless one-off gift the player can tap to collect. Like sheep/rocks,
    // spawns from the very start (no House gate), but capped at
    // kMaxMerchants (1) on the map at a time and on a much longer interval
    // so it stays a rare, noticeable "oh, something new appeared" moment
    // rather than a routine resource tick.
    if (merchantSpawnTimer_ >= kMerchantSpawnIntervalSeconds && merchantCount < kMaxMerchants) {
        merchantSpawnTimer_ = 0.0f;
        if ((rand() % 100) < kMerchantSpawnChancePercent) {
            trySpawnAt(EntityType::MERCHANT, kMerchantMinDist, kMerchantMaxDist, 1);
            pushMessage("A traveling merchant has appeared nearby -- tap them for a gift!");
        }
    }

    // Wolves and enemy camps only start appearing once the player has a
    // completed House -- a brand-new game isn't immediately under threat.
    bool dangerUnlocked = hasCompletedBuildingOfType(EntityType::HOUSE);
    if (dangerUnlocked) {
        // 2026-09-08: on top of the House gate above, the tougher threats are
        // also gated behind elapsed play time (see kRaiderUnlockSeconds etc.)
        // per the user's request -- a brand-new House shouldn't invite every
        // hostile at once, they should ramp in over the first hour-plus of
        // play. Wolves and enemy camps are the original "early" threat and
        // stay on the House-only gate; camps were never mentioned by the
        // user so they're left ungated by time too.
        bool wolfUnlocked = totalPlayTimeSeconds_ >= kWolfUnlockSeconds;
        bool raiderUnlocked = totalPlayTimeSeconds_ >= kRaiderUnlockSeconds;
        bool elephantBearUnlocked = totalPlayTimeSeconds_ >= kElephantBearUnlockSeconds;
        bool apeUnlocked = totalPlayTimeSeconds_ >= kApeBossUnlockSeconds;

        // "|| count == 0" guarantees a fresh wolf/camp shows up right away
        // once the player has wiped every last one out, instead of leaving
        // the map threat-free for up to a full kWolfSpawnIntervalSeconds/
        // kCampSpawnIntervalSeconds wait -- the timer path still governs the
        // normal steady trickle while some are still alive.
        if (wolfUnlocked && (wolfSpawnTimer_ >= kWolfSpawnIntervalSeconds || wolfCount == 0) &&
            wolfCount < kMaxWolves) {
            wolfSpawnTimer_ = 0.0f;
            trySpawnAt(EntityType::WOLF, kWildlifeMinDist, kWildlifeMaxDist, kWolfHealth);
        }
        if ((campSpawnTimer_ >= kCampSpawnIntervalSeconds || campCount == 0) &&
            campCount < kMaxCamps) {
            campSpawnTimer_ = 0.0f;
            trySpawnAt(EntityType::ENEMY_CAMP, kCampMinDist, kCampMaxDist, kCampHealth);
        }

        // Raiding parties: every kRaidCheckIntervalSeconds, roll a chance to
        // launch one -- "once in a while", not guaranteed, and only if
        // there's actually a House/Farm worth marching on and the map isn't
        // already at its cap of simultaneous raiders.
        bool hasRaidTargets = hasCompletedBuildingOfType(EntityType::HOUSE) ||
                               hasCompletedBuildingOfType(EntityType::FARM);
        // 2026-09-09: raiderMonsterCooldownRemaining_ (a shared 30-minute
        // minimum gap after *any* raider/monster attack concludes -- see its
        // doc comment in GameLogic.h) gates both this check and the giant
        // ape's below, on top of each type's own existing timer/chance roll.
        bool raiderMonsterOffCooldown = raiderMonsterCooldownRemaining_ <= 0.0f;
        if (raiderUnlocked && raiderMonsterOffCooldown &&
            raidSpawnTimer_ >= kRaidCheckIntervalSeconds && raiderCount < kMaxRaiders) {
            raidSpawnTimer_ = 0.0f;
            // 2026-09-10: raiders roll at double their usual chance at night
            // (see isNight()/kDayNightCycleSeconds), per the user's request
            // for "simpler things to make the game more interesting" -- a
            // day/night cycle is a lot less noticeable if nothing about the
            // game actually plays differently at night.
            int effectiveRaidChance = isNight() ? std::min(100, kRaidChancePercent * 2)
                                                 : kRaidChancePercent;
            if (hasRaidTargets && (rand() % 100) < effectiveRaidChance) {
                trySpawnAt(EntityType::RAIDER, kCampMinDist, kCampMaxDist, kRaiderHealth);
                pushMessage("Enemy raiders have been spotted approaching your settlement!");
            }
        }

        // The giant ape mini-boss: rare, capped at one on the map at a time,
        // rolled independently of the raider check on its own long interval.
        if (apeUnlocked && raiderMonsterOffCooldown && apeBossSpawnTimer_ >= kApeBossSpawnIntervalSeconds &&
            apeBossCount < kMaxApeBosses) {
            apeBossSpawnTimer_ = 0.0f;
            if ((rand() % 100) < kApeBossSpawnChancePercent) {
                trySpawnAt(EntityType::GIANT_APE, kApeBossMinDist, kApeBossMaxDist, kApeBossHealth);
                pushMessage("A desert ghoul has been sighted in the dunes -- send your strongest soldiers!");
            }
        }

        // 2026-09-11 feature, per the user's request ("repeat them...
        // whenever the gold, wood or food goes very large"): a big enough
        // stockpile of any single resource forces an EXTRA attack right
        // now, deliberately bypassing raiderMonsterOffCooldown/the normal
        // interval-and-chance roll above (see wealthRaiderCooldownRemaining_'s
        // doc comment in GameLogic.h for why that's safe -- its own short
        // cooldown is the only thing standing between "very large" and a
        // flood of attacks). Still respects each type's unlock gate and
        // on-map cap so this can never summon a raider/ape before it's
        // otherwise allowed to exist, or past the normal population limit.
        // 2026-11-28 (economy fix): wood is plentiful and regrows, so it needs a
        // much bigger pile (3x) before it counts as "riches" worth raiding.
        bool isWealthy = gold_ >= kWealthAttackThreshold || wood_ >= kWealthAttackThreshold * 3.0f ||
                          food_ >= kWealthAttackThreshold;
        if (isWealthy && raiderUnlocked && hasRaidTargets && raiderCount < kMaxRaiders &&
            wealthRaiderCooldownRemaining_ <= 0.0f) {
            wealthRaiderCooldownRemaining_ = kWealthAttackCooldownSeconds;
            trySpawnAt(EntityType::RAIDER, kCampMinDist, kCampMaxDist, kRaiderHealth);
            pushMessage("Your overflowing stockpiles have drawn extra raiders -- spend it before they take it!");
        }
        if (isWealthy && apeUnlocked && apeBossCount < kMaxApeBosses && wealthApeCooldownRemaining_ <= 0.0f) {
            wealthApeCooldownRemaining_ = kWealthAttackCooldownSeconds;
            trySpawnAt(EntityType::GIANT_APE, kApeBossMinDist, kApeBossMaxDist, kApeBossHealth);
            pushMessage("Word of your riches has drawn a desert ghoul out of the dunes!");
        }

        // Elephant and bear: same rarity/independent-roll pattern as the
        // giant ape above, each capped at one on the map at a time.
        if (elephantBearUnlocked && elephantSpawnTimer_ >= kElephantBearSpawnIntervalSeconds &&
            elephantCount < kMaxElephants) {
            elephantSpawnTimer_ = 0.0f;
            if ((rand() % 100) < kElephantBearSpawnChancePercent) {
                trySpawnAt(EntityType::ELEPHANT, kElephantBearMinDist, kElephantBearMaxDist,
                           kElephantHealth);
                pushMessage("A raging camel bull has been sighted -- it hits hard, send soldiers together.");
            }
        }
        if (elephantBearUnlocked && bearSpawnTimer_ >= kElephantBearSpawnIntervalSeconds &&
            bearCount < kMaxBears) {
            bearSpawnTimer_ = 0.0f;
            if ((rand() % 100) < kElephantBearSpawnChancePercent) {
                trySpawnAt(EntityType::BEAR, kElephantBearMinDist, kElephantBearMaxDist, kBearHealth);
                pushMessage("A striped hyena has been sighted -- it bites hard, send soldiers together.");
            }
        }
    }
}

std::shared_ptr<Entity> GameLogic::findEntity(int entityId) const {
    for (const auto &entity : entities_) {
        if (entity->id == entityId) return entity;
    }
    return nullptr;
}

std::shared_ptr<Entity> GameLogic::findEntityNear(float x, float y, float maxDist) const {
    std::shared_ptr<Entity> best;
    float bestDist = maxDist;
    for (const auto &entity : entities_) {
        float dx = entity->position.x - x;
        float dy = entity->position.y - y;
        float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < bestDist) {
            bestDist = dist;
            best = entity;
        }
    }
    return best;
}

// A resource tile under (or hugging) a building can never be stood on -- the
// unit-vs-building overlap push keeps villagers out of every footprint. Teamwork
// used to pick such a tile as "nearest" and walk at it forever (about 1 in 5
// new maps had a tree or gold under the palace, leaving the first villager stuck).
bool GameLogic::isTileCoveredByBuilding(int tx, int ty) const {
    float unitRadius = getFootprintRadius(EntityType::VILLAGER);
    for (const auto &e : entities_) {
        if (e->type != EntityType::TOWN_CENTER && e->type != EntityType::HOUSE &&
            e->type != EntityType::FARM && e->type != EntityType::MONUMENT &&
            e->type != EntityType::ENEMY_CAMP && e->type != EntityType::OUTPOST) {
            continue;
        }
        float dx = e->position.x - (float) tx;
        float dy = e->position.y - (float) ty;
        float minDist = getFootprintRadius(e->type) + unitRadius + kUnitBuildingOverlapMargin;
        if (dx * dx + dy * dy < minDist * minDist) return true;
    }
    return false;
}

bool GameLogic::findNearestResourceTile(float fromX, float fromY, int maxRadius,
                                         float &outX, float &outY, int taskFilter) const {
    int cx = (int) std::lround(fromX);
    int cy = (int) std::lround(fromY);
    for (int r = 1; r <= maxRadius; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                // Ring only (perimeter of the r x r square) so tiles are
                // visited in order of increasing distance -- the first hit
                // found is the nearest.
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                int tx = cx + dx;
                int ty = cy + dy;
                auto it = tiles_.find(tileKey(tx, ty));
                if (it == tiles_.end()) continue; // not generated yet -- skip rather than force-generate
                bool typeMatches;
                if (taskFilter == 1) typeMatches = (it->second.type == TileType::WOOD);
                else if (taskFilter == 2) typeMatches = (it->second.type == TileType::GOLD);
                // taskFilter 0 (ungrouped villagers with no rotation match
                // nearby, or a group with no specific task set) falls back
                // to picking up either wood or gold -- see the auto-balance
                // comment in update() for why this is a fallback, not the
                // primary path, for ungrouped villagers now.
                else typeMatches = (it->second.type == TileType::WOOD ||
                                     it->second.type == TileType::GOLD);
                if (typeMatches && it->second.charges > 0 && !isTileCoveredByBuilding(tx, ty) &&
                    getLandComponent(tx, ty) == getLandComponent(cx, cy)) {
                    outX = (float) tx;
                    outY = (float) ty;
                    return true;
                }
            }
        }
    }
    return false;
}

void GameLogic::getTownCenterPosition(float &outX, float &outY) const {
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::TOWN_CENTER) {
            outX = entity->position.x;
            outY = entity->position.y;
            return;
        }
    }
    outX = originX_;
    outY = originY_;
}

bool GameLogic::hasNearbyThreat() const {
    // 2026-09-27: "nearby" rather than "anywhere on the map" -- a camp
    // sitting undiscovered on the far side of a large map shouldn't keep
    // the King looking worried forever; this is meant to reflect an actual
    // threat to the kingdom right now, not just that hostiles exist
    // somewhere in the world.
    constexpr float kThreatRadius = 10.0f;
    float tcx, tcy;
    getTownCenterPosition(tcx, tcy);
    for (const auto &entity : entities_) {
        bool hostile = entity->type == EntityType::ENEMY_CAMP || entity->type == EntityType::WOLF ||
                       entity->type == EntityType::RAIDER || entity->type == EntityType::GIANT_APE ||
                       entity->type == EntityType::ELEPHANT || entity->type == EntityType::BEAR;
        if (!hostile) continue;
        float dx = entity->position.x - tcx;
        float dy = entity->position.y - tcy;
        if (dx * dx + dy * dy <= kThreatRadius * kThreatRadius) return true;
    }
    return false;
}

// 2026-09-27: see its doc comment in GameLogic.h. Same hostile-type list and
// kThreatRadius as hasNearbyThreat() just above -- deliberately kept as a
// separate, slightly more expensive scan (tracks the *nearest* hostile and
// its position, not just "is there one at all") rather than merging the two,
// since hasNearbyThreat() is called every frame from the mood snapshot and
// shouldn't pay for work only the King-info popup ever needs.
bool GameLogic::getNearbyThreatInfo(std::string &outDescription, float &outX, float &outY) const {
    constexpr float kThreatRadius = 10.0f;
    float tcx, tcy;
    getTownCenterPosition(tcx, tcy);
    const Entity *nearest = nullptr;
    float nearestDistSq = kThreatRadius * kThreatRadius;
    for (const auto &entity : entities_) {
        bool hostile = entity->type == EntityType::ENEMY_CAMP || entity->type == EntityType::WOLF ||
                       entity->type == EntityType::RAIDER || entity->type == EntityType::GIANT_APE ||
                       entity->type == EntityType::ELEPHANT || entity->type == EntityType::BEAR;
        if (!hostile) continue;
        float dx = entity->position.x - tcx;
        float dy = entity->position.y - tcy;
        float distSq = dx * dx + dy * dy;
        if (distSq <= nearestDistSq) {
            nearestDistSq = distSq;
            nearest = entity.get();
        }
    }
    if (!nearest) return false;

    outX = nearest->position.x;
    outY = nearest->position.y;
    switch (nearest->type) {
        case EntityType::WOLF:
            outDescription = "A wolf is prowling near your kingdom!";
            break;
        case EntityType::RAIDER:
            outDescription = "Raiders are attacking your kingdom!";
            break;
        case EntityType::ENEMY_CAMP:
            outDescription = "An enemy camp is threatening your kingdom!";
            break;
        case EntityType::GIANT_APE:
            outDescription = "A Desert Ghoul is rampaging near your kingdom!";
            break;
        case EntityType::ELEPHANT:
            outDescription = "A raging camel bull is loose near your kingdom!";
            break;
        case EntityType::BEAR:
            outDescription = "A striped hyena is prowling near your kingdom!";
            break;
        default:
            outDescription = "A threat is near your kingdom!";
            break;
    }
    return true;
}

int GameLogic::getTownCenterLevel() const {
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::TOWN_CENTER) {
            return entity->level;
        }
    }
    return 1; // shouldn't normally happen -- every game starts with a TOWN_CENTER
}

// 2026-09-27: see its doc comment in GameLogic.h.
int GameLogic::getArmyHealthPercent() const {
    int totalHealth = 0;
    int totalMaxHealth = 0;
    for (const auto &e : entities_) {
        if (e->type != EntityType::SOLDIER) continue;
        int maxHealth = getMaxHealthForType(EntityType::SOLDIER, e->soldierType, e->veteranRank);
        totalHealth += e->health;
        totalMaxHealth += maxHealth;
    }
    if (totalMaxHealth <= 0) return 100; // no army yet -- nothing to worry about
    int pct = (int) std::lround(100.0 * totalHealth / totalMaxHealth);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct;
}

// 2026-09-27: see its doc comment in GameLogic.h. Plain multi-line text --
// no markup, since this is handed straight to a Kotlin AlertDialog message.
// 2026-10-17: see its doc comment in GameLogic.h.
std::string GameLogic::getAchievementsSnapshot() const {
    std::string out;
    char line[512];
    for (int i = 0; i < getAchievementCount(); ++i) {
        auto id = (AchievementId) i;
        std::snprintf(line, sizeof(line), "A|%d|%d|%d|%d|%s|%s\n", i, isAchievementUnlocked(id) ? 1 : 0,
                      getAchievementProgress(id), getAchievementTarget(id), getAchievementName(id),
                      getAchievementDescription(id));
        out += line;
    }
    for (int i = 0; i < getFallenHeroCount(); ++i) {
        int ni = getFallenHeroNameIndex(i);
        const char *name = (ni >= 0 && ni < kVeteranNameCount) ? getVeteranName(ni) : "Unknown Soldier";
        std::snprintf(line, sizeof(line), "H|%d|%s|%d|%d\n", i, name, getFallenHeroRank(i), getFallenHeroKills(i));
        out += line;
    }
    out += canInvokeAncestorBlessing() ? "B|1\n" : "B|0\n";
    return out;
}

std::string GameLogic::getKingdomStatsSummary() const {
    char buf[512];
    int playedMinutesTotal = (int) (totalPlayTimeSeconds_ / 60.0f);
    int playedHours = playedMinutesTotal / 60;
    int playedMinutes = playedMinutesTotal % 60;
    std::snprintf(buf, sizeof(buf),
                  "Farmers: %d\n"
                  "Army: %d soldiers (%d%% healthy)\n"
                  "Wealth: %d gold, %d wood, %d food\n"
                  "Level: %d of %d\n"
                  "Lifetime Kills: %d\n"
                  "Palace Level: %d of %d\n"
                  "Wonders Built: %d\n"
                  "Time as Ruler: %dh %dm",
                  getVillagerCount(),
                  getSoldierCount(), getArmyHealthPercent(),
                  gold_, wood_, food_,
                  goalStage_ + 1, kGoalStageCount,
                  totalKills_,
                  getTownCenterLevel(), kMaxUpgradeLevel,
                  getMonumentCount(),
                  playedHours, playedMinutes);
    return std::string(buf);
}

void GameLogic::setTeamworkEnabled(bool enabled) {
    if (enabled && !teamworkEnabled_) {
        // Off -> on: this is the one action that re-engages every unit an
        // explicit player order individually pulled out of teamwork (see
        // Entity::teamworkDisengaged and issueCommand()/handleTap()).
        for (auto &entity : entities_) {
            entity->teamworkDisengaged = false;
        }
    }
    teamworkEnabled_ = enabled;
}

void GameLogic::summonAll() {
    // 2026-09-08: peasant and soldier summon combined into one toggle,
    // triggered by tapping the bell icon drawn above the palace instead of
    // two separate menu buttons (see Renderer::renderGame()'s palace-bell
    // draw block and handleUiTap()'s matching hit-test). Per-unit
    // teamworkDisengaged is still used rather than the global
    // teamworkEnabled_ toggle, for the same reason the old separate
    // summonPeasants()/summonSoldiers() did: summoning is really just a
    // direct order ("everyone, walk to the palace and stop working"), so it
    // should only pull the *summoned* units out of teamwork and leave the
    // global mode -- and every other unit still obeying it -- untouched.
    // Release is the mirror image: it re-engages every villager/soldier
    // this toggle disengaged (a mass re-engage of units disengaged by other
    // direct orders still only happens via the normal teamwork off->on
    // toggle, per setTeamworkEnabled()).
    if (!peasantsSummoned_) {
        float px, py;
        getTownCenterPosition(px, py);

        // 2026-09-09: replaced the old single Archimedean-spiral fan-out
        // (both villagers and soldiers spiraling out from the same center,
        // just phase-offset so they didn't literally overlap) with two
        // separate rank/grid formations, per the user's request that
        // summoned units be grouped in an organized way rather than
        // scattered loosely. Soldiers form tight straight ranks -- a
        // military muster -- on a fixed side of the palace; villagers form
        // a looser grid crowd on the opposite fixed side. The two sides are
        // a deliberately fixed choice (soldiers north/-y, villagers
        // south/+y of the palace) rather than depending on camp direction
        // or anything else that could shift the formation around from one
        // summon to the next.
        constexpr int kSummonVillagerCols = 6;
        constexpr float kSummonVillagerColSpacing = 0.6f;
        constexpr float kSummonVillagerRowSpacing = 0.55f;
        constexpr float kSummonVillagerFrontOffset = 1.1f; // front row's distance from the palace center

        int i = 0;
        for (auto &entity : entities_) {
            if (entity->type != EntityType::VILLAGER) continue;
            int row = i / kSummonVillagerCols;
            int col = i % kSummonVillagerCols;
            float colOffset = ((float) col - (float) (kSummonVillagerCols - 1) / 2.0f) * kSummonVillagerColSpacing;
            float rowOffset = kSummonVillagerFrontOffset + (float) row * kSummonVillagerRowSpacing;
            entity->targetPosition = {px + colOffset, py + rowOffset};
            entity->isMoving = true;
            entity->isGathering = false;
            entity->jobQueue.clear();
            entity->teamworkDisengaged = true;
            i++;
        }

        // 2026-09-11: per the user's request ("organize all the archers
        // together, foot soldiers together, cavalry together... keep them
        // in a grid well organized"), soldiers no longer form one mixed
        // rank -- they're grouped into a separate block per SoldierType
        // (Foot, Archer, Cavalier, and King Kong for completeness even
        // though the user didn't name it) laid out side by side, so each
        // type reads as its own clean unit instead of an interleaved crowd.
        std::vector<std::shared_ptr<Entity>> footSoldiers, archers, cavaliers, kingKongs;
        for (auto &entity : entities_) {
            if (entity->type != EntityType::SOLDIER) continue;
            switch (entity->soldierType) {
                case SoldierType::FOOT: footSoldiers.push_back(entity); break;
                case SoldierType::ARCHER: archers.push_back(entity); break;
                case SoldierType::CAVALIER: cavaliers.push_back(entity); break;
                case SoldierType::KING_KONG: kingKongs.push_back(entity); break;
                default: break;
            }
        }

        // 2026-09-11 bugfix ("keep them idle not the running type when
        // idle"): the old single-block formation used a tight 0.45-tile
        // grid spacing, smaller than two soldiers' combined separation
        // distance (getFootprintRadius(SOLDIER)*2 + kUnitUnitOverlapMargin
        // = ~0.51, see resolveUnitSeparation()'s minDist) -- soldiers
        // converging on neighboring slots never stopped pushing each other
        // apart mid-approach, so isMoving never settled back to false and
        // they stayed stuck playing their running animation even once
        // "arrived". Reusing kGridFormationSpacingSoldier (0.95, the same
        // safe spacing arrangeGroupInGrid()/"Select Soldiers" already use
        // elsewhere) leaves every slot clear of its neighbors, so each
        // soldier's move genuinely completes and it settles into its real
        // idle pose.
        const float spacing = kGridFormationSpacingSoldier;
        constexpr float kSummonSoldierBlockGap = 0.5f; // gap between one type's block and the next
        constexpr float kSummonSoldierFrontOffset = 1.1f; // frontmost row's distance from the palace center

        std::vector<std::vector<std::shared_ptr<Entity>> *> typeBlocks = {
                &footSoldiers, &archers, &cavaliers, &kingKongs};

        // First pass: each block's column count and width, so the whole
        // muster is centered on the palace (like the old single-block
        // layout was) instead of drifting to one side as empty types are
        // skipped.
        std::vector<int> colsForBlock(typeBlocks.size(), 0);
        std::vector<float> widthForBlock(typeBlocks.size(), 0.0f);
        int nonEmptyBlockCount = 0;
        float totalWidth = 0.0f;
        for (size_t t = 0; t < typeBlocks.size(); ++t) {
            size_t n = typeBlocks[t]->size();
            if (n == 0) continue;
            int cols = (int) std::ceil(std::sqrt((float) n));
            colsForBlock[t] = cols;
            float width = (cols > 1) ? (float) (cols - 1) * spacing : 0.0f;
            widthForBlock[t] = width;
            totalWidth += width;
            nonEmptyBlockCount++;
        }
        if (nonEmptyBlockCount > 1) {
            totalWidth += (float) (nonEmptyBlockCount - 1) * kSummonSoldierBlockGap;
        }

        float cursorX = -totalWidth / 2.0f;
        for (size_t t = 0; t < typeBlocks.size(); ++t) {
            auto &group = *typeBlocks[t];
            if (group.empty()) continue;
            int cols = colsForBlock[t];
            float blockWidth = widthForBlock[t];
            float blockCenterX = cursorX + blockWidth / 2.0f;

            for (size_t i = 0; i < group.size(); ++i) {
                int col = (int) (i % (size_t) cols);
                int row = (int) (i / (size_t) cols);
                float offsetX = (cols > 1) ? (((float) col - (float) (cols - 1) / 2.0f) * spacing) : 0.0f;
                float offsetY = (float) row * spacing;
                auto &entity = group[i];
                entity->targetPosition = {px + blockCenterX + offsetX,
                                           py - kSummonSoldierFrontOffset - offsetY};
                entity->isMoving = true;
                entity->isGathering = false;
                entity->actionTimer = 0.0f;
                entity->teamworkDisengaged = true;
                entity->retreatingToHeal = false; // bell summon overrides an in-progress heal retreat
            }

            cursorX += blockWidth + kSummonSoldierBlockGap;
        }
        peasantsSummoned_ = true;
        pushMessage("Everyone summoned to the palace -- awaiting orders.");
    } else {
        for (auto &entity : entities_) {
            if (entity->type != EntityType::VILLAGER && entity->type != EntityType::SOLDIER) continue;
            entity->teamworkDisengaged = false;
        }
        peasantsSummoned_ = false;
        pushMessage("Everyone released back to work.");
    }
}

bool GameLogic::startChallenge(float &outCampX, float &outCampY) {
    // No point marching to a fight with no one to send.
    std::vector<std::shared_ptr<Entity>> soldiers;
    for (auto &entity : entities_) {
        if (entity->type == EntityType::SOLDIER) soldiers.push_back(entity);
    }
    if (soldiers.empty()) {
        pushMessage("You have no soldiers to send on a challenge!");
        return false;
    }

    // Nearest enemy camp to the town center -- same "nearest" convention
    // used elsewhere in this file.
    float px, py;
    getTownCenterPosition(px, py);
    std::shared_ptr<Entity> nearestCamp;
    float bestDist = 1e9f;
    for (auto &entity : entities_) {
        if (entity->type != EntityType::ENEMY_CAMP) continue;
        float dx = entity->position.x - px;
        float dy = entity->position.y - py;
        float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < bestDist) {
            bestDist = dist;
            nearestCamp = entity;
        }
    }
    if (!nearestCamp) {
        pushMessage("No enemy camps remain to challenge right now.");
        return false;
    }

    challengeCampId_ = nearestCamp->id;
    int i = 0;
    for (auto &soldier : soldiers) {
        // Same small fan-out summonSoldiers() uses, just centered on the
        // camp instead of the palace, so the whole army doesn't stack on a
        // single tile when it arrives.
        float angle = (float) i * 0.8f + 3.5f;
        float radius = 1.0f + 0.15f * (float) (i / 8);
        soldier->targetPosition = {nearestCamp->position.x + std::cos(angle) * radius,
                                    nearestCamp->position.y + std::sin(angle) * radius};
        soldier->isMoving = true;
        soldier->isGathering = false;
        soldier->actionTimer = 0.0f;
        i++;
    }

    outCampX = nearestCamp->position.x;
    outCampY = nearestCamp->position.y;
    pushMessage("Challenge issued! All soldiers marching to attack the enemy camp!");
    return true;
}

int GameLogic::assignGroup(int groupId, float minX, float minY, float maxX, float maxY) {
    if (groupId < 1 || groupId > 3) return 0;
    for (auto &entity : entities_) {
        if (entity->groupId == groupId) entity->groupId = 0;
    }
    int count = 0;
    for (auto &entity : entities_) {
        if (entity->type != EntityType::VILLAGER) continue;
        if (entity->position.x >= minX && entity->position.x <= maxX &&
            entity->position.y >= minY && entity->position.y <= maxY) {
            entity->groupId = groupId;
            count++;
        }
    }
    return count;
}

int GameLogic::getGroupMemberCount(int groupId) const {
    if (groupId < 1 || groupId > 3) return 0;
    int count = 0;
    for (const auto &entity : entities_) {
        if (entity->groupId == groupId) count++;
    }
    return count;
}

void GameLogic::cycleGroupTask(int groupId) {
    if (groupId < 1 || groupId > 3) return;
    groupTasks_[groupId - 1] = (groupTasks_[groupId - 1] + 1) % 3;
}

int GameLogic::getGroupTask(int groupId) const {
    if (groupId < 1 || groupId > 3) return 0;
    return groupTasks_[groupId - 1];
}

int GameLogic::getVillagerCount() const {
    int count = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::VILLAGER) count++;
    }
    return count;
}

int GameLogic::getSoldierCount() const {
    int count = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::SOLDIER) count++;
    }
    return count;
}

int GameLogic::getMaxHealthForType(EntityType type, SoldierType soldierType, int veteranRank) const {
    switch (type) {
        case EntityType::WOLF: return kWolfHealth;
        case EntityType::ENEMY_CAMP: return kCampHealth;
        case EntityType::RAIDER: return kRaiderHealth;
        case EntityType::GIANT_APE: return kApeBossHealth;
        case EntityType::ELEPHANT: return kElephantHealth;
        case EntityType::BEAR: return kBearHealth;
        case EntityType::SOLDIER: {
            // King Kong is the one soldier tier with a bigger health pool
            // than the flat default -- see SoldierType::KING_KONG's comment.
            int base = (soldierType == SoldierType::KING_KONG) ? kKingKongHealth : 100;
            // 2026-09-11: Veteran/Elite soldiers carry a bigger health pool
            // on top of that, same bonus fraction as their attack boost --
            // see getVeteranBonusFrac()/Entity::veteranRank's doc comment.
            return (int) std::lround(base * (1.0f + getVeteranBonusFrac(veteranRank)));
        }
        default: return 100;
    }
}

int GameLogic::getUpgradeCost(int currentLevel) const {
    // 50, 100, 150, 200... -- each level costs more than the last.
    return kBaseUpgradeCost * currentLevel;
}

int GameLogic::getMaxQueueForLevel(int level) const {
    return kMaxQueuedJobs + (level - 1);
}

bool GameLogic::tryUpgradeEntity(int entityId) {
    auto entity = findEntity(entityId);
    if (!entity) return false;
    // 2026-09-11: TOWN_CENTER (the palace) added, per the user's request
    // ("add option to upgrade the palace too") -- it caps out at
    // kMaxUpgradeLevel exactly like a House/Farm below (isChainType stays
    // false for it, so it falls straight into the plain entity->level += 1
    // branch), and its level scales the passive heal-radius aura instead of
    // a resource yield -- see kPalaceHealRadiusBonusPerLevel's doc comment.
    bool upgradable = entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER ||
                       entity->type == EntityType::HOUSE || entity->type == EntityType::FARM ||
                       entity->type == EntityType::TOWN_CENTER;
    if (!upgradable) return false;

    // 2026-09-09: a VILLAGER or SOLDIER at max level evolves into the next
    // tier of the chain instead of simply capping out -- see this function's
    // doc comment in GameLogic.h. A House/Farm has no such chain, so it
    // still just caps out at kMaxUpgradeLevel like before.
    bool isChainType = entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER;
    bool isFinalTier = entity->type == EntityType::SOLDIER && entity->soldierType == SoldierType::KING_KONG;
    bool canEvolve = isChainType && !isFinalTier && entity->level >= kMaxUpgradeLevel;

    if (entity->level >= kMaxUpgradeLevel && !canEvolve) return false;

    // Evolving a villager into a soldier would grow the army -- don't let it
    // push past kMaxSoldiers (a soldier-to-soldier evolution doesn't change
    // the army's size, so it's never blocked here).
    if (canEvolve && entity->type == EntityType::VILLAGER && getSoldierCount() >= kMaxSoldiers) {
        return false;
    }

    int cost = getUpgradeCost(entity->level);
    if (gold_ < cost) return false;
    gold_ -= cost;

    if (canEvolve) {
        if (entity->type == EntityType::VILLAGER) {
            entity->type = EntityType::SOLDIER;
            entity->soldierType = SoldierType::FOOT;
            entity->jobQueue.clear(); // villager-only state, meaningless for a soldier
            entity->groupId = 0;      // ditto for work-group membership
            pushMessage("A veteran villager has taken up arms as a Foot Soldier!");
        } else {
            switch (entity->soldierType) {
                case SoldierType::FOOT:
                    entity->soldierType = SoldierType::ARCHER;
                    pushMessage("A veteran Foot Soldier has trained up into an Archer!");
                    break;
                case SoldierType::ARCHER:
                    entity->soldierType = SoldierType::CAVALIER;
                    pushMessage("A veteran Archer has mounted up as a Cavalier!");
                    break;
                case SoldierType::CAVALIER:
                default:
                    entity->soldierType = SoldierType::KING_KONG;
                    pushMessage("A veteran Cavalier has risen to become a mighty Champion!");
                    break;
            }
        }
        entity->level = 1;
        // Top off health on the new tier's (possibly bigger) max, rather
        // than carrying over whatever fraction of the old tier's max it
        // happened to be at -- reads as a reward, not a unit that emerges
        // from evolution looking half-dead.
        entity->health = getMaxHealthForType(entity->type, entity->soldierType, entity->veteranRank);
    } else {
        entity->level += 1;
    }
    xp_ += 15;
    return true;
}

bool GameLogic::tryRepairBuilding(const std::shared_ptr<Entity> &building) {
    if (!building) return false;
    if (gold_ < kBuildingRepairGoldCost) return false;
    gold_ -= kBuildingRepairGoldCost;
    building->health = kBuildingMaxHealth;
    const char *label = (building->type == EntityType::HOUSE) ? "House" : "Farm";
    char msg[96];
    std::snprintf(msg, sizeof(msg), "%s repaired for %d gold.", label, kBuildingRepairGoldCost);
    pushMessage(msg, false);
    return true;
}

bool GameLogic::tryDeleteEntity(int entityId) {
    auto entity = findEntity(entityId);
    if (!entity) return false;
    bool demolishable = entity->type == EntityType::HOUSE || entity->type == EntityType::FARM ||
                         entity->type == EntityType::MONUMENT;
    if (!demolishable) return false;

    const char *label;
    switch (entity->type) {
        case EntityType::HOUSE: label = "House"; break;
        case EntityType::FARM: label = "Farm"; break;
        case EntityType::MONUMENT:
        default: label = "monument"; break;
    }
    char msg[64];
    std::snprintf(msg, sizeof(msg), "%s demolished.", label);
    // Not relevant (see pushMessage()'s doc comment) -- immediate visible
    // feedback from the player's own Delete tap, same treatment as "Rock
    // cleared!" gets.
    pushMessage(msg, false);

    entities_.erase(std::remove(entities_.begin(), entities_.end(), entity), entities_.end());
    return true;
}

// 2026-09-26: extended from 5 stages to kGoalStageCount (25) -- see
// getGoalStage()'s doc comment in GameLogic.h for the full per-level table
// this switch implements. Stages 0-4 are the original tutorial ladder,
// unchanged; every stage from 5 on reuses an existing counter/system
// (soldier counts/upgrades/evolution, kill totals, XP, Town Center level,
// Monuments, the Giant Ape/Elephant/Bear fights) rather than introducing
// anything new, per the user's explicit preference for big, reused-system
// progression over building lots of new mechanics.
int GameLogic::getGoalProgress() const {
    switch (goalStage_) {
        case 0: return std::min(wood_, kGoalWoodTarget);
        case 1: return hasCompletedBuildingOfType(EntityType::HOUSE) ? 1 : 0;
        case 2: return std::min(gold_, kGoalGoldTarget);
        case 3: return hasCompletedBuildingOfType(EntityType::FARM) ? 1 : 0;
        case 4: return std::min(food_, kGoalFoodTarget);
        case 5: return std::min(getSoldierCount(), kLevel6MilitiaSoldiers);
        case 6: return std::min(totalKills_, kLevel7KillsTarget);
        case 7: return std::min(totalKills_, kLevel8KillsTarget);
        case 8: return std::min(getVillagerCount(), kLevel9VillagerTarget);
        case 9: return std::min(countSoldiersAtLevelAtLeast(kLevel10UpgradeLevelMin),
                                 kLevel10UpgradedSoldiers);
        case 10: return std::min(gold_, kLevel11BankedGold);
        case 11: return std::min(getTownCenterLevel(), kLevel12PalaceLevel);
        case 12: return std::min(totalKills_, kLevel13KillsTarget);
        case 13: return std::min(xp_, kLevel14XpTarget);
        case 14: return std::min(getSoldierCount(), kMaxSoldiers);
        case 15: return countSoldiersEvolvedPastFoot() > 0 ? 1 : 0;
        case 16: return std::min(countSoldiersAtVeteranRankOrAbove(), kLevel17VeteranSoldiers);
        case 17: return countSoldiersAtTier(SoldierType::KING_KONG) > 0 ? 1 : 0;
        case 18: return std::min(getTownCenterLevel(), kMaxUpgradeLevel);
        case 19: return countLiveMonuments() > 0 ? 1 : 0;
        case 20: return hasDefeatedGiantApe_ ? 1 : 0;
        case 21: return (hasDefeatedElephant_ ? 1 : 0) + (hasDefeatedBear_ ? 1 : 0);
        case 22: return std::min(countLiveMonuments(), kLevel23SecondMonuments);
        case 23: return std::min(countSoldiersAtTier(SoldierType::KING_KONG), kLevel24KingKongSoldiers);
        case 24: return getEmiratesHeld(); // 2026-11-28: the Union -- all seven emirates
        default: return 1;
    }
}

int GameLogic::getGoalTarget() const {
    switch (goalStage_) {
        case 0: return kGoalWoodTarget;
        case 1: return 1;
        case 2: return kGoalGoldTarget;
        case 3: return 1;
        case 4: return kGoalFoodTarget;
        case 5: return kLevel6MilitiaSoldiers;
        case 6: return kLevel7KillsTarget;
        case 7: return kLevel8KillsTarget;
        case 8: return kLevel9VillagerTarget;
        case 9: return kLevel10UpgradedSoldiers;
        case 10: return kLevel11BankedGold;
        case 11: return kLevel12PalaceLevel;
        case 12: return kLevel13KillsTarget;
        case 13: return kLevel14XpTarget;
        case 14: return kMaxSoldiers;
        case 15: return 1;
        case 16: return kLevel17VeteranSoldiers;
        case 17: return 1;
        case 18: return kMaxUpgradeLevel;
        case 19: return 1;
        case 20: return 1;
        case 21: return 2;
        case 22: return kLevel23SecondMonuments;
        case 23: return kLevel24KingKongSoldiers;
        case 24: return 1 + kEmirateRegionCount; // Abu Dhabi + the six other emirates
        default: return 1;
    }
}

bool GameLogic::consumeStoryPending(int &outStage) {
    if (catchingUpSilently_ || goalStage_ <= storyShownStage_) return false;
    storyShownStage_ = goalStage_; // levels passed while away are skipped; the Chronicle can still page back to them
    outStage = goalStage_;
    return true;
}

void GameLogic::updateGoalProgress() {
    if (goalStage_ >= kGoalStageCount) return;
    if (getGoalProgress() >= getGoalTarget()) {
        goalStage_++;
        // 2026-09-27: per the user's request to be notified when the level
        // changes -- previously the only way to notice was to happen to
        // open the King-info or Achievements popup and see the number had
        // already moved. Reuses the existing native-Toast queue
        // (pushMessage(), same one used for every other in-game event) so
        // no new UI plumbing was needed; `relevant` left at its default
        // true since a level-up is exactly the kind of "direct result of
        // play" message that queue is meant to always show, even outside
        // catch-up/login-grace suppression. Displayed level is goalStage_ +
        // 1 (see getGoalStage()'s doc comment for why), matching every
        // other level readout in this file (HUD banner, King-info popup,
        // LEVEL_10/LEVEL_20 achievements).
        char levelUpMsg[48];
        snprintf(levelUpMsg, sizeof(levelUpMsg), "Level %d reached!", goalStage_ + 1);
        pushMessage(levelUpMsg);
        if (!catchingUpSilently_) levelUpSoundPending_ = true; // 2026-10-17: fanfare, see consumeLevelUpSoundPending()
    }
}

namespace {
// Bumped to 2 when the per-entity line grew a trailing monumentType field
// (see MonumentType/Entity::monumentType) -- the version check in
// loadFromFile() below means an old version-1 save is cleanly rejected
// (falls back to a fresh game) rather than partially misparsed.
constexpr int kSaveFormatVersion = 2;
}

void GameLogic::saveToFile(const std::string &path) const {
    // Written to a temp file first, then renamed over the real save. This
    // runs on the Android device itself (app-private storage), where
    // rename() within the same directory is atomic -- so the OS killing
    // this process mid-write (low battery, backgrounded and reclaimed, or
    // the device/emulator host crashing) leaves either the old good save
    // untouched or a half-written .tmp file that's simply ignored next
    // time, never a half-written koh_save.dat. Writing directly to path
    // with std::ios::trunc (the old approach) truncated the file
    // immediately, so any interruption mid-write left a corrupt/truncated
    // save -- loadFromFile() below is also hardened to reject one of those
    // outright rather than trusting it, as defense in depth.
    std::string tmpPath = path + ".tmp";
    std::ofstream out(tmpPath, std::ios::trunc);
    if (!out.is_open()) return;

    out << "KOHSAVE " << kSaveFormatVersion << '\n';
    out << wood_ << ' ' << gold_ << ' ' << food_ << ' ' << xp_ << ' '
        << goalStage_ << ' ' << nextEntityId_ << '\n';
    out << (teamworkEnabled_ ? 1 : 0) << ' ' << (peasantsSummoned_ ? 1 : 0) << '\n';
    out << groupTasks_[0] << ' ' << groupTasks_[1] << ' ' << groupTasks_[2] << '\n';
    out << (int64_t) std::time(nullptr) << '\n';
    out << entities_.size() << '\n';

    // Tile contents (which wood/gold tiles have been thinned out) are
    // deliberately NOT persisted -- only the entities themselves. See the
    // comment in loadFromFile() for why that's an acceptable trade-off
    // rather than an oversight.
    for (const auto &e : entities_) {
        out << e->id << ' ' << (int) e->type << ' '
            << e->position.x << ' ' << e->position.y << ' '
            << e->targetPosition.x << ' ' << e->targetPosition.y << ' '
            << (e->isMoving ? 1 : 0) << ' ' << e->health << ' '
            << (e->isUnderConstruction ? 1 : 0) << ' '
            << e->constructionTimeRemaining << ' ' << e->constructionDuration << ' '
            << (int) e->plantedCrop << ' ' << e->farmGrowTimer << ' '
            << e->level << ' ' << (int) e->soldierType << ' '
            << e->actionTimer << ' ' << e->groupId << ' '
            << e->gatherTimer << ' ' << (int) e->monumentType << ' '
            << e->jobQueue.size();
        for (const auto &job : e->jobQueue) {
            out << ' ' << job.x << ' ' << job.y;
        }
        out << '\n';
    }

    // 2026-09-08: total elapsed play time, appended as an OPTIONAL trailing
    // field rather than added to the fixed-position header above -- doing it
    // this way means kSaveFormatVersion doesn't need to change, so saves
    // written by an older build (without this line) still load fine (see
    // loadFromFile()'s handling below) instead of being hard-rejected by the
    // version check the way the corruption-range bugfix above nearly was.
    out << "PT " << totalPlayTimeSeconds_ << '\n';

    // 2026-09-11: earned achievements, packed one bit per trophy into a
    // uint32_t -- same optional-trailing-tag pattern as "PT" just above (see
    // its comment), chosen for the same reason: doesn't bump
    // kSaveFormatVersion, so a save written by an older build simply won't
    // have this tag rather than being hard-rejected. See loadFromFile()'s
    // handling, which reads any number of trailing tags in a loop rather
    // than just the one "PT" it used to.
    {
        uint32_t bits = 0;
        for (int i = 0; i < (int) AchievementId::_COUNT; ++i) {
            if (achievementUnlocked_[i]) bits |= (1u << i);
        }
        out << "AC " << bits << '\n';
    }

    // 2026-09-11: veterans & Fallen Heroes -- same optional-trailing-tag
    // pattern as "PT"/"AC" above, for the same reason (no version bump, so
    // this never wipes an existing player's save -- see Entity::kills/
    // veteranRank/nameIndex's doc comment in GameLogic.h). Format:
    // "VET <nextVeteranNameIndex_> <fallenCount> [nameIndex rank kills]... <veteranCount> [entityId kills rank nameIndex]...".
    // Only soldiers with any kills at all are written (kills == 0 is
    // already the default an absent entry implies on load), so a fresh
    // army with no combat history yet adds nothing here.
    {
        out << "VET " << nextVeteranNameIndex_ << ' ' << fallenHeroes_.size();
        for (const auto &hero : fallenHeroes_) {
            out << ' ' << hero.nameIndex << ' ' << hero.veteranRank << ' ' << hero.kills;
        }
        size_t veteranCount = 0;
        for (const auto &e : entities_) {
            if (e->type == EntityType::SOLDIER && e->kills > 0) veteranCount++;
        }
        out << ' ' << veteranCount;
        for (const auto &e : entities_) {
            if (e->type != EntityType::SOLDIER || e->kills <= 0) continue;
            out << ' ' << e->id << ' ' << e->kills << ' ' << e->veteranRank << ' ' << e->nameIndex;
        }
        out << '\n';
    }

    // 2026-09-12: Call to the Ancestors' daily cooldown -- same optional-
    // trailing-tag pattern as the others above. Just the one field; the
    // active attack buff itself is deliberately not persisted (see
    // ancestorBlessingTimeRemaining_'s doc comment).
    out << "ANC " << lastAncestorBlessingEpochDay_ << '\n';

    // 2026-09-26: 25-level progression's Giant Ape/Elephant/Bear "ever
    // defeated" flags -- see hasDefeatedGiantApe_'s doc comment in
    // GameLogic.h. Same optional-trailing-tag pattern as "PT"/"AC"/"VET"/
    // "ANC" above, so this doesn't bump kSaveFormatVersion either.
    out << "BST " << (hasDefeatedGiantApe_ ? 1 : 0) << ' ' << (hasDefeatedElephant_ ? 1 : 0)
        << ' ' << (hasDefeatedBear_ ? 1 : 0) << '\n';
    // 2026-11-28: UAE story -- which Chronicle chapter was last shown.
    // Optional trailing tag like the ones above (no version bump).
    out << "STY " << storyShownStage_ << '\n';
    // 2026-11-28 (emirates): "RGN <count>" then per region: held campId x y.
    out << "RGN " << kRegionCount;
    for (int r = 0; r < kRegionCount; ++r) {
        out << ' ' << (regionHeld_[r] ? 1 : 0) << ' ' << regionCampId_[r] << ' ' << regionX_[r] << ' ' << regionY_[r];
    }
    out << '\n';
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
        out << '\n';
    }

    out.close();
    if (out.fail()) return; // the old save (if any) is untouched -- just leave it in place

    std::remove(path.c_str());     // ok if this fails/doesn't exist (first-ever save)
    std::rename(tmpPath.c_str(), path.c_str());
}

bool GameLogic::loadFromFile(const std::string &path) {
    std::ifstream in(path);
    if (!in.is_open()) return false;

    std::string tag;
    int version = 0;
    in >> tag >> version;
    if (!in || tag != "KOHSAVE" || version != kSaveFormatVersion) return false;

    int savedWood = 0, savedGold = 0, savedFood = 0, savedXp = 0;
    int savedGoalStage = 0, savedNextId = 0;
    in >> savedWood >> savedGold >> savedFood >> savedXp >> savedGoalStage >> savedNextId;

    int teamworkInt = 0, summonedInt = 0;
    in >> teamworkInt >> summonedInt;

    int gt0 = 0, gt1 = 0, gt2 = 0;
    in >> gt0 >> gt1 >> gt2;

    int64_t savedEpoch = 0;
    in >> savedEpoch;

    size_t entityCount = 0;
    in >> entityCount;
    if (!in) return false;

    // A corrupted/truncated save (a process kill or crash mid-write, before
    // the temp-file+rename in saveToFile() was added, or even after it in
    // principle) can leave this field holding garbage. Without a sane upper
    // bound, a huge bogus count would make reserve() below throw
    // (std::length_error/bad_alloc) -- uncaught, this crashes the app
    // before it ever draws a frame, which looks like a permanent blank/
    // black screen on every subsequent launch rather than a one-time
    // error. The real population is capped in the low hundreds at most
    // (kMaxVillagers/kMaxSoldiers plus buildings/wildlife), so anything
    // past a few thousand is unambiguously corruption, not a real save.
    constexpr size_t kMaxPlausibleEntities = 20000;
    if (entityCount > kMaxPlausibleEntities) return false;

    std::vector<std::shared_ptr<Entity>> loadedEntities;
    loadedEntities.reserve(entityCount);
    for (size_t i = 0; i < entityCount; ++i) {
        int id = 0, typeInt = 0;
        float px = 0, py = 0, tx = 0, ty = 0;
        int isMovingInt = 0, health = 0, isUnderConstructionInt = 0;
        float constructionTimeRemaining = 0, constructionDuration = 0;
        int plantedCropInt = 0;
        float farmGrowTimer = 0;
        int level = 1, soldierTypeInt = 0;
        float actionTimer = 0;
        int groupId = 0;
        float gatherTimer = 0;
        int monumentTypeInt = 0;
        size_t jobCount = 0;

        in >> id >> typeInt >> px >> py >> tx >> ty >> isMovingInt >> health
           >> isUnderConstructionInt >> constructionTimeRemaining >> constructionDuration
           >> plantedCropInt >> farmGrowTimer >> level >> soldierTypeInt >> actionTimer
           >> groupId >> gatherTimer >> monumentTypeInt >> jobCount;
        if (!in) return false;

        // Reject the whole load (not just this entity) if any enum-backed
        // field is outside its real range, or the job-queue count is
        // implausible -- same corruption defense as entityCount above.
        // Silently clamping instead could quietly turn e.g. a corrupted
        // typeInt into a wrong-but-valid entity type, which is a subtler,
        // harder-to-spot bug than just discarding the load and starting
        // fresh.
        // 2026-09-08 bugfix: this bound used to stop at EntityType::MONUMENT,
        // which was the last value in the enum when this check was written --
        // but EntityType is append-only (see its doc comment) and has since
        // grown ROCK/ELEPHANT/BEAR/RABBIT past it. Left unfixed, any save
        // containing one of those (which is nearly every real save, since
        // rocks and rabbits spawn from early on) would fail this check and
        // silently discard the *entire* save on the very next load. Bound
        // against the new EntityType::_COUNT sentinel now so a future append
        // can't cause this regression again.
        if (typeInt < 0 || typeInt >= (int) EntityType::_COUNT) return false;
        if (plantedCropInt < 0 || plantedCropInt > (int) CropType::PUMPKIN) return false;
        // 2026-09-09 bugfix: was bounded against SoldierType::CAVALIER (the
        // last value when this check was written) -- same exact bug as the
        // 2026-09-08 EntityType one just above, since SoldierType is also
        // append-only and just grew KING_KONG past it. Bound against the new
        // SoldierType::_COUNT sentinel instead so a future append can't
        // cause this regression again either.
        if (soldierTypeInt < 0 || soldierTypeInt >= (int) SoldierType::_COUNT) return false;
        // 2026-09-09: MonumentType is no longer append-only -- 5 of its 6
        // values were removed (see its doc comment in GameLogic.h), so a
        // saved monumentTypeInt of 2 (EIFFEL_TOWER's old position, before
        // TAJ_MAHAL/BURJ_KHALIFA were removed ahead of it) needs remapping
        // to its new position (0), and a MONUMENT entity saved as one of
        // the other 5 now-removed values needs to just quietly not come
        // back (dropped below, not rejecting the whole save over it -- an
        // old save's Taj Mahal disappearing is expected now, not
        // corruption). A sanity bound against the *old* 6-value range still
        // catches genuine corruption; only a MONUMENT entity's value is
        // remapped/dropped, since every other entity type just carries this
        // field around unused.
        if (monumentTypeInt < 0 || monumentTypeInt > 5) return false;
        bool dropRemovedMonument = false;
        if (typeInt == (int) EntityType::MONUMENT) {
            // 2026-11-28 bugfix: EIFFEL_TOWER is saved as 0 since the 2026-09-09
            // trim, but only the legacy 2 was accepted here -- so every monument
            // built since then vanished on the next load. Accept both.
            if (monumentTypeInt == 2 || monumentTypeInt == (int) MonumentType::EIFFEL_TOWER) {
                monumentTypeInt = (int) MonumentType::EIFFEL_TOWER; // old EIFFEL_TOWER position -> new one
            } else {
                dropRemovedMonument = true; // a removed wonder type -- see comment above
            }
        } else {
            monumentTypeInt = 0; // meaningless for this type; keep it in range regardless
        }
        constexpr size_t kMaxPlausibleJobQueue = 1000; // real cap is kMaxQueuedJobs (5)
        if (jobCount > kMaxPlausibleJobQueue) return false;

        auto entity = std::make_shared<Entity>(id, (EntityType) typeInt, px, py);
        entity->targetPosition = {tx, ty};
        entity->isMoving = isMovingInt != 0;
        entity->health = health;
        entity->isUnderConstruction = isUnderConstructionInt != 0;
        entity->constructionTimeRemaining = constructionTimeRemaining;
        entity->constructionDuration = constructionDuration;
        entity->plantedCrop = (CropType) plantedCropInt;
        entity->farmGrowTimer = farmGrowTimer;
        entity->level = level;
        entity->soldierType = (SoldierType) soldierTypeInt;
        entity->actionTimer = actionTimer;
        entity->groupId = groupId;
        entity->gatherTimer = gatherTimer;
        entity->monumentType = (MonumentType) monumentTypeInt;

        for (size_t j = 0; j < jobCount; ++j) {
            float jx = 0, jy = 0;
            in >> jx >> jy;
            if (!in) return false;
            entity->jobQueue.push_back({jx, jy});
        }
        // Still fully parsed above (including its jobQueue) even when
        // dropped, so the stream stays in sync for the entities that follow
        // it -- only whether it's kept is conditional.
        if (!dropRemovedMonument) {
            loadedEntities.push_back(entity);
        }
    }

    // 2026-09-08: optional trailing "PT <seconds>" field holding total
    // elapsed play time (see totalPlayTimeSeconds_ / saveToFile()). Reading
    // it is best-effort and never fails the load -- a save written before
    // this feature existed simply won't have it, and that's expected, not
    // corruption. In that case the field is left unset here (sentinel -1)
    // and defaulted below once we're committing to live state.
    // 2026-09-11: reworked from a single "if the next token is PT" check
    // into a loop, so a second optional trailing field ("AC", see
    // achievementUnlocked_) can follow "PT" the same way "PT" followed the
    // fixed-position fields above -- each iteration reads one "<TAG> <value>"
    // pair and stops (without erroring) on the first unrecognized tag or
    // end of file, so this stays both forward- and backward-compatible as
    // more optional fields are appended here over time.
    float loadedPlayTimeSeconds = -1.0f;
    bool haveAchievements = false;
    uint32_t loadedAchievementBits = 0;
    // 2026-09-11: veterans & Fallen Heroes -- see saveToFile()'s "VET" tag
    // comment for the on-disk format. Parsed into local scratch storage
    // here (not applied to *this yet, same "don't touch live state until
    // everything has parsed cleanly" discipline the rest of this function
    // follows) and only applied below once loadedEntities has been
    // committed to entities_, since applying a veteran entry means looking
    // its entityId up among the just-loaded entities.
    bool haveVeterans = false;
    int loadedNextVeteranNameIndex = 0;
    std::vector<FallenHero> loadedFallenHeroes;
    struct VeteranEntry {
        int entityId = 0;
        int kills = 0;
        int veteranRank = 0;
        int nameIndex = -1;
    };
    std::vector<VeteranEntry> loadedVeteranEntries;
    // 2026-09-12: Call to the Ancestors' daily cooldown -- see
    // lastAncestorBlessingEpochDay_'s doc comment in GameLogic.h.
    bool haveAncestorBlessingDay = false;
    int64_t loadedAncestorBlessingEpochDay = -1;

    // 2026-09-26: 25-level progression's beast-defeated flags -- see the
    // "BST" tag comment in saveToFile().
    bool haveBeastFlags = false;
    bool loadedDefeatedGiantApe = false;
    bool loadedDefeatedElephant = false;
    bool loadedDefeatedBear = false;
    bool haveStoryShown = false;
    int loadedStoryShownStage = -1;
    bool haveRegions = false;
    int loadedRegionHeld[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    int loadedRegionCamp[kRegionCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float loadedRegionX[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    float loadedRegionY[kRegionCount] = {0, 0, 0, 0, 0, 0, 0, 0};
    struct MonumentDues { int id, wood, gold, food, total, milestone; };
    std::vector<MonumentDues> loadedMonumentDues;

    std::string trailingTag;
    while (in >> trailingTag) {
        if (trailingTag == "PT") {
            in >> loadedPlayTimeSeconds;
            if (!in) { loadedPlayTimeSeconds = -1.0f; break; }
        } else if (trailingTag == "AC") {
            in >> loadedAchievementBits;
            if (!in) { loadedAchievementBits = 0; break; }
            haveAchievements = true;
        } else if (trailingTag == "VET") {
            int nextNameIdx = 0;
            size_t fallenCount = 0;
            in >> nextNameIdx >> fallenCount;
            // kMaxFallenHeroes is the live cap this file is ever written
            // with -- anything past a generous multiple of it is corruption,
            // same defensive reasoning as kMaxPlausibleEntities above.
            if (!in || fallenCount > (size_t) kMaxFallenHeroes * 4) break;
            std::vector<FallenHero> fallen;
            fallen.reserve(fallenCount);
            bool fallenOk = true;
            for (size_t i = 0; i < fallenCount; ++i) {
                int ni = 0, rank = 0, kills = 0;
                in >> ni >> rank >> kills;
                if (!in) { fallenOk = false; break; }
                fallen.push_back({ni, rank, kills});
            }
            if (!fallenOk) break;

            size_t veteranCount = 0;
            in >> veteranCount;
            if (!in || veteranCount > kMaxPlausibleEntities) break;
            std::vector<VeteranEntry> entries;
            entries.reserve(veteranCount);
            bool veteranOk = true;
            for (size_t i = 0; i < veteranCount; ++i) {
                VeteranEntry e;
                in >> e.entityId >> e.kills >> e.veteranRank >> e.nameIndex;
                if (!in) { veteranOk = false; break; }
                entries.push_back(e);
            }
            if (!veteranOk) break;

            loadedNextVeteranNameIndex = nextNameIdx;
            loadedFallenHeroes = std::move(fallen);
            loadedVeteranEntries = std::move(entries);
            haveVeterans = true;
        } else if (trailingTag == "ANC") {
            in >> loadedAncestorBlessingEpochDay;
            if (!in) { loadedAncestorBlessingEpochDay = -1; break; }
            haveAncestorBlessingDay = true;
        } else if (trailingTag == "BST") {
            int ape = 0, elephant = 0, bear = 0;
            in >> ape >> elephant >> bear;
            if (!in) { haveBeastFlags = false; break; }
            loadedDefeatedGiantApe = ape != 0;
            loadedDefeatedElephant = elephant != 0;
            loadedDefeatedBear = bear != 0;
            haveBeastFlags = true;
        } else if (trailingTag == "MDU") {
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
        } else if (trailingTag == "RGN") {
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
        } else if (trailingTag == "STY") {
            in >> loadedStoryShownStage;
            if (!in) { haveStoryShown = false; break; }
            haveStoryShown = true;
        } else {
            break;
        }
    }

    // Everything parsed cleanly -- commit to live state. Nothing above this
    // point touched *this, so a corrupt/truncated file leaves the current
    // game exactly as it was (handled by the early `return false`s above).
    wood_ = savedWood;
    gold_ = savedGold;
    food_ = savedFood;
    xp_ = savedXp;
    goalStage_ = savedGoalStage;
    nextEntityId_ = savedNextId;
    teamworkEnabled_ = teamworkInt != 0;
    peasantsSummoned_ = summonedInt != 0;
    groupTasks_[0] = gt0;
    groupTasks_[1] = gt1;
    groupTasks_[2] = gt2;
    lastSaveEpochSeconds_ = savedEpoch;
    entities_ = std::move(loadedEntities);

    if (loadedPlayTimeSeconds >= 0.0f) {
        totalPlayTimeSeconds_ = loadedPlayTimeSeconds;
    } else {
        // Pre-existing save from before this feature -- treat as already
        // past every unlock threshold rather than resetting an established
        // player back to "no hostiles at all", which would read as a bug,
        // not a new feature.
        //
        // 2026-09-11: this used to just be kApeBossUnlockSeconds, back when
        // it was the largest of the four (90 min). Now that RAIDER/GIANT_APE
        // moved much earlier (10/20 min, see kRaiderUnlockSeconds's doc
        // comment) while Wolf/Elephant/Bear stayed at 45/60 min, the largest
        // threshold is kElephantBearUnlockSeconds instead -- taking the max
        // of all four here keeps this "past every unlock threshold" promise
        // true regardless of which threat currently has the biggest number.
        totalPlayTimeSeconds_ = std::max({kRaiderUnlockSeconds, kWolfUnlockSeconds,
                                           kElephantBearUnlockSeconds, kApeBossUnlockSeconds}) +
                                 1.0f;
    }

    // 2026-09-11: achievements -- see achievementUnlocked_'s doc comment in
    // GameLogic.h. A save that already has the "AC" tag just restores those
    // bits directly (already-earned trophies stay earned, nothing to
    // celebrate again); one written before this feature existed has no such
    // tag, so bootstrap them silently from current live state instead of
    // leaving an established player's clearly-already-earned trophies
    // (e.g. already has a House) locked.
    if (haveAchievements) {
        for (int i = 0; i < (int) AchievementId::_COUNT; ++i) {
            achievementUnlocked_[i] = (loadedAchievementBits & (1u << i)) != 0;
        }
    } else {
        bootstrapAchievementsFromLegacySave();
    }

    // 2026-09-11: veterans & Fallen Heroes -- see saveToFile()'s "VET" tag
    // comment. A save written before this feature existed has no such tag,
    // so this just leaves every soldier at its Entity-default (kills 0,
    // veteranRank 0, nameIndex -1) and fallenHeroes_/nextVeteranNameIndex_
    // at their fresh-game defaults -- unlike achievements, there's no
    // "already earned" live condition to bootstrap here (a veteran rank is
    // built entirely from combat history this save format didn't track
    // yet), so an established player's soldiers simply start fresh at
    // ordinary rank rather than the save being rejected outright.
    if (haveVeterans) {
        nextVeteranNameIndex_ = loadedNextVeteranNameIndex;
        fallenHeroes_ = std::move(loadedFallenHeroes);
        for (const auto &v : loadedVeteranEntries) {
            auto match = findEntity(v.entityId);
            if (match && match->type == EntityType::SOLDIER) {
                match->kills = v.kills;
                match->veteranRank = v.veteranRank;
                match->nameIndex = v.nameIndex;
            }
        }
    }

    // 2026-09-12: Call to the Ancestors' daily cooldown -- a save from
    // before this feature has no "ANC" tag, so it just stays at the fresh-
    // game default (-1, "never invoked"), which is correct: no player could
    // have invoked a blessing that didn't exist yet.
    if (haveAncestorBlessingDay) {
        lastAncestorBlessingEpochDay_ = loadedAncestorBlessingEpochDay;
    }

    // 2026-09-26: 25-level progression's beast-defeated flags -- a save from
    // before this feature has no "BST" tag, so these just stay at the
    // fresh-game default (false). goalStage_ itself (restored above from
    // savedGoalStage) is the real source of truth for how far a returning
    // player has actually progressed -- these three flags only matter for
    // the single stage each gates, and only until it's cleared, so an old
    // save simply re-asks for that one fight if the player happens to still
    // be sitting exactly on stage 20 or 21.
    // 2026-11-28: a save from before the UAE story has no "STY" tag -- show
    // the player's current chapter once, so they meet the story where they are.
    storyShownStage_ = haveStoryShown ? loadedStoryShownStage : goalStage_ - 1;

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

    if (haveBeastFlags) {
        hasDefeatedGiantApe_ = loadedDefeatedGiantApe;
        hasDefeatedElephant_ = loadedDefeatedElephant;
        hasDefeatedBear_ = loadedDefeatedBear;
    }

    // Tile *contents* (which wood/gold tiles have been thinned toward
    // depleting) aren't persisted, only regenerated as grass/wood/gold from
    // scratch around each loaded entity's position -- same lazy generation
    // update() already does every frame as units roam. The one visible
    // consequence is a previously-thinned patch of forest can look fresh
    // again after a reload; deliberately accepted rather than adding a
    // second, much larger (per-tile) section to the save format for it.
    relocateEntitiesOntoLand(); // saves made before the UAE map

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
    for (const auto &e : entities_) {
        ensureExploredAround(e->position.x, e->position.y, kExploreRadius);
    }

    return true;
}

void GameLogic::beginCatchUp(float seconds) {
    if (seconds <= 0.0f) return;

    // Cap how much wall-clock time gets fast-forwarded in one go -- a
    // couple of hours' worth of simulated progress already reads as "the
    // game kept going while I was away"; an extreme gap (closed for days)
    // shouldn't make the player sit through a long catch-up screen just to
    // get back into the game. Halved from the original 4 hours, on top of
    // the wider per-step size below, as part of fixing the "black screen
    // for 10 minutes" report -- see this method's doc comment in
    // GameLogic.h and Renderer::render()'s catch-up phase.
    constexpr float kMaxCatchUpSeconds = 2.0f * 60.0f * 60.0f; // 2 hours
    if (seconds > kMaxCatchUpSeconds) seconds = kMaxCatchUpSeconds;

    catchUpRemainingSeconds_ = seconds;
    catchUpTotalSeconds_ = seconds;
    // 2026-09-08: silence every pushMessage() queued while fast-forwarding
    // through the elapsed time below -- see catchingUpSilently_'s doc
    // comment in GameLogic.h. This is what stops a pile of wolf/camp/raider
    // Toasts from all firing in one burst the instant the app reopens.
    catchingUpSilently_ = true;
}

void GameLogic::processCatchUpChunk(float maxSecondsThisChunk) {
    if (catchUpRemainingSeconds_ <= 0.0f) return;

    // 2026-09-26: widened from 1.0s to 2.0s -- halves the number of
    // update() calls needed to simulate a given gap (the actual cause of
    // the reported multi-minute delay: update() itself isn't free, and a
    // multi-hour gap at 1-second granularity added up to thousands of calls
    // run back-to-back with nothing on screen). Still fine-grained enough
    // that combat/gathering/construction resolve at essentially the same
    // rate they would have in real time.
    constexpr float kCatchUpStepSeconds = 2.0f;

    float budget = std::min(maxSecondsThisChunk, catchUpRemainingSeconds_);
    while (budget > 0.0f) {
        float step = std::min(std::min(budget, catchUpRemainingSeconds_), kCatchUpStepSeconds);
        update(step);
        budget -= step;
        catchUpRemainingSeconds_ -= step;
    }

    if (catchUpRemainingSeconds_ <= 0.0f) {
        catchUpRemainingSeconds_ = 0.0f;
        catchingUpSilently_ = false;
    }
}

void GameLogic::update(float deltaTime) {
    // 2026-09-08: total elapsed play time, used to gate the tougher hostile
    // spawns in (see totalPlayTimeSeconds_ / kRaiderUnlockSeconds etc.).
    // Incremented unconditionally, including during offline catch-up steps
    // (processCatchUpChunk() above calls update() in ~2s chunks), so time
    // away from the game counts toward the unlock the same as time spent
    // actively playing.
    totalPlayTimeSeconds_ += deltaTime;

    // 2026-09-09: only ticks down on genuine per-frame updates, never during
    // processCatchUpChunk()'s fast-forward steps (those are already fully
    // silenced via catchingUpSilently_ regardless) -- see
    // loginMessageGraceRemaining_'s doc comment in GameLogic.h for why that
    // distinction matters.
    if (!catchingUpSilently_ && loginMessageGraceRemaining_ > 0.0f) {
        loginMessageGraceRemaining_ -= deltaTime;
    }

    if (healMessageCooldown_ > 0.0f) healMessageCooldown_ -= deltaTime;
    if (raiderMonsterCooldownRemaining_ > 0.0f) raiderMonsterCooldownRemaining_ -= deltaTime;
    if (wealthRaiderCooldownRemaining_ > 0.0f) wealthRaiderCooldownRemaining_ -= deltaTime;
    if (wealthApeCooldownRemaining_ > 0.0f) wealthApeCooldownRemaining_ -= deltaTime;

    // 2026-09-12: Call to the Ancestors' temporary attack buff winding down
    // -- see ancestorBlessingTimeRemaining_'s doc comment in GameLogic.h.
    if (ancestorBlessingTimeRemaining_ > 0.0f) {
        ancestorBlessingTimeRemaining_ -= deltaTime;
        if (ancestorBlessingTimeRemaining_ <= 0.0f) {
            ancestorBlessingTimeRemaining_ = 0.0f;
            ancestorBlessingAttackBonusFrac_ = 0.0f;
            pushMessage("The ancestors' blessing has faded.", false);
        }
    }

    // 2026-09-10: day/night cycle, per the user's request for "simpler
    // things to make the game more interesting" -- a slow, continuous
    // accumulator wrapped into [0, kDayNightCycleSeconds), consumed via
    // getDayNightPhase()/isNight() by both the renderer (a soft screen tint,
    // see Renderer::renderNightOverlay()) and this file (raiders roll more
    // often at night -- see updateSpawns()). Deliberately session-only, not
    // saved/loaded -- every session starts at dawn (phase 0) rather than
    // adding another field to the save format for what's purely a visual/
    // pacing touch.
    dayTimeSeconds_ += deltaTime;
    if (dayTimeSeconds_ >= kDayNightCycleSeconds) {
        dayTimeSeconds_ = std::fmod(dayTimeSeconds_, kDayNightCycleSeconds);
    }

    // 2026-09-10: kill streak idle-out -- see the doc comment where
    // killStreak_ is incremented (in the WOLF/RAIDER/... defeat block) for
    // why this timeout approach was used instead of a more pointed reset
    // condition. Only ticks while there's actually a streak to lose.
    if (killStreak_ > 0) {
        killStreakIdleTimer_ += deltaTime;
        if (killStreakIdleTimer_ >= kKillStreakResetSeconds) {
            killStreak_ = 0;
            killStreakIdleTimer_ = 0.0f;
        }
    }

    // 2026-09-10: milestone celebrations -- an XP-tier crossing or a goal
    // stage advancing triggers a Toast plus the existing challenge-victory
    // firework burst (see consumeMilestoneCelebration(), polled by the
    // renderer the same way consumeChallengeVictory() already is) and the
    // existing build-placement chime (reusing buildSoundPending_ rather than
    // wiring up a whole separate sound for what's the same kind of "ding,
    // something good happened" moment). Checked once per tick rather than at
    // every individual xp_ += site, so this can't miss a threshold no matter
    // which of the many places in this file hands out XP.
    int currentXpTier = xp_ / kXpMilestoneStep;
    if (currentXpTier > lastMilestoneXpTier_) {
        lastMilestoneXpTier_ = currentXpTier;
        char msg[80];
        std::snprintf(msg, sizeof(msg), "Milestone reached: %d XP!", currentXpTier * kXpMilestoneStep);
        pushMessage(msg);
        milestoneCelebrationPending_ = true;
        buildSoundPending_ = true;
    }
    if (goalStage_ > lastCelebratedGoalStage_) {
        lastCelebratedGoalStage_ = goalStage_;
        // The goal-complete case (stage 5) already gets its own permanent
        // HUD badge and Toast elsewhere -- this just layers the same
        // firework/chime payoff on top for every stage advance, not only
        // the final one.
        milestoneCelebrationPending_ = true;
        buildSoundPending_ = true;
    }

    // 2026-09-10: session goals -- a small rotating checklist ("Build 2
    // Houses", "Reach 200 XP", ...) shown on the HUD's third row, per the
    // user's request. Checked once per tick against live counts already
    // computed for other purposes (never a separate delta-tracked counter),
    // so completing one just means "the live count now happens to satisfy
    // the current goal's target". Advancing to the next goal reuses the
    // exact same milestone celebration as above.
    updateSessionGoal();

    // 2026-09-11: achievements -- see updateAchievements()'s doc comment in
    // GameLogic.h. Checked once per tick, same cadence/reasoning as the
    // session goals just above.
    updateAchievements();

    // 2026-09-10: periodically tidy any idle soldiers standing bunched
    // together into a neat grid -- see arrangeIdleSoldiersIfClustered()'s
    // doc comment in GameLogic.h for why this is a periodic tick rather
    // than a per-frame check.
    idleSoldierGridTimer_ -= deltaTime;
    if (idleSoldierGridTimer_ <= 0.0f) {
        idleSoldierGridTimer_ = kIdleSoldierGridIntervalSeconds;
        arrangeIdleSoldiersIfClustered();
    }

    // Worker hiring is a simple single-slot queue on the settlement (no
    // particular building needs to be selected) -- once it completes, a
    // fresh villager appears next to the town center.
    if (hireTimeRemaining_ > 0.0f) {
        hireTimeRemaining_ -= deltaTime;
        if (hireTimeRemaining_ <= 0.0f) {
            hireTimeRemaining_ = 0.0f;
            float spawnX = originX_, spawnY = originY_;
            for (const auto &entity : entities_) {
                if (entity->type == EntityType::TOWN_CENTER) {
                    spawnX = entity->position.x;
                    spawnY = entity->position.y;
                    break;
                }
            }
            // Fan newly hired villagers out around the town center a little
            // so they don't all stack on the same tile.
            int villagerCount = 0;
            for (const auto &entity : entities_) {
                if (entity->type == EntityType::VILLAGER) villagerCount++;
            }
            float angle = (float) villagerCount * 0.9f;
            spawnEntity(EntityType::VILLAGER,
                        spawnX + std::cos(angle) * 1.3f,
                        spawnY + std::sin(angle) * 1.3f);
            xp_ += 10; // hiring a new villager
        }
    }

    // Soldier hiring is its own single-slot queue (separate from villager
    // hiring above) so training a soldier from the Barracks menu doesn't
    // block/get blocked by hiring a villager from the Build menu.
    if (soldierHireTimeRemaining_ > 0.0f) {
        soldierHireTimeRemaining_ -= deltaTime;
        if (soldierHireTimeRemaining_ <= 0.0f) {
            soldierHireTimeRemaining_ = 0.0f;
            float spawnX = originX_, spawnY = originY_;
            for (const auto &entity : entities_) {
                if (entity->type == EntityType::TOWN_CENTER) {
                    spawnX = entity->position.x;
                    spawnY = entity->position.y;
                    break;
                }
            }
            int soldierCount = 0;
            for (const auto &entity : entities_) {
                if (entity->type == EntityType::SOLDIER) soldierCount++;
            }
            float angle = (float) soldierCount * 1.1f + 3.0f; // offset from the villager fan-out angle
            spawnEntity(EntityType::SOLDIER,
                        spawnX + std::cos(angle) * 1.3f,
                        spawnY + std::sin(angle) * 1.3f);
            entities_.back()->soldierType = pendingSoldierType_;
            xp_ += 15; // hiring a soldier
        }
    }

    updateSpawns(deltaTime);
    updateTreeRespawns(deltaTime);
    updateCampGrowth(deltaTime);

    // Entities defeated/consumed this tick (a soldier killed in combat, a
    // wolf or camp defeated, a sheep hunted) are recorded here instead of
    // being erased immediately -- erasing from entities_ while this
    // range-based for loop is iterating it would invalidate the loop.
    std::vector<int> idsToRemove;

    for (auto& entity : entities_) {
        // Keep generating fresh terrain as this entity roams so the player
        // never hits a hard edge of "nothing" -- more land reveals itself as
        // units approach the border of what's been explored so far.
        ensureExploredAround(entity->position.x, entity->position.y, kExploreRadius);

        if (entity->isUnderConstruction) {
            if (entity->type == EntityType::MONUMENT && entity->monumentDueTotal > 0) {
                payIntoMonument(*entity, deltaTime); // economy fix: rises as it's paid
                continue;
            }
            entity->constructionTimeRemaining -= deltaTime;
            if (entity->constructionTimeRemaining <= 0.0f) {
                entity->constructionTimeRemaining = 0.0f;
                entity->isUnderConstruction = false;
                pushFx(FxType::BUILT, entity->position.x, entity->position.y, 0);
                xp_ += (entity->type == EntityType::HOUSE) ? 20 : 25; // house / farm completed
            }
            continue; // buildings under construction don't move, gather, or farm yet
        }

        if (entity->type == EntityType::FARM) {
            if (entity->plantedCrop != CropType::NONE) {
                entity->farmGrowTimer += deltaTime;
                if (entity->farmGrowTimer >= kFarmGrowSeconds) {
                    entity->farmGrowTimer -= kFarmGrowSeconds;
                    // An upgraded farm yields more food per harvest (each
                    // level adds another kFarmFoodYield's worth), same
                    // pattern as a villager's level-based speed bonus.
                    int harvest = kFarmFoodYield * entity->level;
                    if (regionHeld_[7]) harvest = harvest * 3 / 2; // Liwa
                    food_ += harvest;
                    pushFx(FxType::FOOD, entity->position.x, entity->position.y, harvest);
                    xp_ += 3;
                }
            }
            continue;
        }

        // Passive health regen: a wounded villager or soldier heals back
        // toward full health whenever it isn't actively in combat (a
        // soldier mid-fight has isGathering set true for the duration of
        // each combat/hunt tick -- see the SOLDIER branch below -- so this
        // simply skips regen for that window rather than tracking a
        // separate "in combat" flag) AND it's within kPalaceHealRadius
        // tiles of the palace/town center -- mirrors the familiar RTS
        // convention of units recovering near their home base rather than
        // healing passively anywhere on the map. Villagers can't currently
        // be damaged by anything, so this is a no-op for them today, but
        // keeps their health bar consistent/future-proof if that ever
        // changes.
        entity->isHealing = false;
        if ((entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER) &&
            !entity->isGathering) {
            int maxHealth = getMaxHealthForType(entity->type, entity->soldierType, entity->veteranRank);
            if (entity->health < maxHealth) {
                float tcX, tcY;
                getTownCenterPosition(tcX, tcY);
                float dx = entity->position.x - tcX;
                float dy = entity->position.y - tcY;
                // 2026-09-11: the palace's own upgrade level (see
                // tryUpgradeEntity()/getTownCenterLevel() and
                // kPalaceHealRadiusBonusPerLevel's doc comment) widens this
                // radius and speeds up the regen rate below -- a level-1
                // (un-upgraded) palace behaves exactly as before.
                int palaceLevel = getTownCenterLevel();
                float effectiveHealRadius =
                        kPalaceHealRadius + kPalaceHealRadiusBonusPerLevel * (float) (palaceLevel - 1);
                bool nearPalace = (dx * dx + dy * dy) <= (effectiveHealRadius * effectiveHealRadius);

                // 2026-09-09: the Healing Fountain monument (and its
                // proximity-heal bonus) was removed entirely per the user's
                // request -- see MonumentType's doc comment in GameLogic.h.
                // Only the palace's own regen radius applies now.
                float regenRate = nearPalace ? kHealthRegenPerSecond *
                                                        (1.0f + kPalaceHealRateBonusPerLevel *
                                                                        (float) (palaceLevel - 1))
                                              : 0.0f;
                if (regionHeld_[6]) regenRate *= 2.0f; // Al Ain

                if (regenRate > 0.0f) {
                    // 2026-09-08 bugfix: accumulate the fractional regen
                    // amount instead of rounding a single frame's tiny
                    // delta straight to an int -- see
                    // Entity::healRegenAccumulator's doc comment. Without
                    // this, health effectively never increased at a normal
                    // framerate.
                    entity->healRegenAccumulator += regenRate * deltaTime;
                    int wholeHeal = (int) entity->healRegenAccumulator;
                    if (wholeHeal > 0) {
                        entity->health = std::min(maxHealth, entity->health + wholeHeal);
                        entity->healRegenAccumulator -= (float) wholeHeal;
                    }
                    // isHealing is a live "currently in range and benefiting"
                    // flag polled every frame by the renderer (see
                    // Entity::isHealing) -- not a one-shot event -- so it
                    // stays true for as long as this keeps being true, even
                    // on frames where the accumulated delta hasn't yet
                    // crossed a whole point of health.
                    entity->isHealing = true;
                } else {
                    entity->healRegenAccumulator = 0.0f;
                }
            } else {
                entity->healRegenAccumulator = 0.0f;
            }
        } else {
            entity->healRegenAccumulator = 0.0f;
        }

        if (!entity->isMoving) {
            if (entity->routePlanned) { // UAE map: next move plans afresh
                entity->route.clear();
                entity->routePlanned = false;
            }
            // Reset so the *next* move always ramps up from a standstill
            // instead of resuming at whatever speed a previous move ended at.
            entity->currentSpeedFrac = 0.0f;
            // Reset stuck-progress tracking too (see kStuckCheckIntervalSeconds's
            // doc comment) -- every new move should start counting fresh.
            entity->stuckCheckDistance = -1.0f;
            entity->stuckTimer = 0.0f;
            entity->stuckStrikes = 0;
        }

        if (entity->isMoving) {
            // Each upgrade level moves a villager noticeably faster.
            float effectiveSpeed = entity->speed *
                    (entity->type == EntityType::VILLAGER ? (1.0f + 0.15f * (entity->level - 1)) : 1.0f);
            // UAE map: walk the planned waypoints (around water) before the final leg.
            updateRouteFor(*entity);
            while (!entity->route.empty()) {
                float wx = entity->route.front().x - entity->position.x;
                float wy = entity->route.front().y - entity->position.y;
                if (wx * wx + wy * wy > 0.35f * 0.35f) break;
                entity->route.erase(entity->route.begin());
                entity->stuckCheckDistance = -1.0f;
                entity->stuckTimer = 0.0f;
                entity->stuckStrikes = 0;
            }
            bool onFinalLeg = entity->route.empty();
            Vector2f moveTo = onFinalLeg ? entity->targetPosition : entity->route.front();
            float dx = moveTo.x - entity->position.x;
            float dy = moveTo.y - entity->position.y;
            float distance = std::sqrt(dx * dx + dy * dy);

            entity->isGathering = false;

            // 2026-09-11 bugfix ("the foot soldier is still bumping onto
            // the palace"): a soldier retreating to heal targets the town
            // center's exact center point (see the SOLDIER branch below,
            // retreatingToHeal) so findBlockingBuilding()'s "this building
            // IS the target, never block it" exemption keeps applying the
            // whole way there. But the ordinary 0.08-tile arrival snap
            // below would then put it dead center INSIDE the palace's
            // footprint for one frame, immediately shoved back out by
            // resolveUnitSeparation() right after -- a visible bump into
            // the building every single time a soldier retreated. Such a
            // soldier now stops at the palace's normal building-clearance
            // ring instead (the same distance resolveUnitSeparation()
            // already keeps everyone at), well within the generous
            // kPalaceHealRadius, so it settles just outside the sprite and
            // never overlaps it.
            float arrivalThreshold = 0.08f;
            if (entity->type == EntityType::SOLDIER && entity->retreatingToHeal) {
                arrivalThreshold = getFootprintRadius(EntityType::TOWN_CENTER) +
                                    getFootprintRadius(EntityType::SOLDIER) +
                                    kUnitBuildingOverlapMargin + 0.05f;
            }

            if (onFinalLeg && distance < arrivalThreshold) {
                // Only snap all the way onto the target for the ordinary
                // (small) threshold -- the widened heal-retreat threshold
                // above is itself the stopping point, so snapping to the
                // target here would re-introduce the exact bug this fix is
                // for. Leaving the position as wherever this frame's step
                // already put it (always still outside the clearance ring,
                // by the same reasoning applied every frame) is what keeps
                // it clear of the building.
                if (arrivalThreshold <= 0.08f) {
                    entity->position = entity->targetPosition;
                }
                entity->isMoving = false;
                entity->gatherTimer = 0.0f;
                entity->currentSpeedFrac = 0.0f;
                entity->stuckCheckDistance = -1.0f;
                entity->stuckTimer = 0.0f;
                entity->stuckStrikes = 0;
            } else if ((entity->stuckCheckDistance >= 0.0f &&
                        [&]() {
                            entity->stuckTimer += deltaTime;
                            if (entity->stuckTimer < kStuckCheckIntervalSeconds) return false;
                            float improvement = entity->stuckCheckDistance - distance;
                            entity->stuckCheckDistance = distance;
                            entity->stuckTimer = 0.0f;
                            entity->stuckStrikes = (improvement < kStuckMinProgress)
                                                            ? entity->stuckStrikes + 1
                                                            : 0;
                            return entity->stuckStrikes >= kStuckStrikesLimit;
                        }())) {
                // 2026-09-11 bugfix: this unit has made essentially no real
                // progress toward its target for kStuckStrikesLimit checks in
                // a row -- a steering deadlock (see kStuckCheckIntervalSeconds's
                // doc comment above) rather than a normal detour. Give up right
                // where it stands, exactly like an ordinary arrival, so it
                // drops out of the running/walking animation and idles instead
                // of visibly looping in place forever.
                entity->isMoving = false;
                entity->gatherTimer = 0.0f;
                entity->currentSpeedFrac = 0.0f;
                entity->stuckCheckDistance = -1.0f;
                entity->stuckTimer = 0.0f;
                entity->stuckStrikes = 0;
            } else {
                if (entity->stuckCheckDistance < 0.0f) {
                    // First frame of this move (or first frame after the
                    // check above reset it) -- start tracking from here.
                    entity->stuckCheckDistance = distance;
                    entity->stuckTimer = 0.0f;
                }
                // Face the direction actually being walked, so the renderer
                // can mirror the sprite instead of every unit always facing
                // the same fixed way (see Entity::facingLeft).
                if (dx < -0.001f) {
                    entity->facingLeft = true;
                } else if (dx > 0.001f) {
                    entity->facingLeft = false;
                }

                // Ease-in: ramp up from a standstill instead of snapping to
                // full speed the instant a move starts.
                entity->currentSpeedFrac = std::min(
                        1.0f, entity->currentSpeedFrac + kMoveAccelerationPerSecond * deltaTime);

                // Ease-out: slow down while closing in on the destination
                // instead of moving at full speed then stopping dead. A
                // floor keeps the unit from crawling asymptotically forever
                // as distance shrinks -- it always covers the last stretch
                // at at least a quarter speed, so it reliably arrives.
                float decelFrac = onFinalLeg ? std::min(1.0f, distance / kMoveDecelerationRadius) : 1.0f;
                float speedFrac = entity->currentSpeedFrac * std::max(0.25f, decelFrac);

                // Frame-rate independent movement: scale by deltaTime so units
                // move at the same real-world speed regardless of device FPS.
                float stepX = (dx / distance) * effectiveSpeed * speedFrac * deltaTime;
                float stepY = (dy / distance) * effectiveSpeed * speedFrac * deltaTime;
                // Never step past the target: with a large deltaTime (offline catch-up
                // runs in 2 s steps, or a frame hitch on a slow phone) an uncapped step
                // overshoots, the unit bounces around the target, and the stuck check
                // gives up -- villagers then stop gathering while the app is closed.
                {
                    float stepLen = std::sqrt(stepX * stepX + stepY * stepY);
                    if (stepLen > distance && stepLen > 0.0f) {
                        stepX *= distance / stepLen;
                        stepY *= distance / stepLen;
                    }
                }

                // 2026-09-10: per the user's request that villagers/soldiers
                // "don't bump into buildings, stop before that" -- rather
                // than stepping into a building's footprint and getting
                // shoved back out afterward by resolveUnitSeparation() (a
                // visible bump/stutter right at the wall), the straight-line
                // step is deflected. Only for VILLAGER/SOLDIER -- wildlife/
                // raiders/monsters still walk straight at buildings on
                // purpose (see findBlockingBuilding()'s doc comment).
                //
                // 2026-09-11 bugfix: the original version just stopped dead
                // here (isMoving = false) and never moved again, which is
                // exactly the "soldiers get stuck on an obstacle/building"
                // bug the user reported -- a unit with a real task (walk to
                // a resource, an attack order, a move command) whose direct
                // line happened to cross a building's footprint would simply
                // freeze in place forever instead of ever reaching it. Now,
                // instead of halting, the unit steers around the blocking
                // building (steerAroundBuilding()) and keeps moving -- no
                // stored path/waypoints, this is just recomputed fresh every
                // frame from wherever the unit currently is, so it naturally
                // stops being needed (and the unit resumes walking straight
                // at its real target) the moment the direct line clears.
                // 2026-09-11 bugfix ("soldiers are still bumping into each
                // other and then not able to move... make way and
                // proceed"): findBlockingBuilding() alone only ever steered
                // a unit around a BUILDING -- another villager/soldier
                // standing in the way (idle, fighting, or converging on a
                // nearby formation slot of its own) had no such handling,
                // so the unit just walked straight at it and relied
                // entirely on resolveUnitSeparation() to shove the two
                // apart afterward. When the blocker wasn't going anywhere,
                // that push-then-walk-straight-back-in cycle could repeat
                // every frame with zero net progress -- a standoff that
                // read as being permanently stuck. Checking
                // findBlockingUnit() too (only when no building is already
                // blocking) means a unit now steers around another unit in
                // its path the exact same way it already steers around a
                // building, "making way" instead of shoving to a standstill.
                std::shared_ptr<Entity> blocker;
                if (entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER) {
                    blocker = findBlockingBuilding(entity->type, entity->position.x + stepX,
                                                    entity->position.y + stepY,
                                                    entity->targetPosition.x, entity->targetPosition.y);
                    if (!blocker) {
                        blocker = findBlockingUnit(entity, entity->position.x + stepX,
                                                    entity->position.y + stepY);
                    }
                }
                if (blocker) {
                    Vector2f steerDir = steerAroundBuilding(*entity, *blocker,
                                                             entity->targetPosition.x, entity->targetPosition.y);
                    float steerStepLen = effectiveSpeed * speedFrac * deltaTime;
                    moveRespectingTerrain(*entity, steerDir.x * steerStepLen, steerDir.y * steerStepLen);
                } else {
                    moveRespectingTerrain(*entity, stepX, stepY);
                }
            }
        } else if (entity->type == EntityType::VILLAGER) {
            // Chicken-catching takes priority over resource gathering: a
            // villager standing close enough to a chicken (normally because
            // the player tapped one while this villager was selected -- see
            // the CHICKEN branch in handleTap()) catches it instead of
            // working whatever tile it happens to be on. Mirrors a soldier's
            // SHEEP/RABBIT hunt below, just for a VILLAGER and a much
            // smaller/quicker reward -- catching a chicken is meant to read
            // as a minor, incidental thing, not real hunting.
            std::shared_ptr<Entity> chickenTarget;
            float bestChickenDist = kChickenHuntRange;
            for (auto &other : entities_) {
                if (other->type != EntityType::CHICKEN) continue;
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestChickenDist) {
                    bestChickenDist = dist;
                    chickenTarget = other;
                }
            }
            // Already caught by another villager earlier in this same
            // update() pass -- see the identical idsToRemove check in the
            // SOLDIER branch's SHEEP/RABBIT hunt above.
            if (chickenTarget && std::find(idsToRemove.begin(), idsToRemove.end(), chickenTarget->id) !=
                                          idsToRemove.end()) {
                chickenTarget = nullptr;
            }

            if (chickenTarget) {
                entity->isGathering = true; // reused by the renderer as a generic "busy" flag
                entity->targetPosition = chickenTarget->position; // see the SHEEP branch's comment above
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kChickenHuntSeconds) {
                    entity->actionTimer = 0.0f;
                    food_ += kChickenHuntFoodYield;
                    pushFx(FxType::FOOD, entity->position.x, entity->position.y, kChickenHuntFoodYield);
                    xp_ += 2;
                    idsToRemove.push_back(chickenTarget->id);
                    pushMessage("A villager caught a chicken for food.", false);
                }
                continue; // skip the tile-gathering logic below entirely this tick
            }
            entity->actionTimer = 0.0f;

            // A stationary villager automatically works whatever resource
            // tile it's standing on: one yield tick per kGatherIntervalSeconds
            // (faster at higher levels) until the tile runs dry, at which
            // point it reverts to grass and, if this villager has queued
            // jobs, moves on to the next one.
            int tx = (int) std::lround(entity->position.x);
            int ty = (int) std::lround(entity->position.y);
            Tile &tile = tileAt(tx, ty);

            if ((tile.type == TileType::WOOD || tile.type == TileType::GOLD) && tile.charges > 0) {
                entity->isGathering = true;
                entity->gatheringType = tile.type;

                float gatherInterval = kGatherIntervalSeconds *
                        (1.0f - std::min(0.5f, 0.1f * (entity->level - 1)));
                entity->gatherTimer += deltaTime;
                // while, not if: a long step (offline catch-up) can cover several ticks.
                while (entity->gatherTimer >= gatherInterval && tile.charges > 0) {
                    entity->gatherTimer -= gatherInterval;
                    tile.charges -= 1;
                    TileType depletedType = tile.type; // tile.type may flip to GRASS just below
                    if (tile.type == TileType::WOOD) {
                        wood_ += kGatherYield;
                        pushFx(FxType::WOOD, entity->position.x, entity->position.y, kGatherYield);
                    } else if (tile.type == TileType::GOLD) {
                        int goldTick = kGatherYield + regionGoldBonus(tx, ty); // emirate bonuses
                        gold_ += goldTick;
                        pushFx(FxType::GOLD, entity->position.x, entity->position.y, goldTick);
                    }
                    xp_ += 1;
                    if (tile.charges <= 0) {
                        tile.type = TileType::GRASS;
                        // Only a chopped-down tree grows back on its own --
                        // see Tile::treeRespawnTimer's doc comment for why
                        // gold is deliberately excluded.
                        if (depletedType == TileType::WOOD) {
                            tile.treeRespawnTimer = kTreeRespawnSeconds;
                        }
                    }
                }
            } else {
                entity->isGathering = false;
                entity->gatherTimer = 0.0f;

                // Idle (nothing to gather here) with more work queued up --
                // move on to the next tree/gold tile the player picked.
                if (!entity->jobQueue.empty()) {
                    Vector2f next = entity->jobQueue.front();
                    entity->jobQueue.erase(entity->jobQueue.begin());
                    entity->targetPosition = next;
                    entity->isMoving = true;
                } else if (teamworkEnabled_ && !entity->teamworkDisengaged) {
                    // Fully idle with teamwork engaged: don't wait for the
                    // player to tap this villager -- send it straight to a
                    // wood/gold tile so the whole workforce keeps itself
                    // busy until the player disengages the mode. A villager
                    // in one of the 3 player-defined groups (see
                    // assignGroup/cycleGroupTask) only works its group's
                    // assigned resource; a group set to "idle" (task 0)
                    // deliberately stays put even with teamwork on, which is
                    // how a group gets "paused" without disbanding it.
                    // Ungrouped villagers (groupId 0) keep the original
                    // "nearest wood or gold" behavior.
                    int taskFilter = 0;
                    bool allowAutoWork = true;
                    if (entity->groupId >= 1 && entity->groupId <= 3) {
                        taskFilter = groupTasks_[entity->groupId - 1];
                        allowAutoWork = (taskFilter != 0);
                    }
                    if (allowAutoWork) {
                        float rx, ry;
                        bool found = false;
                        if (entity->groupId == 0) {
                            // 2026-09-08: ungrouped villagers auto-balance
                            // evenly across wood and gold instead of always
                            // chasing whichever tile happens to be physically
                            // nearest, which in practice meant the whole idle
                            // workforce piling onto one resource while the
                            // other sat untouched. (Fishing/food used to be a
                            // third leg of this rotation but was removed --
                            // food now comes entirely from Farms, see the
                            // FARM branch above.) autoWorkRotation_ cycles
                            // wood -> gold -> wood... across successive
                            // assignments, so over many idle villagers the
                            // split evens out to roughly half each. If this
                            // trip's preferred resource has no tile in range,
                            // fall back to the old "nearest of anything"
                            // search rather than leaving the villager idle
                            // just because its preferred resource isn't close
                            // by.
                            int preferred = autoWorkRotation_ + 1; // 1=wood, 2=gold
                            autoWorkRotation_ = (autoWorkRotation_ + 1) % 2;
                            found = findNearestResourceTile(entity->position.x, entity->position.y,
                                                             kTeamworkSearchRadius, rx, ry, preferred);
                            if (!found) {
                                found = findNearestResourceTile(entity->position.x, entity->position.y,
                                                                 kTeamworkSearchRadius, rx, ry, 0);
                            }
                        } else {
                            found = findNearestResourceTile(entity->position.x, entity->position.y,
                                                             kTeamworkSearchRadius, rx, ry, taskFilter);
                        }
                        if (found) {
                            entity->targetPosition = {rx, ry};
                            entity->isMoving = true;
                        }
                    }
                }
            }
        } else if (entity->type == EntityType::SOLDIER) {
            int soldierMaxHealth = getMaxHealthForType(entity->type, entity->soldierType, entity->veteranRank);

            // 2026-09-08: under teamwork, a badly wounded soldier breaks off
            // and falls back to heal at the palace instead of fighting to
            // the death or waiting for the player to notice and manually
            // pull it back -- see Entity::retreatingToHeal. Only soldiers
            // actually under teamwork's control retreat on their own; one
            // the player is directing themselves (teamwork off, or this
            // soldier individually disengaged -- see teamworkDisengaged)
            // keeps following orders as given, health notwithstanding.
            if (teamworkEnabled_ && !entity->teamworkDisengaged) {
                if (!entity->retreatingToHeal && entity->health > 0 &&
                    entity->health < (int) (soldierMaxHealth * kSoldierRetreatHealthFraction)) {
                    entity->retreatingToHeal = true;
                    entity->isGathering = false;
                    entity->actionTimer = 0.0f;
                    float px, py;
                    getTownCenterPosition(px, py);
                    // Target is deliberately the town center's exact
                    // center -- see the shared movement block's
                    // arrivalThreshold special case above (2026-09-11 bump
                    // fix) for why this soldier still stops safely outside
                    // the building despite aiming at its center.
                    entity->targetPosition = {px, py};
                    entity->isMoving = true;
                    if (healMessageCooldown_ <= 0.0f) {
                        pushMessage("Your troops need healing -- soldiers are falling back to the palace to rest.");
                        healMessageCooldown_ = kHealMessageCooldownSeconds;
                    }
                } else if (entity->retreatingToHeal && entity->health >= soldierMaxHealth) {
                    // Fully healed at the palace (see the passive
                    // kPalaceHealRadius regen block above) -- resume normal
                    // teamwork behavior below on the very next tick.
                    entity->retreatingToHeal = false;
                }
            }

            // 2026-09-10: per the user's request "keep the foot soldier idle
            // when its near to the palace for healing" -- retreatingToHeal
            // above only ever gets set under teamwork (a soldier the player
            // parked near the palace themselves, or one left there with
            // teamwork off, never gets it), so a wounded soldier just
            // standing in the palace's heal radius still ran the ordinary
            // stationary-search below every tick and would break off healing
            // the moment any hostile wandered within kCombatRange -- walking
            // (or standing to fight) right out of the radius mid-heal. This
            // mirrors that same check (wounded + within kPalaceHealRadius of
            // the palace, done fresh here since the passive regen block
            // above only computes it while !isGathering, which may already
            // be stale by this point in the same tick) so ANY wounded
            // soldier resting near the palace stays put and heals, teamwork
            // on or off, instead of wandering off to fight.
            bool woundedNearPalace = false;
            if (entity->health < soldierMaxHealth) {
                float healCheckX, healCheckY;
                getTownCenterPosition(healCheckX, healCheckY);
                float hcdx = entity->position.x - healCheckX;
                float hcdy = entity->position.y - healCheckY;
                // 2026-09-11: matches the passive regen block's own
                // palace-level-scaled radius above (kPalaceHealRadiusBonusPerLevel)
                // -- otherwise an upgraded palace's wider heal aura would
                // actually heal a soldier out here while this check still
                // used the un-upgraded radius, letting it wander off/re-engage
                // mid-heal right at the edge of the (wider) real aura.
                float effectiveHealRadius = kPalaceHealRadius +
                                             kPalaceHealRadiusBonusPerLevel *
                                                     (float) (getTownCenterLevel() - 1);
                woundedNearPalace = (hcdx * hcdx + hcdy * hcdy) <=
                                     (effectiveHealRadius * effectiveHealRadius);
            }

            if (entity->retreatingToHeal || woundedNearPalace) {
                // Walking to, or resting at, the palace -- movement is
                // handled by the shared isMoving block above, and healing
                // itself by the passive kPalaceHealRadius regen block above
                // that as well. Deliberately does nothing else here (no
                // target search, no combat) until fully healed.
                entity->isGathering = false;
            } else {
            // A stationary soldier looks for a hostile/huntable target
            // within combat range of wherever it's currently standing --
            // camps/wolves/sheep never move, so there's no need to track
            // *which* one it was originally sent to fight; whatever's
            // closest at arrival is what it engages.
            std::shared_ptr<Entity> target;
            float bestDist = kCombatRange;
            for (auto& other : entities_) {
                if (other->type != EntityType::WOLF && other->type != EntityType::ENEMY_CAMP &&
                    other->type != EntityType::SHEEP && other->type != EntityType::RAIDER &&
                    other->type != EntityType::GIANT_APE && other->type != EntityType::ELEPHANT &&
                    other->type != EntityType::BEAR && other->type != EntityType::RABBIT) {
                    continue;
                }
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestDist) {
                    bestDist = dist;
                    target = other;
                }
            }

            // A target already defeated by another soldier earlier in this
            // same update() pass (removal is deferred to after the loop, see
            // idsToRemove) shouldn't be attacked again -- otherwise two
            // soldiers landing the killing blow in the same frame would pay
            // out the camp/wolf reward twice.
            if (target && std::find(idsToRemove.begin(), idsToRemove.end(), target->id) !=
                                   idsToRemove.end()) {
                target = nullptr;
            }

            if (!target) {
                entity->isGathering = false;
                entity->actionTimer = 0.0f;

                // Teamwork mode also puts idle soldiers to work: instead of
                // waiting for the player to tap a wolf/camp/raider/sheep for
                // it, a soldier with nothing else to do walks toward the
                // nearest known hostile or huntable target (sheep included,
                // per the user's request that soldiers proactively hunt them
                // too, not just react when one wanders close).
                if (teamworkEnabled_ && !entity->isMoving && !entity->teamworkDisengaged) {
                    std::shared_ptr<Entity> nearestHostile;
                    float bestHostileDist = kSoldierTeamworkSearchRadius;
                    // 2026-09-08: prefer joining a fight another soldier has
                    // already committed to over every idle soldier
                    // scattering off toward whatever's nearest to itself
                    // individually -- "hunt in groups" per the user's
                    // request. A hostile counts as already claimed if some
                    // other soldier's targetPosition sits on it -- both a
                    // soldier en route (isMoving) and one already trading
                    // blows (isGathering, see the combat branch below) set
                    // targetPosition to their target's position -- capped at
                    // kSoldierSquadSize soldiers on the same target so the
                    // whole army doesn't dogpile one wolf while a camp sits
                    // untouched.
                    std::shared_ptr<Entity> groupTarget;
                    float bestGroupDist = kSoldierTeamworkSearchRadius;
                    for (auto &other : entities_) {
                        if (other->type != EntityType::WOLF && other->type != EntityType::ENEMY_CAMP &&
                            other->type != EntityType::RAIDER && other->type != EntityType::GIANT_APE &&
                            other->type != EntityType::ELEPHANT && other->type != EntityType::BEAR &&
                            other->type != EntityType::SHEEP) {
                            continue;
                        }
                        float dx = other->position.x - entity->position.x;
                        float dy = other->position.y - entity->position.y;
                        float dist = std::sqrt(dx * dx + dy * dy);
                        if (dist < bestHostileDist) {
                            bestHostileDist = dist;
                            nearestHostile = other;
                        }
                        if (dist < bestGroupDist) {
                            int assignedCount = 0;
                            for (auto &ally : entities_) {
                                if (ally->type != EntityType::SOLDIER || ally->id == entity->id) continue;
                                if (!ally->isMoving && !ally->isGathering) continue;
                                float adx = ally->targetPosition.x - other->position.x;
                                float ady = ally->targetPosition.y - other->position.y;
                                // 2026-09-10: widened from a tight 0.1-tile
                                // match -- a FOOT/ARCHER ally already en
                                // route (isMoving) now has its targetPosition
                                // offset up to kRangedEngageDistance short of
                                // `other` (see computeSoldierEngagePosition()),
                                // not sitting exactly on it, so the old tight
                                // epsilon stopped recognizing a ranged ally as
                                // already committed to this target while it
                                // was still walking there. A soldier that's
                                // arrived and started fighting (isGathering)
                                // still sets targetPosition to the hostile's
                                // exact position (see the combat-tick block
                                // below), so this radius comfortably covers
                                // both cases.
                                float matchRadius = kRangedEngageDistance + 0.3f;
                                if (adx * adx + ady * ady < matchRadius * matchRadius) assignedCount++;
                            }
                            if (assignedCount > 0 && assignedCount < kSoldierSquadSize) {
                                bestGroupDist = dist;
                                groupTarget = other;
                            }
                        }
                    }
                    std::shared_ptr<Entity> chosenHostile = groupTarget ? groupTarget : nearestHostile;
                    if (chosenHostile) {
                        // 2026-09-10: see computeSoldierEngagePosition()'s
                        // doc comment -- same FOOT/ARCHER standoff distance
                        // applies to a teamwork-assigned target as to one
                        // the player taps directly.
                        entity->targetPosition = computeSoldierEngagePosition(
                                *entity, chosenHostile->position.x, chosenHostile->position.y);
                        entity->isMoving = true;
                    }
                }
            } else if (target->type == EntityType::SHEEP) {
                // Hunting takes a short timer rather than resolving
                // instantly, so it reads as an action instead of an
                // instant kill.
                entity->isGathering = true; // reused by the renderer as a generic "busy" flag
                // targetPosition is otherwise only meaningful while
                // isMoving (which is false during combat/hunting) -- reused
                // here so the renderer knows where to aim an archer's
                // flying-arrow visual without GameLogic needing to expose
                // any new combat-target query for it.
                entity->targetPosition = target->position;
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kHuntSeconds) {
                    entity->actionTimer = 0.0f;
                    food_ += kHuntFoodYield;
                    pushFx(FxType::FOOD, entity->position.x, entity->position.y, kHuntFoodYield);
                    xp_ += 5;
                    idsToRemove.push_back(target->id);
                    pushMessage("A soldier hunted a sheep for food.", false);
                }
            } else if (target->type == EntityType::RABBIT) {
                // Same instant-once-cornered hunt mechanic as SHEEP, just a
                // shorter timer (they're small, a quick catch once actually
                // caught) and a smaller food reward -- the real difficulty
                // is the chase itself, since rabbits wander away on their
                // own timer (see the RABBIT branch above) rather than
                // waiting stationary like a sheep.
                entity->isGathering = true;
                entity->targetPosition = target->position;
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kRabbitHuntSeconds) {
                    entity->actionTimer = 0.0f;
                    food_ += kRabbitHuntFoodYield;
                    pushFx(FxType::FOOD, entity->position.x, entity->position.y, kRabbitHuntFoodYield);
                    xp_ += 3;
                    idsToRemove.push_back(target->id);
                    pushMessage("A soldier caught a rabbit for food.", false);
                }
            } else {
                // WOLF, ENEMY_CAMP, or RAIDER: two-way combat, resolved one
                // tick at a time like a villager's gather interval.
                entity->isGathering = true;
                entity->targetPosition = target->position; // see the SHEEP branch's comment above
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kCombatTickSeconds) {
                    entity->actionTimer = 0.0f;
                    // An upgraded soldier hits harder, same +15%-per-level
                    // pattern used for a villager's move/gather speed.
                    // 2026-09-11: a Veteran/Elite soldier hits harder still,
                    // on top of its level bonus -- see getVeteranBonusFrac().
                    // 2026-09-12: and every soldier hits harder still, for a
                    // limited time, while a Call to the Ancestors blessing
                    // is active -- see ancestorBlessingAttackBonusFrac_.
                    int attackAmount = (int) std::lround(
                            getSoldierAttack(entity->soldierType) *
                            (1.0f + 0.15f * (entity->level - 1)) *
                            (1.0f + getVeteranBonusFrac(entity->veteranRank)) *
                            (1.0f + ancestorBlessingAttackBonusFrac_));
                    target->health -= attackAmount;
                    pushFx(FxType::HIT, target->position.x, target->position.y, attackAmount);
                    // 2026-09-10: a plain ENEMY_CAMP left alone grows stronger
                    // over time -- see updateCampGrowth() -- so unlike every
                    // other hostile here its attack scales with target->level
                    // instead of being a flat constant. Everything else keeps
                    // its original flat value; only camps age up this way.
                    int hostileAttack = (int) std::lround(
                            kCampAttack * (1.0f + kCampAttackPerLevelFrac * (target->level - 1)));
                    if (target->type == EntityType::WOLF) hostileAttack = kWolfAttack;
                    else if (target->type == EntityType::RAIDER) hostileAttack = kRaiderAttack;
                    else if (target->type == EntityType::GIANT_APE) hostileAttack = kApeBossAttack;
                    else if (target->type == EntityType::ELEPHANT) hostileAttack = kElephantAttack;
                    else if (target->type == EntityType::BEAR) hostileAttack = kBearAttack;
                    entity->health -= hostileAttack;
                    if (hostileAttack >= 20) pushFx(FxType::HEAVY_HIT, entity->position.x, entity->position.y, hostileAttack);

                    if (target->health <= 0) {
                        idsToRemove.push_back(target->id);

                        // 2026-09-10: kill streak, per the user's request for
                        // "simpler things to make the game more interesting"
                        // -- every WOLF/RAIDER/GIANT_APE/ELEPHANT/BEAR/camp
                        // defeat lands here (this is the one shared "target
                        // died in combat" choke point, regardless of which
                        // type it was), so this is the single place that
                        // needs to bump both the running total and the
                        // current streak. totalKills_ never resets; killStreak_
                        // does, after kKillStreakResetSeconds with no further
                        // kill (see the idle-timer tick near the top of
                        // update()) -- "a village being raided" would be a
                        // more pointed reset condition, but every raid outcome
                        // already funnels through pushMessage() Toasts rather
                        // than a single flag this file can cleanly hook, so a
                        // simple "cooled off" timeout was used instead.
                        totalKills_++;
                        killStreak_++;
                        killStreakIdleTimer_ = 0.0f;

                        // 2026-09-11: individual veteran promotion -- see
                        // Entity::kills/veteranRank/nameIndex's doc comment
                        // in GameLogic.h. entity here is the soldier that
                        // landed this killing blow (this whole branch sits
                        // inside the SOLDIER case), so this is the one
                        // choke point for "did this specific soldier's own
                        // kill count just cross a threshold" -- mirrors
                        // totalKills_/killStreak_ just above, just scoped
                        // to one unit instead of the whole army.
                        entity->kills++;
                        if (entity->veteranRank == 0 && entity->kills >= kVeteranKillsThreshold) {
                            entity->veteranRank = 1;
                            entity->nameIndex = nextVeteranNameIndex_;
                            nextVeteranNameIndex_ = (nextVeteranNameIndex_ + 1) % kVeteranNameCount;
                            char vetMsg[96];
                            std::snprintf(vetMsg, sizeof(vetMsg), "%s has become a Veteran Soldier!",
                                          getVeteranName(entity->nameIndex));
                            pushMessage(vetMsg);
                            milestoneCelebrationPending_ = true;
                            buildSoundPending_ = true;
                        } else if (entity->veteranRank == 1 && entity->kills >= kEliteKillsThreshold) {
                            entity->veteranRank = 2;
                            char vetMsg[96];
                            std::snprintf(vetMsg, sizeof(vetMsg), "%s has been promoted to Elite Soldier!",
                                          getVeteranName(entity->nameIndex));
                            pushMessage(vetMsg);
                            milestoneCelebrationPending_ = true;
                            buildSoundPending_ = true;
                        }

                        if (target->type == EntityType::WOLF) {
                            food_ += kWolfDefeatFoodReward;
                            xp_ += kWolfDefeatXp;
                            pushMessage("Wolf defeated! +20 food.", false);
                        } else if (target->type == EntityType::RAIDER) {
                            xp_ += kRaiderDefeatXp;
                            // 2026-09-09: a raider defeated in combat has had
                            // its attack cut short -- same "attack is over"
                            // withdrawal/cooldown treatment as a raider that
                            // completes its raid or gives up with nothing
                            // left to raid (see the RAIDER branch below).
                            raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                            pushMessage("Raiders driven off before reaching your settlement!");
                        } else if (target->type == EntityType::GIANT_APE) {
                            // Boss-tier reward, and reuses the same big
                            // fireworks/cheer built for a Challenge victory
                            // (see pendingChallengeVictory_) rather than the
                            // smaller routine camp-conquest burst -- a boss
                            // kill deserves the bigger payoff visually too.
                            // 2026-09-09: same attack-concluded cooldown as a
                            // defeated raider -- see its own comment above.
                            raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                            gold_ += kApeBossGoldReward;
                            pushFx(FxType::REWARD, target->position.x, target->position.y, kApeBossGoldReward);
                            wood_ += kApeBossWoodReward;
                            food_ += kApeBossFoodReward;
                            xp_ += kApeBossDefeatXp;
                            hasDefeatedGiantApe_ = true; // 2026-09-26: goal level 21 (see getGoalStage()'s doc comment)
                            pendingChallengeVictory_ = true;
                            pendingChallengeX_ = target->position.x;
                            pendingChallengeY_ = target->position.y;
                            char msg[224];
                            std::snprintf(msg, sizeof(msg),
                                          "VICTORY! The desert ghoul has been slain! "
                                          "+%d gold, +%d wood, +%d food. Fireworks light up the "
                                          "settlement in celebration!",
                                          kApeBossGoldReward, kApeBossWoodReward, kApeBossFoodReward);
                            pushMessage(msg);
                        } else if (target->type == EntityType::ELEPHANT ||
                                   target->type == EntityType::BEAR) {
                            gold_ += kElephantBearGoldReward;
                            pushFx(FxType::REWARD, target->position.x, target->position.y, kElephantBearGoldReward);
                            wood_ += kElephantBearWoodReward;
                            xp_ += kElephantBearDefeatXp;
                            // 2026-09-26: goal level 22 (see getGoalStage()'s doc comment) --
                            // needs both flags set across the two separate fights.
                            if (target->type == EntityType::ELEPHANT) hasDefeatedElephant_ = true;
                            else hasDefeatedBear_ = true;
                            pendingCampConquest_ = true; // reuse the routine celebration burst
                            pendingCampX_ = target->position.x;
                            pendingCampY_ = target->position.y;
                            char msg[160];
                            std::snprintf(msg, sizeof(msg), "%s defeated! +%d gold, +%d wood.",
                                          target->type == EntityType::ELEPHANT ? "Camel bull" : "Striped hyena",
                                          kElephantBearGoldReward, kElephantBearWoodReward);
                            pushMessage(msg);
                        } else {
                            // 2026-09-10: a grown camp pays out more too, on
                            // the same per-level fraction as its attack (see
                            // updateCampGrowth()) -- clearing a tougher, more
                            // dangerous camp should net a better reward, not
                            // just cost more health to get there.
                            float campRewardMult = 1.0f + kCampRewardPerLevelFrac * (target->level - 1);
                            int campGoldPayout = (int) std::lround(kCampGoldReward * campRewardMult);
                            int campWoodPayout = (int) std::lround(kCampWoodReward * campRewardMult);
                            gold_ += campGoldPayout;
                            if (target->regionId >= 0) pendingRegionClaims_.push_back(target->regionId);
                            pushFx(FxType::REWARD, target->position.x, target->position.y, campGoldPayout);
                            wood_ += campWoodPayout;
                            xp_ += kCampDefeatXp;
                            pendingCampConquest_ = true;
                            pendingCampX_ = target->position.x;
                            pendingCampY_ = target->position.y;

                            // If this was the specific camp startChallenge()
                            // sent the army after, it's a challenge victory:
                            // the renderer plays a bigger fireworks effect
                            // for this on top of the ordinary camp-conquest
                            // burst above (see consumeChallengeVictory()),
                            // and the Toast below reads as a triumphant win
                            // rather than a routine camp clear.
                            bool wasChallenge = (challengeCampId_ != -1 &&
                                                  target->id == challengeCampId_);
                            if (wasChallenge) {
                                challengeCampId_ = -1;
                                pendingChallengeVictory_ = true;
                                pendingChallengeX_ = target->position.x;
                                pendingChallengeY_ = target->position.y;
                            }

                            // A conquered camp frees a captured villager, if
                            // there's room for one -- part of the "gold/
                            // people/wood transfer" reward the camp was
                            // meant to give.
                            int villagerCount = 0;
                            for (const auto &e2 : entities_) {
                                if (e2->type == EntityType::VILLAGER) villagerCount++;
                            }
                            bool rescuedVillager = false;
                            if (villagerCount < getMaxVillagers()) {
                                spawnEntity(EntityType::VILLAGER,
                                            target->position.x, target->position.y);
                                rescuedVillager = true;
                            }
                            char msg[192];
                            if (wasChallenge) {
                                std::snprintf(msg, sizeof(msg),
                                              "VICTORY! The challenged camp has fallen! "
                                              "+%d gold, +%d wood%s. Your soldiers return "
                                              "triumphant -- the settlement cheers!",
                                              campGoldPayout, campWoodPayout,
                                              rescuedVillager ? " and a rescued villager" : "");
                            } else if (rescuedVillager) {
                                std::snprintf(msg, sizeof(msg),
                                              "Camp conquered! +%d gold, +%d wood, and a rescued villager.",
                                              campGoldPayout, campWoodPayout);
                            } else {
                                std::snprintf(msg, sizeof(msg),
                                              "Camp conquered! +%d gold, +%d wood.",
                                              campGoldPayout, campWoodPayout);
                            }
                            pushMessage(msg);
                        }
                    }
                    if (entity->health <= 0) {
                        idsToRemove.push_back(entity->id);
                        // 2026-09-11: Fallen Heroes memorial -- see
                        // fallenHeroes_'s doc comment in GameLogic.h. This
                        // is the one choke point for "a soldier's health
                        // just hit 0" (the only place entity->health is
                        // ever reduced for a SOLDIER is the hostileAttack
                        // line above, in this same combat exchange), so a
                        // Veteran/Elite's death is always caught here
                        // regardless of which hostile dealt the blow. An
                        // ordinary (never-promoted) soldier still just gets
                        // the plain message, same as before this feature.
                        if (entity->veteranRank > 0) {
                            fallenHeroes_.insert(fallenHeroes_.begin(),
                                                  FallenHero{entity->nameIndex, entity->veteranRank,
                                                             entity->kills});
                            if ((int) fallenHeroes_.size() > kMaxFallenHeroes) {
                                fallenHeroes_.resize(kMaxFallenHeroes);
                            }
                            char fallenMsg[96];
                            std::snprintf(fallenMsg, sizeof(fallenMsg), "%s has fallen in battle...",
                                          getVeteranName(entity->nameIndex));
                            pushMessage(fallenMsg);
                        } else {
                            pushMessage("A soldier was defeated in battle.");
                        }
                    }
                }
            }
            } // end retreatingToHeal else block
        } else if (entity->type == EntityType::WOLF) {
            // A wolf that's already within biting range of a villager bites
            // it on the same cadence as soldier-vs-wolf combat, instead of
            // just raiding food from a distance -- villagers have no way to
            // fight back, so an undefended one left near a wolf is in real
            // danger. A soldier this close instead gets auto-engaged by its
            // own target search above (the SOLDIER branch already picks the
            // nearest wolf/camp within kCombatRange each frame it's free),
            // so only villagers need handling on the wolf's side here.
            std::shared_ptr<Entity> villagerVictim;
            float bestVillagerDist = kCombatRange;
            for (const auto &other : entities_) {
                if (other->type != EntityType::VILLAGER) continue;
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestVillagerDist) {
                    bestVillagerDist = dist;
                    villagerVictim = other;
                }
            }

            if (villagerVictim) {
                // Reused as a generic "busy/engaged" flag, same convention
                // as a soldier mid-combat.
                entity->isGathering = true;
                entity->targetPosition = villagerVictim->position; // for a future visual, see soldier's combat-target reuse
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kCombatTickSeconds) {
                    entity->actionTimer = 0.0f;
                    villagerVictim->health -= kWolfAttack;
                    if (villagerVictim->health <= 0) {
                        idsToRemove.push_back(villagerVictim->id);
                        pushMessage("A wolf killed an undefended villager! Keep soldiers nearby to protect your workers.");
                        entity->alertMessageSent = false;
                    } else if (!entity->alertMessageSent) {
                        // Only warn once per engagement (see
                        // alertMessageSent's doc comment) -- this used to
                        // fire every single combat tick for as long as the
                        // fight lasted, flooding the player with a new
                        // Toast every second.
                        entity->alertMessageSent = true;
                        pushMessage("A wolf is attacking a villager -- send a soldier to fight it off.");
                    }
                }
            } else {
                entity->isGathering = false;
                entity->alertMessageSent = false; // fight's over (or never started) -- ready to warn again next time

                // Not already in a fight -- every kWolfThreatIntervalSeconds,
                // decide what this wolf does next.
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kWolfThreatIntervalSeconds) {
                    entity->actionTimer = 0.0f;

                    // Random chance so an idle wolf occasionally goes hunting
                    // instead of every single interval -- reads as "once in a
                    // while a wolf comes after someone" rather than clockwork.
                    bool goesHunting = (rand() % 100) < kWolfHuntChancePercent;
                    std::shared_ptr<Entity> prey;
                    if (goesHunting) {
                        float bestPreyDist = kWolfHuntRadius;
                        for (const auto &other : entities_) {
                            if (other->type != EntityType::VILLAGER &&
                                other->type != EntityType::SOLDIER) {
                                continue;
                            }
                            float dx = other->position.x - entity->position.x;
                            float dy = other->position.y - entity->position.y;
                            float dist = std::sqrt(dx * dx + dy * dy);
                            if (dist < bestPreyDist) {
                                bestPreyDist = dist;
                                prey = other;
                            }
                        }
                    }

                    if (prey) {
                        // Walk toward the target -- this reuses the exact
                        // same generic movement/acceleration/facing code
                        // every other entity uses (see the isMoving branch
                        // at the top of this loop), so the wolf visibly
                        // stalks over instead of teleporting into melee.
                        entity->targetPosition = prey->position;
                        entity->isMoving = true;
                        pushMessage("A wolf is prowling nearby and closing in -- keep watch.", false);
                    } else {
                        // Didn't roll a hunt (or nothing was in range to
                        // chase) -- fall back to the old passive behavior:
                        // raid food if a villager just happens to already be
                        // standing close by, without fully charging in.
                        bool nearVillager = false;
                        for (const auto &other : entities_) {
                            if (other->type != EntityType::VILLAGER) continue;
                            float dx = other->position.x - entity->position.x;
                            float dy = other->position.y - entity->position.y;
                            if (std::sqrt(dx * dx + dy * dy) < kWolfThreatRadius) {
                                nearVillager = true;
                                break;
                            }
                        }
                        if (nearVillager) {
                            food_ = std::max(0, food_ - kWolfFoodDrain);
                            pushMessage("A wolf is raiding your food stores -- send a soldier to fight it off.");
                        }
                    }
                }
            }
        } else if (entity->type == EntityType::GIANT_APE) {
            // Mirrors the WOLF branch's structure (melee-lock onto whoever
            // it's already next to, else periodically decide whether to
            // stalk someone) but hits far harder and can maul a soldier
            // just as easily as a villager -- a soldier this close still
            // gets auto-engaged by its own combat-target search above (the
            // SOLDIER branch's search now includes GIANT_APE), so this side
            // only needs to handle the ape actually landing a hit.
            std::shared_ptr<Entity> victim;
            float bestVictimDist = kCombatRange;
            for (const auto &other : entities_) {
                if (other->type != EntityType::VILLAGER && other->type != EntityType::SOLDIER) continue;
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestVictimDist) {
                    bestVictimDist = dist;
                    victim = other;
                }
            }

            if (victim) {
                entity->isGathering = true;
                entity->targetPosition = victim->position;
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kCombatTickSeconds) {
                    entity->actionTimer = 0.0f;
                    victim->health -= kApeBossAttack;
                    pushFx(FxType::HEAVY_HIT, victim->position.x, victim->position.y, kApeBossAttack);
                    if (victim->health <= 0) {
                        idsToRemove.push_back(victim->id);
                        // 2026-09-09: per the user's request, the ape's
                        // attack is over the moment it lands a kill -- it
                        // withdraws (despawns) right here instead of sticking
                        // around to immediately hunt its next victim, and the
                        // usual 30-minute cooldown starts before another
                        // raider/monster attack can begin.
                        char msg[192];
                        if (victim->type == EntityType::SOLDIER) {
                            // economy fix 2026-11-28: stays and fights the army
                            std::snprintf(msg, sizeof(msg), "The desert ghoul crushed a soldier! Send your soldiers in together.");
                        } else {
                            idsToRemove.push_back(entity->id);
                            raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                            std::snprintf(msg, sizeof(msg),
                                          "The desert ghoul crushed an undefended villager and withdrew back into the dunes.");
                        }
                        pushMessage(msg);
                        entity->alertMessageSent = false;
                    } else if (!entity->alertMessageSent) {
                        // Only warn once per engagement -- see the identical
                        // guard/comment on the WOLF branch above.
                        entity->alertMessageSent = true;
                        pushMessage("The desert ghoul is on the attack -- send soldiers to fight it off!");
                    }
                }
            } else {
                entity->isGathering = false;
                entity->alertMessageSent = false;

                // 2026-09-11 feature, per the user's request ("let the
                // giant ape... take 65% of gold food and wood"): checked
                // first, before the hunt-roll/movement logic below, exactly
                // like the RAIDER branch's own "has it arrived" check --
                // an ape that has walked up to a House/Farm (see the
                // march-toward-building fallback further down) raids it
                // the same way a raider does, just with a steeper cut
                // (kApeBossStealFraction vs kRaidStealFraction) reflecting
                // how much more dangerous it is than an ordinary raider.
                std::shared_ptr<Entity> buildingHere;
                float bestBuildingDist = 0.6f; // same arrival tolerance as the RAIDER branch
                for (const auto &other : entities_) {
                    if ((other->type != EntityType::HOUSE && other->type != EntityType::FARM) ||
                        other->isUnderConstruction) {
                        continue;
                    }
                    float dx = other->position.x - entity->position.x;
                    float dy = other->position.y - entity->position.y;
                    float dist = std::sqrt(dx * dx + dy * dy);
                    if (dist < bestBuildingDist) {
                        bestBuildingDist = dist;
                        buildingHere = other;
                    }
                }

                if (buildingHere) {
                    idsToRemove.push_back(entity->id); // the rampage is over -- ape withdraws
                    raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;

                    int stolenFood = (int) std::lround(food_ * kApeBossStealFraction);
                    int stolenGold = (int) std::lround(gold_ * kApeBossStealFraction);
                    int stolenWood = (int) std::lround(wood_ * kApeBossStealFraction);
                    food_ = std::max(0, food_ - stolenFood);
                    gold_ = std::max(0, gold_ - stolenGold);
                    wood_ = std::max(0, wood_ - stolenWood);

                    const char *label = (buildingHere->type == EntityType::HOUSE) ? "House" : "Farm";
                    char msg[224];
                    buildingHere->health -= kRaidBuildingDamage; // same damage amount as a raider -- only the steal % differs
                    if (buildingHere->health <= 0) {
                        idsToRemove.push_back(buildingHere->id);
                        std::snprintf(msg, sizeof(msg),
                                      "The desert ghoul smashed your already-damaged %s to rubble and made "
                                      "off with much of your gold, wood, and food!",
                                      label);
                    } else {
                        std::snprintf(msg, sizeof(msg),
                                      "The desert ghoul rampaged through your %s and made off with much of "
                                      "your gold, wood, and food! Tap it to repair for %d gold before "
                                      "it's destroyed for good.",
                                      label, kBuildingRepairGoldCost);
                    }
                    pushMessage(msg);
                } else {
                    entity->actionTimer += deltaTime;
                    if (entity->actionTimer >= kApeBossThreatIntervalSeconds) {
                        entity->actionTimer = 0.0f;
                        bool goesHunting = (rand() % 100) < kApeBossHuntChancePercent;
                        std::shared_ptr<Entity> prey;
                        if (goesHunting) {
                            float bestPreyDist = kApeBossHuntRadius;
                            for (const auto &other : entities_) {
                                if (other->type != EntityType::VILLAGER && other->type != EntityType::SOLDIER) continue;
                                float dx = other->position.x - entity->position.x;
                                float dy = other->position.y - entity->position.y;
                                float dist = std::sqrt(dx * dx + dy * dy);
                                if (dist < bestPreyDist) {
                                    bestPreyDist = dist;
                                    prey = other;
                                }
                            }
                        }
                        if (prey) {
                            entity->targetPosition = prey->position;
                            entity->isMoving = true;
                            pushMessage("The desert ghoul is on the move and closing in -- keep watch!");
                        }
                        // If it didn't roll a hunt this check, fall through to
                        // the march-on-building fallback below instead of just
                        // standing still -- see that block's own doc comment.
                    }

                    // 2026-09-11 feature: if the ape isn't already moving
                    // (no hunt target was just picked above, and no march
                    // is already under way), default to marching on the
                    // nearest House/Farm -- mirrors the RAIDER branch's own
                    // fallback target-picking below, so a giant ape with
                    // nothing to hunt right now still eventually threatens
                    // a building instead of idling forever. Unlike the
                    // raider, it does NOT give up/withdraw when no building
                    // exists -- it just keeps prowling and re-rolling hunts,
                    // since (unlike a raider, whose whole purpose is
                    // raiding) hunting villagers/soldiers is still a
                    // perfectly good reason for it to be there.
                    if (!entity->isMoving) {
                        std::shared_ptr<Entity> targetBuilding;
                        float bestDist = 1.0e9f;
                        for (const auto &other : entities_) {
                            if ((other->type != EntityType::HOUSE && other->type != EntityType::FARM) ||
                                other->isUnderConstruction) {
                                continue;
                            }
                            float dx = other->position.x - entity->position.x;
                            float dy = other->position.y - entity->position.y;
                            float dist = std::sqrt(dx * dx + dy * dy);
                            if (dist < bestDist) {
                                bestDist = dist;
                                targetBuilding = other;
                            }
                        }
                        if (targetBuilding) {
                            entity->targetPosition = targetBuilding->position;
                            entity->isMoving = true;
                        }
                    }
                }
            }
        } else if (entity->type == EntityType::ELEPHANT || entity->type == EntityType::BEAR) {
            // 2026-10-10: elephants and bears used to have no branch here at
            // all (they fell through to the plain `else` below and just
            // stood still), so they never threatened anyone -- a soldier
            // could walk up and kill one for free loot. Now they behave like
            // a lighter Giant Ape: melee whoever is already within
            // kCombatRange, otherwise every kElephantBearThreatIntervalSeconds
            // roll a chance to stalk the nearest villager/soldier within
            // kElephantBearHuntRadius. A soldier this close still gets
            // auto-engaged by its own target search in the SOLDIER branch
            // above (which already includes ELEPHANT/BEAR), and the soldier
            // side of that fight already applies kElephantAttack/kBearAttack
            // back to the soldier -- so this side only needs to handle the
            // animal attacking someone who isn't already fighting it.
            // Unlike the Giant Ape, a kill doesn't make it withdraw, and it
            // never raids buildings or steals resources.
            const bool isBear = entity->type == EntityType::BEAR;
            const int attack = isBear ? kBearAttack : kElephantAttack;
            const char *name = isBear ? "striped hyena" : "raging camel bull"; // 2026-11-28 UAE reskin

            std::shared_ptr<Entity> victim;
            float bestVictimDist = kCombatRange;
            for (const auto &other : entities_) {
                if (other->type != EntityType::VILLAGER && other->type != EntityType::SOLDIER) continue;
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestVictimDist) {
                    bestVictimDist = dist;
                    victim = other;
                }
            }

            if (victim) {
                entity->isGathering = true;
                entity->isMoving = false; // stop and fight rather than walk past
                entity->targetPosition = victim->position;
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kCombatTickSeconds) {
                    entity->actionTimer = 0.0f;
                    victim->health -= attack;
                    pushFx(attack >= 20 ? FxType::HEAVY_HIT : FxType::HIT, victim->position.x, victim->position.y, attack);
                    char msg[160];
                    if (victim->health <= 0) {
                        idsToRemove.push_back(victim->id);
                        if (victim->type == EntityType::SOLDIER) {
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
                        entity->alertMessageSent = false;
                    } else if (!entity->alertMessageSent) {
                        // Only warn once per engagement -- same guard as the
                        // WOLF/GIANT_APE branches above.
                        entity->alertMessageSent = true;
                        std::snprintf(msg, sizeof(msg), "A %s is attacking your people -- send soldiers to fight it off!",
                                      name);
                        pushMessage(msg);
                    }
                }
            } else {
                entity->isGathering = false;
                entity->alertMessageSent = false;
                if (!entity->isMoving) {
                    entity->actionTimer += deltaTime;
                    if (entity->actionTimer >= kElephantBearThreatIntervalSeconds) {
                        entity->actionTimer = 0.0f;
                        int huntChance = isBear ? kBearHuntChancePercent : kElephantHuntChancePercent;
                        if ((rand() % 100) < huntChance) {
                            std::shared_ptr<Entity> prey;
                            float bestPreyDist = kElephantBearHuntRadius;
                            for (const auto &other : entities_) {
                                if (other->type != EntityType::VILLAGER && other->type != EntityType::SOLDIER) continue;
                                float dx = other->position.x - entity->position.x;
                                float dy = other->position.y - entity->position.y;
                                float dist = std::sqrt(dx * dx + dy * dy);
                                if (dist < bestPreyDist) {
                                    bestPreyDist = dist;
                                    prey = other;
                                }
                            }
                            if (prey) {
                                entity->targetPosition = prey->position;
                                entity->isMoving = true;
                                char msg[128];
                                std::snprintf(msg, sizeof(msg), "A %s is charging toward your people -- keep watch!",
                                              name);
                                pushMessage(msg);
                            }
                        }
                    }
                }
            }
        } else if (entity->type == EntityType::RAIDER) {
            // A raider that has just walked up to a House/Farm destroys it
            // and steals a cut of current stockpiles, then withdraws --
            // checked first so an interrupted march (soldier killed it en
            // route, or it simply arrived) is handled before picking a new
            // target. A soldier fighting this raider is handled entirely by
            // the SOLDIER branch above (its own hostile-target search now
            // includes RAIDER), so nothing extra is needed here for that.
            std::shared_ptr<Entity> buildingHere;
            float bestBuildingDist = 0.6f; // arrival tolerance -- generic movement snaps exactly onto the target tile
            for (const auto &other : entities_) {
                if ((other->type != EntityType::HOUSE && other->type != EntityType::FARM) ||
                    other->isUnderConstruction) {
                    continue;
                }
                float dx = other->position.x - entity->position.x;
                float dy = other->position.y - entity->position.y;
                float dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestBuildingDist) {
                    bestBuildingDist = dist;
                    buildingHere = other;
                }
            }

            if (buildingHere) {
                idsToRemove.push_back(entity->id); // the raid is over -- raider withdraws
                // 2026-09-09: 30-minute minimum gap before another raider/
                // monster attack can begin -- see kRaiderMonsterMinGapSeconds's
                // doc comment in GameLogic.h.
                raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;

                int stolenFood = (int) std::lround(food_ * kRaidStealFraction);
                int stolenGold = (int) std::lround(gold_ * kRaidStealFraction);
                int stolenWood = (int) std::lround(wood_ * kRaidStealFraction);
                food_ = std::max(0, food_ - stolenFood);
                gold_ = std::max(0, gold_ - stolenGold);
                wood_ = std::max(0, wood_ - stolenWood);

                const char *label = (buildingHere->type == EntityType::HOUSE) ? "House" : "Farm";
                char msg[224];
                // 2026-09-10: "building repair instead of only rebuild" --
                // a raid now damages the building (kRaidBuildingDamage,
                // reusing Entity::health) instead of destroying it outright
                // in one hit -- see kBuildingRepairGoldCost's doc comment.
                // It only actually falls if this raid finishes off a
                // building that was already damaged from a previous one.
                buildingHere->health -= kRaidBuildingDamage;
                if (buildingHere->health <= 0) {
                    idsToRemove.push_back(buildingHere->id);
                    std::snprintf(msg, sizeof(msg),
                                  "Raiders destroyed your already-damaged %s and captured much of your "
                                  "gold, wood, and food! Pull yourself together and fight back!",
                                  label);
                } else {
                    std::snprintf(msg, sizeof(msg),
                                  "Raiders damaged your %s and captured much of your gold, wood, and "
                                  "food! Tap it to repair for %d gold before it's destroyed for good.",
                                  label, kBuildingRepairGoldCost);
                }
                pushMessage(msg);
            } else if (!entity->isMoving) {
                // No target yet (just spawned, or the previous target was
                // destroyed by something else before arrival) -- march on
                // the nearest House/Farm. Reuses the same generic movement/
                // acceleration/facing code every other entity uses.
                std::shared_ptr<Entity> targetBuilding;
                float bestDist = 1.0e9f;
                for (const auto &other : entities_) {
                    if ((other->type != EntityType::HOUSE && other->type != EntityType::FARM) ||
                        other->isUnderConstruction) {
                        continue;
                    }
                    float dx = other->position.x - entity->position.x;
                    float dy = other->position.y - entity->position.y;
                    float dist = std::sqrt(dx * dx + dy * dy);
                    if (dist < bestDist) {
                        bestDist = dist;
                        targetBuilding = other;
                    }
                }
                if (targetBuilding) {
                    entity->targetPosition = targetBuilding->position;
                    entity->isMoving = true;
                } else {
                    // Nothing left worth raiding -- give up and withdraw
                    // rather than standing around forever. Also starts the
                    // 30-minute cooldown, same as every other way a raider's
                    // attack can conclude.
                    idsToRemove.push_back(entity->id);
                    raiderMonsterCooldownRemaining_ = kRaiderMonsterMinGapSeconds;
                }
            }
        } else if (entity->type == EntityType::RABBIT) {
            // Passive wildlife like SHEEP, but deliberately harder to pin
            // down: every kRabbitWanderIntervalSeconds it picks a new random
            // spot nearby and scurries there (reusing the same generic
            // movement code every other entity uses), so a soldier sent
            // after one may need to give chase instead of finding it
            // waiting in place. actionTimer is otherwise unused by rabbits
            // (they never fight), so it's reused here as the wander
            // cooldown. Hunting itself is still resolved by the SOLDIER
            // branch above once one gets close enough, on its own shorter
            // timer/smaller reward (see kRabbitHuntSeconds/kRabbitHuntFoodYield).
            entity->isGathering = false;
            if (!entity->isMoving) {
                entity->actionTimer += deltaTime;
                if (entity->actionTimer >= kRabbitWanderIntervalSeconds) {
                    entity->actionTimer = 0.0f;
                    float angle = ((float) (rand() % 360)) * 3.14159265f / 180.0f;
                    float wanderDist = kRabbitWanderMinDist +
                            ((float) (rand() % 100) / 100.0f) *
                                    (kRabbitWanderMaxDist - kRabbitWanderMinDist);
                    entity->targetPosition.x = entity->position.x + std::cos(angle) * wanderDist;
                    entity->targetPosition.y = entity->position.y + std::sin(angle) * wanderDist;
                    entity->isMoving = true;
                }
            }
        } else {
            entity->isGathering = false;
        }
    }

    if (!idsToRemove.empty()) {
        entities_.erase(
                std::remove_if(entities_.begin(), entities_.end(),
                                [&](const std::shared_ptr<Entity> &e) {
                                    return std::find(idsToRemove.begin(), idsToRemove.end(), e->id) !=
                                           idsToRemove.end();
                                }),
                entities_.end());
    }

    for (int r : pendingRegionClaims_) claimRegion(r); // 2026-11-28: emirates
    pendingRegionClaims_.clear();
    updateRegions();

    resolveUnitSeparation();
    // UAE map: undo any overlap push that shoved a unit off the land.
    for (auto &e : entities_) {
        if (isWalkableTile((int) std::lround(e->position.x), (int) std::lround(e->position.y))) {
            e->lastLandPosition = e->position;
            e->hasLastLand = true;
        } else if (e->hasLastLand) {
            e->position = e->lastLandPosition;
        }
    }
    updateGoalProgress();
    updateFoodAlert(deltaTime);
}

void GameLogic::resolveUnitSeparation() {
    // O(unitCount^2) per frame -- trivial at this project's scale (at most
    // kMaxSoldiers=20 soldiers + kMaxVillagers=30 villagers), and simplest
    // to reason about. Every pair of VILLAGER/SOLDIER units closer together
    // than their combined getFootprintRadius() gets pushed apart
    // symmetrically along the line between them, same idea as the classic
    // "separation" boid rule. This runs after movement/combat have already
    // set this frame's positions, and after idsToRemove's erase, so it
    // never touches a unit that died this frame.
    for (size_t i = 0; i < entities_.size(); ++i) {
        auto &a = entities_[i];
        if (a->type != EntityType::SOLDIER && a->type != EntityType::VILLAGER) continue;
        for (size_t j = i + 1; j < entities_.size(); ++j) {
            auto &b = entities_[j];
            if (b->type != EntityType::SOLDIER && b->type != EntityType::VILLAGER) continue;

            float minDist = getFootprintRadius(a->type) + getFootprintRadius(b->type) +
                             kUnitUnitOverlapMargin;
            float dx = b->position.x - a->position.x;
            float dy = b->position.y - a->position.y;
            float distSq = dx * dx + dy * dy;
            if (distSq >= minDist * minDist) continue;

            // 2026-09-09: per the user's report of soldiers/peasants
            // "bumping into each other" -- this pass used to push BOTH
            // units apart unconditionally, every frame, regardless of
            // whether either was actually doing anything. Two units with no
            // task assigned (not moving, not gathering/fighting -- e.g. a
            // cluster left idle near the palace after Summon, or after
            // finishing a job) that happened to end up overlapping would
            // fight the same half-a-push-each correction forever, reading
            // as a constant jitter. A genuinely idle unit's own position
            // now only moves if there's a non-idle unit actively pushing
            // through it; two idle units are simply left overlapping rather
            // than shoved apart every frame, and one idle + one active unit
            // gets a full (not split) push so the active one still can't
            // clip through it while the idle one stays put -- "stay idle if
            // there is no task assigned", per the user's request.
            bool aIdle = !a->isMoving && !a->isGathering;
            bool bIdle = !b->isMoving && !b->isGathering;
            if (aIdle && bIdle) continue;

            if (distSq < 0.0001f) {
                // Exactly (or almost exactly) stacked -- e.g. two units
                // hired/summoned onto the identical tile -- there's no
                // meaningful direction to push along, so just nudge them
                // apart along a fixed axis instead of dividing by ~zero.
                if (aIdle) {
                    b->position.x += minDist * 0.5f;
                } else if (bIdle) {
                    a->position.x -= minDist * 0.5f;
                } else {
                    a->position.x -= minDist * 0.25f;
                    b->position.x += minDist * 0.25f;
                }
                continue;
            }

            float dist = std::sqrt(distSq);
            float nx = dx / dist;
            float ny = dy / dist;
            if (aIdle) {
                // Only b is active -- push it the full remaining distance
                // rather than splitting, since a isn't going to move to
                // meet it halfway.
                float push = minDist - dist;
                b->position.x += nx * push;
                b->position.y += ny * push;
            } else if (bIdle) {
                float push = minDist - dist;
                a->position.x -= nx * push;
                a->position.y -= ny * push;
            } else {
                float pushEach = (minDist - dist) * 0.5f;
                a->position.x -= nx * pushEach;
                a->position.y -= ny * pushEach;
                b->position.x += nx * pushEach;
                b->position.y += ny * pushEach;
            }
        }
    }

    // Unit vs. static building: buildings never move, so simply push the
    // unit fully out along the line from the building's center through the
    // unit's current position, instead of splitting the correction as
    // above. Kept as a second, separate pass (rather than folding buildings
    // into the loop above) since it's a different shape of problem -- one
    // side is immovable -- and this keeps both loops easy to follow.
    for (auto &entity : entities_) {
        if (entity->type != EntityType::SOLDIER && entity->type != EntityType::VILLAGER) continue;
        float unitRadius = getFootprintRadius(entity->type);
        for (const auto &other : entities_) {
            if (other->type != EntityType::TOWN_CENTER && other->type != EntityType::HOUSE &&
                other->type != EntityType::FARM && other->type != EntityType::MONUMENT) {
                continue;
            }
            float minDist = unitRadius + getFootprintRadius(other->type) + kUnitBuildingOverlapMargin;
            float dx = entity->position.x - other->position.x;
            float dy = entity->position.y - other->position.y;
            float dist = std::sqrt(dx * dx + dy * dy);
            if (dist >= minDist) continue;

            if (dist > 0.0001f) {
                float push = minDist - dist;
                entity->position.x += (dx / dist) * push;
                entity->position.y += (dy / dist) * push;
            } else {
                // Degenerate case (unit sitting exactly on the building's
                // center) -- nudge it off along a fixed axis rather than
                // dividing by zero.
                entity->position.x += minDist;
            }
        }
    }
}

std::shared_ptr<Entity> GameLogic::findBlockingBuilding(EntityType movingType, float proposedX, float proposedY,
                                                          float targetX, float targetY) const {
    float unitRadius = getFootprintRadius(movingType);
    std::shared_ptr<Entity> nearest;
    float nearestDistSq = 0.0f;
    for (const auto &other : entities_) {
        if (other->type != EntityType::TOWN_CENTER && other->type != EntityType::HOUSE &&
            other->type != EntityType::FARM && other->type != EntityType::MONUMENT) {
            continue;
        }

        // This building IS where the move is actually headed (e.g. a
        // soldier retreating to heal at the palace, or a job that
        // legitimately ends at a building) -- never block reaching it.
        float tdx = other->position.x - targetX;
        float tdy = other->position.y - targetY;
        if (tdx * tdx + tdy * tdy < 0.0225f) continue; // within 0.15 tiles of the target

        float minDist = unitRadius + getFootprintRadius(other->type) + kUnitBuildingOverlapMargin;
        float dx = proposedX - other->position.x;
        float dy = proposedY - other->position.y;
        float distSq = dx * dx + dy * dy;
        if (distSq < minDist * minDist && (!nearest || distSq < nearestDistSq)) {
            nearest = other;
            nearestDistSq = distSq;
        }
    }
    return nearest;
}

std::shared_ptr<Entity> GameLogic::findBlockingUnit(const std::shared_ptr<Entity> &self, float proposedX,
                                                      float proposedY) const {
    float unitRadius = getFootprintRadius(self->type);
    std::shared_ptr<Entity> nearest;
    float nearestDistSq = 0.0f;
    for (const auto &other : entities_) {
        if (other->id == self->id) continue;
        if (other->type != EntityType::SOLDIER && other->type != EntityType::VILLAGER) continue;

        // Same clearance formula resolveUnitSeparation()'s unit-unit pass
        // enforces after the fact -- steering around it here means that
        // pass should rarely even need to fire for a unit that's actually
        // making progress toward a real target.
        float minDist = unitRadius + getFootprintRadius(other->type) + kUnitUnitOverlapMargin;
        float dx = proposedX - other->position.x;
        float dy = proposedY - other->position.y;
        float distSq = dx * dx + dy * dy;
        if (distSq < minDist * minDist && (!nearest || distSq < nearestDistSq)) {
            nearest = other;
            nearestDistSq = distSq;
        }
    }
    return nearest;
}

Vector2f GameLogic::steerAroundBuilding(const Entity &entity, const Entity &blocker,
                                         float targetX, float targetY) const {
    float awayX = entity.position.x - blocker.position.x;
    float awayY = entity.position.y - blocker.position.y;
    float awayLen = std::sqrt(awayX * awayX + awayY * awayY);
    if (awayLen < 0.0001f) {
        // Degenerate: unit sitting almost exactly on the building's center
        // (shouldn't normally happen -- resolveUnitSeparation() keeps units
        // clear of buildings -- but fall back to an arbitrary side rather
        // than dividing by zero).
        awayX = 1.0f;
        awayY = 0.0f;
        awayLen = 1.0f;
    }
    awayX /= awayLen;
    awayY /= awayLen;

    // Two tangent directions around the building's circle (perpendicular to
    // the away vector); pick whichever one still points roughly toward the
    // real target, so the unit detours the shorter way around instead of
    // the long way.
    float toTargetX = targetX - entity.position.x;
    float toTargetY = targetY - entity.position.y;
    float toTargetLen = std::sqrt(toTargetX * toTargetX + toTargetY * toTargetY);
    if (toTargetLen > 0.0001f) {
        toTargetX /= toTargetLen;
        toTargetY /= toTargetLen;
    }

    float perp1X = -awayY, perp1Y = awayX;
    float perp2X = awayY, perp2Y = -awayX;
    float score1 = perp1X * toTargetX + perp1Y * toTargetY;
    float score2 = perp2X * toTargetX + perp2Y * toTargetY;
    float perpX = (score1 >= score2) ? perp1X : perp2X;
    float perpY = (score1 >= score2) ? perp1Y : perp2Y;

    // Blend the tangent direction with a bit of outward push so the unit
    // actually gains clearance from the building's edge as it circles
    // around, rather than skimming exactly along the boundary (which would
    // just re-trigger findBlockingBuilding() next frame and stall).
    float steerX = perpX * 0.7f + awayX * 0.6f;
    float steerY = perpY * 0.7f + awayY * 0.6f;
    float steerLen = std::sqrt(steerX * steerX + steerY * steerY);
    if (steerLen < 0.0001f) return {awayX, awayY};
    return {steerX / steerLen, steerY / steerLen};
}

Vector2f GameLogic::computeSoldierEngagePosition(const Entity &soldier, float targetX, float targetY) const {
    if (soldier.soldierType != SoldierType::FOOT && soldier.soldierType != SoldierType::ARCHER) {
        // CAVALIER/KING_KONG -- melee, close all the way in as before.
        return {targetX, targetY};
    }

    float dx = soldier.position.x - targetX;
    float dy = soldier.position.y - targetY;
    float dist = std::sqrt(dx * dx + dy * dy);

    // 2026-09-10 bugfix: the first version of this function pointed every
    // ranged soldier straight at the target from its OWN current position,
    // with no awareness of any other soldier doing the same thing at the
    // same moment. Two (or more) FOOT/ARCHER soldiers ordered onto the same
    // target from roughly the same starting spot -- e.g. a squad teamwork
    // just sent off together, or one arrangeIdleSoldiersIfClustered() had
    // tidied into a grid a moment earlier -- computed nearly identical
    // standoff points and walked to the same tile, which read as exactly
    // the "bumping into each other" overlap this whole feature was meant to
    // fix, just relocated to the standoff point instead of the target
    // itself. Now each soldier counts how many OTHER ranged allies are
    // already engaging (en route to, or already fighting) this same
    // target, and takes the next slot around it instead -- a lone attacker
    // still approaches from its own natural direction (slot 0), and each
    // later arrival rotates kSlotAngleStep further around the target,
    // fanning a whole squad out into a ring instead of stacking them.
    int slot = 0;
    constexpr float kEngagedSearchRadiusSq = (kRangedEngageDistance + 1.0f) * (kRangedEngageDistance + 1.0f);
    for (const auto &ally : entities_) {
        if (ally.get() == &soldier) continue;
        if (ally->type != EntityType::SOLDIER) continue;
        if (ally->soldierType != SoldierType::FOOT && ally->soldierType != SoldierType::ARCHER) continue;
        if (!ally->isMoving && !ally->isGathering) continue;
        float adx = ally->targetPosition.x - targetX;
        float ady = ally->targetPosition.y - targetY;
        if (adx * adx + ady * ady < kEngagedSearchRadiusSq) slot++;
    }

    float baseAngle;
    if (dist < 0.0001f) {
        // Degenerate: soldier is exactly on the target's position already
        // (e.g. it was mid-melee-combat when upgraded into a ranged type) --
        // pick an arbitrary base direction rather than dividing by zero.
        baseAngle = 0.0f;
    } else {
        baseAngle = std::atan2(dy, dx);
    }
    constexpr float kSlotAngleStep = 0.9f; // radians (~51 degrees) between squadmates sharing a target
    float angle = baseAngle + (float) slot * kSlotAngleStep;

    // min(dist, kRangedEngageDistance) does double duty here: if the
    // soldier is already closer than the standoff distance, this collapses
    // to `dist`, so a soldier that's already comfortably close doesn't get
    // pulled outward just because its slot rotated -- it only ever rotates
    // around the target at whatever distance it already keeps, never
    // stepping closer than that.
    float engageDist = (dist < 0.0001f) ? kRangedEngageDistance : std::min(dist, kRangedEngageDistance);
    return {targetX + std::cos(angle) * engageDist, targetY + std::sin(angle) * engageDist};
}

void GameLogic::updateFoodAlert(float deltaTime) {
    foodAlertTimer_ += deltaTime;
    if (foodAlertTimer_ < kFoodAlertIntervalSeconds) return;
    foodAlertTimer_ = 0.0f;

    int mouths = 0;
    for (const auto &entity : entities_) {
        if (entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER) {
            mouths++;
        }
    }
    if (mouths == 0) return;

    if (food_ < mouths * kFoodPerMouth) {
        pendingFoodAlert_ = true;
    }
}

bool GameLogic::consumeFoodAlertPending() {
    bool pending = pendingFoodAlert_;
    pendingFoodAlert_ = false;
    return pending;
}

bool GameLogic::consumeBuildSoundPending() {
    bool pending = buildSoundPending_;
    buildSoundPending_ = false;
    return pending;
}

bool GameLogic::consumeLevelUpSoundPending() {
    bool pending = levelUpSoundPending_;
    levelUpSoundPending_ = false;
    return pending;
}

bool GameLogic::consumeAchievementSoundPending() {
    bool pending = achievementSoundPending_;
    achievementSoundPending_ = false;
    return pending;
}

bool GameLogic::isAnyoneChoppingWood() const {
    for (const auto &e : entities_) {
        if (e->isGathering && e->gatheringType == TileType::WOOD) {
            return true;
        }
    }
    return false;
}

void GameLogic::selectEntity(float x, float y) {
    for (auto& entity : entities_) {
        float dx = entity->position.x - x;
        float dy = entity->position.y - y;
        float dist = std::sqrt(dx * dx + dy * dy);
        entity->isSelected = (dist < 0.5f);
    }
}

void GameLogic::issueCommand(float x, float y) {
    for (auto& entity : entities_) {
        // Buildings (House, Farm, Town Center) can now be selected too --
        // just for the renderer's name-label feedback -- but they still
        // aren't movable, so only villagers/soldiers actually respond to a
        // "go here" order.
        if (!entity->isSelected) continue;
        if (entity->type != EntityType::VILLAGER && entity->type != EntityType::SOLDIER) continue;
        entity->targetPosition = {x, y};
        entity->isMoving = true;
        // A direct "go here" order pulls this unit out of teamwork's
        // auto-work for as long as teamwork stays engaged -- see
        // Entity::teamworkDisengaged and setTeamworkEnabled().
        entity->teamworkDisengaged = true;
        entity->retreatingToHeal = false; // a direct order overrides an in-progress heal retreat
    }
}

bool GameLogic::hasSelection() const {
    for (const auto& entity : entities_) {
        if (entity->isSelected) return true;
    }
    return false;
}

std::shared_ptr<Entity> GameLogic::getSelectedEntity() const {
    for (const auto& entity : entities_) {
        if (entity->isSelected) return entity;
    }
    return nullptr;
}

void GameLogic::handleTap(float x, float y) {
    // Find the closest entity within selection range, if any.
    std::shared_ptr<Entity> hitEntity;
    float bestDist = 0.5f;
    for (auto& entity : entities_) {
        float dx = entity->position.x - x;
        float dy = entity->position.y - y;
        float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < bestDist) {
            bestDist = dist;
            hitEntity = entity;
        }
    }

    if (hitEntity && hitEntity->type == EntityType::FARM) {
        // 2026-09-10: a damaged farm (see kRaidBuildingDamage's doc comment)
        // repairs on tap instead of cycling its crop -- repairing needs to
        // take priority, since the crop cycle below is a purely cosmetic
        // "which crop is planted" choice that can wait until the farm is
        // actually fixed. Only reachable once it's damaged, so a healthy
        // farm's tap behavior is completely unchanged.
        if (!hitEntity->isUnderConstruction && hitEntity->health < kBuildingMaxHealth) {
            if (!tryRepairBuilding(hitEntity)) {
                char msg[96];
                std::snprintf(msg, sizeof(msg),
                              "Not enough gold to repair -- need %d.", kBuildingRepairGoldCost);
                pushMessage(msg, false);
            }
            for (auto& entity : entities_) {
                entity->isSelected = (entity == hitEntity);
            }
            return;
        }

        // Tapping a finished farm cycles which crop it's growing; tapping one
        // still under construction does nothing yet. Either way, the farm
        // also becomes the sole selection (so the renderer can name it) --
        // farms aren't movable, but they are still worth "selecting" for the
        // label/title feedback.
        if (!hitEntity->isUnderConstruction) {
            switch (hitEntity->plantedCrop) {
                case CropType::NONE: hitEntity->plantedCrop = CropType::WHEAT; break;
                case CropType::WHEAT: hitEntity->plantedCrop = CropType::CORN; break;
                case CropType::CORN: hitEntity->plantedCrop = CropType::PUMPKIN; break;
                case CropType::PUMPKIN: hitEntity->plantedCrop = CropType::WHEAT; break;
            }
            hitEntity->farmGrowTimer = 0.0f;
        }
        for (auto& entity : entities_) {
            entity->isSelected = (entity == hitEntity);
        }
        return;
    }

    if (hitEntity && hitEntity->type == EntityType::HOUSE &&
        !hitEntity->isUnderConstruction && hitEntity->health < kBuildingMaxHealth) {
        // 2026-09-10: same repair-on-tap as the FARM branch above, but a
        // House has no dedicated tap branch of its own to fold into (a
        // healthy House just falls through to the generic "select whatever
        // was tapped" case at the very end of this function) -- so this is
        // its own small branch, only reachable while damaged.
        if (!tryRepairBuilding(hitEntity)) {
            char msg[96];
            std::snprintf(msg, sizeof(msg),
                          "Not enough gold to repair -- need %d.", kBuildingRepairGoldCost);
            pushMessage(msg, false);
        }
        for (auto& entity : entities_) {
            entity->isSelected = (entity == hitEntity);
        }
        return;
    }

    if (hitEntity && hitEntity->type == EntityType::TOWN_CENTER) {
        // The town center (palace) isn't movable, but it's selectable now --
        // same as House/Farm, purely so the renderer can show its "Palace"
        // name-label Toast.
        for (auto& entity : entities_) {
            entity->isSelected = (entity == hitEntity);
        }
        return;
    }

    if (hitEntity && (hitEntity->type == EntityType::ENEMY_CAMP ||
                       hitEntity->type == EntityType::RAIDER ||
                       hitEntity->type == EntityType::GIANT_APE ||
                       hitEntity->type == EntityType::ELEPHANT ||
                       hitEntity->type == EntityType::BEAR)) {
        // Camps, raiders, the giant ape, and the elephant/bear stay attack-target-only (no
        // info popup makes sense for them, and there's no sense selecting a
        // hostile that isn't yours) -- tapping one only matters if a soldier
        // is currently selected, in which case it's sent to its *current*
        // position right now. update() resolves the actual combat
        // automatically once the soldier arrives -- camps never move so
        // this is exact, while a raider can wander off before the soldier
        // gets there (its own hostile-target search will still pick it back
        // up once close enough). Tapping one with no soldier selected is a
        // no-op.
        for (auto& entity : entities_) {
            if (!entity->isSelected || entity->type != EntityType::SOLDIER) continue;
            // 2026-09-10: FOOT/ARCHER stop a short distance short of the
            // target instead of walking onto its exact tile, per the user's
            // request -- see computeSoldierEngagePosition()'s doc comment.
            entity->targetPosition = computeSoldierEngagePosition(
                    *entity, hitEntity->position.x, hitEntity->position.y);
            entity->isMoving = true;
            entity->jobQueue.clear();
            entity->teamworkDisengaged = true;
            entity->retreatingToHeal = false; // a direct attack order overrides an in-progress heal retreat
        }
        return;
    }

    if (hitEntity && (hitEntity->type == EntityType::WOLF || hitEntity->type == EntityType::SHEEP ||
                       hitEntity->type == EntityType::RABBIT)) {
        // Wolves, sheep, and rabbits are selectable now too (for the
        // name-label Toast), but they're also valid soldier attack/hunt
        // targets -- so if a soldier is currently selected, tapping one
        // still sends that soldier there (same as the camp/raider/ape case
        // above) *instead* of stealing the selection away. Only when no
        // selected soldier responds to this tap does the wolf/sheep/rabbit
        // itself become the new selection, mirroring how tapping a
        // villager/soldier/house always does below.
        bool sentSoldier = false;
        for (auto& entity : entities_) {
            if (!entity->isSelected || entity->type != EntityType::SOLDIER) continue;
            // 2026-09-10: see the identical comment in the camp/raider/ape
            // block just above.
            entity->targetPosition = computeSoldierEngagePosition(
                    *entity, hitEntity->position.x, hitEntity->position.y);
            entity->isMoving = true;
            entity->jobQueue.clear();
            entity->teamworkDisengaged = true;
            entity->retreatingToHeal = false; // a direct attack order overrides an in-progress heal retreat
            sentSoldier = true;
        }
        if (!sentSoldier) {
            for (auto& entity : entities_) {
                entity->isSelected = (entity == hitEntity);
            }
        }
        return;
    }

    if (hitEntity && hitEntity->type == EntityType::CHICKEN) {
        // Chickens are selectable (for the name-label Toast) like every
        // other wildlife type, but they're a VILLAGER's target, not a
        // soldier's -- see the CHICKEN branch in update() for the actual
        // catch. Mirrors the WOLF/SHEEP/RABBIT block above, just aimed at
        // whichever villager (not soldier) is currently selected.
        bool sentVillager = false;
        for (auto& entity : entities_) {
            if (!entity->isSelected || entity->type != EntityType::VILLAGER) continue;
            entity->targetPosition = hitEntity->position;
            entity->isMoving = true;
            entity->jobQueue.clear();
            sentVillager = true;
        }
        if (!sentVillager) {
            for (auto& entity : entities_) {
                entity->isSelected = (entity == hitEntity);
            }
        }
        return;
    }

    if (hitEntity && hitEntity->type == EntityType::ROCK) {
        // Rocks are pure map clutter -- "just for fun", per the request. If
        // a villager or soldier is currently selected, tapping a rock
        // instantly clears it (no gathering animation/timer, this is meant
        // to be a quick, minor thing) and hands over a small token wood
        // reward. With nothing selected, the rock just becomes the
        // selection instead, mirroring the wolf/sheep pattern above, so the
        // renderer can show its "Rock" name-label Toast.
        bool clearedByUnit = false;
        for (auto& entity : entities_) {
            if (!entity->isSelected) continue;
            if (entity->type != EntityType::VILLAGER && entity->type != EntityType::SOLDIER) continue;
            clearedByUnit = true;
            break;
        }
        if (clearedByUnit) {
            wood_ += kRockClearWoodYield;
            entities_.erase(std::remove(entities_.begin(), entities_.end(), hitEntity), entities_.end());
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Rock cleared! +%d wood.", kRockClearWoodYield);
            pushMessage(msg, false);
        } else {
            for (auto& entity : entities_) {
                entity->isSelected = (entity == hitEntity);
            }
        }
        return;
    }

    if (hitEntity && hitEntity->type == EntityType::MERCHANT) {
        // 2026-09-10: a random small event, per the user's request for
        // "simpler things to make the game more interesting" -- a wandering
        // merchant appears on the map every so often (see
        // trySpawnMerchant()) and just sits there. A tap collects it
        // instantly, no unit selection needed (unlike the Rock's "needs a
        // villager/soldier selected" gate above) -- it's a gift, not a
        // resource to work for. One of a small random spread of
        // wood/gold/food is granted, then the merchant vanishes.
        int roll = rand() % 3;
        char msg[112];
        if (roll == 0) {
            int amount = kMerchantGiftMinAmount +
                         (rand() % (kMerchantGiftMaxAmount - kMerchantGiftMinAmount + 1));
            wood_ += amount;
            std::snprintf(msg, sizeof(msg), "A traveling merchant left a gift of %d wood!", amount);
        } else if (roll == 1) {
            int amount = kMerchantGiftMinAmount +
                         (rand() % (kMerchantGiftMaxAmount - kMerchantGiftMinAmount + 1));
            gold_ += amount;
            std::snprintf(msg, sizeof(msg), "A traveling merchant left a gift of %d gold!", amount);
        } else {
            int amount = kMerchantGiftMinAmount +
                         (rand() % (kMerchantGiftMaxAmount - kMerchantGiftMinAmount + 1));
            food_ += amount;
            std::snprintf(msg, sizeof(msg), "A traveling merchant left a gift of %d food!", amount);
        }
        entities_.erase(std::remove(entities_.begin(), entities_.end(), hitEntity), entities_.end());
        pushMessage(msg);
        return;
    }

    if (hitEntity) {
        // Tapped directly on a villager, soldier, or house: make it the sole
        // selection. Houses aren't movable, but selecting one still drives
        // the renderer's "House" name label.
        for (auto& entity : entities_) {
            entity->isSelected = (entity == hitEntity);
        }
        return;
    }

    int tx = (int) std::lround(x);
    int ty = (int) std::lround(y);
    TileType tappedType = getTileType(tx, ty);

    if (!hasSelection()) {
        // Tapped empty ground with nothing selected: normally a no-op, but
        // if it landed on a tree or gold-mine tile, name it via the same
        // Toast channel as unit selection -- lets the player identify map
        // features ("allow selecting trees ... going mines") without
        // requiring a villager to be selected first.
        if (tappedType == TileType::WOOD) {
            pushMessage("Tree", false);
        } else if (tappedType == TileType::GOLD) {
            pushMessage("Gold Mine", false);
        }
        return;
    }

    if (tappedType == TileType::WOOD || tappedType == TileType::GOLD) {
        // Tapped a tree/gold tile with a villager selected: if it's free
        // right now, send it there immediately; if it's already busy
        // (moving or gathering somewhere else), queue this tile as the next
        // job instead of interrupting it -- up to that villager's queue
        // capacity (see getMaxQueueForLevel).
        for (auto& entity : entities_) {
            if (!entity->isSelected || entity->type != EntityType::VILLAGER) continue;
            bool busy = entity->isMoving || entity->isGathering;
            if (!busy) {
                entity->targetPosition = {x, y};
                entity->isMoving = true;
            } else if ((int) entity->jobQueue.size() < getMaxQueueForLevel(entity->level)) {
                entity->jobQueue.push_back({x, y});
            }
            // Queue full: silently drop this tap rather than interrupting
            // work already queued.
            entity->teamworkDisengaged = true;
        }
        return;
    }

    // Tapped empty/other ground with a selection active: move there right
    // away and drop anything still queued, since this is an explicit
    // "stop and go here" order.
    for (auto& entity : entities_) {
        if (!entity->isSelected) continue;
        entity->jobQueue.clear();
    }
    issueCommand(x, y);
}

int GameLogic::selectAllVillagers() {
    int count = 0;
    for (auto& entity : entities_) {
        bool match = (entity->type == EntityType::VILLAGER);
        entity->isSelected = match;
        if (match) count++;
    }
    arrangeSelectedInGrid(EntityType::VILLAGER, kGridFormationSpacingVillager);
    return count;
}

int GameLogic::selectAllSoldiers() {
    int count = 0;
    for (auto& entity : entities_) {
        bool match = (entity->type == EntityType::SOLDIER);
        entity->isSelected = match;
        if (match) count++;
    }
    arrangeSelectedInGrid(EntityType::SOLDIER, kGridFormationSpacingSoldier);
    return count;
}

void GameLogic::arrangeSelectedInGrid(EntityType type, float cellSize) {
    std::vector<std::shared_ptr<Entity>> group;
    for (auto &entity : entities_) {
        if (entity->type != type || !entity->isSelected) continue;
        group.push_back(entity);
    }
    arrangeGroupInGrid(group, cellSize);
}

// 2026-09-10: a moving unit's own movement code (update()'s isMoving block)
// already stops it dead 0.08f short of an exact target (see that block's
// `distance < 0.08f` arrival check) -- this needs to be a bit more forgiving
// than that so a soldier that arrived at its slot a frame or two ago (and
// has since drifted a hair via resolveUnitSeparation()) still reads as
// "already there" instead of being re-issued the identical move order every
// time arrangeIdleSoldiersIfClustered() ticks.
constexpr float kGridAlreadySettledTolerance = 0.12f;

void GameLogic::arrangeGroupInGrid(const std::vector<std::shared_ptr<Entity>> &group, float cellSize) {
    if (group.size() < 2) return; // nothing to arrange -- 0 or 1 unit can't overlap itself

    float sumX = 0.0f, sumY = 0.0f;
    for (auto &entity : group) {
        sumX += entity->position.x;
        sumY += entity->position.y;
    }
    float centerX = sumX / (float) group.size();
    float centerY = sumY / (float) group.size();

    int cols = (int) std::ceil(std::sqrt((float) group.size()));
    int rows = (int) std::ceil((float) group.size() / (float) cols);

    for (size_t i = 0; i < group.size(); ++i) {
        int col = (int) (i % (size_t) cols);
        int row = (int) (i / (size_t) cols);
        float offsetX = ((float) col - (float) (cols - 1) / 2.0f) * cellSize;
        float offsetY = ((float) row - (float) (rows - 1) / 2.0f) * cellSize;
        float slotX = centerX + offsetX;
        float slotY = centerY + offsetY;

        auto &entity = group[i];

        float dx = entity->position.x - slotX;
        float dy = entity->position.y - slotY;
        if (dx * dx + dy * dy < kGridAlreadySettledTolerance * kGridAlreadySettledTolerance) {
            // Already sitting in (or very near) its slot -- don't reissue
            // the same move order every time this runs, see
            // kGridAlreadySettledTolerance's doc comment above.
            continue;
        }

        entity->targetPosition = {slotX, slotY};
        entity->isMoving = true;
        entity->jobQueue.clear();
        // Same override as any other direct player order (see the WOLF/
        // SHEEP/CAMP tap-to-attack handlers in handleTap()) -- a soldier
        // mid-retreat-to-heal gets redirected into formation instead of
        // silently keeping its old heal destination underneath the new one.
        entity->retreatingToHeal = false;
    }
}

// 2026-09-10: how close two idle soldiers need to already be to count as
// "standing together" for arrangeIdleSoldiersIfClustered()'s clustering --
// generous enough to catch a loose knot of soldiers left idle near the
// palace after Summon/training, but tight enough that soldiers idling far
// apart (e.g. one left on guard at a captured camp) are never lumped into
// the same formation.
constexpr float kIdleSoldierClusterRadius = kGridFormationSpacingSoldier * 2.5f;

void GameLogic::arrangeIdleSoldiersIfClustered() {
    std::vector<std::shared_ptr<Entity>> idleSoldiers;
    for (auto &entity : entities_) {
        if (entity->type == EntityType::SOLDIER && !entity->isMoving && !entity->isGathering &&
            entity->jobQueue.empty() && !entity->retreatingToHeal) {
            idleSoldiers.push_back(entity);
        }
    }
    if (idleSoldiers.size() < 2) return;

    // Simple radius-based flood-fill clustering: grow each cluster by
    // repeatedly absorbing any not-yet-clustered idle soldier within
    // kIdleSoldierClusterRadius of an existing cluster member, so a chain of
    // soldiers close enough to their neighbors (even if not all mutually in
    // range) still ends up in one cluster together.
    std::vector<bool> clustered(idleSoldiers.size(), false);
    for (size_t start = 0; start < idleSoldiers.size(); ++start) {
        if (clustered[start]) continue;
        std::vector<size_t> clusterIdx = {start};
        clustered[start] = true;

        bool grew = true;
        while (grew) {
            grew = false;
            for (size_t i = 0; i < idleSoldiers.size(); ++i) {
                if (clustered[i]) continue;
                for (size_t member : clusterIdx) {
                    float dx = idleSoldiers[i]->position.x - idleSoldiers[member]->position.x;
                    float dy = idleSoldiers[i]->position.y - idleSoldiers[member]->position.y;
                    if (dx * dx + dy * dy <= kIdleSoldierClusterRadius * kIdleSoldierClusterRadius) {
                        clusterIdx.push_back(i);
                        clustered[i] = true;
                        grew = true;
                        break;
                    }
                }
            }
        }

        if (clusterIdx.size() < 2) continue; // a lone idle soldier has nothing to arrange against

        std::vector<std::shared_ptr<Entity>> group;
        group.reserve(clusterIdx.size());
        for (size_t idx : clusterIdx) group.push_back(idleSoldiers[idx]);
        arrangeGroupInGrid(group, kGridFormationSpacingSoldier);
    }
}

int GameLogic::selectInRect(float minX, float minY, float maxX, float maxY) {
    int count = 0;
    for (auto& entity : entities_) {
        bool match = (entity->type == EntityType::VILLAGER || entity->type == EntityType::SOLDIER) &&
                     entity->position.x >= minX && entity->position.x <= maxX &&
                     entity->position.y >= minY && entity->position.y <= maxY;
        entity->isSelected = match;
        if (match) count++;
    }
    return count;
}
