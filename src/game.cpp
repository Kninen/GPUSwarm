#include "game.hpp"
#include "shaders.hpp"
#include "sim.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <GLFW/glfw3.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

namespace {

constexpr uint32_t kMaxEnemies = 500000;
constexpr uint32_t kGrid = 128;
constexpr uint32_t kMaxProj = 64;
constexpr uint32_t kMaxGems = 8192;
constexpr uint32_t kMaxKnives = 16;

struct alignas(16) SimParams {
    float player_pos[2];
    float dt;
    float time;
    float player_vel[2];
    float zoom;
    float aspect;
    float chunk_size;
    float aura_radius;
    float player_radius;
    float knife_radius;
    uint32_t enemy_count;
    uint32_t grid_dim;
    uint32_t proj_count;
    uint32_t gem_count;
    uint32_t knife_count;
    uint32_t level;
    uint32_t paused;
    uint32_t seed;
    float player_hp;
    float magnet_radius;
    float spawn_radius;
    float shake;
    uint32_t show_grid;
    uint32_t vis_span_x;
    int32_t vis_origin[2];
    float fb_size[2];
    float _pad2[2] = {0, 0};
};
static_assert(sizeof(SimParams) == 128, "SimParams WGSL layout");

struct Enemy {
    float pos[2];
    float vel[2];
    float hp;
    float radius;
    uint32_t kind;
    uint32_t flags;
};
static_assert(sizeof(Enemy) == 32);

struct Projectile {
    float pos[2];
    float vel[2];
    float life;
    float damage;
    float radius;
    uint32_t flags;
};
static_assert(sizeof(Projectile) == 32);

struct Gem {
    float pos[2];
    float alive;
    float value;
};
static_assert(sizeof(Gem) == 16);

struct Stats {
    uint32_t kills;
    uint32_t hits;
    uint32_t xp;
    uint32_t alive;
};

struct FlowCell {
    float dir[2];
    float dist;
    uint32_t wall;
};
static_assert(sizeof(FlowCell) == 16);

constexpr uint32_t kFlowRelaxIters = 32;

WGPUBindGroupLayoutEntry buf_entry(uint32_t binding, WGPUShaderStage vis,
                                   WGPUBufferBindingType type, uint64_t min_size) {
    WGPUBindGroupLayoutEntry e = {};
    e.binding = binding;
    e.visibility = vis;
    e.buffer.type = type;
    e.buffer.minBindingSize = min_size;
    return e;
}

WGPUBindGroupEntry bg_entry(uint32_t binding, WGPUBuffer buffer) {
    WGPUBindGroupEntry e = {};
    e.binding = binding;
    e.buffer = buffer;
    e.offset = 0;
    e.size = WGPU_WHOLE_SIZE;
    return e;
}

WGPUBindGroupLayoutEntry tex_entry(uint32_t binding, WGPUShaderStage vis) {
    WGPUBindGroupLayoutEntry e = {};
    e.binding = binding;
    e.visibility = vis;
    e.texture.sampleType = WGPUTextureSampleType_Float;
    e.texture.viewDimension = WGPUTextureViewDimension_2D;
    e.texture.multisampled = false;
    return e;
}

WGPUBindGroupLayoutEntry samp_entry(uint32_t binding, WGPUShaderStage vis) {
    WGPUBindGroupLayoutEntry e = {};
    e.binding = binding;
    e.visibility = vis;
    e.sampler.type = WGPUSamplerBindingType_Filtering;
    return e;
}

WGPUBindGroupEntry tex_bg(uint32_t binding, WGPUTextureView view) {
    WGPUBindGroupEntry e = {};
    e.binding = binding;
    e.textureView = view;
    return e;
}

WGPUBindGroupEntry samp_bg(uint32_t binding, WGPUSampler sampler) {
    WGPUBindGroupEntry e = {};
    e.binding = binding;
    e.sampler = sampler;
    return e;
}

std::string find_atlas() {
    std::vector<std::string> paths;
#ifdef __EMSCRIPTEN__
    paths.emplace_back("/assets/atlas.png");
    paths.emplace_back("assets/atlas.png");
#else
#ifdef CHUNK_ASSET_DIR
    paths.emplace_back(std::string(CHUNK_ASSET_DIR) + "/atlas.png");
#endif
    paths.emplace_back("assets/atlas.png");
    paths.emplace_back("../assets/atlas.png");
    paths.emplace_back("../../assets/atlas.png");
    paths.emplace_back("../../../assets/atlas.png");
#endif
    for (const auto& p : paths) {
        if (FILE* f = std::fopen(p.c_str(), "rb")) {
            std::fclose(f);
            return p;
        }
    }
#ifdef __EMSCRIPTEN__
    return "/assets/atlas.png";
#else
    return "assets/atlas.png";
#endif
}

WGPUBlendState blend_alpha() {
    WGPUBlendState b = {};
    b.color.operation = WGPUBlendOperation_Add;
    b.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    b.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    b.alpha.operation = WGPUBlendOperation_Add;
    b.alpha.srcFactor = WGPUBlendFactor_One;
    b.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    return b;
}

WGPUBlendState blend_add() {
    WGPUBlendState b = {};
    b.color.operation = WGPUBlendOperation_Add;
    b.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    b.color.dstFactor = WGPUBlendFactor_One;
    b.alpha.operation = WGPUBlendOperation_Add;
    b.alpha.srcFactor = WGPUBlendFactor_One;
    b.alpha.dstFactor = WGPUBlendFactor_One;
    return b;
}

WGPUComputePipeline make_compute(WGPUDevice device, WGPUPipelineLayout layout,
                                 WGPUShaderModule shader, const char* entry, const char* label) {
    WGPUComputePipelineDescriptor d = {};
    d.label = gpu_sv(label);
    d.layout = layout;
    d.compute.module = shader;
    d.compute.entryPoint = gpu_sv(entry);
    return wgpuDeviceCreateComputePipeline(device, &d);
}

WGPURenderPipeline make_render(WGPUDevice device, WGPUPipelineLayout layout, WGPUShaderModule shader,
                               WGPUTextureFormat format, const char* vs, const char* fs,
                               const WGPUBlendState* blend, const char* label) {
    WGPUColorTargetState ct = {};
    ct.format = format;
    ct.writeMask = WGPUColorWriteMask_All;
    ct.blend = blend;

    WGPUFragmentState frag = {};
    frag.module = shader;
    frag.entryPoint = gpu_sv(fs);
    frag.targetCount = 1;
    frag.targets = &ct;

    WGPUStencilFaceState face = {};
    face.compare = WGPUCompareFunction_Always;
    face.failOp = WGPUStencilOperation_Keep;
    face.depthFailOp = WGPUStencilOperation_Keep;
    face.passOp = WGPUStencilOperation_Keep;

    WGPUDepthStencilState ds = {};
    ds.format = WGPUTextureFormat_Depth24Plus;
    ds.depthWriteEnabled = WGPUOptionalBool_True;
    ds.depthCompare = WGPUCompareFunction_Less;
    ds.stencilFront = face;
    ds.stencilBack = face;
    ds.stencilReadMask = 0xffffffffu;
    ds.stencilWriteMask = 0xffffffffu;

    WGPURenderPipelineDescriptor d = {};
    d.label = gpu_sv(label);
    d.layout = layout;
    d.vertex.module = shader;
    d.vertex.entryPoint = gpu_sv(vs);
    d.fragment = &frag;
    d.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    d.primitive.cullMode = WGPUCullMode_None;
    d.primitive.frontFace = WGPUFrontFace_CCW;
    d.depthStencil = &ds;
    d.multisample.count = 1;
    d.multisample.mask = 0xffffffffu;
    return wgpuDeviceCreateRenderPipeline(device, &d);
}

} // namespace

