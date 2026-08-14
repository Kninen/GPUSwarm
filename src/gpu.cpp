#include "gpu.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "stb_image.h"

#include <GLFW/glfw3.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#endif

#if defined(_WIN32)
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
#else
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#endif

#if defined(WEBGPU_BACKEND_WGPU)
#include <webgpu/wgpu.h>
#endif

WGPUStringView gpu_sv(const char* s) {
#ifdef WGPU_STRLEN
    return WGPUStringView{s, WGPU_STRLEN};
#else
    return WGPUStringView{s, s ? std::strlen(s) : 0};
#endif
}

#if defined(__EMSCRIPTEN__)
static void web_status(const char* msg) {
    std::fprintf(stderr, "%s\n", msg);
    std::fflush(stderr);
}
#else
static void web_status(const char* msg) {
    std::fprintf(stderr, "%s\n", msg);
    std::fflush(stderr);
}
#endif

static WGPUSurface create_surface(WGPUInstance instance, GLFWwindow* window) {
#if defined(__EMSCRIPTEN__)
    WGPUSurfaceDescriptor desc = {};
#if defined(WEBGPU_BACKEND_EMDAWNWEBGPU)
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector from_canvas = {};
    from_canvas.chain.sType = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector;
    from_canvas.selector = gpu_sv("#canvas");
    desc.nextInChain = &from_canvas.chain;
    desc.label = gpu_sv("canvas");
#else
    WGPUSurfaceDescriptorFromCanvasHTMLSelector from_canvas = {};
    from_canvas.chain.sType = WGPUSType_SurfaceDescriptorFromCanvasHTMLSelector;
    from_canvas.selector = "#canvas";
    desc.nextInChain = &from_canvas.chain;
#endif
    return wgpuInstanceCreateSurface(instance, &desc);
#elif defined(_WIN32)
    WGPUSurfaceSourceWindowsHWND from_hwnd = {};
    from_hwnd.chain.sType = WGPUSType_SurfaceSourceWindowsHWND;
    from_hwnd.hinstance = GetModuleHandle(nullptr);
    from_hwnd.hwnd = glfwGetWin32Window(window);
    WGPUSurfaceDescriptor desc = {};
    desc.nextInChain = &from_hwnd.chain;
    desc.label = gpu_sv("hwnd");
    return wgpuInstanceCreateSurface(instance, &desc);
#elif defined(__APPLE__)
    (void)instance;
    (void)window;
    std::fprintf(stderr, "macOS surface is not wired in this demo (Windows / Linux / Web).\n");
    return nullptr;
#else
    WGPUSurfaceSourceXlibWindow from_x11 = {};
    from_x11.chain.sType = WGPUSType_SurfaceSourceXlibWindow;
    from_x11.display = glfwGetX11Display();
    from_x11.window = glfwGetX11Window(window);
    WGPUSurfaceDescriptor desc = {};
    desc.nextInChain = &from_x11.chain;
    desc.label = gpu_sv("x11");
    return wgpuInstanceCreateSurface(instance, &desc);
#endif
}

static void pump_instance(WGPUInstance instance) {
#if defined(__EMSCRIPTEN__)
    (void)instance;
    emscripten_sleep(10);
#elif defined(WEBGPU_BACKEND_WGPU)
    (void)instance;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
#else
    if (instance) wgpuInstanceProcessEvents(instance);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
#endif
}

static void on_uncaptured_error(WGPUDevice const*, WGPUErrorType type, WGPUStringView message,
                                void*, void*) {
    const char* t = "unknown";
    if (type == WGPUErrorType_Validation) t = "validation";
    else if (type == WGPUErrorType_OutOfMemory) t = "oom";
    else if (type == WGPUErrorType_Internal) t = "internal";
    else if (type == WGPUErrorType_Unknown) t = "unknown";
    char buf[1024];
    std::snprintf(buf, sizeof(buf), "[webgpu %s] %.*s", t, (int)message.length,
                  message.data ? message.data : "");
    web_status(buf);
}

