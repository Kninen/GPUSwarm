#pragma once

// GPU simulation + rendering. Compute workgroups are the 500k "workers".
// Spatial hashing uses a player-centered chunk grid (see cs_hash / walk_chunk).
// Visible enemies are compacted (cs_cull) and drawn with DrawIndirect.

inline constexpr char kShaderCode[] = R"(
struct SimParams {
    player_pos: vec2<f32>,
    dt: f32,
    time: f32,
    player_vel: vec2<f32>,
    zoom: f32,
    aspect: f32,
    chunk_size: f32,
    aura_radius: f32,
    player_radius: f32,
    knife_radius: f32,
    enemy_count: u32,
    grid_dim: u32,
    proj_count: u32,
    gem_count: u32,
    knife_count: u32,
    level: u32,
    paused: u32,
    seed: u32,
    player_hp: f32,
    magnet_radius: f32,
    spawn_radius: f32,
    shake: f32,
    show_grid: u32,
    vis_span_x: u32,
    vis_origin: vec2<i32>,
    fb_size: vec2<f32>,
    _pad2: vec2<f32>,
};

struct Enemy {
    pos: vec2<f32>,
    vel: vec2<f32>,
    hp: f32,
    radius: f32,
    kind: u32,
    flags: u32,
};

struct Projectile {
    pos: vec2<f32>,
    vel: vec2<f32>,
    life: f32,
    damage: f32,
    radius: f32,
    flags: u32,
};

struct Gem {
    pos: vec2<f32>,
    alive: f32,
    value: f32,
};

struct Stats {
    kills: atomic<u32>,
    hits: atomic<u32>,
    xp: atomic<u32>,
    alive: atomic<u32>,
};

struct FlowCell {
    dir: vec2<f32>,
    dist: f32,
    wall: u32,
};

struct DrawIndirect {
    vertex_count: u32,
    instance_count: atomic<u32>,
    first_vertex: u32,
    first_instance: u32,
};

@group(0) @binding(0) var<uniform> P: SimParams;
@group(0) @binding(1) var<storage, read_write> enemies: array<Enemy>;
@group(0) @binding(2) var<storage, read_write> projectiles: array<Projectile>;
@group(0) @binding(3) var<storage, read_write> gems: array<Gem>;
@group(0) @binding(4) var<storage, read_write> chunk_head: array<atomic<u32>>;
@group(0) @binding(5) var<storage, read_write> enemy_next: array<u32>;
@group(0) @binding(6) var<storage, read_write> stats: Stats;
@group(0) @binding(7) var<storage, read_write> flow: array<FlowCell>;
@group(0) @binding(8) var<storage, read_write> visible_ids: array<u32>;
@group(0) @binding(9) var<storage, read_write> draw_args: DrawIndirect;

fn hash_u32(x: u32) -> u32 {
    var h = x;
    h *= 747796405u;
    h ^= h >> 16u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return h;
}

fn hash_f(x: u32) -> f32 {
    return f32(hash_u32(x)) * (1.0 / 4294967295.0);
}

fn imod(a: i32, m: i32) -> i32 {
    return ((a % m) + m) % m;
}

fn floor_div(a: i32, b: i32) -> i32 {
    return i32(floor(f32(a) / f32(b)));
}

fn world_tile(p: vec2<f32>) -> vec2<i32> {
    return vec2<i32>(i32(floor(p.x / P.chunk_size)), i32(floor(p.y / P.chunk_size)));
}

fn map_hash(x: i32, y: i32) -> u32 {
    var h = u32(x) * 747796405u + u32(y) * 1597334677u;
    h ^= h >> 16u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return h;
}

struct MapFeature {
    room: u32,
    ruin: u32,
    x0: i32,
    y0: i32,
    x1: i32,
    y1: i32,
    dx0: i32,
    dy0: i32,
    dx1: i32,
    dy1: i32,
    rx0: i32,
    ry0: i32,
    rx1: i32,
    ry1: i32,
}