bool Game::init(GLFWwindow* window, GpuContext* gpu) {
    (void)window;
    gpu_ = gpu;
    workers_ = std::make_unique<WorkerPool>();
    width_ = gpu->width;
    height_ = gpu->height;
    std::printf("Compiling shaders...\n");
    std::fflush(stdout);

    compute_shader_ = gpu_create_shader(gpu_->device, kShaderCode, "compute");
    render_shader_ = gpu_create_shader(gpu_->device, kRenderCode, "render");
    bg_shader_ = gpu_create_shader(gpu_->device, kBgCode, "bg");
    if (!compute_shader_ || !render_shader_ || !bg_shader_) return false;

    if (!create_pipelines()) return false;
    std::printf("Pipelines OK, creating buffers...\n");
    std::fflush(stdout);
    if (!create_buffers()) return false;

    const std::string atlas_path = find_atlas();
    std::printf("Loading atlas %s\n", atlas_path.c_str());
    std::fflush(stdout);
    if (!gpu_load_texture_rgba8(gpu_->device, gpu_->queue, atlas_path.c_str(), &atlas_)) {
        return false;
    }

    WGPUBindGroupEntry e_tiles[] = {
        bg_entry(0, buf_params_),
        tex_bg(1, atlas_.view),
        samp_bg(2, atlas_.sampler),
        bg_entry(3, buf_flow_),
    };
    WGPUBindGroupEntry e_all[] = {
        bg_entry(0, buf_params_),
        bg_entry(1, buf_enemies_),
        bg_entry(2, buf_proj_),
        bg_entry(3, buf_gems_),
        tex_bg(4, atlas_.view),
        samp_bg(5, atlas_.sampler),
        bg_entry(6, buf_visible_),
    };
    bg_bg_ = bind_pipeline(p_bg_, e_tiles, 4);
    bg_player_ = bind_pipeline(p_player_, e_tiles, 4);
    bg_enemy_ = bind_pipeline(p_enemy_, e_all, 7);
    bg_gem_ = bind_pipeline(p_gem_, e_all, 7);
    bg_proj_ = bind_pipeline(p_proj_, e_all, 7);
    if (!bg_bg_ || !bg_enemy_ || !bg_gem_ || !bg_proj_ || !bg_player_) return false;

    compute_bg_ = make_compute_bind();
    cull_bg_ = make_cull_bind();
    if (!compute_bg_ || !cull_bg_) return false;

    ensure_depth(width_, height_);

    restart();
    std::printf("Workers: %u CPU threads, %u GPU workgroups (256 wide) for %u enemies\n",
                workers_->thread_count(), (kMaxEnemies + 255) / 256, kMaxEnemies);
    return true;
}