static void on_adapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message,
                       void* userdata1, void*) {
    auto* ctx = static_cast<GpuContext*>(userdata1);
    if (status == WGPURequestAdapterStatus_Success) {
        ctx->adapter = adapter;
        ctx->adapter_failed = false;
    } else {
        ctx->adapter = nullptr;
        ctx->adapter_failed = true;
        char buf[512];
        std::snprintf(buf, sizeof(buf), "RequestAdapter failed: %.*s", (int)message.length,
                      message.data ? message.data : "");
        web_status(buf);
    }
}

static void on_device(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message,
                      void* userdata1, void*) {
    auto* ctx = static_cast<GpuContext*>(userdata1);
    if (status == WGPURequestDeviceStatus_Success) {
        ctx->device = device;
        ctx->device_failed = false;
    } else {
        ctx->device = nullptr;
        ctx->device_failed = true;
        char buf[512];
        std::snprintf(buf, sizeof(buf), "RequestDevice failed: %.*s", (int)message.length,
                      message.data ? message.data : "");
        web_status(buf);
    }
}

static void submit_adapter_request(GpuContext* ctx, WGPUSurface surface, WGPUFeatureLevel level) {
    ctx->adapter = nullptr;
    ctx->adapter_failed = false;
    WGPURequestAdapterOptions adapter_opts = {};
    adapter_opts.compatibleSurface = surface;
    adapter_opts.powerPreference = WGPUPowerPreference_HighPerformance;
    adapter_opts.featureLevel = level;

    WGPURequestAdapterCallbackInfo adapter_cb = {};
    adapter_cb.callback = on_adapter;
    adapter_cb.userdata1 = ctx;
    adapter_cb.mode = WGPUCallbackMode_AllowSpontaneous;
    wgpuInstanceRequestAdapter(ctx->instance, &adapter_opts, adapter_cb);
}

static void submit_device_request(GpuContext* ctx) {
    ctx->device = nullptr;
    ctx->device_failed = false;

    WGPUUncapturedErrorCallbackInfo err = {};
    err.callback = on_uncaptured_error;

    WGPUDeviceDescriptor device_desc = {};
    device_desc.label = gpu_sv("GPUSwarm");
    device_desc.uncapturedErrorCallbackInfo = err;

    WGPURequestDeviceCallbackInfo device_cb = {};
    device_cb.callback = on_device;
    device_cb.userdata1 = ctx;
    device_cb.mode = WGPUCallbackMode_AllowSpontaneous;
    wgpuAdapterRequestDevice(ctx->adapter, &device_desc, device_cb);
}

static const char* present_mode_name(WGPUPresentMode mode) {
    switch (mode) {
    case WGPUPresentMode_Immediate: return "Immediate";
    case WGPUPresentMode_Mailbox: return "Mailbox";
    case WGPUPresentMode_Fifo: return "Fifo(vsync)";
    case WGPUPresentMode_FifoRelaxed: return "FifoRelaxed";
    default: return "Unknown";
    }
}

#if defined(WEBGPU_BACKEND_WGPU)
static void on_wgpu_log(WGPULogLevel level, WGPUStringView message, void*) {
    const char* l = "log";
    if (level == WGPULogLevel_Error) l = "error";
    else if (level == WGPULogLevel_Warn) l = "warn";
    std::fprintf(stderr, "[wgpu %s] %.*s\n", l, (int)message.length,
                 message.data ? message.data : "");
    std::fflush(stderr);
}
#endif