fn map_rect_has(x: i32, y: i32, x0: i32, y0: i32, x1: i32, y1: i32) -> bool {
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

fn map_feature(sx: i32, sy: i32) -> MapFeature {
    var f = MapFeature(0u, 0u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    if (sx == 0 && sy == 0) {
        return f;
    }
    let h = map_hash(sx, sy);
    if ((sx == 1 && sy == 0) || (h % 4u) == 0u) {
        f.room = 1u;
        let w = 10 + i32(h % 7u);
        let ht = 10 + i32((h >> 4u) % 7u);
        f.x0 = 3 + i32((h >> 8u) % u32(40 - w - 6));
        f.y0 = 3 + i32((h >> 16u) % u32(40 - ht - 6));
        f.x1 = f.x0 + w;
        f.y1 = f.y0 + ht;
        let side = i32((h >> 20u) % 4u);
        let span = select(ht, w, side == 0 || side == 2);
        let off = 2 + i32((h >> 22u) % u32(max(1, span - 6)));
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
        f.ruin = 1u;
        let len = 5 + i32((h >> 8u) % 5u);
        let vert = ((h >> 16u) & 1u) != 0u;
        let rx = 4 + i32((h >> 4u) % u32(40 - 14));
        let ry = 4 + i32((h >> 12u) % u32(40 - 14));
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

fn map_is_door(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    if (f.room == 0u) {
        return false;
    }
    return map_rect_has(t.x - sx * 40, t.y - sy * 40, f.dx0, f.dy0, f.dx1, f.dy1);
}

fn map_in_room(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    if (f.room == 0u) {
        return false;
    }
    let lx = t.x - sx * 40;
    let ly = t.y - sy * 40;
    return lx > f.x0 && lx < f.x1 - 1 && ly > f.y0 && ly < f.y1 - 1;
}

fn map_structure_wall(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    let lx = t.x - sx * 40;
    let ly = t.y - sy * 40;
    if (f.room != 0u) {
        let on_ring = lx >= f.x0 && lx < f.x1 && ly >= f.y0 && ly < f.y1 &&
            (lx == f.x0 || lx == f.x1 - 1 || ly == f.y0 || ly == f.y1 - 1);
        if (on_ring && !map_rect_has(lx, ly, f.dx0, f.dy0, f.dx1, f.dy1)) {
            return true;
        }
    }
    return f.ruin != 0u && map_rect_has(lx, ly, f.rx0, f.ry0, f.rx1, f.ry1);
}

fn map_is_pillar_base(t: vec2<i32>) -> bool {
    if (t.x >= -2 && t.x <= 2 && t.y >= -2 && t.y <= 2) {
        return false;
    }
    let north = t + vec2<i32>(0, 1);
    if (map_structure_wall(t) || map_structure_wall(north)) {
        return false;
    }
    if (map_in_room(t) || map_in_room(north) || map_is_door(t) || map_is_door(north)) {
        return false;
    }
    if ((map_hash(t.x, t.y + 1) % 61u) == 0u) {
        return false;
    }
    return (map_hash(t.x, t.y) % 61u) == 0u;
}

fn is_wall_tile(t: vec2<i32>) -> bool {
    return map_structure_wall(t) || map_is_pillar_base(t);
}

fn map_walkable(t: vec2<i32>) -> bool {
    return !is_wall_tile(t);
}

fn is_wall_world(p: vec2<f32>) -> bool {
    return is_wall_tile(world_tile(p));
}

fn unstuck(p: vec2<f32>) -> vec2<f32> {
    if (!is_wall_world(p)) {
        return p;
    }
    for (var s = 1; s <= 8; s++) {
        let r = f32(s) * P.chunk_size;
        for (var k = 0; k < 8; k++) {
            let a = f32(k) * 0.78539816;
            let q = p + vec2<f32>(cos(a), sin(a)) * r;
            if (!is_wall_world(q)) {
                return q;
            }
        }
    }
    return p;
}

fn flow_index_of(world: vec2<f32>) -> u32 {
    let t = world_tile(world);
    let pt = world_tile(P.player_pos);
    let half = i32(P.grid_dim / 2u);
    let c = clamp(t - pt + vec2<i32>(half, half), vec2<i32>(0), vec2<i32>(i32(P.grid_dim) - 1));
    return u32(c.y) * P.grid_dim + u32(c.x);
}

fn sample_flow(world: vec2<f32>, fallback: vec2<f32>) -> vec2<f32> {
    let f = flow[flow_index_of(world)];
    if (f.wall != 0u || f.dist > 9000.0) {
        return fallback;
    }
    if (dot(f.dir, f.dir) < 0.0001) {
        return fallback;
    }
    return f.dir;
}

fn cell_of(world: vec2<f32>) -> vec2<i32> {
    let local = (world - P.player_pos) / P.chunk_size;
    let half = i32(P.grid_dim / 2u);
    return vec2<i32>(
        clamp(i32(floor(local.x)) + half, 0, i32(P.grid_dim) - 1),
        clamp(i32(floor(local.y)) + half, 0, i32(P.grid_dim) - 1)
    );
}

fn cell_index(c: vec2<i32>) -> u32 {
    return u32(c.y) * P.grid_dim + u32(c.x);
}

fn cam_half() -> vec2<f32> {
    let hh = 1.0 / max(P.zoom, 0.0001);
    return vec2<f32>(hh * max(P.aspect, 0.01), hh);
}

fn in_padded_view(world: vec2<f32>, pad: f32) -> bool {
    let d = abs(world - P.player_pos);
    let h = cam_half();
    return d.x <= h.x + pad && d.y <= h.y + pad;
}

fn spawn_pos(i: u32) -> vec2<f32> {
    let h = hash_u32(i * 747796405u + P.seed * 1597334677u);
    let ang = hash_f(h) * 6.2831853;
    let rim = P.spawn_radius;
    let band = max(90.0, rim * 0.40);
    let r = rim + hash_f(h ^ 0x9e3779b9u) * band;
    return P.player_pos + vec2<f32>(cos(ang), sin(ang)) * r;
}

fn scaled_level() -> u32 {
    return min(P.level, 8u);
}

fn enemy_speed(kind: u32) -> f32 {
    switch kind {
        case 0u: { return 22.0; }
        case 1u: { return 10.0; }
        default: { return 16.0; }
    }
}

fn enemy_max_hp(kind: u32) -> f32 {
    switch kind {
        case 0u: { return 18.0; }
        case 1u: { return 55.0; }
        default: { return 32.0; }
    }
}

fn knife_pos(k: u32) -> vec2<f32> {
    let n = max(P.knife_count, 1u);
    let lv = f32(scaled_level());
    let ang = P.time * (2.4 + lv * 0.12) + f32(k) * 6.2831853 / f32(n);
    let orbit = 28.0 + lv * 1.5;
    return P.player_pos + vec2<f32>(cos(ang), sin(ang)) * orbit;
}

fn bolt_pos(i: u32) -> vec2<f32> {
    let n = max(P.proj_count, 1u);
    let lv = f32(scaled_level());
    let rate = 1.8 + lv * 0.22;
    let age = fract(P.time * rate + f32(i) * 0.6180339);
    let waves = floor(P.time * rate);
    let ang = (f32(i) / f32(n)) * 6.2831853 + waves * 0.37;
    let reach = min(72.0 + lv * 5.0, P.spawn_radius * 0.34);
    let dist = age * reach;
    return P.player_pos + vec2<f32>(cos(ang), sin(ang)) * dist;
}

fn init_enemy(i: u32) -> Enemy {
    var e: Enemy;
    e.kind = i % 3u;
    e.pos = unstuck(spawn_pos(i));
    e.vel = vec2<f32>(0.0);
    e.hp = enemy_max_hp(e.kind);
    e.radius = select(select(2.1, 3.4, e.kind == 1u), 2.6, e.kind == 2u);
    e.flags = 1u;
    return e;
}

@compute @workgroup_size(256)
fn cs_flow_init(@builtin(global_invocation_id) gid: vec3<u32>) {
    let n = P.grid_dim * P.grid_dim;
    let i = gid.x;
    if (i >= n) { return; }
    let gx = i32(i % P.grid_dim);
    let gy = i32(i / P.grid_dim);
    let half = i32(P.grid_dim / 2u);
    let t = world_tile(P.player_pos) + vec2<i32>(gx - half, gy - half);
    var cell: FlowCell;
    cell.dir = vec2<f32>(0.0);
    cell.wall = select(0u, 1u, is_wall_tile(t));
    cell.dist = 100000.0;
    if (gx == half && gy == half) {
        cell.dist = 0.0;
        cell.wall = 0u;
    }
    if (cell.wall != 0u) {
        cell.dist = 100000.0;
    }
    flow[i] = cell;
}

@compute @workgroup_size(256)
fn cs_flow_relax(@builtin(global_invocation_id) gid: vec3<u32>) {
    let n = P.grid_dim * P.grid_dim;
    let i = gid.x;
    if (i >= n) { return; }
    if (flow[i].wall != 0u) {
        flow[i].dist = 100000.0;
        return;
    }
    let gx = i % P.grid_dim;
    let gy = i / P.grid_dim;
    var d = flow[i].dist;
    if (gx > 0u) {
        d = min(d, flow[i - 1u].dist + 1.0);
    }
    if (gx + 1u < P.grid_dim) {
        d = min(d, flow[i + 1u].dist + 1.0);
    }
    if (gy > 0u) {
        d = min(d, flow[i - P.grid_dim].dist + 1.0);
    }
    if (gy + 1u < P.grid_dim) {
        d = min(d, flow[i + P.grid_dim].dist + 1.0);
    }
    flow[i].dist = d;
}

@compute @workgroup_size(256)
fn cs_flow_vector(@builtin(global_invocation_id) gid: vec3<u32>) {
    let n = P.grid_dim * P.grid_dim;
    let i = gid.x;
    if (i >= n) { return; }
    if (flow[i].wall != 0u) {
        flow[i].dir = vec2<f32>(0.0);
        return;
    }
    let gx = i32(i % P.grid_dim);
    let gy = i32(i / P.grid_dim);
    let last = i32(P.grid_dim) - 1;
    var best = flow[i].dist;
    var dir = vec2<f32>(0.0);
    for (var oy = -1; oy <= 1; oy++) {
        for (var ox = -1; ox <= 1; ox++) {
            if (ox == 0 && oy == 0) { continue; }
            let nx = gx + ox;
            let ny = gy + oy;
            if (nx < 0 || ny < 0 || nx > last || ny > last) { continue; }
            let ni = u32(ny) * P.grid_dim + u32(nx);
            if (flow[ni].wall != 0u) { continue; }
            let cost = flow[ni].dist + select(0.0, 0.41, ox != 0 && oy != 0);
            if (cost < best) {
                best = cost;
                dir = vec2<f32>(f32(ox), f32(oy));
            }
        }
    }
    if (dot(dir, dir) > 0.001) {
        flow[i].dir = normalize(dir);
    } else {
        flow[i].dir = vec2<f32>(0.0);
    }
}

@compute @workgroup_size(256)
fn cs_clear(@builtin(global_invocation_id) gid: vec3<u32>) {
    let n = P.grid_dim * P.grid_dim;
    let i = gid.x;
    if (i < n) {
        atomicStore(&chunk_head[i], 0xffffffffu);
    }
    if (i == 0u) {
        atomicStore(&stats.hits, 0u);
        atomicStore(&stats.alive, 0u);
    }
}

@compute @workgroup_size(256)
fn cs_hash(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x;
    if (i >= P.enemy_count) { return; }
    let e = enemies[i];
    if (e.hp <= 0.0 || (e.flags & 1u) == 0u || !in_padded_view(e.pos, P.chunk_size * 3.0)) {
        enemy_next[i] = 0xffffffffu;
        return;
    }
    let ci = cell_index(cell_of(e.pos));
    let old = atomicExchange(&chunk_head[ci], i);
    enemy_next[i] = old;
}

@compute @workgroup_size(256)
fn cs_sim_enemies(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x;
    if (i >= P.enemy_count) { return; }
    if (P.paused != 0u) { return; }

    var e = enemies[i];
    if ((e.flags & 1u) == 0u || e.hp <= 0.0) {
        e = init_enemy(i);
    }

    let to_player = P.player_pos - e.pos;
    let dist_p = length(to_player);
    var seek = vec2<f32>(0.0, 1.0);
    if (dist_p > 0.001) {
        seek = to_player / dist_p;
    }
    let full = in_padded_view(e.pos, P.chunk_size * 2.0);
    var dir = seek;
    var sep = vec2<f32>(0.0);
    var packed = 0u;
    if (full) {
        if (dist_p < P.spawn_radius * 0.6) {
            dir = sample_flow(e.pos, seek);
        }
        // Neighbor walk is capped so 500k stays O(1).
        let base = cell_of(e.pos);
        var seen = 0u;
        for (var oy = -1; oy <= 1; oy++) {
            for (var ox = -1; ox <= 1; ox++) {
                let cc = clamp(base + vec2<i32>(ox, oy), vec2<i32>(0), vec2<i32>(i32(P.grid_dim) - 1));
                var idx = atomicLoad(&chunk_head[cell_index(cc)]);
                var walk = 0u;
                while (idx != 0xffffffffu && walk < 10u && seen < 20u) {
                    walk = walk + 1u;
                    if (idx != i) {
                        let other = enemies[idx];
                        if (other.hp > 0.0 && (other.flags & 1u) != 0u) {
                            var d = e.pos - other.pos;
                            var d2 = dot(d, d);
                            let minr = 11.0 + e.radius + other.radius;
                            if (d2 < 0.04) {
                                let a = f32(i) * 2.3999632 + f32(idx) * 0.7548777;
                                d = vec2<f32>(cos(a), sin(a));
                                sep += d * minr;
                                packed = packed + 1u;
                                seen = seen + 1u;
                            } else if (d2 < minr * minr) {
                                let dist = sqrt(d2);
                                sep += d * ((minr - dist) / dist);
                                packed = packed + 1u;
                                seen = seen + 1u;
                            }
                        }
                    }
                    idx = enemy_next[idx];
                }
            }
        }
    }

    var spd = enemy_speed(e.kind) * (1.0 + f32(scaled_level()) * 0.03);
    if (dist_p > P.spawn_radius * 1.55) {
        spd *= 1.15;
    }
    let crowd = saturate(f32(packed) * 0.12);
    e.vel = dir * spd * (1.0 - crowd * 0.55);
    let sep_len = length(sep);
    if (sep_len > 0.001) {
        let nsep = sep / sep_len;
        e.vel += nsep * min(sep_len * 4.0, 28.0);
    }
    var next = e.pos + e.vel * P.dt;
    if (is_wall_world(next)) {
        let nx = vec2<f32>(next.x, e.pos.y);
        let ny = vec2<f32>(e.pos.x, next.y);
        if (!is_wall_world(nx)) {
            next = nx;
        } else if (!is_wall_world(ny)) {
            next = ny;
        } else {
            next = e.pos;
        }
    }
    e.pos = next;

    var dmg = 0.0;
    let hit_r = max(e.radius, 6.5);
    if (full) {
        if (dist_p < P.aura_radius + hit_r) {
            let fall = 1.0 - clamp(dist_p / max(P.aura_radius, 1.0), 0.0, 1.0);
            dmg += (55.0 + f32(scaled_level()) * 12.0) * fall * P.dt;
        }
        let knife_range = 28.0 + f32(scaled_level()) * 1.5 + P.knife_radius + hit_r + 2.0;
        if (dist_p < knife_range) {
            let kcount = min(P.knife_count, 24u);
            for (var k = 0u; k < kcount; k = k + 1u) {
                let kp = knife_pos(k);
                if (distance(e.pos, kp) < P.knife_radius + hit_r) {
                    dmg += (140.0 + f32(scaled_level()) * 18.0) * P.dt;
                }
            }
        }
        let bolt_reach = min(72.0 + f32(scaled_level()) * 5.0, P.spawn_radius * 0.34);
        if (dist_p < bolt_reach + 7.0 + hit_r) {
            let bcount = min(P.proj_count, 96u);
            for (var b = 0u; b < bcount; b = b + 1u) {
                let bp = bolt_pos(b);
                if (distance(e.pos, bp) < 7.0 + hit_r) {
                    dmg += (100.0 + f32(scaled_level()) * 14.0) * P.dt;
                }
            }
        }

        e.hp -= dmg;
        let dist_now = length(P.player_pos - e.pos);
        if (dist_now < P.player_radius + hit_r) {
            atomicAdd(&stats.hits, 1u);
            if (dist_now > 0.001) {
                e.pos -= (P.player_pos - e.pos) / dist_now * 2.0;
            }
        }
    }

    if (e.hp <= 0.0) {
        atomicAdd(&stats.kills, 1u);
        if ((hash_u32(i + P.seed) % 20u) == 0u) {
            let slot = atomicAdd(&stats.xp, 1u) % P.gem_count;
            gems[slot].pos = e.pos;
            gems[slot].alive = 1.0;
            gems[slot].value = 1.0 + f32(e.kind);
        } else {
            atomicAdd(&stats.xp, 1u);
        }
        e = init_enemy(i ^ (P.seed + 17u));
        e.pos = unstuck(spawn_pos(i + 7919u));
    }

    atomicAdd(&stats.alive, 1u);
    enemies[i] = e;
}

@compute @workgroup_size(256)
fn cs_cull(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x;
    if (i >= P.enemy_count) { return; }
    let e = enemies[i];
    if (e.hp <= 0.0 || (e.flags & 1u) == 0u) { return; }
    let half = max(e.radius * 2.8, 7.0) + 8.0;
    if (!in_padded_view(e.pos, half)) { return; }
    let slot = atomicAdd(&draw_args.instance_count, 1u);
    visible_ids[slot] = i;
}

@compute @workgroup_size(64)
fn cs_sim_fx(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x;
    if (P.paused != 0u) { return; }

    if (i < P.proj_count) {
        var p: Projectile;
        p.pos = bolt_pos(i);
        p.life = 1.0;
        p.damage = 20.0;
        p.radius = 3.2;
        p.flags = 1u;
        let n = max(P.proj_count, 1u);
        let rate = 1.8 + f32(P.level) * 0.22;
        let age = fract(P.time * rate + f32(i) * 0.6180339);
        let waves = floor(P.time * rate);
        let ang = (f32(i) / f32(n)) * 6.2831853 + waves * 0.37;
        p.vel = vec2<f32>(cos(ang), sin(ang)) * (210.0 + f32(P.level) * 14.0);
        p.life = 1.0 - age;
        projectiles[i] = p;
    }

    if (i < P.gem_count) {
        var g = gems[i];
        if (g.alive > 0.5) {
            let d = P.player_pos - g.pos;
            let dist = length(d);
            if (dist < P.player_radius + 5.0) {
                g.alive = 0.0;
                atomicAdd(&stats.xp, 1u);
            } else if (dist < P.magnet_radius && dist > 0.001) {
                g.pos += (d / dist) * (220.0 + f32(scaled_level()) * 8.0) * P.dt;
            }
        }
        gems[i] = g;
    }

}

)";

inline constexpr char kRenderCode[] = R"(
struct SimParams {
    player_pos: vec2<f32>,
    dt: f32,
    time: f32,
    player_vel: vec2<f32>,
    zoom: f32,
    aspect: f32,
    chunk_size: f32,
    aura_radius: f32,
    player_radius: f32,
    knife_radius: f32,
    enemy_count: u32,
    grid_dim: u32,
    proj_count: u32,
    gem_count: u32,
    knife_count: u32,
    level: u32,
    paused: u32,
    seed: u32,
    player_hp: f32,
    magnet_radius: f32,
    spawn_radius: f32,
    shake: f32,
    show_grid: u32,
    vis_span_x: u32,
    vis_origin: vec2<i32>,
    fb_size: vec2<f32>,
    _pad2: vec2<f32>,
};

struct Enemy {
    pos: vec2<f32>,
    vel: vec2<f32>,
    hp: f32,
    radius: f32,
    kind: u32,
    flags: u32,
};

struct Projectile {
    pos: vec2<f32>,
    vel: vec2<f32>,
    life: f32,
    damage: f32,
    radius: f32,
    flags: u32,
};

struct Gem {
    pos: vec2<f32>,
    alive: f32,
    value: f32,
};

@group(0) @binding(0) var<uniform> P: SimParams;
@group(0) @binding(1) var<storage, read> enemies: array<Enemy>;
@group(0) @binding(2) var<storage, read> projectiles: array<Projectile>;
@group(0) @binding(3) var<storage, read> gems: array<Gem>;
@group(0) @binding(4) var atlas: texture_2d<f32>;
@group(0) @binding(5) var atlas_samp: sampler;
@group(0) @binding(6) var<storage, read> visible_ids: array<u32>;

fn enemy_max_hp(kind: u32) -> f32 {
    switch kind {
        case 0u: { return 18.0; }
        case 1u: { return 55.0; }
        default: { return 32.0; }
    }
}

fn knife_pos(k: u32) -> vec2<f32> {
    let n = max(P.knife_count, 1u);
    let ang = P.time * (2.4 + f32(P.level) * 0.12) + f32(k) * 6.2831853 / f32(n);
    let orbit = 28.0 + f32(P.level) * 1.5;
    return P.player_pos + vec2<f32>(cos(ang), sin(ang)) * orbit;
}

struct VSOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) color: vec4<f32>,
    @location(2) style: f32,
    @location(3) @interpolate(flat) tile: u32,
};

fn ppu() -> f32 {
    return max(floor(0.5 * max(P.fb_size.y, 1.0) * max(P.zoom, 0.0001) + 0.5), 1.0);
}

fn cam_px() -> vec2<f32> {
    return floor(P.player_pos * ppu() + vec2<f32>(0.5));
}

fn shake_px() -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return floor(vec2<f32>(P.shake * 0.002, P.shake * -0.0015) * 0.5 * fb + vec2<f32>(0.5));
}