bool Game::create_pipelines() {
    WGPUDevice device = gpu_->device;
    const auto compute_vis = static_cast<WGPUShaderStage>(WGPUShaderStage_Compute);
    const auto render_vis =
        static_cast<WGPUShaderStage>(WGPUShaderStage_Vertex | WGPUShaderStage_Fragment);

    WGPUBindGroupLayoutEntry c_entries[8] = {
        buf_entry(0, compute_vis, WGPUBufferBindingType_Uniform, sizeof(SimParams)),
        buf_entry(1, compute_vis, WGPUBufferBindingType_Storage, sizeof(Enemy) * kMaxEnemies),
        buf_entry(2, compute_vis, WGPUBufferBindingType_Storage, sizeof(Projectile) * kMaxProj),
        buf_entry(3, compute_vis, WGPUBufferBindingType_Storage, sizeof(Gem) * kMaxGems),
        buf_entry(4, compute_vis, WGPUBufferBindingType_Storage, sizeof(uint32_t) * kGrid * kGrid),
        buf_entry(5, compute_vis, WGPUBufferBindingType_Storage, sizeof(uint32_t) * kMaxEnemies),
        buf_entry(6, compute_vis, WGPUBufferBindingType_Storage, sizeof(Stats)),
        buf_entry(7, compute_vis, WGPUBufferBindingType_Storage, sizeof(FlowCell) * kGrid * kGrid),
    };
    WGPUBindGroupLayoutDescriptor c_bgl = {};
    c_bgl.label = gpu_sv("compute_bgl");
    c_bgl.entryCount = 8;
    c_bgl.entries = c_entries;
    compute_bgl_ = wgpuDeviceCreateBindGroupLayout(device, &c_bgl);

    WGPUBindGroupLayoutEntry r_entries[7] = {
        buf_entry(0, render_vis, WGPUBufferBindingType_Uniform, sizeof(SimParams)),
        buf_entry(1, render_vis, WGPUBufferBindingType_ReadOnlyStorage, sizeof(Enemy) * kMaxEnemies),
        buf_entry(2, render_vis, WGPUBufferBindingType_ReadOnlyStorage, sizeof(Projectile) * kMaxProj),
        buf_entry(3, render_vis, WGPUBufferBindingType_ReadOnlyStorage, sizeof(Gem) * kMaxGems),
        tex_entry(4, render_vis),
        samp_entry(5, render_vis),
        buf_entry(6, render_vis, WGPUBufferBindingType_ReadOnlyStorage, sizeof(uint32_t) * kMaxEnemies),
    };
    WGPUBindGroupLayoutDescriptor r_bgl = {};
    r_bgl.label = gpu_sv("render_bgl");
    r_bgl.entryCount = 7;
    r_bgl.entries = r_entries;
    render_bgl_ = wgpuDeviceCreateBindGroupLayout(device, &r_bgl);

    WGPUPipelineLayoutDescriptor c_pl = {};
    c_pl.bindGroupLayoutCount = 1;
    c_pl.bindGroupLayouts = &compute_bgl_;
    compute_pl_ = wgpuDeviceCreatePipelineLayout(device, &c_pl);

    WGPUPipelineLayoutDescriptor r_pl = {};
    r_pl.bindGroupLayoutCount = 1;
    r_pl.bindGroupLayouts = &render_bgl_;
    render_pl_ = wgpuDeviceCreatePipelineLayout(device, &r_pl);

    p_clear_ = make_compute(device, compute_pl_, compute_shader_, "cs_clear", "clear");
    p_hash_ = make_compute(device, compute_pl_, compute_shader_, "cs_hash", "hash");
    p_sim_ = make_compute(device, compute_pl_, compute_shader_, "cs_sim_enemies", "sim");
    p_fx_ = make_compute(device, compute_pl_, compute_shader_, "cs_sim_fx", "fx");
    p_flow_init_ = make_compute(device, compute_pl_, compute_shader_, "cs_flow_init", "flow_init");
    p_flow_relax_ = make_compute(device, compute_pl_, compute_shader_, "cs_flow_relax", "flow_relax");
    p_flow_vec_ = make_compute(device, compute_pl_, compute_shader_, "cs_flow_vector", "flow_vec");

    WGPUBindGroupLayoutEntry cull_entries[4] = {
        buf_entry(0, compute_vis, WGPUBufferBindingType_Uniform, sizeof(SimParams)),
        buf_entry(1, compute_vis, WGPUBufferBindingType_Storage, sizeof(Enemy) * kMaxEnemies),
        buf_entry(8, compute_vis, WGPUBufferBindingType_Storage, sizeof(uint32_t) * kMaxEnemies),
        buf_entry(9, compute_vis, WGPUBufferBindingType_Storage, 16),
    };
    WGPUBindGroupLayoutDescriptor cull_bgl = {};
    cull_bgl.label = gpu_sv("cull_bgl");
    cull_bgl.entryCount = 4;
    cull_bgl.entries = cull_entries;
    cull_bgl_ = wgpuDeviceCreateBindGroupLayout(device, &cull_bgl);
    WGPUPipelineLayoutDescriptor cull_pl = {};
    cull_pl.bindGroupLayoutCount = 1;
    cull_pl.bindGroupLayouts = &cull_bgl_;
    cull_pl_ = wgpuDeviceCreatePipelineLayout(device, &cull_pl);
    p_cull_ = make_compute(device, cull_pl_, compute_shader_, "cs_cull", "cull");

    WGPUBlendState alpha = blend_alpha();
    WGPUBlendState add = blend_add();
    const WGPUTextureFormat fmt = gpu_->surface_format;

    WGPUBindGroupLayoutEntry t_entries[4] = {
        buf_entry(0, render_vis, WGPUBufferBindingType_Uniform, sizeof(SimParams)),
        tex_entry(1, render_vis),
        samp_entry(2, render_vis),
        buf_entry(3, render_vis, WGPUBufferBindingType_ReadOnlyStorage, sizeof(FlowCell) * kGrid * kGrid),
    };
    WGPUBindGroupLayoutDescriptor t_bgl = {};
    t_bgl.label = gpu_sv("tile_bgl");
    t_bgl.entryCount = 4;
    t_bgl.entries = t_entries;
    tile_bgl_ = wgpuDeviceCreateBindGroupLayout(device, &t_bgl);
    WGPUPipelineLayoutDescriptor t_pl = {};
    t_pl.bindGroupLayoutCount = 1;
    t_pl.bindGroupLayouts = &tile_bgl_;
    tile_pl_ = wgpuDeviceCreatePipelineLayout(device, &t_pl);

    p_bg_ = make_render(device, tile_pl_, bg_shader_, fmt, "vs_tile", "fs_tile", nullptr, "tiles");
    p_player_ = make_render(device, tile_pl_, bg_shader_, fmt, "vs_player", "fs_player", &alpha,
                            "player");
    p_pillar_ = make_render(device, tile_pl_, bg_shader_, fmt, "vs_pillar", "fs_pillar", &alpha,
                            "pillar");
    p_enemy_ = make_render(device, render_pl_, render_shader_, fmt, "vs_enemy", "fs_sprite", &alpha,
                           "enemy");
    p_gem_ = make_render(device, render_pl_, render_shader_, fmt, "vs_gem", "fs_sprite", &alpha, "gem");
    p_proj_ = make_render(device, render_pl_, render_shader_, fmt, "vs_proj", "fs_sprite", &add, "proj");

    if (!p_clear_ || !p_hash_ || !p_sim_ || !p_fx_ || !p_flow_init_ || !p_flow_relax_ ||
        !p_flow_vec_ || !p_cull_ || !p_bg_ || !p_enemy_ || !p_gem_ || !p_proj_ || !p_player_ ||
        !p_pillar_) {
        std::fprintf(stderr,
                     "Pipeline create failed: clear=%d hash=%d sim=%d fx=%d flowi=%d flowr=%d "
                     "flowv=%d cull=%d bg=%d enemy=%d gem=%d proj=%d player=%d pillar=%d\n",
                     int(!!p_clear_), int(!!p_hash_), int(!!p_sim_), int(!!p_fx_),
                     int(!!p_flow_init_), int(!!p_flow_relax_), int(!!p_flow_vec_), int(!!p_cull_),
                     int(!!p_bg_), int(!!p_enemy_), int(!!p_gem_), int(!!p_proj_), int(!!p_player_),
                     int(!!p_pillar_));
        return false;
    }
    return true;
}

