#include "sim.hpp"

#include <cstdio>
#include <string>

static int g_fails = 0;

#define CHECK(cond)                                                                                 \
    do {                                                                                            \
        if (!(cond)) {                                                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
            g_fails++;                                                                              \
        }                                                                                           \
    } while (0)

static void test_map_is_open() {
    CHECK(!is_wall_tile(0, 0));
    CHECK(!is_wall_world(kMapStart, kMapStart));
    CHECK(!is_wall_tile(1, 1));
    const uint32_t spawn_id = map_tile_id(0, 0);
    CHECK(spawn_id == kTileGround || spawn_id == kTileGroundAlt || spawn_id == kTileGroundSpot);

    int walls = 0;
    constexpr int n = 80;
    for (int y = -n; y < n; y++) {
        for (int x = -n; x < n; x++) {
            if (is_wall_tile(x, y)) walls++;
        }
    }
    const int cells = (2 * n) * (2 * n);
    const float frac = float(walls) / float(cells);
    CHECK(frac > 0.002f);
    CHECK(frac < 0.08f);

    int room_walls = 0;
    int doors = 0;
    int interiors = 0;
    int overlays = 0;
    for (int y = 0; y < kMapSector; y++) {
        for (int x = kMapSector; x < kMapSector * 2; x++) {
            if (is_wall_tile(x, y)) {
                room_walls++;
                const uint32_t id = map_tile_id(x, y);
                CHECK(id == kTileWall || id == kTileGround || id == kTileGroundAlt ||
                      id == kTileGroundSpot);
            }
            if (map_is_door(x, y)) {
                doors++;
                const uint32_t id = map_tile_id(x, y);
                CHECK(id == kTileGround || id == kTileGroundAlt || id == kTileGroundSpot);
            }
            if (map_in_room(x, y)) {
                interiors++;
                CHECK(map_tile_id(x, y) == kTileRoom);
            }
            const uint32_t over = map_overlay_id(x, y);
            if (over != 0u) {
                overlays++;
                CHECK(over == kTileOverA || over == kTileOverB);
            }
        }
    }
    CHECK(room_walls >= 20);
    CHECK(doors == 2);
    CHECK(interiors >= 16);

    int over_all = 0;
    int alt_ground = 0;
    for (int y = -40; y < 40; y++) {
        for (int x = -40; x < 40; x++) {
            if (map_overlay_id(x, y) != 0u) over_all++;
            const uint32_t id = map_tile_id(x, y);
            if (id == kTileGroundAlt || id == kTileGroundSpot) alt_ground++;
        }
    }
    CHECK(over_all > 0);
    CHECK(alt_ground > 0);
}

static void test_spawn_outside_camera() {
    constexpr float zoom = 0.009f;
    constexpr float aspect = 16.f / 9.f;
    CHECK(outside_camera(spawn_rim(zoom, aspect), 0.f, zoom, aspect));
    CHECK(outside_camera(0.f, spawn_rim(zoom, aspect), zoom, aspect));
    CHECK(!outside_camera(8.f, 8.f, zoom, aspect));
    const float rim = spawn_rim(zoom, aspect);
    const float band = spawn_band(rim);
    for (int i = 0; i < 64; i++) {
        const float u = float(i) / 63.f;
        const float ang = float(i) * 0.4f;
        const float r = rim + u * band;
        CHECK(outside_camera(std::cos(ang) * r, std::sin(ang) * r, zoom, aspect));
    }
}

static void test_map_is_unbounded() {
    CHECK(!is_wall_tile(0, 0));
    CHECK(map_tile_id(-100000, 50000) <= kTileOverB);
    CHECK(map_tile_id(250000, -180000) <= kTileOverB);
    int floors = 0;
    int walls = 0;
    for (int y = 40000; y < 40040; y++) {
        for (int x = -80000; x < -79960; x++) {
            if (is_wall_tile(x, y)) walls++;
            else floors++;
        }
    }
    CHECK(floors > 0);
    CHECK(walls >= 0);
}

static void test_enemy_hp_all_kinds() {
    for (uint32_t kind = 0; kind < 3; kind++) {
        CHECK(enemy_max_hp(kind) > 1.f);
        CHECK(enemy_hit_radius(kind) >= enemy_radius(kind));
    }
    CHECK(enemy_max_hp(0) < enemy_max_hp(2));
    CHECK(enemy_max_hp(2) < enemy_max_hp(1));
}