fn world_to_pixel(world: vec2<f32>) -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return world * ppu() - cam_px() + 0.5 * fb + shake_px();
}

fn pixel_to_ndc(px: vec2<f32>) -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return (px / fb) * 2.0 - vec2<f32>(1.0);
}

fn world_to_clip(world: vec2<f32>) -> vec2<f32> {
    return pixel_to_ndc(floor(world_to_pixel(world) + vec2<f32>(0.5)));
}

fn sprite_depth(sort_y: f32, stable: u32) -> f32 {
    // Map visible camera Y to the depth buffer so top/bottom of the screen
    // keep distinct order instead of clamping into one band.
    let z_y = 0.5 + (sort_y - P.player_pos.y) * max(P.zoom, 0.0001) * 0.45;
    let tie = f32(stable % 32768u) / 32768.0 * (0.45 / max(P.fb_size.y, 1.0));
    return clamp(z_y + tie, 0.01, 0.98);
}

fn y_depth(sort_y: f32, stable: u32) -> f32 {
    return sprite_depth(sort_y, stable);
}

fn clip_sprite(center: vec2<f32>, corner: vec2<f32>, half_world: f32, stable: u32) -> vec4<f32> {
    let origin = floor(world_to_pixel(center) + vec2<f32>(0.5));
    let half_px = max(floor(half_world * ppu() + 0.5), 1.0);
    return vec4<f32>(pixel_to_ndc(origin + corner * half_px), sprite_depth(center.y, stable), 1.0);
}

