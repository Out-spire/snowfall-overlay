#include "backends.hpp"
#include "snow_gl_common.hpp"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#define namespace wl_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <vector>

namespace snow_linux {

namespace {

double NowSec() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

GLuint CompileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "GLES3 shader compile error: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint BuildProgram() {
    GLuint vs = CompileShader(GL_VERTEX_SHADER, snow_gl::VertexShaderSource(true));
    GLuint fs = CompileShader(GL_FRAGMENT_SHADER, snow_gl::FragmentShaderSource(true));
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "GLES3 program link error: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

struct WaylandApp;

struct WaylandOutput {
    WaylandApp* app = nullptr;
    uint32_t globalName = 0;
    wl_output* output = nullptr;
    int32_t scale = 1;

    wl_surface* surface = nullptr;
    zwlr_layer_surface_v1* layerSurface = nullptr;
    wl_egl_window* eglWindow = nullptr;
    EGLSurface eglSurface = EGL_NO_SURFACE;
    wl_callback* frameCallback = nullptr;

    int width = 0;
    int height = 0;
    bool configured = false;
    bool closed = false;
    bool needsRender = false;
};

struct WaylandApp {
    snow::Config* config = nullptr;
    wl_display* display = nullptr;
    wl_registry* registry = nullptr;
    wl_compositor* compositor = nullptr;
    zwlr_layer_shell_v1* layerShell = nullptr;

    EGLDisplay eglDisplay = EGL_NO_DISPLAY;
    EGLConfig eglConfig = nullptr;
    EGLContext eglContext = EGL_NO_CONTEXT;
    EGLSurface dummySurface = EGL_NO_SURFACE;

    GLuint prog = 0;
    GLint locScreenTime = -1;
    GLint locParams = -1;
    GLuint vao = 0;
    GLuint vbo = 0;

    double prevTime = 0.0;
    double simTime = 0.0;
    double windOffset = 0.0;

    std::vector<WaylandOutput*> outputs;
};

void RequestFrame(WaylandOutput* out);
void RenderOutput(WaylandOutput* out, bool clearOnly);

void OnFrameDone(void* data, wl_callback* cb, uint32_t) {
    wl_callback_destroy(cb);
    auto* out = static_cast<WaylandOutput*>(data);
    out->frameCallback = nullptr;
    if (!out->closed && !out->app->config->paused) {
        out->needsRender = true;
    }
}

const wl_callback_listener kFrameListener = {
    OnFrameDone
};

void RequestFrame(WaylandOutput* out) {
    if (out->frameCallback || out->closed || !out->surface) return;
    out->frameCallback = wl_surface_frame(out->surface);
    wl_callback_add_listener(out->frameCallback, &kFrameListener, out);
}

void OnLayerConfigure(void* data, zwlr_layer_surface_v1* layerSurface, uint32_t serial, uint32_t w, uint32_t h) {
    auto* out = static_cast<WaylandOutput*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);

    int newW = static_cast<int>(w) * out->scale;
    int newH = static_cast<int>(h) * out->scale;
    if (newW <= 0 || newH <= 0) return;

    out->width = newW;
    out->height = newH;
    wl_surface_set_buffer_scale(out->surface, out->scale);

    if (!out->eglWindow) {
        out->eglWindow = wl_egl_window_create(out->surface, newW, newH);
        out->eglSurface = eglCreateWindowSurface(out->app->eglDisplay, out->app->eglConfig,
                                                 reinterpret_cast<EGLNativeWindowType>(out->eglWindow), nullptr);
    } else {
        wl_egl_window_resize(out->eglWindow, newW, newH, 0, 0);
    }