bool GpuContext::begin(GLFWwindow* window, uint32_t w, uint32_t h) {
    width = w;
    height = h;
    boot_phase = 1;
    adapter_attempt = 0;

#if defined(WEBGPU_BACKEND_WGPU)
    wgpuSetLogCallback(on_wgpu_log, nullptr);
    wgpuSetLogLevel(WGPULogLevel_Warn);
#endif

    WGPUInstanceDescriptor inst_desc = {};
#if defined(__EMSCRIPTEN__)
    inst_desc.capabilities.timedWaitAnyEnable = 1;
    instance = wgpuCreateInstance(&inst_desc);
    emscripten_set_canvas_element_size("#canvas", int(w), int(h));
    web_status("WebGPU: creating instance/surface…");
#else
    instance = wgpuCreateInstance(nullptr);
    if (!instance) instance = wgpuCreateInstance(&inst_desc);
#endif
    if (!instance) {
        web_status("wgpuCreateInstance failed");
        boot_phase = -1;
        return false;
    }

    surface = create_surface(instance, window);
    if (!surface) {
        web_status("Failed to create WGPU surface (canvas #canvas)");
        boot_phase = -1;
        return false;
    }

    web_status("WebGPU: requesting adapter…");
    submit_adapter_request(this, surface, WGPUFeatureLevel_Core);
    return true;
}

void GpuContext::poll_boot() {
    if (boot_phase == 1) {
        if (adapter) {
            WGPUAdapterInfo info = {};
            wgpuAdapterGetInfo(adapter, &info);
            if (info.device.data && info.device.length) {
                adapter_name.assign(info.device.data, info.device.length);
            } else if (info.description.data && info.description.length) {
                adapter_name.assign(info.description.data, info.description.length);
            } else {
                adapter_name = "WebGPU adapter";
            }
            wgpuAdapterInfoFreeMembers(info);
            char buf[256];
            std::snprintf(buf, sizeof(buf), "Adapter: %s", adapter_name.c_str());
            web_status(buf);
            web_status("WebGPU: requesting device…");
            submit_device_request(this);
            boot_phase = 2;
            return;
        }
        if (adapter_failed) {
            if (adapter_attempt == 0) {
                adapter_attempt = 1;
                adapter_failed = false;
                web_status("Core adapter unavailable, trying Compatibility…");
                submit_adapter_request(this, surface, WGPUFeatureLevel_Compatibility);
                return;
            }
            if (adapter_attempt == 1) {
                adapter_attempt = 2;
                adapter_failed = false;
                web_status("Retrying adapter without a surface constraint…");
                submit_adapter_request(this, nullptr, WGPUFeatureLevel_Core);
                return;
            }
            web_status("No WebGPU adapter. Use Chrome or Edge with WebGPU enabled.");
            boot_phase = -1;
        }
        return;
    }

    if (boot_phase == 2) {
        if (device) {
            queue = wgpuDeviceGetQueue(device);
            configure_surface(width, height);
            std::printf("GPU: %s  present: %s\n", adapter_name.c_str(), present_name.c_str());
            std::fflush(stdout);
            boot_phase = 3;
            return;
        }
        if (device_failed) {
            web_status("No WebGPU device");
            boot_phase = -1;
        }
    }
}

bool GpuContext::init(GLFWwindow* window, uint32_t w, uint32_t h) {
    if (!begin(window, w, h)) return false;
#if defined(__EMSCRIPTEN__)
    return true;
#else
    for (int i = 0; i < 2000 && !boot_ready() && !boot_failed(); ++i) {
        pump_instance(instance);
        poll_boot();
    }
    return boot_ready();
#endif
}