static void test_weapons_kill_all_kinds() {
    constexpr float dt = 1.f / 60.f;
    constexpr uint32_t level = 1;
    constexpr float aura = 24.f;
    for (uint32_t kind = 0; kind < 3; kind++) {
        float hp = enemy_max_hp(kind);
        bool killed = false;
        for (int i = 0; i < 180; i++) {
            const float dmg = aura_damage(0.f, aura, enemy_hit_radius(kind), level, dt);
            CHECK(dmg > 0.f);
            if (enemy_apply_damage(hp, dmg)) {
                killed = true;
                break;
            }
        }
        CHECK(killed);
        CHECK(hp <= 0.f);
    }
}

static void test_player_hp_and_death() {
    PlayerCombat p{};
    CHECK(p.hp == kPlayerMaxHp);
    CHECK(player_apply_hits(p, 1, 1.f / 60.f));
    CHECK(p.hp == kPlayerMaxHp - kPlayerHitDamage);
    CHECK(!player_apply_hits(p, 4, 1.f / 60.f));
    CHECK(p.hp == kPlayerMaxHp - kPlayerHitDamage);

    int hits = 1;
    while (!p.dead && hits < 40) {
        player_apply_hits(p, 1, kPlayerIFrame + 0.01f);
        hits++;
    }
    CHECK(p.dead);
    CHECK(p.hp == 0.f);
}

static void test_enemy_keep_distance() {
    const float minr = enemy_sep_radius(0, 0);
    CHECK(minr > 14.f);

    float sx = 0.f, sy = 0.f;
    uint32_t packed = 0;
    enemy_sep_add(0.f, 0.f, 40.f, 0.f, minr, 1u, sx, sy, packed);
    CHECK(packed == 0);
    CHECK(sx == 0.f && sy == 0.f);

    enemy_sep_add(0.f, 0.f, 2.f, 0.f, minr, 1u, sx, sy, packed);
    CHECK(packed == 1);
    CHECK(sx < 0.f);
    CHECK(std::fabs(sy) < 0.001f);

    const EnemySep far = enemy_sep_apply(0.f, 0.f, 0u, 1.f, 0.f, 42.f);
    CHECK(std::fabs(far.vel_x - 42.f) < 0.001f);
    CHECK(far.leap_x == 0.f && far.leap_y == 0.f);

    const EnemySep close = enemy_sep_apply(sx, sy, packed, 1.f, 0.f, 42.f);
    CHECK(close.leap_x < 0.f);
    CHECK(close.vel_x < far.vel_x);

    float zx = 0.f, zy = 0.f;
    uint32_t zp = 0;
    enemy_sep_add(5.f, 5.f, 5.f, 5.f, minr, 3u, zx, zy, zp);
    CHECK(zp == 1);
    CHECK(zx * zx + zy * zy > 1.f);
}

static void test_spawn_ramps() {
    CHECK(spawn_unlocked(0.f, 500000) == kSpawnStart);
    CHECK(spawn_unlocked(1.f, 500000) > kSpawnStart);
    CHECK(spawn_unlocked(1.f, 500000) < spawn_unlocked(8.f, 500000));
    CHECK(spawn_unlocked(8.f, 500000) < 50000u);
    CHECK(spawn_unlocked(10000.f, 500000) == 500000u);
    CHECK(spawn_unlocked(100.f, 50u) == 50u);
    CHECK(spawn_rate(0.f) == kSpawnPerSec);
    CHECK(spawn_rate(1000.f) == kSpawnPerSecMax);
}

static void test_pillars() {
    CHECK(kTilePillarTop == 63u);
    CHECK(kTilePillarBase == 75u);
    CHECK(!map_is_pillar_base(0, 0));
    CHECK(!is_wall_tile(0, 0));

    int n = 0;
    for (int y = -80; y < 80; y++) {
        for (int x = -80; x < 80; x++) {
            if (!map_is_pillar_base(x, y)) continue;
            n++;
            CHECK(is_wall_tile(x, y));
            CHECK(!map_walkable(x, y));
            CHECK(map_walkable(x, y + 1));
            CHECK(!map_is_pillar_base(x, y + 1));
            const uint32_t id = map_tile_id(x, y);
            CHECK(id == kTileGround || id == kTileGroundAlt || id == kTileGroundSpot);
        }
    }
    CHECK(n > 8);
}

int main() {
    test_map_is_open();
    test_spawn_outside_camera();
    test_map_is_unbounded();
    test_enemy_hp_all_kinds();
    test_weapons_kill_all_kinds();
    test_player_hp_and_death();
    test_enemy_keep_distance();
    test_spawn_ramps();
    test_pillars();
    if (g_fails) {
        std::fprintf(stderr, "%d checks failed\n", g_fails);
        return 1;
    }
    std::printf("test_sim: all combat/map checks passed\n");
    return 0;
}