fn clip_tile(t: vec2<i32>, corner: vec2<f32>, sort_y: f32) -> vec4<f32> {
    let p = ppu();
    let fb = max(P.fb_size, vec2<f32>(1.0));
    let tile_px = p * P.chunk_size;
    let origin = vec2<f32>(f32(t.x), f32(t.y)) * tile_px - cam_px() + 0.5 * fb + shake_px();
    let px = origin + (corner * 0.5 + vec2<f32>(0.5)) * tile_px;
    return vec4<f32>(pixel_to_ndc(px), y_depth(sort_y, 0u), 1.0);
}

fn quad_uv(vid: u32) -> vec2<f32> {
    let verts = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(-1.0, 1.0),
        vec2<f32>(-1.0, 1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0)
    );
    return verts[vid];
}

fn atlas_texel(id: u32, local: vec2<f32>) -> vec4<f32> {
    let col = i32(id % 12u);
    let row = i32(id / 12u);
    let lx = clamp(local.x, 0.0, 0.9999);
    let ly = clamp(1.0 - local.y, 0.0, 0.9999);
    let p = vec2<i32>(col * 16 + i32(lx * 16.0), row * 16 + i32(ly * 16.0));
    return textureLoad(atlas, p, 0);
}

fn vs_clear() -> VSOut {
    var o: VSOut;
    o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
    o.uv = vec2<f32>(0.0);
    o.color = vec4<f32>(1.0);
    o.style = 0.0;
    o.tile = 0u;
    return o;
}

