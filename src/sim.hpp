#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// CPU copy of the GPU rules. Keep in sync with shaders.hpp (is_wall_tile, enemy_max_hp, weapon DPS).

inline constexpr float kChunkSize = 16.f;
inline constexpr float kPlayerMaxHp = 100.f;
inline constexpr float kPlayerHitDamage = 9.f;
inline constexpr float kPlayerIFrame = 0.45f;
inline constexpr float kPlayerRadius = 6.5f;
inline constexpr uint32_t kMaxLevel = 8;
inline constexpr uint32_t kXpPerLevel = 80;
inline constexpr int kMapSector = 40;
inline constexpr float kMapStart = 0.5f * kChunkSize;
inline constexpr float kZoomMin = 0.0022f;
inline constexpr float kZoomMax = 0.06f;
inline constexpr uint32_t kSpawnStart = 24;
inline constexpr float kSpawnPerSec = 90.f;
inline constexpr float kSpawnAccel = 55.f;
inline constexpr float kSpawnPerSecMax = 3200.f;

inline uint32_t spawn_unlocked(float time, uint32_t target) {
    if (target == 0) return 0;
    const float t = std::max(time, 0.f);
    const float t_cap = (kSpawnPerSecMax - kSpawnPerSec) / kSpawnAccel;
    float n;
    if (t < t_cap) {
        n = float(kSpawnStart) + kSpawnPerSec * t + 0.5f * kSpawnAccel * t * t;
    } else {
        n = float(kSpawnStart) + kSpawnPerSec * t_cap + 0.5f * kSpawnAccel * t_cap * t_cap +
            kSpawnPerSecMax * (t - t_cap);
    }
    if (n < 0.f) n = 0.f;
    if (n > float(target)) n = float(target);
    return uint32_t(n);
}

inline float spawn_rate(float time) {
    return std::min(kSpawnPerSecMax, kSpawnPerSec + kSpawnAccel * std::max(time, 0.f));
}

inline float pixels_per_world(float zoom, float fb_h) {
    return 0.5f * std::max(fb_h, 1.f) * std::max(zoom, 0.0001f);
}

inline float snap_zoom_to_pixels(float zoom, float fb_h) {
    const float ppu = pixels_per_world(zoom, fb_h);
    const float snapped = std::clamp(std::round(ppu), 1.f, 48.f);
    return snapped / (0.5f * std::max(fb_h, 1.f));
}

inline float clamp_pixel_zoom(float zoom, float fb_h, float min_zoom, float max_zoom) {
    zoom = std::clamp(zoom, min_zoom, max_zoom);
    zoom = snap_zoom_to_pixels(zoom, fb_h);
    if (zoom < min_zoom) {
        const float ppu = std::max(1.f, std::ceil(pixels_per_world(min_zoom, fb_h)));
        zoom = ppu / (0.5f * std::max(fb_h, 1.f));
    }
    return std::min(zoom, max_zoom);
}

inline float camera_half_height(float zoom) { return 1.f / std::max(zoom, 0.0001f); }

inline float camera_half_width(float zoom, float aspect) {
    return camera_half_height(zoom) * std::max(aspect, 0.01f);
}

inline float camera_corner(float zoom, float aspect) {
    const float hh = camera_half_height(zoom);
    const float hw = camera_half_width(zoom, aspect);
    return std::sqrt(hw * hw + hh * hh);
}

// Distance from the player that is just off every screen edge (circumradius * margin).
inline float spawn_rim(float zoom, float aspect) { return camera_corner(zoom, aspect) * 1.08f; }

inline float spawn_band(float rim) { return std::max(90.f, rim * 0.40f); }

inline bool outside_camera(float dx, float dy, float zoom, float aspect) {
    return std::fabs(dx) > camera_half_width(zoom, aspect) ||
           std::fabs(dy) > camera_half_height(zoom);
}

inline int sim_imod(int a, int m) {
    const int r = a % m;
    return r < 0 ? r + m : r;
}

inline int map_floor_div(int a, int b) {
    int q = a / b;
    const int r = a % b;
    if (r != 0 && a < 0) --q;
    return q;
}

