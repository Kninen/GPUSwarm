#pragma once

#include "gpu.hpp"
#include "workers.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct GLFWwindow;

class Game {
public:
    bool init(GLFWwindow* window, GpuContext* gpu);
    void resize(uint32_t w, uint32_t h);
    void update(GLFWwindow* window, float dt);
    void render();
    void shutdown();
    void on_stats_mapped(WGPUMapAsyncStatus status);
    bool run_self_test();

    const std::string& hud() const { return hud_text_; }
    bool wants_close() const { return wants_close_; }
    void on_scroll(double yoff);

private:
    bool create_pipelines();
    bool create_buffers();
    void write_params();
    void restart();
    void encode_compute(WGPUCommandEncoder enc);
    void ensure_depth(uint32_t w, uint32_t h);
    WGPUBindGroup make_compute_bind();
    WGPUBindGroup make_cull_bind();
    WGPUBindGroup bind_pipeline(WGPURenderPipeline pipe, const WGPUBindGroupEntry* entries,
                                uint32_t count);

    GpuContext* gpu_ = nullptr;
    std::unique_ptr<WorkerPool> workers_;

    WGPUShaderModule compute_shader_ = nullptr;
    WGPUShaderModule render_shader_ = nullptr;
    WGPUShaderModule bg_shader_ = nullptr;
    WGPUBindGroupLayout compute_bgl_ = nullptr;
    WGPUBindGroupLayout render_bgl_ = nullptr;
    WGPUPipelineLayout compute_pl_ = nullptr;
    WGPUPipelineLayout render_pl_ = nullptr;
    WGPUComputePipeline p_clear_ = nullptr;
    WGPUComputePipeline p_hash_ = nullptr;
    WGPUComputePipeline p_sim_ = nullptr;
    WGPUComputePipeline p_fx_ = nullptr;
    WGPUComputePipeline p_flow_init_ = nullptr;
    WGPUComputePipeline p_flow_relax_ = nullptr;
    WGPUComputePipeline p_flow_vec_ = nullptr;
    WGPURenderPipeline p_bg_ = nullptr;
    WGPURenderPipeline p_enemy_ = nullptr;
    WGPURenderPipeline p_gem_ = nullptr;
    WGPURenderPipeline p_proj_ = nullptr;
    WGPURenderPipeline p_player_ = nullptr;
    WGPURenderPipeline p_pillar_ = nullptr;
    WGPUBindGroupLayout tile_bgl_ = nullptr;
    WGPUPipelineLayout tile_pl_ = nullptr;
    WGPUBindGroupLayout cull_bgl_ = nullptr;
    WGPUPipelineLayout cull_pl_ = nullptr;
    WGPUComputePipeline p_cull_ = nullptr;
    WGPUBindGroup compute_bg_ = nullptr;
    WGPUBindGroup cull_bg_ = nullptr;
    WGPUBindGroup bg_bg_ = nullptr;
    WGPUBindGroup bg_enemy_ = nullptr;
    WGPUBindGroup bg_gem_ = nullptr;
    WGPUBindGroup bg_proj_ = nullptr;
    WGPUBindGroup bg_player_ = nullptr;

    WGPUBuffer buf_params_ = nullptr;
    WGPUBuffer buf_enemies_ = nullptr;
    WGPUBuffer buf_proj_ = nullptr;
    WGPUBuffer buf_gems_ = nullptr;
    WGPUBuffer buf_chunks_ = nullptr;
    WGPUBuffer buf_next_ = nullptr;
    WGPUBuffer buf_stats_ = nullptr;
    WGPUBuffer buf_stats_read_ = nullptr;
    WGPUBuffer buf_flow_ = nullptr;
    WGPUBuffer buf_visible_ = nullptr;
    WGPUBuffer buf_indirect_ = nullptr;
    GpuTexture atlas_;
    WGPUTexture depth_tex_ = nullptr;
    WGPUTextureView depth_view_ = nullptr;
    uint32_t depth_w_ = 0;
    uint32_t depth_h_ = 0;

    uint32_t enemy_count_ = 0;
    uint32_t enemy_target_ = 500000;
    uint32_t width_ = 1280;
    uint32_t height_ = 720;

    float player_x_ = 0.f;
    float player_y_ = 0.f;
    float player_vx_ = 0.f;
    float player_vy_ = 0.f;
    float player_hp_ = 100.f;
    float invuln_ = 0.f;
    float shake_ = 0.f;
    float time_ = 0.f;
    float dt_ = 1.f / 144.f;
    float zoom_ = 0.009f;
    uint32_t xp_ = 0;
    uint32_t kills_ = 0;
    uint32_t alive_ = 0;
    uint32_t level_ = 1;
    uint32_t seed_ = 1;
    bool paused_ = false;
    bool dead_ = false;
    uint32_t show_grid_ = 0;
    bool wants_close_ = false;
    bool map_pending_ = false;
    uint32_t last_hits_ = 0;
    bool test_aura_only_ = false;
    float spawn_accum_ = 0.f;
    uint32_t tile_instances_ = 16384;
    bool flow_valid_ = false;
    int flow_tx_ = 0;
    int flow_ty_ = 0;

    float fps_ = 0.f;
    float fps_accum_ = 0.f;
    int fps_frames_ = 0;
    std::string hud_text_;
};