    out->configured = true;
    out->needsRender = true;
}

void OnLayerClosed(void* data, zwlr_layer_surface_v1*) {
    auto* out = static_cast<WaylandOutput*>(data);
    out->closed = true;
}

const zwlr_layer_surface_v1_listener kLayerListener = {
    OnLayerConfigure,
    OnLayerClosed
};

void OnOutputGeometry(void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t,
                      const char*, const char*, int32_t) {}
void OnOutputMode(void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {}
void OnOutputDone(void*, wl_output*) {}
void OnOutputScale(void* data, wl_output*, int32_t factor) {
    auto* out = static_cast<WaylandOutput*>(data);
    if (factor >= 1 && factor <= 8) out->scale = factor;
}

const wl_output_listener kOutputListener = {
    OnOutputGeometry,
    OnOutputMode,
    OnOutputDone,
    OnOutputScale
};

void SetupOutputSurface(WaylandApp* app, WaylandOutput* out) {
    if (out->surface || !app->compositor || !app->layerShell) return;

    out->surface = wl_compositor_create_surface(app->compositor);

    wl_region* emptyRegion = wl_compositor_create_region(app->compositor);
    wl_surface_set_input_region(out->surface, emptyRegion);
    wl_region_destroy(emptyRegion);

    out->layerSurface = zwlr_layer_shell_v1_get_layer_surface(
        app->layerShell, out->surface, out->output,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "snowfall-overlay"
    );
    zwlr_layer_surface_v1_set_anchor(
        out->layerSurface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_exclusive_zone(out->layerSurface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(out->layerSurface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_add_listener(out->layerSurface, &kLayerListener, out);
    wl_surface_commit(out->surface);
}

void DestroyOutput(WaylandApp* app, WaylandOutput* out) {
    if (out->frameCallback) wl_callback_destroy(out->frameCallback);
    if (out->eglSurface != EGL_NO_SURFACE) eglDestroySurface(app->eglDisplay, out->eglSurface);
    if (out->eglWindow) wl_egl_window_destroy(out->eglWindow);
    if (out->layerSurface) zwlr_layer_surface_v1_destroy(out->layerSurface);
    if (out->surface) wl_surface_destroy(out->surface);
    if (out->output) wl_output_destroy(out->output);
    delete out;
}

void OnRegistryGlobal(void* data, wl_registry* reg, uint32_t name, const char* iface, uint32_t version) {
    auto* app = static_cast<WaylandApp*>(data);
    if (std::strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor = static_cast<wl_compositor*>(
            wl_registry_bind(reg, name, &wl_compositor_interface, std::min(version, 4u)));
    } else if (std::strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layerShell = static_cast<zwlr_layer_shell_v1*>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, std::min(version, 4u)));
    } else if (std::strcmp(iface, wl_output_interface.name) == 0) {
        auto* out = new WaylandOutput();
        out->app = app;
        out->globalName = name;
        out->output = static_cast<wl_output*>(
            wl_registry_bind(reg, name, &wl_output_interface, std::min(version, 3u)));
        wl_output_add_listener(out->output, &kOutputListener, out);
        app->outputs.push_back(out);
        if (app->compositor && app->layerShell && app->eglContext != EGL_NO_CONTEXT) {
            SetupOutputSurface(app, out);
        }
    }
}

void OnRegistryRemove(void* data, wl_registry*, uint32_t name) {
    auto* app = static_cast<WaylandApp*>(data);
    for (auto it = app->outputs.begin(); it != app->outputs.end(); ++it) {
        if ((*it)->globalName == name) {
            DestroyOutput(app, *it);
            app->outputs.erase(it);
            break;
        }
    }
}

const wl_registry_listener kRegistryListener = {
    OnRegistryGlobal,
    OnRegistryRemove
};

void RenderOutput(WaylandOutput* out, bool clearOnly) {
    WaylandApp* app = out->app;
    if (!out->configured || out->closed || out->eglSurface == EGL_NO_SURFACE) return;

    eglMakeCurrent(app->eglDisplay, out->eglSurface, out->eglSurface, app->eglContext);

    eglSwapInterval(app->eglDisplay, 0);

    glViewport(0, 0, out->width, out->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (!clearOnly) {
        glUseProgram(app->prog);
        glUniform4f(app->locScreenTime,
                    static_cast<float>(out->width),
                    static_cast<float>(out->height),
                    static_cast<float>(app->simTime),
                    static_cast<float>(app->windOffset));
        glUniform4f(app->locParams,
                    app->config->SpeedMultiplier(),
                    app->config->OpacityMultiplier(),
                    static_cast<float>(out->scale),
                    0.0f);

        int count = snow::FlakeCountForScreen(app->config->BaseFlakeCount(), out->width, out->height);
        glBindVertexArray(app->vao);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, count);
        RequestFrame(out);
    }

    eglSwapBuffers(app->eglDisplay, out->eglSurface);
    out->needsRender = false;
}

}

int RunWaylandOverlay(snow::Config& config) {
    WaylandApp app;
    app.config = &config;
    app.display = wl_display_connect(nullptr);
    if (!app.display) {
        return -1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &kRegistryListener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.layerShell) {

        for (auto* out : app.outputs) DestroyOutput(&app, out);
        if (app.layerShell) zwlr_layer_shell_v1_destroy(app.layerShell);
        if (app.compositor) wl_compositor_destroy(app.compositor);
        wl_registry_destroy(app.registry);
        wl_display_disconnect(app.display);
        return -1;
    }

    app.eglDisplay = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(app.display));
    if (app.eglDisplay == EGL_NO_DISPLAY || !eglInitialize(app.eglDisplay, nullptr, nullptr)) {
        std::fprintf(stderr, "Wayland: EGL initialization failed.\n");
        return 1;
    }

    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfgAttribs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLint numCfg = 0;
    if (!eglChooseConfig(app.eglDisplay, cfgAttribs, &app.eglConfig, 1, &numCfg) || numCfg == 0) {
        std::fprintf(stderr, "Wayland: no 32-bit ARGB EGLConfig found.\n");
        return 1;
    }

    const EGLint ctxAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    app.eglContext = eglCreateContext(app.eglDisplay, app.eglConfig, EGL_NO_CONTEXT, ctxAttribs);
    const EGLint pbufAttribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    app.dummySurface = eglCreatePbufferSurface(app.eglDisplay, app.eglConfig, pbufAttribs);
    if (app.eglContext == EGL_NO_CONTEXT || app.dummySurface == EGL_NO_SURFACE) {
        std::fprintf(stderr, "Wayland: failed to create EGL context.\n");
        return 1;
    }

    eglMakeCurrent(app.eglDisplay, app.dummySurface, app.dummySurface, app.eglContext);
    app.prog = BuildProgram();
    if (!app.prog) return 1;

    app.locScreenTime = glGetUniformLocation(app.prog, "uScreenAndTime");
    app.locParams = glGetUniformLocation(app.prog, "uParams");

    auto flakes = snow::GenerateFlakes(snow::kMaxFlakesPerMonitor);
    glGenVertexArrays(1, &app.vao);
    glBindVertexArray(app.vao);
    glGenBuffers(1, &app.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, app.vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(flakes.size() * sizeof(snow::FlakeData)),
                 flakes.data(), GL_STATIC_DRAW);

    for (GLuint attr = 0; attr < 3; ++attr) {
        glEnableVertexAttribArray(attr);
        glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, sizeof(snow::FlakeData),
                              reinterpret_cast<const void*>(static_cast<uintptr_t>(attr * 16)));
        glVertexAttribDivisor(attr, 1);
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    for (auto* out : app.outputs) {
        SetupOutputSurface(&app, out);
    }
    wl_display_flush(app.display);

    app.prevTime = NowSec();
    int wlFd = wl_display_get_fd(app.display);

    while (gRunning.load(std::memory_order_acquire)) {
        if (gTogglePauseRequested.exchange(false, std::memory_order_acq_rel)) {
            config.paused = !config.paused;
            for (auto* out : app.outputs) {
                if (config.paused) {
                    RenderOutput(out, true);
                } else {
                    out->needsRender = true;
                }
            }
            app.prevTime = NowSec();
        }

        bool anyNeedRender = false;
        for (auto* out : app.outputs) {
            if (out->needsRender && !out->closed) { anyNeedRender = true; break; }
        }
        if (anyNeedRender && !config.paused) {
            double now = NowSec();
            double dt = std::clamp(now - app.prevTime, 0.0, 0.1);
            app.prevTime = now;
            app.simTime += dt;
            if (config.windEnabled) {
                app.windOffset += snow::ComputeWindVelocity(app.simTime) * dt;
            }
            for (auto* out : app.outputs) {
                if (out->needsRender && !out->closed) {
                    RenderOutput(out, false);
                }
            }
        }

        while (wl_display_prepare_read(app.display) != 0) {
            wl_display_dispatch_pending(app.display);
        }
        wl_display_flush(app.display);

        struct pollfd pfd{};
        pfd.fd = wlFd;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 100);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            wl_display_read_events(app.display);
            wl_display_dispatch_pending(app.display);
        } else {
            wl_display_cancel_read(app.display);
            if (pr < 0 && errno != EINTR) break;
        }
    }

    eglMakeCurrent(app.eglDisplay, app.dummySurface, app.dummySurface, app.eglContext);
    glDeleteBuffers(1, &app.vbo);
    glDeleteVertexArrays(1, &app.vao);
    glDeleteProgram(app.prog);

    for (auto* out : app.outputs) DestroyOutput(&app, out);
    app.outputs.clear();

    eglMakeCurrent(app.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(app.eglDisplay, app.dummySurface);
    eglDestroyContext(app.eglDisplay, app.eglContext);
    eglTerminate(app.eglDisplay);

    zwlr_layer_shell_v1_destroy(app.layerShell);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}

}

