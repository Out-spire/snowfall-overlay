#define GL_GLEXT_PROTOTYPES

#include "backends.hpp"
#include "snow_gl_common.hpp"

#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <GL/glxext.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <vector>

namespace snow_linux {

namespace {

using GlxCreateContextAttribsFn = GLXContext (*)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
using GlxSwapIntervalExtFn = void (*)(Display*, GLXDrawable, int);
using GlxSwapIntervalMesaFn = int (*)(unsigned int);
using GlxSwapIntervalSgiFn = int (*)(int);

struct MonitorInfo {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    double refreshHz = 60.0;
    Window win = 0;
    bool mapped = false;
    bool fullscreenHidden = false;
};

struct Atoms {
    Atom netWmWindowType = None;
    Atom netWmWindowTypeDock = None;
    Atom netWmWindowTypeDesktop = None;
    Atom netWmWindowTypeSplash = None;
    Atom netWmWindowTypeNotification = None;
    Atom netWmState = None;
    Atom netWmStateAbove = None;
    Atom netWmStateSticky = None;
    Atom netWmStateSkipTaskbar = None;
    Atom netWmStateSkipPager = None;
    Atom netWmStateFullscreen = None;
    Atom netWmStateHidden = None;
    Atom netClientListStacking = None;
    Atom netActiveWindow = None;
    Atom wmBypassCompositor = None;
};

double NowSec() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

void SleepUntilSec(double targetSec) {
    struct timespec ts{};
    ts.tv_sec = static_cast<time_t>(targetSec);
    ts.tv_nsec = static_cast<long>((targetSec - static_cast<double>(ts.tv_sec)) * 1e9);
    if (ts.tv_nsec < 0) ts.tv_nsec = 0;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
}

int IgnoreXError(Display*, XErrorEvent*) {
    return 0;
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
        std::fprintf(stderr, "OpenGL shader compile error: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint BuildProgram() {
    GLuint vs = CompileShader(GL_VERTEX_SHADER, snow_gl::VertexShaderSource(false));
    GLuint fs = CompileShader(GL_FRAGMENT_SHADER, snow_gl::FragmentShaderSource(false));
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
        std::fprintf(stderr, "OpenGL program link error: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

bool WindowHasAtomInList(Display* dpy, Window w, Atom prop, Atom target) {
    if (prop == None || target == None) return false;
    Atom actualType = None;
    int actualFormat = 0;
    unsigned long nItems = 0, bytesAfter = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(dpy, w, prop, 0, 64, False, XA_ATOM,
                           &actualType, &actualFormat, &nItems, &bytesAfter, &data) != Success || !data) {
        return false;
    }
    bool found = false;
    auto* atoms = reinterpret_cast<Atom*>(data);
    for (unsigned long i = 0; i < nItems; ++i) {
        if (atoms[i] == target) {
            found = true;
            break;
        }
    }
    XFree(data);
    return found;
}

bool PickArgbFbConfig(Display* dpy, int screen, GLXFBConfig& outCfg, XVisualInfo*& outVi) {
    static const int kAttribs[] = {
        GLX_X_RENDERABLE, True,
        GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT,
        GLX_RENDER_TYPE, GLX_RGBA_BIT,
        GLX_X_VISUAL_TYPE, GLX_TRUE_COLOR,
        GLX_RED_SIZE, 8,
        GLX_GREEN_SIZE, 8,
        GLX_BLUE_SIZE, 8,
        GLX_ALPHA_SIZE, 8,
        GLX_DOUBLEBUFFER, True,
        None
    };

    int count = 0;
    GLXFBConfig* configs = glXChooseFBConfig(dpy, screen, kAttribs, &count);
    if (!configs || count == 0) return false;

    bool found = false;
    for (int i = 0; i < count; ++i) {
        XVisualInfo* vi = glXGetVisualFromFBConfig(dpy, configs[i]);
        if (!vi) continue;
        if (vi->depth == 32) {
            outCfg = configs[i];
            outVi = vi;
            found = true;
            break;
        }
        XFree(vi);
    }
    XFree(configs);
    return found;
}

std::vector<MonitorInfo> QueryMonitors(Display* dpy, Window root) {
    std::vector<MonitorInfo> result;

    int rrEvent = 0, rrError = 0;
    if (XRRQueryExtension(dpy, &rrEvent, &rrError)) {
        XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy, root);
        if (res) {
            for (int i = 0; i < res->ncrtc; ++i) {
                XRRCrtcInfo* crtc = XRRGetCrtcInfo(dpy, res, res->crtcs[i]);
                if (!crtc) continue;
                if (crtc->width > 0 && crtc->height > 0 && crtc->mode != None) {
                    MonitorInfo m;
                    m.x = crtc->x;
                    m.y = crtc->y;
                    m.width = static_cast<int>(crtc->width);
                    m.height = static_cast<int>(crtc->height);
                    m.refreshHz = 60.0;
                    for (int k = 0; k < res->nmode; ++k) {
                        if (res->modes[k].id == crtc->mode) {
                            const XRRModeInfo& mi = res->modes[k];
                            if (mi.hTotal > 0 && mi.vTotal > 0 && mi.dotClock > 0) {
                                double hz = static_cast<double>(mi.dotClock) /
                                            (static_cast<double>(mi.hTotal) * static_cast<double>(mi.vTotal));
                                if (mi.modeFlags & RR_Interlace) hz *= 2.0;
                                if (hz >= 20.0 && hz <= 480.0) m.refreshHz = hz;
                            }
                            break;
                        }
                    }
                    result.push_back(m);
                }
                XRRFreeCrtcInfo(crtc);
            }
            XRRFreeScreenResources(res);
        }
    }

    if (result.empty()) {
        MonitorInfo m;
        m.x = 0;
        m.y = 0;
        m.width = DisplayWidth(dpy, DefaultScreen(dpy));
        m.height = DisplayHeight(dpy, DefaultScreen(dpy));
        m.refreshHz = 60.0;
        result.push_back(m);
    }
    return result;
}

Window CreateOverlayWindow(Display* dpy, Window root, XVisualInfo* vi, Colormap cmap, const Atoms& a, const MonitorInfo& m) {
    XSetWindowAttributes swa{};
    swa.colormap = cmap;
    swa.background_pixel = 0;
    swa.border_pixel = 0;
    swa.override_redirect = True;
    swa.event_mask = StructureNotifyMask;

    Window win = XCreateWindow(
        dpy, root, m.x, m.y, static_cast<unsigned int>(m.width), static_cast<unsigned int>(m.height),
        0, vi->depth, InputOutput, vi->visual,
        CWColormap | CWBackPixel | CWBorderPixel | CWOverrideRedirect | CWEventMask,
        &swa
    );

    XserverRegion region = XFixesCreateRegion(dpy, nullptr, 0);
    XFixesSetWindowShapeRegion(dpy, win, ShapeInput, 0, 0, region);
    XFixesDestroyRegion(dpy, region);

    Atom states[] = {a.netWmStateAbove, a.netWmStateSticky, a.netWmStateSkipTaskbar, a.netWmStateSkipPager};
    XChangeProperty(dpy, win, a.netWmState, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(states), 4);
    unsigned long bypass = 0;
    if (a.wmBypassCompositor != None) {
        XChangeProperty(dpy, win, a.wmBypassCompositor, XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(&bypass), 1);
    }
    return win;
}

void UpdateFullscreenState(Display* dpy, Window root, const Atoms& a, std::vector<MonitorInfo>& monitors, bool paused) {
    for (auto& m : monitors) m.fullscreenHidden = false;

    if (!paused && a.netClientListStacking != None) {
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long nItems = 0, bytesAfter = 0;
        unsigned char* data = nullptr;

        if (XGetWindowProperty(dpy, root, a.netClientListStacking, 0, 512, False, XA_WINDOW,
                               &actualType, &actualFormat, &nItems, &bytesAfter, &data) == Success && data) {
            auto* wins = reinterpret_cast<Window*>(data);

            for (long idx = static_cast<long>(nItems) - 1; idx >= 0; --idx) {
                Window w = wins[idx];
                bool isSelf = false;
                for (const auto& m : monitors) {
                    if (m.win == w) { isSelf = true; break; }
                }
                if (isSelf) continue;

                XWindowAttributes attrs{};
                if (!XGetWindowAttributes(dpy, w, &attrs) || attrs.map_state != IsViewable) continue;
                if (attrs.width < 120 || attrs.height < 120) continue;

                if (WindowHasAtomInList(dpy, w, a.netWmState, a.netWmStateHidden)) continue;
                if (WindowHasAtomInList(dpy, w, a.netWmWindowType, a.netWmWindowTypeDesktop) ||
                    WindowHasAtomInList(dpy, w, a.netWmWindowType, a.netWmWindowTypeDock) ||
                    WindowHasAtomInList(dpy, w, a.netWmWindowType, a.netWmWindowTypeSplash) ||
                    WindowHasAtomInList(dpy, w, a.netWmWindowType, a.netWmWindowTypeNotification)) {
                    continue;
                }

                int rx = 0, ry = 0;
                Window child = None;
                if (!XTranslateCoordinates(dpy, w, root, 0, 0, &rx, &ry, &child)) continue;

                bool hasFsAtom = WindowHasAtomInList(dpy, w, a.netWmState, a.netWmStateFullscreen);

                for (auto& m : monitors) {
                    if (m.fullscreenHidden) continue;
                    constexpr int tol = 2;
                    bool coversFull =
                        rx <= m.x + tol &&
                        ry <= m.y + tol &&
                        (rx + attrs.width) >= (m.x + m.width - tol) &&
                        (ry + attrs.height) >= (m.y + m.height - tol);

                    bool intersects =
                        rx < (m.x + m.width) && (rx + attrs.width) > m.x &&
                        ry < (m.y + m.height) && (ry + attrs.height) > m.y;

                    if (coversFull || (hasFsAtom && intersects)) {
                        m.fullscreenHidden = true;
                    }
                }
            }
            XFree(data);
        }
    }

    for (auto& m : monitors) {
        bool wantMap = !paused && !m.fullscreenHidden;
        if (wantMap && !m.mapped) {
            XMapRaised(dpy, m.win);
            m.mapped = true;
        } else if (!wantMap && m.mapped) {
            XUnmapWindow(dpy, m.win);
            m.mapped = false;
        }
    }
    XFlush(dpy);
}

}

int RunX11Overlay(snow::Config& config) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        std::fprintf(stderr, "X11: failed to open display.\n");
        return -1;
    }
    XSetErrorHandler(IgnoreXError);

    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);

    GLXFBConfig fbCfg{};
    XVisualInfo* vi = nullptr;
    if (!PickArgbFbConfig(dpy, screen, fbCfg, vi)) {
        std::fprintf(stderr, "X11: no 32-bit ARGB GLX FBConfig found (is a compositor running?).\n");
        XCloseDisplay(dpy);
        return 1;
    }

    Colormap cmap = XCreateColormap(dpy, root, vi->visual, AllocNone);

    Atoms a;
    a.netWmWindowType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    a.netWmWindowTypeDock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    a.netWmWindowTypeDesktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    a.netWmWindowTypeSplash = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", False);
    a.netWmWindowTypeNotification = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);
    a.netWmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    a.netWmStateAbove = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
    a.netWmStateSticky = XInternAtom(dpy, "_NET_WM_STATE_STICKY", False);
    a.netWmStateSkipTaskbar = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    a.netWmStateSkipPager = XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False);
    a.netWmStateFullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    a.netWmStateHidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    a.netClientListStacking = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
    a.netActiveWindow = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    a.wmBypassCompositor = XInternAtom(dpy, "_NET_WM_BYPASS_COMPOSITOR", False);

    XSelectInput(dpy, root, PropertyChangeMask);
    int rrEventBase = 0, rrErrorBase = 0;
    bool hasRandr = XRRQueryExtension(dpy, &rrEventBase, &rrErrorBase) != 0;
    if (hasRandr) {
        XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
    }

    auto createMonitors = [&]() {
        auto mons = QueryMonitors(dpy, root);
        for (auto& m : mons) {
            m.win = CreateOverlayWindow(dpy, root, vi, cmap, a, m);
        }
        return mons;
    };

    std::vector<MonitorInfo> monitors = createMonitors();

    auto glXCreateContextAttribsARB = reinterpret_cast<GlxCreateContextAttribsFn>(
        glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXCreateContextAttribsARB")));
    GLXContext glCtx = nullptr;
    if (glXCreateContextAttribsARB) {
        const int ctxAttribs[] = {
            GLX_CONTEXT_MAJOR_VERSION_ARB, 3,
            GLX_CONTEXT_MINOR_VERSION_ARB, 3,
            GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
            None
        };
        glCtx = glXCreateContextAttribsARB(dpy, fbCfg, nullptr, True, ctxAttribs);
    }
    if (!glCtx) {
        glCtx = glXCreateNewContext(dpy, fbCfg, GLX_RGBA_TYPE, nullptr, True);
    }
    if (!glCtx) {
        std::fprintf(stderr, "X11: failed to create GLX context.\n");
        for (auto& m : monitors) XDestroyWindow(dpy, m.win);
        XFreeColormap(dpy, cmap);
        XFree(vi);
        XCloseDisplay(dpy);
        return 1;
    }

    glXMakeCurrent(dpy, monitors[0].win, glCtx);

    auto glXSwapIntervalEXT = reinterpret_cast<GlxSwapIntervalExtFn>(
        glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXSwapIntervalEXT")));
    auto glXSwapIntervalMESA = reinterpret_cast<GlxSwapIntervalMesaFn>(
        glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXSwapIntervalMESA")));
    auto glXSwapIntervalSGI = reinterpret_cast<GlxSwapIntervalSgiFn>(
        glXGetProcAddressARB(reinterpret_cast<const GLubyte*>("glXSwapIntervalSGI")));

    auto setSwapInterval = [&](Window w, int interval) {
        if (glXSwapIntervalEXT) glXSwapIntervalEXT(dpy, w, interval);
        else if (glXSwapIntervalMESA) glXSwapIntervalMESA(static_cast<unsigned int>(interval));
        else if (glXSwapIntervalSGI && interval > 0) glXSwapIntervalSGI(interval);
    };

    GLuint prog = BuildProgram();
    if (!prog) {
        glXMakeCurrent(dpy, None, nullptr);
        glXDestroyContext(dpy, glCtx);
        for (auto& m : monitors) XDestroyWindow(dpy, m.win);
        XFreeColormap(dpy, cmap);
        XFree(vi);
        XCloseDisplay(dpy);
        return 1;
    }

    GLint locScreenTime = glGetUniformLocation(prog, "uScreenAndTime");
    GLint locParams = glGetUniformLocation(prog, "uParams");

    auto flakes = snow::GenerateFlakes(snow::kMaxFlakesPerMonitor);
    GLuint vao = 0, vbo = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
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
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);

    UpdateFullscreenState(dpy, root, a, monitors, config.paused);

    double prevTime = NowSec();
    double lastFsPoll = prevTime;
    double simTime = 0.0;
    double windOffset = 0.0;
    int xfd = ConnectionNumber(dpy);

    while (gRunning.load(std::memory_order_acquire)) {
        if (gTogglePauseRequested.exchange(false, std::memory_order_acq_rel)) {
            config.paused = !config.paused;
            UpdateFullscreenState(dpy, root, a, monitors, config.paused);
        }

        bool needFsCheck = false;
        bool needRebuild = false;
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == PropertyNotify && ev.xproperty.window == root) {
                if (ev.xproperty.atom == a.netClientListStacking || ev.xproperty.atom == a.netActiveWindow) {
                    needFsCheck = true;
                }
            } else if (hasRandr && ev.type == rrEventBase + RRScreenChangeNotify) {
                needRebuild = true;
            }
        }

        if (needRebuild) {
            glXMakeCurrent(dpy, None, nullptr);
            for (auto& m : monitors) XDestroyWindow(dpy, m.win);
            monitors = createMonitors();
            glXMakeCurrent(dpy, monitors[0].win, glCtx);
            needFsCheck = true;
        }

        double now = NowSec();
        if (needFsCheck || (now - lastFsPoll) >= 0.25) {
            UpdateFullscreenState(dpy, root, a, monitors, config.paused);
            lastFsPoll = now;
        }

        int visibleCount = 0;
        double maxRefreshHz = 60.0;
        for (const auto& m : monitors) {
            if (m.mapped) {
                visibleCount++;
                if (m.refreshHz > maxRefreshHz || visibleCount == 1) {
                    maxRefreshHz = m.refreshHz;
                }
            }
        }

        if (visibleCount == 0) {
            struct pollfd pfd{};
            pfd.fd = xfd;
            pfd.events = POLLIN;
            poll(&pfd, 1, 250);
            prevTime = NowSec();
            continue;
        }

        double frameStart = NowSec();
        double dt = std::clamp(frameStart - prevTime, 0.0, 0.1);
        prevTime = frameStart;

        simTime += dt;
        if (config.windEnabled) {
            windOffset += snow::ComputeWindVelocity(simTime) * dt;
        }

        const float speedMul = config.SpeedMultiplier();
        const float opacityMul = config.OpacityMultiplier();
        const int baseFlakes = config.BaseFlakeCount();

        size_t vsyncIdx = 0;
        double bestHz = -1.0;
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (monitors[i].mapped && monitors[i].refreshHz > bestHz) {
                bestHz = monitors[i].refreshHz;
                vsyncIdx = i;
            }
        }

        for (size_t i = 0; i < monitors.size(); ++i) {
            const auto& m = monitors[i];
            if (!m.mapped) continue;

            glXMakeCurrent(dpy, m.win, glCtx);
            setSwapInterval(m.win, (i == vsyncIdx) ? 1 : 0);

            glViewport(0, 0, m.width, m.height);
            glClear(GL_COLOR_BUFFER_BIT);

            glUseProgram(prog);
            glUniform4f(locScreenTime,
                        static_cast<float>(m.width),
                        static_cast<float>(m.height),
                        static_cast<float>(simTime),
                        static_cast<float>(windOffset));
            glUniform4f(locParams, speedMul, opacityMul, 1.0f, 0.0f);

            int count = snow::FlakeCountForScreen(baseFlakes, m.width, m.height);
            glBindVertexArray(vao);
            glDrawArraysInstanced(GL_TRIANGLES, 0, 6, count);
            glXSwapBuffers(dpy, m.win);
        }

        double frameEnd = NowSec();
        double targetFrameSec = 1.0 / std::clamp(maxRefreshHz, 15.0, 480.0);
        if ((frameEnd - frameStart) < targetFrameSec * 0.5) {
            SleepUntilSec(frameStart + targetFrameSec);
        }
    }

    glDeleteBuffers(1, &vbo);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(prog);
    glXMakeCurrent(dpy, None, nullptr);
    glXDestroyContext(dpy, glCtx);
    for (auto& m : monitors) XDestroyWindow(dpy, m.win);
    XFreeColormap(dpy, cmap);
    XFree(vi);
    XCloseDisplay(dpy);
    return 0;
}

}