fn enemy_tile(kind: u32) -> u32 {
    switch kind {
        case 0u: { return 120u; }
        case 1u: { return 108u; }
        default: { return 121u; }
    }
}

@vertex
fn vs_enemy(@builtin(vertex_index) vid: u32, @builtin(instance_index) iid: u32) -> VSOut {
    var o = vs_clear();
    o.style = 1.0;
    let e = enemies[visible_ids[iid]];
    if (e.hp <= 0.0) {
        o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
        return o;
    }
    let uv = quad_uv(vid);
    let half = select(8.0, 12.0, e.kind == 1u);
    let local = uv * 0.5 + vec2<f32>(0.5);
    o.clip = clip_sprite(e.pos, uv, half, visible_ids[iid] + 1u);
    o.uv = local;
    o.tile = enemy_tile(e.kind);
    let hurt = clamp(e.hp / enemy_max_hp(e.kind), 0.0, 1.0);
    o.color = vec4<f32>(1.0, 0.25 + 0.75 * hurt, 0.25 + 0.75 * hurt, 1.0);
    return o;
}

@vertex
fn vs_gem(@builtin(vertex_index) vid: u32, @builtin(instance_index) iid: u32) -> VSOut {
    var o = vs_clear();
    o.style = 2.0;
    if (iid >= P.gem_count) {
        o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
        return o;
    }
    let g = gems[iid];
    if (g.alive < 0.5) {
        o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
        return o;
    }
    let uv = quad_uv(vid);
    let c = world_to_clip(g.pos);
    if (abs(c.x) > 1.25 || abs(c.y) > 1.25) {
        o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
        return o;
    }
    o.clip = clip_sprite(g.pos, uv, 8.0, 700001u + iid);
    o.uv = uv * 0.5 + vec2<f32>(0.5);
    o.tile = 114u;
    o.color = vec4<f32>(1.0, 1.0, 1.0, 1.0);
    return o;
}