bool Game::create_buffers() {
    WGPUDevice device = gpu_->device;
    buf_params_ = gpu_create_buffer(device, sizeof(SimParams),
                                    WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, "params");
    buf_enemies_ = gpu_create_buffer(device, sizeof(Enemy) * kMaxEnemies,
                                     WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst |
                                         WGPUBufferUsage_CopySrc,
                                     "enemies");
    buf_proj_ = gpu_create_buffer(device, sizeof(Projectile) * kMaxProj,
                                  WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "proj");
    buf_gems_ = gpu_create_buffer(device, sizeof(Gem) * kMaxGems,
                                  WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "gems");
    buf_chunks_ = gpu_create_buffer(device, sizeof(uint32_t) * kGrid * kGrid,
                                    WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "chunks");
    buf_next_ = gpu_create_buffer(device, sizeof(uint32_t) * kMaxEnemies,
                                  WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "next");
    buf_stats_ = gpu_create_buffer(device, sizeof(Stats),
                                   WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst |
                                       WGPUBufferUsage_CopySrc,
                                   "stats");
    buf_stats_read_ = gpu_create_buffer(device, sizeof(Stats),
                                        WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, "stats_read");
    buf_flow_ = gpu_create_buffer(device, sizeof(FlowCell) * kGrid * kGrid,
                                  WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "flow");
    buf_visible_ = gpu_create_buffer(device, sizeof(uint32_t) * kMaxEnemies,
                                     WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, "visible");
    buf_indirect_ = gpu_create_buffer(device, 256,
                                      WGPUBufferUsage_Indirect | WGPUBufferUsage_Storage |
                                          WGPUBufferUsage_CopyDst,
                                      "draw_indirect");
    return buf_params_ && buf_enemies_ && buf_proj_ && buf_gems_ && buf_chunks_ && buf_next_ &&
           buf_stats_ && buf_stats_read_ && buf_flow_ && buf_visible_ && buf_indirect_;
}

WGPUBindGroup Game::make_compute_bind() {
    WGPUBindGroupEntry entries[8] = {
        bg_entry(0, buf_params_), bg_entry(1, buf_enemies_), bg_entry(2, buf_proj_),
        bg_entry(3, buf_gems_),   bg_entry(4, buf_chunks_),  bg_entry(5, buf_next_),
        bg_entry(6, buf_stats_),  bg_entry(7, buf_flow_),
    };
    WGPUBindGroupDescriptor d = {};
    d.layout = compute_bgl_;
    d.entryCount = 8;
    d.entries = entries;
    d.label = gpu_sv("compute_bg");
    return wgpuDeviceCreateBindGroup(gpu_->device, &d);
}

WGPUBindGroup Game::make_cull_bind() {
    WGPUBindGroupEntry entries[4] = {
        bg_entry(0, buf_params_),
        bg_entry(1, buf_enemies_),
        bg_entry(8, buf_visible_),
        bg_entry(9, buf_indirect_),
    };
    WGPUBindGroupDescriptor d = {};
    d.layout = cull_bgl_;
    d.entryCount = 4;
    d.entries = entries;
    d.label = gpu_sv("cull_bg");
    return wgpuDeviceCreateBindGroup(gpu_->device, &d);
}

WGPUBindGroup Game::bind_pipeline(WGPURenderPipeline pipe, const WGPUBindGroupEntry* entries,
                                  uint32_t count) {
    WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(pipe, 0);
    WGPUBindGroupDescriptor d = {};
    d.layout = layout;
    d.entryCount = count;
    d.entries = entries;
    d.label = gpu_sv("render_bg");
    return wgpuDeviceCreateBindGroup(gpu_->device, &d);
}

void Game::restart() {
    player_x_ = kMapStart;
    player_y_ = kMapStart;
    player_vx_ = 0;
    player_vy_ = 0;
    player_hp_ = kPlayerMaxHp;
    invuln_ = 1.0f;
    shake_ = 0;
    time_ = 0;
    xp_ = 0;
    kills_ = 0;
    alive_ = 0;
    level_ = 1;
    dead_ = false;
    paused_ = false;
    seed_ += 0x9e3779b9u;
    enemy_count_ = 0;
    spawn_accum_ = 0.f;
    flow_valid_ = false;

    std::vector<Enemy> host(kMaxEnemies);
    workers_->wait_idle();
    wgpuQueueWriteBuffer(gpu_->queue, buf_enemies_, 0, host.data(), host.size() * sizeof(Enemy));

    Stats zero{};
    wgpuQueueWriteBuffer(gpu_->queue, buf_stats_, 0, &zero, sizeof(zero));
    std::vector<Gem> gems(kMaxGems);
    wgpuQueueWriteBuffer(gpu_->queue, buf_gems_, 0, gems.data(), gems.size() * sizeof(Gem));
}

void Game::resize(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return;
    width_ = w;
    height_ = h;
    gpu_->configure_surface(w, h);
    ensure_depth(w, h);
}

void Game::ensure_depth(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || !gpu_ || !gpu_->device) return;
    if (depth_view_ && depth_w_ == w && depth_h_ == h) return;
    if (depth_view_) wgpuTextureViewRelease(depth_view_);
    if (depth_tex_) wgpuTextureRelease(depth_tex_);
    depth_view_ = nullptr;
    depth_tex_ = nullptr;

    WGPUTextureDescriptor td = {};
    td.label = gpu_sv("depth");
    td.usage = WGPUTextureUsage_RenderAttachment;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {w, h, 1};
    td.format = WGPUTextureFormat_Depth24Plus;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    depth_tex_ = wgpuDeviceCreateTexture(gpu_->device, &td);
    if (!depth_tex_) return;

    WGPUTextureViewDescriptor vd = {};
    vd.format = WGPUTextureFormat_Depth24Plus;
    vd.dimension = WGPUTextureViewDimension_2D;
    vd.mipLevelCount = 1;
    vd.arrayLayerCount = 1;
    vd.aspect = WGPUTextureAspect_All;
    depth_view_ = wgpuTextureCreateView(depth_tex_, &vd);
    depth_w_ = w;
    depth_h_ = h;
}