inline uint32_t map_hash(int x, int y) {
    uint32_t h = uint32_t(x) * 747796405u + uint32_t(y) * 1597334677u;
    h ^= h >> 16;
    h *= 2246822519u;
    h ^= h >> 13;
    return h;
}

struct MapFeature {
    bool room = false;
    bool ruin = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int dx0 = 0, dy0 = 0, dx1 = 0, dy1 = 0;
    int rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
};

inline bool map_rect_has(int x, int y, int x0, int y0, int x1, int y1) {
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

// Open field with occasional walled rooms (door gap) and short ruin walls.
inline MapFeature map_feature(int sx, int sy) {
    MapFeature f{};
    if (sx == 0 && sy == 0) return f;
    const uint32_t h = map_hash(sx, sy);
    if ((sx == 1 && sy == 0) || (h % 4u) == 0u) {
        f.room = true;
        const int w = 10 + int(h % 7u);
        const int ht = 10 + int((h >> 4) % 7u);
        f.x0 = 3 + int((h >> 8) % uint32_t(kMapSector - w - 6));
        f.y0 = 3 + int((h >> 16) % uint32_t(kMapSector - ht - 6));
        f.x1 = f.x0 + w;
        f.y1 = f.y0 + ht;
        const int side = int((h >> 20) % 4u);
        const int span = (side == 0 || side == 2) ? w : ht;
        const int off = 2 + int((h >> 22) % uint32_t(std::max(1, span - 6)));
        if (side == 0) {
            f.dx0 = f.x0 + off;
            f.dx1 = f.dx0 + 2;
            f.dy0 = f.y0;
            f.dy1 = f.y0 + 1;
        } else if (side == 1) {
            f.dx0 = f.x1 - 1;
            f.dx1 = f.x1;
            f.dy0 = f.y0 + off;
            f.dy1 = f.dy0 + 2;
        } else if (side == 2) {
            f.dx0 = f.x0 + off;
            f.dx1 = f.dx0 + 2;
            f.dy0 = f.y1 - 1;
            f.dy1 = f.y1;
        } else {
            f.dx0 = f.x0;
            f.dx1 = f.x0 + 1;
            f.dy0 = f.y0 + off;
            f.dy1 = f.dy0 + 2;
        }
        return f;
    }
    if ((h % 4u) == 1u) {
        f.ruin = true;
        const int len = 5 + int((h >> 8) % 5u);
        const bool vert = ((h >> 16) & 1u) != 0;
        const int rx = 4 + int((h >> 4) % uint32_t(kMapSector - 14));
        const int ry = 4 + int((h >> 12) % uint32_t(kMapSector - 14));
        if (vert) {
            f.rx0 = rx;
            f.rx1 = rx + 1;
            f.ry0 = ry;
            f.ry1 = ry + len;
        } else {
            f.rx0 = rx;
            f.rx1 = rx + len;
            f.ry0 = ry;
            f.ry1 = ry + 1;
        }
    }
    return f;
}

inline bool map_is_door(int tx, int ty) {
    const int sx = map_floor_div(tx, kMapSector);
    const int sy = map_floor_div(ty, kMapSector);
    const MapFeature f = map_feature(sx, sy);
    if (!f.room) return false;
    return map_rect_has(tx - sx * kMapSector, ty - sy * kMapSector, f.dx0, f.dy0, f.dx1, f.dy1);
}

inline bool map_in_room(int tx, int ty) {
    const int sx = map_floor_div(tx, kMapSector);
    const int sy = map_floor_div(ty, kMapSector);
    const MapFeature f = map_feature(sx, sy);
    if (!f.room) return false;
    const int lx = tx - sx * kMapSector;
    const int ly = ty - sy * kMapSector;
    return lx > f.x0 && lx < f.x1 - 1 && ly > f.y0 && ly < f.y1 - 1;
}

inline bool map_structure_wall(int tx, int ty) {
    const int sx = map_floor_div(tx, kMapSector);
    const int sy = map_floor_div(ty, kMapSector);
    const MapFeature f = map_feature(sx, sy);
    const int lx = tx - sx * kMapSector;
    const int ly = ty - sy * kMapSector;
    if (f.room) {
        const bool on_ring = lx >= f.x0 && lx < f.x1 && ly >= f.y0 && ly < f.y1 &&
                             (lx == f.x0 || lx == f.x1 - 1 || ly == f.y0 || ly == f.y1 - 1);
        if (on_ring && !map_rect_has(lx, ly, f.dx0, f.dy0, f.dx1, f.dy1)) return true;
    }
    return f.ruin && map_rect_has(lx, ly, f.rx0, f.ry0, f.rx1, f.ry1);
}

// Wooden pillar base (atlas row 7 tile 4). Blocks walking; capital is drawn on the tile north.
inline bool map_is_pillar_base(int tx, int ty) {
    if (tx >= -2 && tx <= 2 && ty >= -2 && ty <= 2) return false;
    if (map_structure_wall(tx, ty) || map_structure_wall(tx, ty + 1)) return false;
    if (map_in_room(tx, ty) || map_in_room(tx, ty + 1)) return false;
    if (map_is_door(tx, ty) || map_is_door(tx, ty + 1)) return false;
    if ((map_hash(tx, ty + 1) % 61u) == 0u) return false;
    return (map_hash(tx, ty) % 61u) == 0u;
}

inline bool is_wall_tile(int tx, int ty) {
    return map_structure_wall(tx, ty) || map_is_pillar_base(tx, ty);
}

inline bool map_walkable(int tx, int ty) { return !is_wall_tile(tx, ty); }

inline bool is_wall_world(float x, float y) {
    const int tx = int(std::floor(x / kChunkSize));
    const int ty = int(std::floor(y / kChunkSize));
    return is_wall_tile(tx, ty);
}

// Kenney Tiny Dungeon packed 12-wide (1-based row/col → id).
inline constexpr uint32_t kTileRoom = 0u;        // row 1 tile 1
inline constexpr uint32_t kTileWall = 40u;       // row 4 tile 5
inline constexpr uint32_t kTileGroundSpot = 42u; // row 4 tile 7
inline constexpr uint32_t kTileGround = 48u;     // row 5 tile 1
inline constexpr uint32_t kTileGroundAlt = 49u;  // row 5 tile 2
inline constexpr uint32_t kTileOverA = 64u;      // row 6 tile 5
inline constexpr uint32_t kTileOverB = 65u;      // row 6 tile 6
inline constexpr uint32_t kTilePillarTop = 63u;  // row 6 tile 4
inline constexpr uint32_t kTilePillarBase = 75u; // row 7 tile 4

inline uint32_t map_ground_id(int tx, int ty) {
    const uint32_t h = map_hash(tx, ty);
    if ((h % 17u) == 0u) return kTileGroundSpot;
    if ((h % 8u) == 0u) return kTileGroundAlt;
    return kTileGround;
}

inline uint32_t map_tile_id(int tx, int ty) {
    if (map_is_pillar_base(tx, ty)) return map_ground_id(tx, ty);
    if (!map_walkable(tx, ty)) return kTileWall;
    if (map_in_room(tx, ty)) return kTileRoom;
    return map_ground_id(tx, ty);
}

// Decorative props drawn on top of outdoor ground (0 = none).
inline uint32_t map_overlay_id(int tx, int ty) {
    if (!map_walkable(tx, ty) || map_in_room(tx, ty) || map_is_door(tx, ty)) return 0u;
    if (map_is_pillar_base(tx, ty - 1)) return 0u;
    const uint32_t h = map_hash(tx, ty);
    if ((h % 37u) == 0u) return kTileOverA;
    if ((h % 37u) == 1u) return kTileOverB;
    return 0u;
}

inline float enemy_max_hp(uint32_t kind) {
    switch (kind) {
    case 0:
        return 18.f;
    case 1:
        return 55.f;
    default:
        return 32.f;
    }
}

inline float enemy_radius(uint32_t kind) {
    switch (kind) {
    case 0:
        return 2.1f;
    case 1:
        return 3.4f;
    default:
        return 2.6f;
    }
}

inline float enemy_hit_radius(uint32_t kind) {
    return std::max(enemy_radius(kind), 6.5f);
}

inline constexpr float kEnemySepPad = 11.f;
inline constexpr float kEnemySepVelGain = 4.f;
inline constexpr float kEnemySepVelMax = 28.f;
inline constexpr float kEnemySepLeapGain = 0.35f;
inline constexpr float kEnemySepLeapMax = 1.2f;

inline float enemy_sep_radius(uint32_t a, uint32_t b) {
    return kEnemySepPad + enemy_radius(a) + enemy_radius(b);
}

// Accumulate a keep-away push on A away from B. Same numbers as cs_sim_enemies.
inline void enemy_sep_add(float ax, float ay, float bx, float by, float minr, uint32_t salt, float& sep_x,
                          float& sep_y, uint32_t& packed) {
    float dx = ax - bx;
    float dy = ay - by;
    float d2 = dx * dx + dy * dy;
    if (d2 < 0.04f) {
        const float a = float(salt) * 2.3999632f;
        dx = std::cos(a);
        dy = std::sin(a);
        sep_x += dx * minr;
        sep_y += dy * minr;
        packed++;
        return;
    }
    if (d2 >= minr * minr) return;
    const float dist = std::sqrt(d2);
    const float m = (minr - dist) / dist;
    sep_x += dx * m;
    sep_y += dy * m;
    packed++;
}

struct EnemySep {
    float vel_x = 0.f;
    float vel_y = 0.f;
    float leap_x = 0.f;
    float leap_y = 0.f;
};

inline EnemySep enemy_sep_apply(float sep_x, float sep_y, uint32_t packed, float dir_x, float dir_y,
                                float spd) {
    const float crowd = std::clamp(float(packed) * 0.12f, 0.f, 1.f);
    EnemySep o;
    o.vel_x = dir_x * spd * (1.f - crowd * 0.55f);
    o.vel_y = dir_y * spd * (1.f - crowd * 0.55f);
    const float sep_len = std::sqrt(sep_x * sep_x + sep_y * sep_y);
    if (sep_len > 0.001f) {
        const float nx = sep_x / sep_len;
        const float ny = sep_y / sep_len;
        const float v = std::min(sep_len * kEnemySepVelGain, kEnemySepVelMax);
        o.vel_x += nx * v;
        o.vel_y += ny * v;
        const float leap = std::min(sep_len * kEnemySepLeapGain, kEnemySepLeapMax);
        o.leap_x = nx * leap;
        o.leap_y = ny * leap;
    }
    return o;
}

inline float aura_dps(uint32_t level) { return 55.f + float(level) * 12.f; }
inline float knife_dps(uint32_t level) { return 140.f + float(level) * 18.f; }
inline float bolt_dps(uint32_t level) { return 100.f + float(level) * 14.f; }

inline float aura_damage(float dist, float aura_radius, float hit_r, uint32_t level, float dt) {
    if (dist >= aura_radius + hit_r) return 0.f;
    const float fall = 1.f - std::clamp(dist / std::max(aura_radius, 1.f), 0.f, 1.f);
    return aura_dps(level) * fall * dt;
}

struct PlayerCombat {
    float hp = kPlayerMaxHp;
    float invuln = 0.f;
    bool dead = false;
};

inline bool player_apply_hits(PlayerCombat& p, uint32_t hits, float dt) {
    p.invuln = std::max(0.f, p.invuln - dt);
    if (p.dead || hits == 0 || p.invuln > 0.f) return false;
    p.hp -= kPlayerHitDamage;
    p.invuln = kPlayerIFrame;
    if (p.hp <= 0.f) {
        p.hp = 0.f;
        p.dead = true;
    }
    return true;
}

inline bool enemy_apply_damage(float& hp, float dmg) {
    if (hp <= 0.f || dmg <= 0.f) return false;
    hp -= dmg;
    return hp <= 0.f;
}