void GpuContext::configure_surface(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return;
    width = w;
    height = h;

#if defined(__EMSCRIPTEN__)
    emscripten_set_canvas_element_size("#canvas", int(w), int(h));
#endif

    WGPUSurfaceCapabilities caps = {};
    wgpuSurfaceGetCapabilities(surface, adapter, &caps);
    if (caps.formatCount > 0) surface_format = caps.formats[0];

    const WGPUPresentMode preferred[] = {
#if defined(__EMSCRIPTEN__)
        WGPUPresentMode_Fifo,
        WGPUPresentMode_FifoRelaxed,
        WGPUPresentMode_Mailbox,
        WGPUPresentMode_Immediate,
#else
        WGPUPresentMode_Mailbox,
        WGPUPresentMode_FifoRelaxed,
        WGPUPresentMode_Fifo,
        WGPUPresentMode_Immediate,
#endif
    };

    auto is_standard = [](WGPUPresentMode mode) {
        return mode == WGPUPresentMode_Fifo || mode == WGPUPresentMode_FifoRelaxed ||
               mode == WGPUPresentMode_Immediate || mode == WGPUPresentMode_Mailbox;
    };

    auto has_mode = [&](WGPUPresentMode mode) {
        for (size_t i = 0; i < caps.presentModeCount; ++i) {
            if (is_standard(caps.presentModes[i]) && caps.presentModes[i] == mode) return true;
        }
        return false;
    };

    std::vector<WGPUPresentMode> available;
    for (WGPUPresentMode mode : preferred) {
        if (has_mode(mode)) available.push_back(mode);
    }
    if (available.empty()) available.push_back(WGPUPresentMode_Fifo);

    present_choice = present_choice % static_cast<int>(available.size());
    present_mode = available[static_cast<size_t>(present_choice)];
    present_name = present_mode_name(present_mode);

    WGPUSurfaceConfiguration config = {};
    config.device = device;
    config.format = surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = w;
    config.height = h;
    config.presentMode = present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Opaque;
    if (caps.alphaModeCount > 0) {
        config.alphaMode = caps.alphaModes[0];
    }
    std::printf("Surface %ux%u format=%u present=%s\n", w, h, unsigned(surface_format),
                present_name.c_str());
    std::fflush(stdout);
    wgpuSurfaceConfigure(surface, &config);
    wgpuSurfaceCapabilitiesFreeMembers(caps);
}

#if defined(__EMSCRIPTEN__)
void gpu_web_canvas_pixels(uint32_t* out_w, uint32_t* out_h) {
    const double css_w = EM_ASM_DOUBLE({ return window.innerWidth; });
    const double css_h = EM_ASM_DOUBLE({ return window.innerHeight; });
    const double dpr = std::max(1.0, emscripten_get_device_pixel_ratio());
    const int css_iw = std::max(1, int(std::lround(css_w)));
    const int css_ih = std::max(1, int(std::lround(css_h)));
    const int w = std::max(1, int(std::lround(double(css_iw) * dpr)));
    const int h = std::max(1, int(std::lround(double(css_ih) * dpr)));
    emscripten_set_canvas_element_size("#canvas", w, h);
    emscripten_set_element_css_size("#canvas", double(css_iw), double(css_ih));
    if (out_w) *out_w = uint32_t(w);
    if (out_h) *out_h = uint32_t(h);
}
#endif

bool GpuContext::cycle_present_mode() {
    ++present_choice;
    configure_surface(width, height);
    return true;
}

void GpuContext::tick() {
#if defined(WEBGPU_BACKEND_WGPU)
    wgpuDevicePoll(device, 0, nullptr);
#elif !defined(__EMSCRIPTEN__)
    if (instance) wgpuInstanceProcessEvents(instance);
#endif
}

void GpuContext::wait() {
#if defined(WEBGPU_BACKEND_WGPU)
    wgpuDevicePoll(device, 1, nullptr);
#elif !defined(__EMSCRIPTEN__)
    if (instance) wgpuInstanceProcessEvents(instance);
#endif
}

void GpuContext::shutdown() {
    if (queue) wgpuQueueRelease(queue);
    if (device) wgpuDeviceRelease(device);
    if (adapter) wgpuAdapterRelease(adapter);
    if (surface) wgpuSurfaceRelease(surface);
    if (instance) wgpuInstanceRelease(instance);
    queue = nullptr;
    device = nullptr;
    adapter = nullptr;
    surface = nullptr;
    instance = nullptr;
}