void Game::on_scroll(double yoff) {
    if (yoff == 0.0) return;
    zoom_ *= std::pow(1.18f, float(yoff));
    const float aspect = height_ > 0 ? float(width_) / float(height_) : 1.f;
    const float cover = float(kGrid / 2u) * kChunkSize * 0.90f;
    const float min_zoom = std::max(kZoomMin, aspect / cover);
    zoom_ = clamp_pixel_zoom(zoom_, float(height_), min_zoom, kZoomMax);
}

void Game::write_params() {
    SimParams p{};
    p.player_pos[0] = player_x_;
    p.player_pos[1] = player_y_;
    p.dt = dt_;
    p.time = time_;
    p.player_vel[0] = player_vx_;
    p.player_vel[1] = player_vy_;
    p.zoom = zoom_;
    p.aspect = height_ > 0 ? float(width_) / float(height_) : 1.f;
    p.fb_size[0] = float(std::max(1u, width_));
    p.fb_size[1] = float(std::max(1u, height_));
    p.chunk_size = kChunkSize;
    p.player_radius = kPlayerRadius;
    p.knife_radius = 4.0f;
    p.enemy_count = enemy_count_;
    p.grid_dim = kGrid;
    p.proj_count = std::min(24u + level_ * 4u, kMaxProj);
    p.gem_count = kMaxGems;
    p.knife_count = std::min(4u + level_, kMaxKnives);
    if (test_aura_only_) {
        p.proj_count = 0;
        p.knife_count = 0;
    }
    p.level = level_;
    p.paused = (paused_ || dead_) ? 1u : 0u;
    p.seed = seed_;
    p.player_hp = player_hp_;
    p.spawn_radius = spawn_rim(zoom_, p.aspect);
    p.aura_radius = std::min(18.f + float(level_) * 2.2f, p.spawn_radius * 0.20f);
    p.magnet_radius = std::min(38.f + float(level_) * 2.5f, p.spawn_radius * 0.16f);
    p.shake = shake_;
    p.show_grid = show_grid_;
    const int half = int(kGrid / 2);
    const int rad_x =
        std::clamp(int(std::ceil(camera_half_width(zoom_, p.aspect) / kChunkSize)) + 1, 1, half);
    const int rad_y =
        std::clamp(int(std::ceil(camera_half_height(zoom_) / kChunkSize)) + 1, 1, half);
    const int x0 = std::max(0, half - rad_x);
    const int y0 = std::max(0, half - rad_y);
    const int x1 = std::min(int(kGrid), half + rad_x + 1);
    const int y1 = std::min(int(kGrid), half + rad_y + 1);
    p.vis_span_x = uint32_t(std::max(1, x1 - x0));
    p.vis_origin[0] = x0;
    p.vis_origin[1] = y0;
    tile_instances_ = p.vis_span_x * uint32_t(std::max(1, y1 - y0));
    wgpuQueueWriteBuffer(gpu_->queue, buf_params_, 0, &p, sizeof(p));
    const uint32_t draw_zero[4] = {6u, 0u, 0u, 0u};
    wgpuQueueWriteBuffer(gpu_->queue, buf_indirect_, 0, draw_zero, sizeof(draw_zero));
}