@vertex
fn vs_proj(@builtin(vertex_index) vid: u32, @builtin(instance_index) iid: u32) -> VSOut {
    var o = vs_clear();
    o.style = 3.0;
    let uv = quad_uv(vid);
    if (iid < P.proj_count) {
        let p = projectiles[iid];
        let fwd = normalize(p.vel + vec2<f32>(0.001, 0.0));
        let side = vec2<f32>(-fwd.y, fwd.x);
        let origin = floor(world_to_pixel(p.pos) + vec2<f32>(0.5));
        let off = (fwd * uv.y * 6.5 + side * uv.x * 1.6) * ppu();
        o.clip = vec4<f32>(pixel_to_ndc(origin + off), sprite_depth(p.pos.y, 600001u + iid), 1.0);
        o.uv = uv * 0.5 + vec2<f32>(0.5);
        o.tile = 129u;
        o.color = vec4<f32>(1.0, 0.95, 0.55, 1.0);
        return o;
    }
    let k = iid - P.proj_count;
    if (k < P.knife_count) {
        let kp = knife_pos(k);
        o.clip = clip_sprite(kp, uv, max(P.knife_radius, 5.0), 800001u + k);
        o.uv = uv * 0.5 + vec2<f32>(0.5);
        o.tile = 117u;
        o.color = vec4<f32>(0.85, 0.95, 1.0, 1.0);
        o.style = 2.0;
        return o;
    }
    o.clip = vec4<f32>(9.0, 9.0, 0.0, 1.0);
    return o;
}

@fragment
fn fs_sprite(in: VSOut) -> @location(0) vec4<f32> {
    let s = atlas_texel(in.tile, in.uv);
    if (s.a < 0.1) {
        discard;
    }
    return vec4<f32>(s.rgb * in.color.rgb, s.a * in.color.a);
}
)";

inline constexpr char kBgCode[] = R"(
struct SimParams {
    player_pos: vec2<f32>,
    dt: f32,
    time: f32,
    player_vel: vec2<f32>,
    zoom: f32,
    aspect: f32,
    chunk_size: f32,
    aura_radius: f32,
    player_radius: f32,
    knife_radius: f32,
    enemy_count: u32,
    grid_dim: u32,
    proj_count: u32,
    gem_count: u32,
    knife_count: u32,
    level: u32,
    paused: u32,
    seed: u32,
    player_hp: f32,
    magnet_radius: f32,
    spawn_radius: f32,
    shake: f32,
    show_grid: u32,
    vis_span_x: u32,
    vis_origin: vec2<i32>,
    fb_size: vec2<f32>,
    _pad2: vec2<f32>,
};

struct FlowCell {
    dir: vec2<f32>,
    dist: f32,
    wall: u32,
};

@group(0) @binding(0) var<uniform> P: SimParams;
@group(0) @binding(1) var atlas: texture_2d<f32>;
@group(0) @binding(2) var atlas_samp: sampler;
@group(0) @binding(3) var<storage, read> flow: array<FlowCell>;

struct VSOut {
    @builtin(position) clip: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) color: vec4<f32>,
    @location(2) uv_over: vec2<f32>,
    @location(3) @interpolate(flat) tile: u32,
    @location(4) @interpolate(flat) tile_over: u32,
};

fn ppu() -> f32 {
    return max(floor(0.5 * max(P.fb_size.y, 1.0) * max(P.zoom, 0.0001) + 0.5), 1.0);
}

fn cam_px() -> vec2<f32> {
    return floor(P.player_pos * ppu() + vec2<f32>(0.5));
}

fn shake_px() -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return floor(vec2<f32>(P.shake * 0.002, P.shake * -0.0015) * 0.5 * fb + vec2<f32>(0.5));
}

fn world_to_pixel(world: vec2<f32>) -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return world * ppu() - cam_px() + 0.5 * fb + shake_px();
}

fn pixel_to_ndc(px: vec2<f32>) -> vec2<f32> {
    let fb = max(P.fb_size, vec2<f32>(1.0));
    return (px / fb) * 2.0 - vec2<f32>(1.0);
}

fn world_to_clip(world: vec2<f32>) -> vec2<f32> {
    return pixel_to_ndc(floor(world_to_pixel(world) + vec2<f32>(0.5)));
}

fn sprite_depth(sort_y: f32, stable: u32) -> f32 {
    // Map visible camera Y to the depth buffer so top/bottom of the screen
    // keep distinct order instead of clamping into one band.
    let z_y = 0.5 + (sort_y - P.player_pos.y) * max(P.zoom, 0.0001) * 0.45;
    let tie = f32(stable % 32768u) / 32768.0 * (0.45 / max(P.fb_size.y, 1.0));
    return clamp(z_y + tie, 0.01, 0.98);
}

fn y_depth(sort_y: f32, stable: u32) -> f32 {
    return sprite_depth(sort_y, stable);
}

fn clip_sprite(center: vec2<f32>, corner: vec2<f32>, half_world: f32, stable: u32) -> vec4<f32> {
    let origin = floor(world_to_pixel(center) + vec2<f32>(0.5));
    let half_px = max(floor(half_world * ppu() + 0.5), 1.0);
    return vec4<f32>(pixel_to_ndc(origin + corner * half_px), sprite_depth(center.y, stable), 1.0);
}

fn clip_tile(t: vec2<i32>, corner: vec2<f32>, sort_y: f32) -> vec4<f32> {
    let p = ppu();
    let fb = max(P.fb_size, vec2<f32>(1.0));
    let tile_px = p * P.chunk_size;
    let origin = vec2<f32>(f32(t.x), f32(t.y)) * tile_px - cam_px() + 0.5 * fb + shake_px();
    let px = origin + (corner * 0.5 + vec2<f32>(0.5)) * tile_px;
    return vec4<f32>(pixel_to_ndc(px), y_depth(sort_y, 0u), 1.0);
}

fn imod(a: i32, m: i32) -> i32 {
    return ((a % m) + m) % m;
}

fn floor_div(a: i32, b: i32) -> i32 {
    return i32(floor(f32(a) / f32(b)));
}

fn world_tile(p: vec2<f32>) -> vec2<i32> {
    return vec2<i32>(i32(floor(p.x / P.chunk_size)), i32(floor(p.y / P.chunk_size)));
}

