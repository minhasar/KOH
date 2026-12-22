"""Applies the UAE-map changes to GameLogic.h/.cpp (CRLF preserved). Usage: patch_gamelogic.py <dir>"""
import sys, os

d = sys.argv[1]

def load(name):
    raw = open(os.path.join(d, name), newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)

def save(name, text, crlf):
    if crlf:
        text = text.replace('\n', '\r\n')
    open(os.path.join(d, name), 'w', newline='').write(text)

def sub(text, old, new, count=1):
    n = text.count(old)
    if n != count:
        raise SystemExit(f'expected {count} match(es), found {n}:\n{old[:200]}')
    return text.replace(old, new)

# ------------------------------------------------------------------ GameLogic.h
h, hcrlf = load('GameLogic.h')

h = sub(h, 'struct Vector2f {\n    float x, y;\n};\n',
'''struct Vector2f {
    float x, y;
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
''')

h = sub(h, '    Entity(int id, EntityType type, float x, float y)',
'''    // 2026-11-28 (UAE map): terrain-aware routing. When the straight line to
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

    Entity(int id, EntityType type, float x, float y)''')

h = sub(h, '    TileType getTileType(int x, int y) const;',
'''    TileType getTileType(int x, int y) const;
    // UAE map (2026-11-28). Tiles outside the map are SEA.
    TerrainType getTerrain(int x, int y) const;
    bool isWalkableTile(int x, int y) const;
    bool isBuildableTerrain(int x, int y) const;
    // Connected land area id (islands without a bridge differ); -1 = water/off-map.
    int getLandComponent(int x, int y) const;''')

h = sub(h, '    bool isTileCoveredByBuilding(int tx, int ty) const;',
'''    bool isTileCoveredByBuilding(int tx, int ty) const;
    bool isLineWalkable(float ax, float ay, float bx, float by) const;
    bool planRoute(Vector2f from, Vector2f to, std::vector<Vector2f> &outRoute) const;
    void updateRouteFor(Entity &e);
    void moveRespectingTerrain(Entity &e, float stepX, float stepY);
    void relocateEntitiesOntoLand();
    bool mapIndexFor(int x, int y, int &outIndex) const;''')

# ------------------------------------------------------------------ GameLogic.cpp
c, ccrlf = load('GameLogic.cpp')

c = sub(c, '#include "GameLogic.h"\n', '#include "GameLogic.h"\n#include "UaeMapData.h"\n#include <queue>\n\nnamespace {\nunsigned int tileHash(int x, int y); // UAE map, defined below\n}\n')

# --- map decoding + terrain queries, placed before getTileType()
c = sub(c, 'TileType GameLogic::getTileType(int x, int y) const {',
'''// ---- UAE map (2026-11-28) ----------------------------------------------------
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
                          e->type == EntityType::ENEMY_CAMP;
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

TileType GameLogic::getTileType(int x, int y) const {''')

# --- resources follow the terrain (deterministic), replacing the old uniform random roll
c = sub(c, '''    Tile tile;
    int roll = rand() % 100;
    if (roll < kGoldChancePercent) {
        tile.type = TileType::GOLD;
        tile.charges = kGoldCharges;
    } else if (roll < kGoldChancePercent + kWoodChancePercent) {
        tile.type = TileType::WOOD;
        tile.charges = kWoodCharges;
    } else {
        tile.type = TileType::GRASS;
        tile.charges = 0;
    }''',
'''    Tile tile;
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
    }''')
c = sub(c, 'constexpr int kWoodChancePercent = 3;\nconstexpr int kGoldChancePercent = 1;\n',
        '// (Uniform kWoodChancePercent/kGoldChancePercent replaced by per-terrain\n// densities in ensureGenerated() for the UAE map, 2026-11-28.)\n')