void Game::update(GLFWwindow* window, float dt) {
    dt = std::clamp(dt, 1.f / 1000.f, 1.f / 30.f);
    dt_ = dt;
    fps_accum_ += dt;
    fps_frames_++;
    if (fps_accum_ >= 0.25f) {
        fps_ = float(fps_frames_) / fps_accum_;
        fps_accum_ = 0;
        fps_frames_ = 0;
    }

    auto pressed = [&](int key) { return glfwGetKey(window, key) == GLFW_PRESS; };

    static bool prev[16]{};
    auto tap = [&](int slot, int key) {
        const bool now = pressed(key);
        const bool hit = now && !prev[slot];
        prev[slot] = now;
        return hit;
    };

    if (tap(0, GLFW_KEY_ESCAPE)) wants_close_ = true;
    if (tap(1, GLFW_KEY_SPACE)) paused_ = !paused_;
    if (tap(2, GLFW_KEY_R)) restart();
    if (tap(3, GLFW_KEY_G)) show_grid_ = (show_grid_ + 1u) % 3u;
    if (tap(4, GLFW_KEY_V)) gpu_->cycle_present_mode();
    if (tap(5, GLFW_KEY_1)) enemy_target_ = 50000;
    if (tap(6, GLFW_KEY_2)) enemy_target_ = 200000;
    if (tap(7, GLFW_KEY_3)) enemy_target_ = kMaxEnemies;
    if (pressed(GLFW_KEY_MINUS) || pressed(GLFW_KEY_KP_SUBTRACT)) zoom_ *= std::pow(0.35f, dt);
    if (pressed(GLFW_KEY_EQUAL) || pressed(GLFW_KEY_KP_ADD)) zoom_ *= std::pow(2.8f, dt);
    const float aspect = height_ > 0 ? float(width_) / float(height_) : 1.f;
    const float cover = float(kGrid / 2u) * kChunkSize * 0.90f;
    const float min_zoom = std::max(kZoomMin, aspect / cover);
    zoom_ = clamp_pixel_zoom(zoom_, float(height_), min_zoom, kZoomMax);

    if (!paused_ && !dead_) {
        time_ += dt;
        float ax = 0, ay = 0;
        if (pressed(GLFW_KEY_W) || pressed(GLFW_KEY_UP)) ay += 1;
        if (pressed(GLFW_KEY_S) || pressed(GLFW_KEY_DOWN)) ay -= 1;
        if (pressed(GLFW_KEY_A) || pressed(GLFW_KEY_LEFT)) ax -= 1;
        if (pressed(GLFW_KEY_D) || pressed(GLFW_KEY_RIGHT)) ax += 1;
        const float len = std::sqrt(ax * ax + ay * ay);
        const float spd = (pressed(GLFW_KEY_LEFT_SHIFT) || pressed(GLFW_KEY_RIGHT_SHIFT)) ? 165.f
                                                                                           : 98.f;
        if (len > 0.001f) {
            ax /= len;
            ay /= len;
        }
        player_vx_ = ax * spd;
        player_vy_ = ay * spd;
        const float nx = player_x_ + player_vx_ * dt;
        const float ny = player_y_ + player_vy_ * dt;
        if (!is_wall_world(nx, player_y_)) player_x_ = nx;
        if (!is_wall_world(player_x_, ny)) player_y_ = ny;

        PlayerCombat pc{player_hp_, invuln_, dead_};
        if (player_apply_hits(pc, last_hits_, dt)) {
            shake_ = 4.f;
        }
        player_hp_ = pc.hp;
        invuln_ = pc.invuln;
        dead_ = pc.dead;
        last_hits_ = 0;
        if (dead_) paused_ = true;
        shake_ = std::max(0.f, shake_ - dt * 8.f);
        level_ = 1 + xp_ / kXpPerLevel;
        if (level_ > kMaxLevel) level_ = kMaxLevel;
        if (enemy_count_ < enemy_target_) {
            if (enemy_count_ < kSpawnStart) enemy_count_ = std::min(kSpawnStart, enemy_target_);
            spawn_accum_ += spawn_rate(time_) * dt;
            const uint32_t add = uint32_t(spawn_accum_);
            spawn_accum_ -= float(add);
            const uint32_t room = enemy_target_ - enemy_count_;
            enemy_count_ += std::min(add, room);
        }
    }
    if (enemy_count_ > enemy_target_) enemy_count_ = enemy_target_;

    write_params();

    char line[512];
    std::snprintf(line, sizeof(line),
                  "GPU Swarm   FPS %.0f %s   HP %.0f/%.0f   LV %u   XP %u   Kills %u   Alive %u / %u\n"
                  "GPU %s   present %s   CPU workers %u   GPU workgroups %u   chunks %ux%u %s",
                  fps_, fps_ >= 143.f ? "[144]" : (fps_ >= 59.f ? "[60]" : "[LOW]"), player_hp_,
                  kPlayerMaxHp, level_, xp_, kills_, alive_, enemy_target_, gpu_->adapter_name.c_str(),
                  gpu_->present_name.c_str(), workers_->thread_count(),
                  (enemy_count_ + 255) / 256, kGrid, kGrid,
                  show_grid_ == 2 ? "FLOW" : (show_grid_ == 1 ? "GRID" : ""));
    hud_text_ = line;
    if (dead_) hud_text_ += "\nYOU DIED — press R";
    else if (paused_) hud_text_ += "\nPAUSED";

#if defined(__EMSCRIPTEN__)
    EM_ASM(
        {
            var el = document.getElementById('overlay');
            if (el) el.innerText = UTF8ToString($0);
        },
        hud_text_.c_str());
#endif
}

void Game::render() {
    WGPUSurfaceTexture surf = {};
    wgpuSurfaceGetCurrentTexture(gpu_->surface, &surf);
    switch (surf.status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
        break;
    case WGPUSurfaceGetCurrentTextureStatus_Timeout:
    case WGPUSurfaceGetCurrentTextureStatus_Outdated:
    case WGPUSurfaceGetCurrentTextureStatus_Lost:
        if (surf.texture) wgpuTextureRelease(surf.texture);
        gpu_->configure_surface(width_, height_);
        return;
    default:
        if (surf.texture) wgpuTextureRelease(surf.texture);
        return;
    }

    WGPUTextureView view = wgpuTextureCreateView(surf.texture, nullptr);
    ensure_depth(width_, height_);
    if (!depth_view_) {
        wgpuTextureViewRelease(view);
        wgpuTextureRelease(surf.texture);
        return;
    }
    WGPUCommandEncoderDescriptor ed = {};
    ed.label = gpu_sv("frame");
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(gpu_->device, &ed);

    encode_compute(enc);

    if (!map_pending_) {
        wgpuCommandEncoderCopyBufferToBuffer(enc, buf_stats_, 0, buf_stats_read_, 0, sizeof(Stats));
    }

    WGPURenderPassColorAttachment ca = {};
    ca.view = view;
    ca.loadOp = WGPULoadOp_Clear;
    ca.storeOp = WGPUStoreOp_Store;
    ca.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    ca.clearValue = WGPUColor{0.05, 0.03, 0.08, 1.0};
    WGPURenderPassDepthStencilAttachment da = {};
    da.view = depth_view_;
    da.depthLoadOp = WGPULoadOp_Clear;
    da.depthStoreOp = WGPUStoreOp_Discard;
    da.depthClearValue = 1.0f;
    da.stencilLoadOp = WGPULoadOp_Undefined;
    da.stencilStoreOp = WGPUStoreOp_Undefined;
    WGPURenderPassDescriptor rd = {};
    rd.colorAttachmentCount = 1;
    rd.colorAttachments = &ca;
    rd.depthStencilAttachment = &da;
    WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
    wgpuRenderPassEncoderSetPipeline(rp, p_bg_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_bg_, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 6, tile_instances_, 0, 0);

    wgpuRenderPassEncoderSetPipeline(rp, p_gem_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_gem_, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 6, kMaxGems, 0, 0);

    wgpuRenderPassEncoderSetPipeline(rp, p_enemy_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_enemy_, 0, nullptr);
    wgpuRenderPassEncoderDrawIndirect(rp, buf_indirect_, 0);

    wgpuRenderPassEncoderSetPipeline(rp, p_proj_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_proj_, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 6, kMaxProj + kMaxKnives, 0, 0);

    wgpuRenderPassEncoderSetPipeline(rp, p_player_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_player_, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 6, 1, 0, 0);

    wgpuRenderPassEncoderSetPipeline(rp, p_pillar_);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, bg_bg_, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 6, tile_instances_ * 2u, 0, 0);

    wgpuRenderPassEncoderEnd(rp);
    wgpuRenderPassEncoderRelease(rp);

    WGPUCommandBufferDescriptor cbd = {};
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, &cbd);
    wgpuQueueSubmit(gpu_->queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);

