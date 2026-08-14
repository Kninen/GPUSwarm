#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <webgpu/webgpu.h>

struct GLFWwindow;

struct GpuContext {
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUSurface surface = nullptr;
    WGPUTextureFormat surface_format = WGPUTextureFormat_BGRA8Unorm;
    WGPUPresentMode present_mode = WGPUPresentMode_Fifo;
    uint32_t width = 1280;
    uint32_t height = 720;
    std::string adapter_name;
    std::string present_name;
    int present_choice = 0;
    bool adapter_failed = false;
    bool device_failed = false;
    int boot_phase = 0; // 0 idle, 1 adapter, 2 device, 3 ready, -1 failed
    int adapter_attempt = 0;

    bool init(GLFWwindow* window, uint32_t w, uint32_t h);
    bool begin(GLFWwindow* window, uint32_t w, uint32_t h);
    void poll_boot();
    bool boot_ready() const { return boot_phase == 3; }
    bool boot_failed() const { return boot_phase < 0; }
    void configure_surface(uint32_t w, uint32_t h);
    bool cycle_present_mode();
    void tick();
    void wait();
    void shutdown();
};

WGPUStringView gpu_sv(const char* s);
WGPUShaderModule gpu_create_shader(WGPUDevice device, const char* code, const char* label);
WGPUBuffer gpu_create_buffer(WGPUDevice device, uint64_t size, WGPUBufferUsage usage, const char* label);
WGPUBuffer gpu_create_buffer_with_data(WGPUDevice device, WGPUQueue queue, const void* data,
                                       uint64_t size, WGPUBufferUsage usage, const char* label);

struct GpuTexture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    WGPUSampler sampler = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    void release();
};

bool gpu_load_texture_rgba8(WGPUDevice device, WGPUQueue queue, const char* path, GpuTexture* out);

#if defined(__EMSCRIPTEN__)
// CSS size × devicePixelRatio so 1 framebuffer pixel maps to 1 screen pixel.
void gpu_web_canvas_pixels(uint32_t* out_w, uint32_t* out_h);
#endif

#ifndef WGPU_DEPTH_SLICE_UNDEFINED
#define WGPU_DEPTH_SLICE_UNDEFINED (0xffffffffu)
#endif
#ifndef WGPU_WHOLE_SIZE
#define WGPU_WHOLE_SIZE (0xffffffffffffffffull)
#endif