# --- buildability / spawning respects terrain
c = sub(c, '''bool GameLogic::isBuildable(int x, int y, EntityType placingType) const {
    if (getTileType(x, y) != TileType::GRASS) {
        return false;
    }''',
'''bool GameLogic::isBuildable(int x, int y, EntityType placingType) const {
    if (getTileType(x, y) != TileType::GRASS) {
        return false;
    }
    // UAE map: buildings need open ground under their whole footprint;
    // anything else (wildlife, raiders, chickens) just needs walkable land.
    bool isBuilding = placingType == EntityType::TOWN_CENTER || placingType == EntityType::HOUSE ||
                      placingType == EntityType::FARM || placingType == EntityType::MONUMENT ||
                      placingType == EntityType::ENEMY_CAMP;
    if (isBuilding) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (!isBuildableTerrain(x + dx, y + dy)) return false;
    } else if (!isWalkableTile(x, y)) {
        return false;
    }''')
c = sub(c, '''                            float speedOverride) {
    constexpr int kAttempts = 8;''', '''                            float speedOverride) {
    constexpr int kAttempts = 24; // UAE map: many random spots near Abu Dhabi are sea''')

# --- teamwork only picks resources on the villager's own landmass
c = sub(c, 'if (typeMatches && it->second.charges > 0 && !isTileCoveredByBuilding(tx, ty)) {',
        'if (typeMatches && it->second.charges > 0 && !isTileCoveredByBuilding(tx, ty) &&\n'
        '                    getLandComponent(tx, ty) == getLandComponent(cx, cy)) {')

# --- movement: follow the route, slide along coasts
c = sub(c, '''        if (!entity->isMoving) {
            // Reset so the *next* move always ramps up from a standstill''', '''        if (!entity->isMoving) {
            if (entity->routePlanned) { // UAE map: next move plans afresh
                entity->route.clear();
                entity->routePlanned = false;
            }
            // Reset so the *next* move always ramps up from a standstill''')
c = sub(c, '''            float dx = entity->targetPosition.x - entity->position.x;
            float dy = entity->targetPosition.y - entity->position.y;
            float distance = std::sqrt(dx * dx + dy * dy);

            entity->isGathering = false;
''', '''            // UAE map: walk the planned waypoints (around water) before the final leg.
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
''')
c = sub(c, '            if (distance < arrivalThreshold) {\n                // Only snap all the way',
        '            if (onFinalLeg && distance < arrivalThreshold) {\n                // Only snap all the way')
c = sub(c, 'float decelFrac = std::min(1.0f, distance / kMoveDecelerationRadius);',
        'float decelFrac = onFinalLeg ? std::min(1.0f, distance / kMoveDecelerationRadius) : 1.0f;')
c = sub(c, '''                    entity->position.x += steerDir.x * steerStepLen;
                    entity->position.y += steerDir.y * steerStepLen;
                } else {
                    entity->position.x += stepX;
                    entity->position.y += stepY;
                }''', '''                    moveRespectingTerrain(*entity, steerDir.x * steerStepLen, steerDir.y * steerStepLen);
                } else {
                    moveRespectingTerrain(*entity, stepX, stepY);
                }''')

# --- nothing ends a frame in the water
c = sub(c, '''    resolveUnitSeparation();
    updateGoalProgress();''', '''    resolveUnitSeparation();
    // UAE map: undo any overlap push that shoved a unit off the land.
    for (auto &e : entities_) {
        if (isWalkableTile((int) std::lround(e->position.x), (int) std::lround(e->position.y))) {
            e->lastLandPosition = e->position;
            e->hasLastLand = true;
        } else if (e->hasLastLand) {
            e->position = e->lastLandPosition;
        }
    }
    updateGoalProgress();''')

# --- old saves: move things off the water after loading
c = sub(c, '''    for (const auto &e : entities_) {
        ensureExploredAround(e->position.x, e->position.y, kExploreRadius);
    }

    return true;''', '''    relocateEntitiesOntoLand(); // saves made before the UAE map
    for (const auto &e : entities_) {
        ensureExploredAround(e->position.x, e->position.y, kExploreRadius);
    }

    return true;''')

save('GameLogic.cpp', c, ccrlf)
save('GameLogic.h', h, hcrlf)
print('patched OK')