#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(gpu_->surface);
#endif
    wgpuTextureViewRelease(view);
    wgpuTextureRelease(surf.texture);

    if (!map_pending_) {
        map_pending_ = true;
        WGPUBufferMapCallbackInfo cb = {};
        cb.mode = WGPUCallbackMode_AllowSpontaneous;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void* u1, void*) {
            static_cast<Game*>(u1)->on_stats_mapped(status);
        };
        cb.userdata1 = this;
        wgpuBufferMapAsync(buf_stats_read_, WGPUMapMode_Read, 0, sizeof(Stats), cb);
    }

    gpu_->tick();
}

void Game::encode_compute(WGPUCommandEncoder enc) {
    auto dispatch = [&](WGPUComputePipeline pipe, WGPUBindGroup bg, uint32_t groups) {
        if (groups == 0) return;
        WGPUComputePassDescriptor pd = {};
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &pd);
        wgpuComputePassEncoderSetPipeline(pass, pipe);
        wgpuComputePassEncoderSetBindGroup(pass, 0, bg, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, groups, 1, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    };

    const uint32_t enemy_groups = (enemy_count_ + 255) / 256;
    const uint32_t chunk_groups = (kGrid * kGrid + 255) / 256;
    const uint32_t fx_groups = (std::max(kMaxProj, kMaxGems) + 63) / 64;
    const bool sim_on = !paused_ && !dead_;

    if (sim_on) {
        const int tx = int(std::floor(player_x_ / kChunkSize));
        const int ty = int(std::floor(player_y_ / kChunkSize));
        if (!flow_valid_ || tx != flow_tx_ || ty != flow_ty_) {
            const float aspect = height_ > 0 ? float(width_) / float(height_) : 1.f;
            const float need = spawn_rim(zoom_, aspect) * 0.6f / kChunkSize + 4.f;
            const uint32_t flow_iters =
                std::clamp(uint32_t(std::ceil(need)), 8u, kFlowRelaxIters);
            dispatch(p_flow_init_, compute_bg_, chunk_groups);
            for (uint32_t i = 0; i < flow_iters; i++) dispatch(p_flow_relax_, compute_bg_, chunk_groups);
            dispatch(p_flow_vec_, compute_bg_, chunk_groups);
            flow_valid_ = true;
            flow_tx_ = tx;
            flow_ty_ = ty;
        }
        dispatch(p_clear_, compute_bg_, chunk_groups);
        dispatch(p_hash_, compute_bg_, enemy_groups);
        dispatch(p_sim_, compute_bg_, enemy_groups);
        dispatch(p_fx_, compute_bg_, fx_groups);
    }

    dispatch(p_cull_, cull_bg_, enemy_groups);
}

bool Game::run_self_test() {
    constexpr uint32_t n = 6;
    constexpr uint64_t enemy_bytes = n * sizeof(Enemy);

    enemy_count_ = n;
    enemy_target_ = n;
    paused_ = false;
    dead_ = false;
    player_x_ = kMapStart;
    player_y_ = kMapStart;
    player_hp_ = kPlayerMaxHp;
    invuln_ = 0;
    time_ = 0;
    dt_ = 1.f / 60.f;
    level_ = 1;
    seed_ = 1;
    map_pending_ = true; // skip async HUD map during the test
    flow_valid_ = false;

    test_aura_only_ = true;
    std::vector<Enemy> host(n);
    for (uint32_t i = 0; i < n; i++) {
        host[i] = {};
        host[i].kind = i % 3;
        host[i].pos[0] = kMapStart + 5.f;
        host[i].pos[1] = kMapStart;
        host[i].hp = enemy_max_hp(host[i].kind);
        host[i].radius = enemy_radius(host[i].kind);
        host[i].flags = 1;
    }
    wgpuQueueWriteBuffer(gpu_->queue, buf_enemies_, 0, host.data(), enemy_bytes);
    Stats zero{};
    wgpuQueueWriteBuffer(gpu_->queue, buf_stats_, 0, &zero, sizeof(zero));

    WGPUBuffer enemy_read = gpu_create_buffer(gpu_->device, enemy_bytes,
                                              WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst,
                                              "test_enemies");
    if (!enemy_read) {
        std::fprintf(stderr, "self-test: staging buffer failed\n");
        return false;
    }

    auto submit_sim = [&](bool copy_enemies) {
        write_params();
        WGPUCommandEncoderDescriptor ed = {};
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(gpu_->device, &ed);
        encode_compute(enc);
        wgpuCommandEncoderCopyBufferToBuffer(enc, buf_stats_, 0, buf_stats_read_, 0, sizeof(Stats));
        if (copy_enemies) {
            wgpuCommandEncoderCopyBufferToBuffer(enc, buf_enemies_, 0, enemy_read, 0, enemy_bytes);
        }
        WGPUCommandBufferDescriptor cbd = {};
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, &cbd);
        wgpuQueueSubmit(gpu_->queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        gpu_->wait();
        time_ += dt_;
    };

    struct MapWait {
        WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
        bool done = false;
    };

    auto map_copy = [&](WGPUBuffer buf, void* dst, uint64_t size) -> bool {
        MapWait wait{};
        WGPUBufferMapCallbackInfo cb = {};
        cb.mode = WGPUCallbackMode_AllowSpontaneous;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void* u1, void*) {
            auto* w = static_cast<MapWait*>(u1);
            w->status = status;
            w->done = true;
        };
        cb.userdata1 = &wait;
        wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, size, cb);
        for (int i = 0; i < 2000 && !wait.done; i++) gpu_->wait();
        if (!wait.done || wait.status != WGPUMapAsyncStatus_Success) {
            if (wait.done) wgpuBufferUnmap(buf);
            return false;
        }
        const void* raw = wgpuBufferGetConstMappedRange(buf, 0, size);
        if (!raw) {
            wgpuBufferUnmap(buf);
            return false;
        }
        std::memcpy(dst, raw, size_t(size));
        wgpuBufferUnmap(buf);
        return true;
    };

    for (int i = 0; i < 2; i++) submit_sim(false);
    submit_sim(true);

    std::vector<Enemy> after(n);
    Stats st{};
    if (!map_copy(enemy_read, after.data(), enemy_bytes) ||
        !map_copy(buf_stats_read_, &st, sizeof(st))) {
        std::fprintf(stderr, "self-test: GPU readback failed\n");
        wgpuBufferRelease(enemy_read);
        return false;
    }

    int damaged_kinds = 0;
    bool saw[3]{};
    for (uint32_t i = 0; i < n; i++) {
        const float mx = enemy_max_hp(after[i].kind);
        if (after[i].kind < 3 && after[i].hp < mx - 0.5f) {
            if (!saw[after[i].kind]) {
                saw[after[i].kind] = true;
                damaged_kinds++;
            }
        }
    }

    PlayerCombat pc{kPlayerMaxHp, 0.f, false};
    const bool player_hurt = player_apply_hits(pc, st.hits, dt_);
    const uint32_t hits_near = st.hits;

    test_aura_only_ = false;
    for (int i = 0; i < 90; i++) submit_sim(false);
    submit_sim(true);
    if (!map_copy(buf_stats_read_, &st, sizeof(st))) {
        std::fprintf(stderr, "self-test: stats readback failed\n");
        wgpuBufferRelease(enemy_read);
        return false;
    }

    wgpuBufferRelease(enemy_read);

    std::printf("self-test: damaged_kinds=%d kills=%u hits=%u xp=%u player_hurt=%d hp=%.0f\n",
                damaged_kinds, st.kills, hits_near, st.xp, int(player_hurt), pc.hp);
    std::fflush(stdout);

    bool ok = true;
    if (damaged_kinds < 3) {
        std::fprintf(stderr, "self-test FAIL: not all enemy kinds took damage (%d/3)\n",
                     damaged_kinds);
        ok = false;
    }
    if (st.kills == 0) {
        std::fprintf(stderr, "self-test FAIL: no kills recorded\n");
        ok = false;
    }
    if (hits_near == 0 || !player_hurt || pc.hp >= kPlayerMaxHp) {
        std::fprintf(stderr, "self-test FAIL: player did not take contact damage (hits=%u)\n",
                     hits_near);
        ok = false;
    }
    if (ok) std::printf("self-test PASS\n");
    return ok;
}