WGPUShaderModule gpu_create_shader(WGPUDevice device, const char* code, const char* label) {
    WGPUShaderSourceWGSL wgsl = {};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = gpu_sv(code);
    WGPUShaderModuleDescriptor desc = {};
    desc.nextInChain = &wgsl.chain;
    desc.label = gpu_sv(label);
    return wgpuDeviceCreateShaderModule(device, &desc);
}

WGPUBuffer gpu_create_buffer(WGPUDevice device, uint64_t size, WGPUBufferUsage usage,
                             const char* label) {
    WGPUBufferDescriptor desc = {};
    desc.label = gpu_sv(label);
    desc.size = (size + 3ull) & ~3ull;
    desc.usage = usage;
    desc.mappedAtCreation = false;
    return wgpuDeviceCreateBuffer(device, &desc);
}

WGPUBuffer gpu_create_buffer_with_data(WGPUDevice device, WGPUQueue queue, const void* data,
                                       uint64_t size, WGPUBufferUsage usage, const char* label) {
    WGPUBuffer buf = gpu_create_buffer(device, size, usage | WGPUBufferUsage_CopyDst, label);
    wgpuQueueWriteBuffer(queue, buf, 0, data, static_cast<size_t>(size));
    return buf;
}

void GpuTexture::release() {
    if (sampler) wgpuSamplerRelease(sampler);
    if (view) wgpuTextureViewRelease(view);
    if (texture) wgpuTextureRelease(texture);
    sampler = nullptr;
    view = nullptr;
    texture = nullptr;
}

bool gpu_load_texture_rgba8(WGPUDevice device, WGPUQueue queue, const char* path, GpuTexture* out) {
    int w = 0, h = 0, n = 0;
    stbi_uc* pixels = stbi_load(path, &w, &h, &n, 4);
    if (!pixels) {
        std::fprintf(stderr, "Failed to load texture '%s'\n", path);
        return false;
    }

    WGPUTextureDescriptor td = {};
    td.label = gpu_sv("atlas");
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {uint32_t(w), uint32_t(h), 1};
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    out->texture = wgpuDeviceCreateTexture(device, &td);
    out->width = uint32_t(w);
    out->height = uint32_t(h);

    WGPUTexelCopyTextureInfo dst = {};
    dst.texture = out->texture;
    dst.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferLayout layout = {};
    layout.bytesPerRow = uint32_t(w) * 4;
    layout.rowsPerImage = uint32_t(h);
    WGPUExtent3D extent = {uint32_t(w), uint32_t(h), 1};
    wgpuQueueWriteTexture(queue, &dst, pixels, size_t(w) * size_t(h) * 4, &layout, &extent);
    stbi_image_free(pixels);

    WGPUTextureViewDescriptor vd = {};
    vd.format = WGPUTextureFormat_RGBA8Unorm;
    vd.dimension = WGPUTextureViewDimension_2D;
    vd.mipLevelCount = 1;
    vd.arrayLayerCount = 1;
    vd.aspect = WGPUTextureAspect_All;
    out->view = wgpuTextureCreateView(out->texture, &vd);

    WGPUSamplerDescriptor sd = {};
    sd.addressModeU = WGPUAddressMode_ClampToEdge;
    sd.addressModeV = WGPUAddressMode_ClampToEdge;
    sd.addressModeW = WGPUAddressMode_ClampToEdge;
    sd.magFilter = WGPUFilterMode_Nearest;
    sd.minFilter = WGPUFilterMode_Nearest;
    sd.mipmapFilter = WGPUMipmapFilterMode_Nearest;
    sd.lodMinClamp = 0.f;
    sd.lodMaxClamp = 32.f;
    sd.compare = WGPUCompareFunction_Undefined;
    sd.maxAnisotropy = 1;
    out->sampler = wgpuDeviceCreateSampler(device, &sd);
    return out->texture && out->view && out->sampler;
}