fn map_hash(x: i32, y: i32) -> u32 {
    var h = u32(x) * 747796405u + u32(y) * 1597334677u;
    h ^= h >> 16u;
    h *= 2246822519u;
    h ^= h >> 13u;
    return h;
}

struct MapFeature {
    room: u32,
    ruin: u32,
    x0: i32,
    y0: i32,
    x1: i32,
    y1: i32,
    dx0: i32,
    dy0: i32,
    dx1: i32,
    dy1: i32,
    rx0: i32,
    ry0: i32,
    rx1: i32,
    ry1: i32,
}

fn map_rect_has(x: i32, y: i32, x0: i32, y0: i32, x1: i32, y1: i32) -> bool {
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

fn map_feature(sx: i32, sy: i32) -> MapFeature {
    var f = MapFeature(0u, 0u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    if (sx == 0 && sy == 0) {
        return f;
    }
    let h = map_hash(sx, sy);
    if ((sx == 1 && sy == 0) || (h % 4u) == 0u) {
        f.room = 1u;
        let w = 10 + i32(h % 7u);
        let ht = 10 + i32((h >> 4u) % 7u);
        f.x0 = 3 + i32((h >> 8u) % u32(40 - w - 6));
        f.y0 = 3 + i32((h >> 16u) % u32(40 - ht - 6));
        f.x1 = f.x0 + w;
        f.y1 = f.y0 + ht;
        let side = i32((h >> 20u) % 4u);
        let span = select(ht, w, side == 0 || side == 2);
        let off = 2 + i32((h >> 22u) % u32(max(1, span - 6)));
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
        f.ruin = 1u;
        let len = 5 + i32((h >> 8u) % 5u);
        let vert = ((h >> 16u) & 1u) != 0u;
        let rx = 4 + i32((h >> 4u) % u32(40 - 14));
        let ry = 4 + i32((h >> 12u) % u32(40 - 14));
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

fn map_is_door(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    if (f.room == 0u) {
        return false;
    }
    return map_rect_has(t.x - sx * 40, t.y - sy * 40, f.dx0, f.dy0, f.dx1, f.dy1);
}

fn map_in_room(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    if (f.room == 0u) {
        return false;
    }
    let lx = t.x - sx * 40;
    let ly = t.y - sy * 40;
    return lx > f.x0 && lx < f.x1 - 1 && ly > f.y0 && ly < f.y1 - 1;
}

fn map_structure_wall(t: vec2<i32>) -> bool {
    let sx = floor_div(t.x, 40);
    let sy = floor_div(t.y, 40);
    let f = map_feature(sx, sy);
    let lx = t.x - sx * 40;
    let ly = t.y - sy * 40;
    if (f.room != 0u) {
        let on_ring = lx >= f.x0 && lx < f.x1 && ly >= f.y0 && ly < f.y1 &&
            (lx == f.x0 || lx == f.x1 - 1 || ly == f.y0 || ly == f.y1 - 1);
        if (on_ring && !map_rect_has(lx, ly, f.dx0, f.dy0, f.dx1, f.dy1)) {
            return true;
        }
    }
    return f.ruin != 0u && map_rect_has(lx, ly, f.rx0, f.ry0, f.rx1, f.ry1);
}

fn map_is_pillar_base(t: vec2<i32>) -> bool {
    if (t.x >= -2 && t.x <= 2 && t.y >= -2 && t.y <= 2) {
        return false;
    }
    let north = t + vec2<i32>(0, 1);
    if (map_structure_wall(t) || map_structure_wall(north)) {
        return false;
    }
    if (map_in_room(t) || map_in_room(north) || map_is_door(t) || map_is_door(north)) {
        return false;
    }
    if ((map_hash(t.x, t.y + 1) % 61u) == 0u) {
        return false;
    }
    return (map_hash(t.x, t.y) % 61u) == 0u;
}

fn is_wall_tile(t: vec2<i32>) -> bool {
    return map_structure_wall(t) || map_is_pillar_base(t);
}

fn map_walkable(t: vec2<i32>) -> bool {
    return !is_wall_tile(t);
}

fn map_ground_id(t: vec2<i32>) -> u32 {
    let h = map_hash(t.x, t.y);
    if ((h % 17u) == 0u) {
        return 42u;
    }
    if ((h % 8u) == 0u) {
        return 49u;
    }
    return 48u;
}

fn map_tile_id(t: vec2<i32>) -> u32 {
    if (map_is_pillar_base(t)) {
        return map_ground_id(t);
    }
    if (!map_walkable(t)) {
        return 40u;
    }
    if (map_in_room(t)) {
        return 0u;
    }
    return map_ground_id(t);
}

fn map_overlay_id(t: vec2<i32>) -> u32 {
    if (!map_walkable(t) || map_in_room(t) || map_is_door(t)) {
        return 0u;
    }
    if (map_is_pillar_base(t + vec2<i32>(0, -1))) {
        return 0u;
    }
    let h = map_hash(t.x, t.y);
    if ((h % 37u) == 0u) {
        return 64u;
    }
    if ((h % 37u) == 1u) {
        return 65u;
    }
    return 0u;
}

fn atlas_texel(id: u32, local: vec2<f32>) -> vec4<f32> {
    let col = i32(id % 12u);
    let row = i32(id / 12u);
    let lx = clamp(local.x, 0.0, 0.9999);
    let ly = clamp(1.0 - local.y, 0.0, 0.9999);
    let p = vec2<i32>(col * 16 + i32(lx * 16.0), row * 16 + i32(ly * 16.0));
    return textureLoad(atlas, p, 0);
}

fn vs_clear() -> VSOut {
    var o: VSOut;
    o.clip = vec4<f32>(9.0, 9.0, 1.0, 1.0);
    o.uv = vec2<f32>(0.0);
    o.color = vec4<f32>(1.0);
    o.uv_over = vec2<f32>(0.0);
    o.tile = 0u;
    o.tile_over = 0u;
    return o;
}

@vertex
fn vs_tile(@builtin(vertex_index) vid: u32, @builtin(instance_index) iid: u32) -> VSOut {
    var o = vs_clear();
    var verts = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(-1.0, 1.0),
        vec2<f32>(-1.0, 1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0)
    );
    let uv = verts[vid];
    let span = max(P.vis_span_x, 1u);
    let gx = i32(iid % span) + P.vis_origin.x;
    let gy = i32(iid / span) + P.vis_origin.y;
    let half = i32(P.grid_dim / 2u);
    let t = world_tile(P.player_pos) + vec2<i32>(gx - half, gy - half);
    let center = (vec2<f32>(f32(t.x), f32(t.y)) + vec2<f32>(0.5, 0.5)) * P.chunk_size;
    let local = uv * 0.5 + vec2<f32>(0.5, 0.5);
    var clip = clip_tile(t, uv, center.y);
    clip.z = 0.999;
    o.clip = clip;
    let id = map_tile_id(t);
    o.uv = local;
    o.tile = id;
    let oid = map_overlay_id(t);
    o.tile_over = oid;
    o.uv_over = local;
    o.color = vec4<f32>(1.0, 1.0, 1.0, 1.0);
    if (P.show_grid == 2u) {
        let gxc = clamp(gx, 0, i32(P.grid_dim) - 1);
        let gyc = clamp(gy, 0, i32(P.grid_dim) - 1);
        let fi = u32(gyc) * P.grid_dim + u32(gxc);
        let f = flow[fi];
        o.color = vec4<f32>(0.5 + 0.5 * f.dir.x, 0.5 + 0.5 * f.dir.y, 0.35, 1.0);
        if (f.wall != 0u) {
            o.color = vec4<f32>(0.15, 0.08, 0.08, 1.0);
        }
    } else if (P.show_grid == 1u) {
        let edge = max(abs(uv.x), abs(uv.y));
        if (edge > 0.92) {
            o.color = vec4<f32>(0.55, 0.28, 0.85, 1.0);
        }
    }
    return o;
}

@vertex
fn vs_player(@builtin(vertex_index) vid: u32) -> VSOut {
    var o = vs_clear();
    var verts = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(-1.0, 1.0),
        vec2<f32>(-1.0, 1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0)
    );
    let uv = verts[vid];
    o.clip = clip_sprite(P.player_pos, uv, 8.0, 0u);
    o.uv = uv * 0.5 + vec2<f32>(0.5, 0.5);
    o.tile = 99u;
    o.tile_over = 0u;
    o.color = vec4<f32>(1.0, 1.0, 1.0, 1.0);
    o.uv_over = vec2<f32>(0.0, 0.0);
    return o;
}

fn vis_tile_of(iid: u32) -> vec2<i32> {
    let span = max(P.vis_span_x, 1u);
    let gx = i32(iid % span) + P.vis_origin.x;
    let gy = i32(iid / span) + P.vis_origin.y;
    let half = i32(P.grid_dim / 2u);
    return world_tile(P.player_pos) + vec2<i32>(gx - half, gy - half);
}

fn player_behind_pillar(base_t: vec2<i32>) -> bool {
    let col_x = (f32(base_t.x) + 0.5) * P.chunk_size;
    let base_y0 = f32(base_t.y) * P.chunk_size;
    let top_y1 = f32(base_t.y + 2) * P.chunk_size;
    let p = P.player_pos;
    if (abs(p.x - col_x) > P.player_radius + P.chunk_size * 0.45) {
        return false;
    }
    if (p.y < base_y0) {
        return false;
    }
    if (p.y > top_y1 + P.player_radius) {
        return false;
    }
    return true;
}

@vertex
fn vs_pillar(@builtin(vertex_index) vid: u32, @builtin(instance_index) iid: u32) -> VSOut {
    var o = vs_clear();
    var verts = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(-1.0, 1.0),
        vec2<f32>(-1.0, 1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0)
    );
    let tile_i = iid / 2u;
    let is_top = (iid & 1u) != 0u;
    let t = vis_tile_of(tile_i);
    if (!map_is_pillar_base(t)) {
        o.clip = vec4<f32>(9.0, 9.0, 1.0, 1.0);
        o.uv_over = vec2<f32>(-1.0, -1.0);
        return o;
    }
    let uv = verts[vid];
    let base_c = (vec2<f32>(f32(t.x), f32(t.y)) + vec2<f32>(0.5, 0.5)) * P.chunk_size;
    var id = 75u;
    var tt = t;
    if (is_top) {
        tt.y += 1;
        id = 63u;
    }
    var z = y_depth(base_c.y - P.chunk_size * 0.5, 1u);
    if (is_top) {
        z = max(z - 0.00015, 0.01);
    }
    var clip = clip_tile(tt, uv, base_c.y);
    clip.z = z;
    o.clip = clip;
    o.uv = uv * 0.5 + vec2<f32>(0.5, 0.5);
    o.tile = id;
    o.tile_over = 0u;
    o.uv_over = vec2<f32>(0.0, 0.0);
    var a = 1.0;
    if (player_behind_pillar(t)) {
        a = 0.38;
    }
    o.color = vec4<f32>(1.0, 1.0, 1.0, a);
    return o;
}

@fragment
fn fs_tile(in: VSOut) -> @location(0) vec4<f32> {
    let g = atlas_texel(in.tile, in.uv);
    var rgb = g.rgb;
    if (in.tile_over != 0u) {
        let o = atlas_texel(in.tile_over, in.uv);
        rgb = mix(g.rgb, o.rgb, o.a);
    }
    return vec4<f32>(rgb * in.color.rgb, 1.0);
}

@fragment
fn fs_player(in: VSOut) -> @location(0) vec4<f32> {
    let s = atlas_texel(in.tile, in.uv);
    if (s.a < 0.1) {
        discard;
    }
    var tint = vec3<f32>(1.0, 1.0, 1.0);
    if (P.player_hp < 30.0) {
        let t = clamp(P.player_hp / 30.0, 0.0, 1.0);
        tint = vec3<f32>(1.0, 0.35 + 0.65 * t, 0.35 + 0.65 * t);
    }
    return vec4<f32>(s.rgb * in.color.rgb * tint, s.a);
}

@fragment
fn fs_pillar(in: VSOut) -> @location(0) vec4<f32> {
    let s = atlas_texel(in.tile, in.uv);
    if (s.a < 0.1) {
        discard;
    }
    return vec4<f32>(s.rgb * in.color.rgb, s.a * in.color.a);
}
)";
