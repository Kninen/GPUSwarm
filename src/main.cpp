#include "game.hpp"
#include "gpu.hpp"

#include <cstdio>
#include <cstring>
#include <string>

#include <GLFW/glfw3.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#endif

namespace {
GLFWwindow* g_window = nullptr;
GpuContext g_gpu;
Game g_game;
double g_last = 0.0;
#if defined(__EMSCRIPTEN__)
int g_boot_frames = 0;
bool g_game_ready = false;
#endif

void on_fb_size(GLFWwindow*, int w, int h) {
    if (w > 0 && h > 0) g_game.resize(uint32_t(w), uint32_t(h));
}

void on_scroll(GLFWwindow*, double, double yoff) { g_game.on_scroll(yoff); }

void frame() {
    glfwPollEvents();
    const double now = glfwGetTime();
    float dt = float(now - g_last);
    g_last = now;
    if (dt <= 0.f || dt > 0.25f) dt = 1.f / 144.f;

    g_game.update(g_window, dt);
    g_game.render();

#ifndef __EMSCRIPTEN__
    const std::string& hud = g_game.hud();
    const auto nl = hud.find('\n');
    glfwSetWindowTitle(g_window, hud.substr(0, nl).c_str());
#endif

    if (g_game.wants_close()) glfwSetWindowShouldClose(g_window, GLFW_TRUE);
}

#if defined(__EMSCRIPTEN__)
void tick() {
    uint32_t cw = 0, ch = 0;
    gpu_web_canvas_pixels(&cw, &ch);
    if (cw != g_gpu.width || ch != g_gpu.height) {
        if (g_game_ready) {
            g_game.resize(cw, ch);
        } else if (g_gpu.boot_ready()) {
            g_gpu.configure_surface(cw, ch);
        } else {
            g_gpu.width = cw;
            g_gpu.height = ch;
        }
    }
    if (!g_game_ready) {
        g_gpu.poll_boot();
        ++g_boot_frames;
        if (g_gpu.boot_failed()) {
            emscripten_cancel_main_loop();
            return;
        }
        if (!g_gpu.boot_ready()) {
            if (g_boot_frames > 600) {
                std::fprintf(stderr, "Timed out waiting for WebGPU adapter/device.\n");
                emscripten_cancel_main_loop();
            }
            return;
        }
        if (!g_game.init(g_window, &g_gpu)) {
            std::fprintf(stderr, "Game init failed (shader compile?). Check console.\n");
            emscripten_cancel_main_loop();
            return;
        }
        glfwSetFramebufferSizeCallback(g_window, on_fb_size);
        glfwSetScrollCallback(g_window, on_scroll);
        g_last = glfwGetTime();
        g_game_ready = true;
        EM_ASM({
            var boot = document.getElementById('boot');
            if (boot) boot.style.display = 'none';
        });
        return;
    }
    frame();
}
#endif

} // namespace

int main(int argc, char** argv) {
    bool self_test = false;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--self-test") == 0) self_test = true;
    }

    std::printf("GPU Swarm starting...\n");
    std::fflush(stdout);
    if (!glfwInit()) {
        std::fprintf(stderr, "glfwInit failed\n");
        return 1;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    if (self_test) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    const int w = 1600;
    const int h = 900;
    g_window = glfwCreateWindow(w, h, "GPU Swarm - 500k GPU enemies", nullptr, nullptr);
    if (!g_window) {
        std::fprintf(stderr, "glfwCreateWindow failed\n");
        glfwTerminate();
        return 1;
    }

    int fbw = w, fbh = h;
    glfwGetFramebufferSize(g_window, &fbw, &fbh);
    if (fbw <= 0 || fbh <= 0) {
        fbw = w;
        fbh = h;
    }
#if defined(__EMSCRIPTEN__)
    uint32_t cw = uint32_t(fbw), ch = uint32_t(fbh);
    gpu_web_canvas_pixels(&cw, &ch);
    emscripten_set_canvas_element_size("#canvas", int(cw), int(ch));
    fbw = int(cw);
    fbh = int(ch);
#endif
    if (!g_gpu.init(g_window, uint32_t(fbw), uint32_t(fbh))) {
        std::fprintf(stderr, "WebGPU init failed. Native: GPU driver. Web: chrome://gpu\n");
        return 1;
    }

#ifdef __EMSCRIPTEN__
    (void)self_test;
    emscripten_set_main_loop(tick, 0, true);
#else
    if (!g_game.init(g_window, &g_gpu)) {
        std::fprintf(stderr, "Game init failed (shader compile?). Check console.\n");
        return 1;
    }

    if (self_test) {
        const bool ok = g_game.run_self_test();
        g_game.shutdown();
        g_gpu.shutdown();
        glfwDestroyWindow(g_window);
        glfwTerminate();
        return ok ? 0 : 1;
    }

    glfwSetFramebufferSizeCallback(g_window, on_fb_size);
    glfwSetScrollCallback(g_window, on_scroll);
    g_last = glfwGetTime();

    while (!glfwWindowShouldClose(g_window)) {
        frame();
    }
    g_game.shutdown();
    g_gpu.shutdown();
    glfwDestroyWindow(g_window);
    glfwTerminate();
#endif
    return 0;
}