void Game::on_stats_mapped(WGPUMapAsyncStatus status) {
    if (status == WGPUMapAsyncStatus_Success) {
        const void* raw = wgpuBufferGetConstMappedRange(buf_stats_read_, 0, sizeof(Stats));
        if (raw) {
            const auto* s = static_cast<const Stats*>(raw);
            kills_ = s->kills;
            last_hits_ = s->hits;
            xp_ = s->xp;
            alive_ = s->alive;
        }
        wgpuBufferUnmap(buf_stats_read_);
    }
    map_pending_ = false;
}

void Game::shutdown() {
    if (compute_bg_) wgpuBindGroupRelease(compute_bg_);
    if (cull_bg_) wgpuBindGroupRelease(cull_bg_);
    if (bg_bg_) wgpuBindGroupRelease(bg_bg_);
    if (bg_enemy_) wgpuBindGroupRelease(bg_enemy_);
    if (bg_gem_) wgpuBindGroupRelease(bg_gem_);
    if (bg_proj_) wgpuBindGroupRelease(bg_proj_);
    if (bg_player_) wgpuBindGroupRelease(bg_player_);
    if (p_clear_) wgpuComputePipelineRelease(p_clear_);
    if (p_hash_) wgpuComputePipelineRelease(p_hash_);
    if (p_sim_) wgpuComputePipelineRelease(p_sim_);
    if (p_fx_) wgpuComputePipelineRelease(p_fx_);
    if (p_flow_init_) wgpuComputePipelineRelease(p_flow_init_);
    if (p_flow_relax_) wgpuComputePipelineRelease(p_flow_relax_);
    if (p_flow_vec_) wgpuComputePipelineRelease(p_flow_vec_);
    if (p_cull_) wgpuComputePipelineRelease(p_cull_);
    if (p_bg_) wgpuRenderPipelineRelease(p_bg_);
    if (p_enemy_) wgpuRenderPipelineRelease(p_enemy_);
    if (p_gem_) wgpuRenderPipelineRelease(p_gem_);
    if (p_proj_) wgpuRenderPipelineRelease(p_proj_);
    if (p_player_) wgpuRenderPipelineRelease(p_player_);
    if (p_pillar_) wgpuRenderPipelineRelease(p_pillar_);
    if (compute_pl_) wgpuPipelineLayoutRelease(compute_pl_);
    if (render_pl_) wgpuPipelineLayoutRelease(render_pl_);
    if (tile_pl_) wgpuPipelineLayoutRelease(tile_pl_);
    if (cull_pl_) wgpuPipelineLayoutRelease(cull_pl_);
    if (compute_bgl_) wgpuBindGroupLayoutRelease(compute_bgl_);
    if (render_bgl_) wgpuBindGroupLayoutRelease(render_bgl_);
    if (tile_bgl_) wgpuBindGroupLayoutRelease(tile_bgl_);
    if (cull_bgl_) wgpuBindGroupLayoutRelease(cull_bgl_);
    if (compute_shader_) wgpuShaderModuleRelease(compute_shader_);
    if (render_shader_) wgpuShaderModuleRelease(render_shader_);
    if (bg_shader_) wgpuShaderModuleRelease(bg_shader_);
    if (buf_params_) wgpuBufferRelease(buf_params_);
    if (buf_enemies_) wgpuBufferRelease(buf_enemies_);
    if (buf_proj_) wgpuBufferRelease(buf_proj_);
    if (buf_gems_) wgpuBufferRelease(buf_gems_);
    if (buf_chunks_) wgpuBufferRelease(buf_chunks_);
    if (buf_next_) wgpuBufferRelease(buf_next_);
    if (buf_stats_) wgpuBufferRelease(buf_stats_);
    if (buf_stats_read_) wgpuBufferRelease(buf_stats_read_);
    if (buf_flow_) wgpuBufferRelease(buf_flow_);
    if (buf_visible_) wgpuBufferRelease(buf_visible_);
    if (buf_indirect_) wgpuBufferRelease(buf_indirect_);
    if (depth_view_) wgpuTextureViewRelease(depth_view_);
    if (depth_tex_) wgpuTextureRelease(depth_tex_);
    depth_view_ = nullptr;
    depth_tex_ = nullptr;
    atlas_.release();
}
