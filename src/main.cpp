#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_ttf.h>

#include "controller3d.h"
#include "health.h"
#include "inputlog.h"
#include "log.h"
#include "pad.h"
#include "report.h"
#include "sysinfo.h"
#include "ui.h"
#include "views.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#ifdef DS4_PS4
// OpenOrbis declares these exports as void f(); declare the real signatures under new names.
extern "C" int ds4SystemServiceGetStatus(void* status) __asm__("sceSystemServiceGetStatus");
extern "C" int ds4SystemServiceReceiveEvent(void* event) __asm__("sceSystemServiceReceiveEvent");
extern "C" int ds4SystemServiceLoadExec(const char* path, const char* args[]) __asm__("sceSystemServiceLoadExec");
#endif

namespace {

constexpr std::array<SDL_Color, 4> LightColors{{{255, 0, 0, 255}, {0, 255, 0, 255},
                                                {0, 0, 255, 255}, {255, 255, 255, 255}}};
constexpr std::array<const char*, TabCount> TabLogNames{{"Live", "Device test", "Report", "About"}};

enum Action : unsigned {
    PrevTab = 1u << 0,
    NextTab = 1u << 1,
    OutputTest = 1u << 2,
    Recenter = 1u << 3,
    NextSlot = 1u << 4,
    Restart = 1u << 5,
    Exit = 1u << 6,
};

std::string actionNames(unsigned actions) {
    std::string out;
    const std::array<std::pair<unsigned, const char*>, 7> names{{{PrevTab, "PrevTab"}, {NextTab, "NextTab"},
                                                                 {OutputTest, "OutputTest"}, {Recenter, "Recenter"},
                                                                 {NextSlot, "NextSlot"}, {Restart, "Restart"}, {Exit, "Exit"}}};
    for (const auto& [bit, name] : names) {
        if (actions & bit) out += (out.empty() ? "" : "+") + std::string(name);
    }
    return out;
}

// Controller shortcuts. Options acts as a modifier so plain presses stay free for testing.
#ifndef DS4_PS4
// Desktop preview only (DS4_MOCK=1): a scripted controller so screenshots have data. Buttons are
// pressed one after another, the sticks trace circles, the triggers pump, a finger sweeps the
// touchpad and the controller slowly rolls around, all as a function of the frame number.
PadState mockPad(unsigned long long frame) {
    const float t = static_cast<float>(frame);
    PadState s;
    s.connected = true;
    s.slot = 1;
    s.name = "Wireless Controller";
    s.transport = "Bluetooth";
    s.charging = "Not charging";
    s.battery = SDL_JOYSTICK_POWER_MEDIUM;
    s.vendor = 0x054C;
    s.product = 0x09CC;
    s.reportRate = 250;
    s.stamp = frame;
    s.available = ((1u << ButtonCount) - 1) & ~((1u << Share) | (1u << PS));
    static constexpr Button order[] = {Cross, Circle, Square, Triangle, Up, Down, Left, Right,
                                       L1, R1, L3, R3, Options, TouchClick};
    if (frame >= 10) {
        const std::size_t step = static_cast<std::size_t>((frame - 10) / 6);
        if (step < std::size(order) && (frame - 10) % 6 < 4) s.buttons |= 1u << order[step];
    }
    auto stick = [&](Point& point, float angle, float reach) {
        point.x = 128 + static_cast<int>(127.0f * reach * std::cos(angle));
        point.y = 128 + static_cast<int>(127.0f * reach * std::sin(angle));
    };
    const float ramp = std::min(1.0f, t / 140.0f);
    stick(s.sticks[0], t * 0.09f, 0.97f * ramp);
    stick(s.sticks[1], -t * 0.07f + 1.0f, 0.95f * ramp);
    s.triggers[0] = static_cast<int>(255.0f * std::max(0.0f, std::sin(t * 0.05f)));
    s.triggers[1] = static_cast<int>(255.0f * std::max(0.0f, std::sin(t * 0.05f - 1.2f)));
    s.touchWidth = 1920;
    s.touchHeight = 942;
    s.touch = true;
    s.fingers[0] = {true, 0.5f + 0.44f * std::sin(t * 0.045f), 0.5f + 0.38f * std::sin(t * 0.071f)};  // 0..1 on the desktop
    s.gyro = s.accel = true;
    s.gyroUnit = "rad/s";
    s.accelUnit = "m/s2";
    s.acceleration = {0.3f * std::sin(t * 0.03f), 9.7f, 0.5f * std::cos(t * 0.02f)};
    // Attitude: yaw, pitch and roll in turn, all zero at frame 0 (that first sample is the reference).
    constexpr float Deg = 3.14159265f / 180.0f;
    const float pitch = 25.0f * std::sin(t * 0.021f) * Deg, yaw = 40.0f * std::sin(t * 0.017f) * Deg,
                roll = 30.0f * std::sin(t * 0.013f) * Deg;
    using Q = std::array<float, 4>;  // x, y, z, w
    auto axis = [](float x, float y, float z, float angle) {
        const float h = angle * 0.5f, k = std::sin(h);
        return Q{x * k, y * k, z * k, std::cos(h)};
    };
    auto mul = [](const Q& a, const Q& b) {
        return Q{a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                 a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    };
    s.attitude = mul(mul(axis(0, 1, 0, yaw), axis(1, 0, 0, pitch)), axis(0, 0, 1, roll));
    s.attitudeValid = true;
    return s;
}
#endif

unsigned comboActions(const PadState& s) {
    if (!s.connected) return 0;
    unsigned actions = 0;
    if (held(s, Options)) {
        if (held(s, L1)) actions |= PrevTab;
        if (held(s, R1)) actions |= NextTab;
        // Hidden shortcut (not shown on screen): next signed-in user's controller. It only matters
        // when two signed-in users each have a controller; see the README.
        if (held(s, Triangle)) actions |= NextSlot;
        if (held(s, Cross)) actions |= Restart;
        if (held(s, Circle)) actions |= Exit;
    } else if (held(s, L1) && held(s, R1)) {
        actions |= OutputTest;
    }
    if (held(s, L3) && held(s, R3)) actions |= Recenter;
    return actions;
}

// ---------- Diagnostics ----------

// ---------- Hang tracing ----------
// The main thread names the step it is about to run. A watchdog thread reports any step that
// lasts too long, so a freeze shows which call it was stuck in, even when the log stops after.
std::atomic<const char*> traceStage{"startup"};
std::atomic<long long> traceStageSince{0};
std::atomic<unsigned long long> traceFrame{0};
std::atomic<int> traceBackground{0};
std::atomic<int> traceOverlay{0};
std::atomic<bool> watchdogStop{false};

inline void stage(const char* name) {
    traceStage.store(name, std::memory_order_relaxed);
    traceStageSince.store(ds4LogMs(), std::memory_order_relaxed);
}

void watchdogLoop() {
    long long reportedSince = -1;
    long long nextReportAt = 0;
    int reports = 0;
    while (!watchdogStop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const long long now = ds4LogMs();
        const long long since = traceStageSince.load();
        const long long age = now - since;
        if (age < 750) continue;
        if (since != reportedSince) {
            reportedSince = since;
            reports = 0;
            nextReportAt = 0;
        }
        if (now >= nextReportAt && reports < 40) {
            ds4Log("WATCHDOG: main thread in step '%s' for %lld ms (frame %llu, background=%d overlay=%d)",
                   traceStage.load(), age, traceFrame.load(), traceBackground.load(), traceOverlay.load());
            ++reports;
            nextReportAt = now + 1000;
        }
    }
}

[[maybe_unused]] std::string hexBytes(const unsigned char* data, int count) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
        if (i + 1 < count) out += ' ';
    }
    return out;
}

volatile std::sig_atomic_t quitSignal = 0;
bool exitRequested = false;

void onQuitSignal(int signal) {
    quitSignal = signal;
    ds4LogRaw(signal == SIGTERM ? "signal: SIGTERM received"
              : signal == SIGINT ? "signal: SIGINT received"
              : signal == SIGHUP ? "signal: SIGHUP received"
                                 : "signal: quit signal received");
}

void onFatalSignal(int signal) {
    ds4LogRaw(signal == SIGSEGV ? "signal: SIGSEGV (invalid memory access)"
              : signal == SIGBUS ? "signal: SIGBUS"
              : signal == SIGILL ? "signal: SIGILL"
              : signal == SIGFPE ? "signal: SIGFPE"
              : signal == SIGABRT ? "signal: SIGABRT"
                                  : "signal: fatal signal");
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

// Signals that should not occur: recorded by number so any other close mechanism is visible.
void onOtherSignal(int signal) {
    char message[40] = "signal: other signal NN";
    message[21] = static_cast<char>('0' + (signal / 10) % 10);
    message[22] = static_cast<char>('0' + signal % 10);
    ds4LogRaw(message);
}

void onExit() { ds4LogRaw("atexit: process exiting"); }

void installSignalHandlers() {
    for (int s : {SIGTERM, SIGINT, SIGHUP}) std::signal(s, onQuitSignal);
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) std::signal(s, onFatalSignal);
    for (int s : {SIGQUIT, SIGUSR1, SIGUSR2, SIGTSTP, SIGCONT, SIGWINCH}) std::signal(s, onOtherSignal);
    std::signal(SIGPIPE, SIG_IGN);
    std::atexit(onExit);
    ds4Log("signal handlers installed");
}

const char* eventName(Uint32 type) {
    switch (type) {
        case SDL_QUIT: return "QUIT";
        case SDL_APP_TERMINATING: return "APP_TERMINATING";
        case SDL_APP_LOWMEMORY: return "APP_LOWMEMORY";
        case SDL_APP_WILLENTERBACKGROUND: return "APP_WILLENTERBACKGROUND";
        case SDL_APP_DIDENTERBACKGROUND: return "APP_DIDENTERBACKGROUND";
        case SDL_APP_WILLENTERFOREGROUND: return "APP_WILLENTERFOREGROUND";
        case SDL_APP_DIDENTERFOREGROUND: return "APP_DIDENTERFOREGROUND";
        case SDL_WINDOWEVENT: return "WINDOWEVENT";
        case SDL_KEYDOWN: return "KEYDOWN";
        case SDL_KEYUP: return "KEYUP";
        case SDL_MOUSEBUTTONDOWN: return "MOUSEBUTTONDOWN";
        case SDL_MOUSEBUTTONUP: return "MOUSEBUTTONUP";
        case SDL_JOYDEVICEADDED: return "JOYDEVICEADDED";
        case SDL_JOYDEVICEREMOVED: return "JOYDEVICEREMOVED";
        case SDL_CONTROLLERDEVICEADDED: return "CONTROLLERDEVICEADDED";
        case SDL_CONTROLLERDEVICEREMOVED: return "CONTROLLERDEVICEREMOVED";
        case SDL_CONTROLLERDEVICEREMAPPED: return "CONTROLLERDEVICEREMAPPED";
        case SDL_RENDER_TARGETS_RESET: return "RENDER_TARGETS_RESET";
        case SDL_RENDER_DEVICE_RESET: return "RENDER_DEVICE_RESET";
        default: return nullptr;
    }
}

// Events that fire continuously while something is held or moved; not worth a log line each.
bool noisyEvent(Uint32 type) {
    return type == SDL_MOUSEMOTION || type == SDL_JOYAXISMOTION || type == SDL_CONTROLLERAXISMOTION ||
#if SDL_VERSION_ATLEAST(2, 0, 14)
           type == SDL_CONTROLLERSENSORUPDATE || type == SDL_CONTROLLERTOUCHPADMOTION ||
#endif
           type == SDL_FINGERMOTION || type == SDL_JOYBALLMOTION || type == SDL_JOYHATMOTION ||
           type == SDL_JOYBUTTONDOWN || type == SDL_JOYBUTTONUP || type == SDL_CONTROLLERBUTTONDOWN ||
           type == SDL_CONTROLLERBUTTONUP || type == SDL_TEXTINPUT || type == SDL_MOUSEWHEEL;
}

void logEvent(const SDL_Event& event) {
    if (noisyEvent(event.type)) return;
    const char* name = eventName(event.type);
    if (event.type == SDL_WINDOWEVENT) {
        ds4Log("sdl event: WINDOWEVENT %d (data %d, %d)", event.window.event, event.window.data1, event.window.data2);
    } else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
        if (!event.key.repeat) ds4Log("sdl event: %s %s", name, SDL_GetKeyName(event.key.keysym.sym));
    } else if (name) {
        ds4Log("sdl event: %s", name);
    } else {
        ds4Log("sdl event: type 0x%x", event.type);
    }
}

#ifdef DS4_PS4
// System service status, read into an oversized buffer because only the leading fields are
// relied on: int32 event count, then flags for system UI overlay and background execution.
struct SystemStatus {
    int events = -1;
    bool overlay = false;
    bool background = false;
    int result = 0;
    unsigned char raw[16] = {};
};

SystemStatus readSystemStatus() {
    alignas(8) static unsigned char buffer[512];
    std::fill(std::begin(buffer), std::end(buffer), 0);
    SystemStatus s;
    s.result = ds4SystemServiceGetStatus(buffer);
    if (s.result == 0) {
        std::memcpy(&s.events, buffer, sizeof(int));
        s.overlay = buffer[4] != 0;
        s.background = buffer[5] != 0;
        std::memcpy(s.raw, buffer, sizeof(s.raw));
    }
    return s;
}

void pollSystemService(SystemStatus& last, Uint32 now, Uint32& nextAt) {
    if (!SDL_TICKS_PASSED(now, nextAt)) return;
    nextAt = now + 200;
    const SystemStatus s = readSystemStatus();
    if (s.result != last.result || s.overlay != last.overlay || s.background != last.background ||
        (s.events > 0) != (last.events > 0) || std::memcmp(s.raw, last.raw, sizeof(s.raw)) != 0) {
        ds4Log("system status: result=0x%08x events=%d overlay=%d background=%d raw=[%s]",
               static_cast<unsigned>(s.result), s.events, s.overlay ? 1 : 0, s.background ? 1 : 0,
               hexBytes(s.raw, 16).c_str());
    }
    if (s.result == 0 && s.events > 0 && s.events < 64) {
        alignas(8) static unsigned char event[16384];
        for (int i = 0; i < std::min(s.events, 8); ++i) {
            std::fill(std::begin(event), std::end(event), 0);
            const int received = ds4SystemServiceReceiveEvent(event);
            int type = 0;
            std::memcpy(&type, event, sizeof(int));
            ds4Log("system event: receive=0x%08x type=0x%08x data=[%s]", static_cast<unsigned>(received),
                   static_cast<unsigned>(type), hexBytes(event, 32).c_str());
            if (received != 0) break;
        }
    }
    last = s;
}
#endif

void logChecks(const std::vector<Check>& checks, std::vector<Status>& last, const Verdict& summary, std::string& lastVerdict) {
    if (last.size() != checks.size()) last.assign(checks.size(), Status::Pending);
    for (std::size_t i = 0; i < checks.size(); ++i) {
        if (checks[i].status == last[i]) continue;
        ds4Log("check: %s / %s -> %s (%s)", checks[i].area.c_str(), checks[i].check.c_str(),
               statusLabel(checks[i].status), checks[i].detail.c_str());
        last[i] = checks[i].status;
    }
    if (summary.title != lastVerdict) {
        ds4Log("verdict: %s; %s", summary.title.c_str(), summary.summary.c_str());
        lastVerdict = summary.title;
    }
}

int run() {
#ifdef DS4_PS4
    SDL_DisplayMode mode{};
    const int modeResult = SDL_GetCurrentDisplayMode(0, &mode);
    ds4Log("display mode: result=%d %dx%d @%d Hz format=%s", modeResult, mode.w, mode.h, mode.refresh_rate,
           SDL_GetPixelFormatName(mode.format));
    const bool detected = modeResult == 0 && mode.w > 0 && mode.h > 0;
    const int windowWidth = detected ? mode.w : CanvasWidth;
    const int windowHeight = detected ? mode.h : CanvasHeight;
    constexpr int position = 0;
    constexpr Uint32 flags = 0;
    constexpr const char* fontPath = "/app0/assets/font.ttf";
    constexpr const char* modelPath = "/app0/assets/dualshock4";
    constexpr const char* iconPath = "/app0/assets/icon.bmp";
#else
    constexpr int windowWidth = 1280;
    constexpr int windowHeight = 720;
    constexpr int position = SDL_WINDOWPOS_CENTERED;
    constexpr Uint32 flags = SDL_WINDOW_RESIZABLE;
    constexpr const char* fontPath = "assets/font.ttf";
    constexpr const char* modelPath = "assets/dualshock4";
    constexpr const char* iconPath = "assets/icon.bmp";
#endif
    ds4Log("creating window %dx%d", windowWidth, windowHeight);
    auto* window = SDL_CreateWindow("DS4Health", position, position, windowWidth, windowHeight, flags);
    if (!window) {
        ds4Log("window creation failed: %s", SDL_GetError());
        return 1;
    }
    ds4Log("window created");
#ifdef DS4_PS4
    auto* surface = SDL_GetWindowSurface(window);
    if (surface)
        ds4Log("window surface: %dx%d format=%s pitch=%d", surface->w, surface->h,
               SDL_GetPixelFormatName(surface->format->format), surface->pitch);
    else
        ds4Log("window surface unavailable: %s", SDL_GetError());
    auto* renderer = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
#else
    auto* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        ds4Log("accelerated renderer unavailable (%s); trying software", SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
#endif
    int result = 1;
    if (!renderer) ds4Log("renderer creation failed: %s", SDL_GetError());
    if (renderer) {
        SDL_RendererInfo info{};
        if (SDL_GetRendererInfo(renderer, &info) == 0)
            ds4Log("renderer: %s flags=0x%x", info.name, info.flags);
        Screen ui(renderer);
        const bool fontLoaded = ui.load(fontPath);
        ds4Log("font %s: %s", fontPath, fontLoaded ? "loaded" : "failed");
        const int logical = fontLoaded ? SDL_RenderSetLogicalSize(renderer, CanvasWidth, CanvasHeight) : -1;
        if (fontLoaded) ds4Log("logical size %dx%d: result=%d", CanvasWidth, CanvasHeight, logical);
        if (fontLoaded && logical == 0) {
            Controller3D model;
            if (!model.load(renderer, modelPath, theme::Background)) ds4Log("3D controller view unavailable; check packaged model files");
            SDL_Texture* icon = nullptr;
            if (SDL_Surface* bitmap = SDL_LoadBMP(iconPath)) {
                icon = SDL_CreateTextureFromSurface(renderer, bitmap);
                ds4Log("app icon %s: %dx%d texture=%s", iconPath, bitmap->w, bitmap->h, icon ? "ok" : SDL_GetError());
                SDL_FreeSurface(bitmap);
            } else {
                ds4Log("app icon unavailable: %s", SDL_GetError());
            }

            ds4Log("initializing pad");
            Pad pad;
            ds4Log("initializing system info");
            SystemInfo system;
            HealthTest test;
            InputLog log;
            OutputState output;
#ifndef DS4_PS4
            if (std::getenv("DS4_FAKE_OUTPUT")) {  // preview only: pretend two lightbar colors were sent
                output.lightIndex = 1;
                output.led = output.rumble = output.speaker = Output::Accepted;
                model.setLight(LightColors[1]);
            }
#endif
            int tab = TabLive;
#ifndef DS4_PS4
            if (const char* start = std::getenv("DS4_TAB")) tab = std::clamp(std::atoi(start), 0, TabCount - 1);  // preview only
#endif
            SaveState saved = SaveState::None;
            int previousSlot = 0;
            int testedSlot = 0;
            unsigned previousActions = 0;
            bool outputHeld = false;  // L1 + R1 vibration and melody run while the buttons stay down
            bool loggedConnected = false;
            int loggedSlot = 0;
            bool running = true;
            std::vector<Status> loggedChecks;
            std::string loggedVerdict;
            result = 0;
            // Frame timing: a heartbeat line every second, and an immediate line for slow frames.
            const double tick = 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
            Uint32 beatAt = SDL_GetTicks();
            unsigned long long frame = 0;
            int beatFrames = 0;
            double beatUpdate = 0, beatDraw = 0, beatPresent = 0, beatWorst = 0;
            int beatSamples = 0;
#ifdef DS4_PS4
            SystemStatus systemStatus;
            Uint32 systemPollAt = 0;
            SDL_ShowCursor(SDL_DISABLE);
#else
            const auto frequency = SDL_GetPerformanceFrequency();
            const auto frameTime = frequency / 60;
            auto deadline = SDL_GetPerformanceCounter();
#endif
#ifdef DS4_PS4
            bool quitLogged = false;
            bool pausedInBackground = false;
            Uint32 pausedBeatAt = 0;
            Uint32 backgroundSince = 0;
#endif
            std::thread watchdog;
            ds4Log("entering main loop (pid %d)", static_cast<int>(getpid()));
            watchdogStop = false;
            stage("loop start");
            watchdog = std::thread(watchdogLoop);
            while (running) {
                ++frame;
                traceFrame.store(frame);
                stage("frame: poll events");
                // The first frames log every step, to show where startup stops if it does.
                const bool trace = frame <= 3;
                if (trace) ds4Log("frame %llu: events", frame);
                unsigned keyboard = 0;
                int clickedTab = -1;
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    logEvent(event);
                    if (event.type == SDL_QUIT) {
                        ds4Log("SDL_QUIT received");
                        running = false;
                    }
                    if (event.type == SDL_APP_TERMINATING) running = false;
                    if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                        switch (event.key.keysym.sym) {
                            case SDLK_ESCAPE: running = false; break;
                            case SDLK_TAB: keyboard |= NextSlot; break;
                            case SDLK_SPACE: keyboard |= OutputTest; break;
                            case SDLK_LEFT: keyboard |= PrevTab; break;
                            case SDLK_RIGHT: keyboard |= NextTab; break;
                            case SDLK_c: keyboard |= Recenter; break;
                            case SDLK_r: keyboard |= Restart; break;
                            default: break;
                        }
                    }
                    if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT)
                        clickedTab = tabAt(ui, tab, event.button.x, event.button.y);
                }
#ifdef DS4_PS4
                // Returning from main after tearing SDL down is reported by other OpenOrbis apps to
                // end in CE-34878-0, so a quit signal takes the same clean exit as Options + Circle:
                // release everything, then leave through sceSystemServiceLoadExec("exit").
                if (quitSignal && !quitLogged) {
                    ds4Log("quit signal %d received; leaving through the clean exit", static_cast<int>(quitSignal));
                    quitLogged = true;
                    exitRequested = true;
                    running = false;
                }
#else
                if (quitSignal) {
                    ds4Log("quit signal %d handled; leaving main loop", static_cast<int>(quitSignal));
                    running = false;
                }
#endif
                if (!running) {
                    ds4Log("main loop exit requested at frame %llu", frame);
                    break;
                }
                const Uint64 frameStart = SDL_GetPerformanceCounter();
                const Uint32 now = SDL_GetTicks();
#ifdef DS4_PS4
                stage("frame: system service poll");
                pollSystemService(systemStatus, now, systemPollAt);
                traceBackground.store(systemStatus.background ? 1 : 0);
                traceOverlay.store(systemStatus.overlay ? 1 : 0);
                // In the background the system may stop consuming video flips, and a present that
                // never returns hangs "Close Application". Keep reading events and the system
                // status, but submit no frames until the app is in front again.
                if (systemStatus.background) {
                    if (!pausedInBackground) {
                        ds4Log("app in background at frame %llu; frames paused", frame);
                        pausedInBackground = true;
                        ds4Log("background: releasing pad and network");
                        pad.release();
                        system.releaseNetwork();
                        ds4Log("background: pad and network released");
                        backgroundSince = now;
                    }
                    // The system ends a backgrounded app by killing it with the video output still
                    // open, which hangs the console. Leave through the clean exit instead, once the
                    // app has stayed in the background long enough not to be a brief overlay.
                    if (SDL_TICKS_PASSED(now, backgroundSince + 1000)) {
                        ds4Log("in background for over 1 s; leaving through the clean exit");
                        exitRequested = true;
                        running = false;
                        continue;
                    }
                    if (SDL_TICKS_PASSED(now, pausedBeatAt)) {
                        pausedBeatAt = now + 1000;
                        ds4Log("paused heartbeat: frame %llu, status events=%d overlay=%d background=%d", frame,
                               systemStatus.events, systemStatus.overlay ? 1 : 0, systemStatus.background ? 1 : 0);
                    }
                    stage("paused: sleep");
                    SDL_Delay(50);
                    continue;
                }
                if (pausedInBackground) {
                    ds4Log("app in front again at frame %llu; frames resumed", frame);
                    pausedInBackground = false;
                    system.resumeNetwork();
                    beatAt = SDL_GetTicks();
                    beatFrames = 0;
                    beatUpdate = beatDraw = beatPresent = beatWorst = 0;
                }
#endif
                if (trace) ds4Log("frame %llu: pad read", frame);
                stage("frame: pad.read");
#ifndef DS4_PS4
                const auto s = std::getenv("DS4_MOCK") ? mockPad(frame) : pad.read(now);  // mock is preview only
#else
                const auto s = pad.read(now);
#endif
                if (s.connected != loggedConnected || (s.connected && s.slot != loggedSlot)) {
                    ds4Log("controller %s%s%s", s.connected ? "connected" : "disconnected",
                           s.connected ? "; slot " : "", s.connected ? std::to_string(s.slot).c_str() : "");
                    loggedConnected = s.connected;
                    loggedSlot = s.slot;
                }
                if (previousSlot != s.slot) output = {};
#ifndef DS4_PS4
                if (std::getenv("DS4_FAKE_OUTPUT") && frame == 3) {  // preview only: show the outputs as already sent
                    output.lightIndex = 1;
                    output.led = output.rumble = output.speaker = Output::Accepted;
                    model.setLight(LightColors[1]);
                }
#endif
                // A different controller restarts the test; a brief disconnect does not.
                if (s.connected && s.slot != testedSlot) {
                    if (testedSlot != 0) {
                        ds4Log("different controller slot %d (was %d); test reset", s.slot, testedSlot);
                        model.clearLight();
                        test.reset(now);
                        saved = SaveState::None;
                    }
                    testedSlot = s.slot;
                }
                const unsigned combos = comboActions(s);
                // Suppress buttons held across a slot change until released.
                const unsigned actions = keyboard | (previousSlot == s.slot ? combos & ~previousActions : 0);
                if (actions) ds4Log("actions: %s (%s)", actionNames(actions).c_str(), keyboard ? "keyboard" : "controller");
                previousSlot = s.slot;
                previousActions = combos;

                if (trace) ds4Log("frame %llu: update", frame);
                stage("frame: update");
                model.update(s);
                test.update(s, now);
                log.update(s, now);
                system.refresh(now);
                beatSamples += s.motionSampleCount;

                const int previousTab = tab;
                if (actions & PrevTab) tab = (tab + TabCount - 1) % TabCount;
                if (actions & NextTab) tab = (tab + 1) % TabCount;
                if (clickedTab >= 0) tab = clickedTab;
                if (tab != previousTab) ds4Log("tab: %s -> %s", TabLogNames[previousTab], TabLogNames[tab]);
                if (actions & NextSlot) {
                    ds4Log("next controller slot requested");
                    pad.next();
                }
                if (actions & Recenter) {
                    model.recenter();
                    log.add(now, "3D view", "recentered", theme::Blue);
                    ds4Log("3D view recentered");
                }
                if (actions & Restart) {
                    test.reset(now);
                    output = {};
                    saved = SaveState::None;
                    log.add(now, "Test", "restarted", theme::Amber);
                    ds4Log("test restarted");
                }
                if (outputHeld && !(combos & OutputTest)) {
                    pad.stopHold(now);
                    outputHeld = false;
                    ds4Log("output test: buttons released");
                }
                if (s.connected && (actions & OutputTest)) {
                    outputHeld = (combos & OutputTest) != 0;
                    output.lightIndex = (output.lightIndex + 1) % static_cast<int>(LightColors.size());
                    const Uint64 outputStart = SDL_GetPerformanceCounter();
                    output.led = pad.light(LightColors[output.lightIndex]);
                    const Uint64 afterLight = SDL_GetPerformanceCounter();
                    if (output.led == Output::Accepted) model.setLight(LightColors[output.lightIndex]);
                    output.rumble = pad.rumble(now);
                    const Uint64 afterRumble = SDL_GetPerformanceCounter();
                    output.speaker = pad.speaker();
                    const Uint64 afterSpeaker = SDL_GetPerformanceCounter();
                    {
                        const double ms = 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
                        ds4Log("output test timing: lightbar %.1f ms, rumble %.1f ms, speaker %.1f ms",
                               (afterLight - outputStart) * ms, (afterRumble - afterLight) * ms,
                               (afterSpeaker - afterRumble) * ms);
                    }
                    log.add(now, "Output", "lightbar+rumble+speaker", theme::Amber);
                    ds4Log("output test: color=%d light=%d rumble=%d speaker=%d", output.lightIndex, static_cast<int>(output.led),
                           static_cast<int>(output.rumble), static_cast<int>(output.speaker));
                }

                if (actions & Exit) {
                    ds4Log("exit requested from the controller");
                    exitRequested = true;
                    running = false;
                }
                stage("frame: checks and report");
                const auto checks = buildChecks(test, s, output);
                const auto summary = verdict(checks);
                logChecks(checks, loggedChecks, summary, loggedVerdict);
                if (tab == TabReport && previousTab != TabReport) {
                    saved = writeReport(summary, checks, controllerRows(s), system.console(), now - test.startedAt())
                                ? SaveState::Saved
                                : SaveState::Failed;
                }

                if (trace) ds4Log("frame %llu: draw", frame);
                const Uint64 drawStart = SDL_GetPerformanceCounter();
                stage("frame: draw");
                drawFrame(ui, ViewState{s, test, log, system, output, checks, summary, model, icon, tab, now, saved});
                if (trace) ds4Log("frame %llu: present", frame);
                const Uint64 presentStart = SDL_GetPerformanceCounter();
                stage("frame: SDL_RenderPresent");
#ifndef DS4_PS4
                // Desktop preview only: DS4_SCREENSHOT=<file.bmp> saves frame 25 and quits.
                if (const char* shot = std::getenv("DS4_SCREENSHOT"); shot && frame == (std::getenv("DS4_SHOT_FRAME") ? static_cast<unsigned long long>(std::atoll(std::getenv("DS4_SHOT_FRAME"))) : 25ull)) {
                    int w = 0, h = 0;
                    SDL_GetRendererOutputSize(renderer, &w, &h);
                    if (SDL_Surface* capture = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888)) {
                        SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, capture->pixels, capture->pitch);
                        SDL_SaveBMP(capture, shot);
                        SDL_FreeSurface(capture);
                        ds4Log("screenshot saved to %s (%dx%d)", shot, w, h);
                    }
                    running = false;
                }
#endif
                SDL_RenderPresent(renderer);
#ifdef DS4_PS4
                stage("frame: SDL_UpdateWindowSurface");
                // While the system overlay is up, bracket the flip so a hang shows where it stopped.
                if (systemStatus.overlay) ds4Log("frame %llu: flip begin (overlay)", frame);
                // OpenOrbis presents the window surface on the next video flip.
                if (SDL_UpdateWindowSurface(window) < 0) {
                    ds4Log("SDL_UpdateWindowSurface failed: %s", SDL_GetError());
                    result = 1;
                    break;
                }
                if (systemStatus.overlay) ds4Log("frame %llu: flip end (overlay)", frame);
#endif
                stage("frame: end");
                const Uint64 frameEnd = SDL_GetPerformanceCounter();
                if (trace) ds4Log("frame %llu: done", frame);
                const double update = (drawStart - frameStart) * tick;
                const double draw = (presentStart - drawStart) * tick;
                const double present = (frameEnd - presentStart) * tick;
                const double total = update + draw + present;
                if (total > 400.0)
                    ds4Log("slow frame %llu: %.0f ms (update %.0f, draw %.0f, present %.0f) tab %s", frame, total,
                           update, draw, present, TabLogNames[tab]);
                beatUpdate += update;
                beatDraw += draw;
                beatPresent += present;
                beatWorst = std::max(beatWorst, total);
                ++beatFrames;
                if (now - beatAt >= 1000) {
                    ds4Log("alive: frame %llu, %.1f fps, avg update %.1f / draw %.1f / present %.1f ms, worst %.0f ms; "
                           "tab %s; pad %s slot %d buttons 0x%04x rate %d gyro samples %d",
                           frame, beatFrames * 1000.0 / (now - beatAt), beatUpdate / beatFrames, beatDraw / beatFrames,
                           beatPresent / beatFrames, beatWorst, TabLogNames[tab], s.connected ? "on" : "off", s.slot,
                           s.buttons, s.reportRate, beatSamples);
                    char phases[200];
                    model.timingReport(phases, sizeof phases);
                    ds4Log("3D phases: %s", phases);
                    beatAt = now;
                    beatFrames = 0;
                    beatSamples = 0;
                    beatUpdate = beatDraw = beatPresent = beatWorst = 0;
                }
#ifndef DS4_PS4
                deadline += frameTime;
                const auto counter = SDL_GetPerformanceCounter();
                if (counter < deadline) {
                    SDL_Delay(static_cast<Uint32>((deadline - counter) * 1000 / frequency));
                } else if (counter - deadline > frameTime) {
                    deadline = counter;
                }
#endif
            }
            stage("shutdown");
            watchdogStop = true;
            if (watchdog.joinable()) watchdog.join();
            ds4Log("main loop ended after %llu frames; releasing resources", frame);
            if (icon) SDL_DestroyTexture(icon);
            ds4Log("releasing system info, pad and 3D view");
        } else {
            ds4Log("Could not load %s or set render size: %s", fontPath, SDL_GetError());
        }
        ds4Log("resources released");
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    ds4Log("renderer destroyed");
    SDL_DestroyWindow(window);
    ds4Log("window destroyed");
    return result;
}
}

int main(int, char**) {
    SDL_SetMainReady();
    ds4LogOpen();
    ds4Log("startup: DS4Health %s, built %s %s", appVersion().c_str(), __DATE__, __TIME__);
    SDL_version compiled{}, linked{};
    SDL_VERSION(&compiled);
    SDL_GetVersion(&linked);
    ds4Log("SDL compiled %d.%d.%d, linked %d.%d.%d; SDL_ttf %d.%d.%d", compiled.major, compiled.minor, compiled.patch,
           linked.major, linked.minor, linked.patch, SDL_TTF_MAJOR_VERSION, SDL_TTF_MINOR_VERSION, SDL_TTF_PATCHLEVEL);
    installSignalHandlers();
#ifdef DS4_PS4
    constexpr Uint32 systems = SDL_INIT_VIDEO | SDL_INIT_TIMER;
#else
    constexpr Uint32 systems = SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER;
#endif
    ds4Log("SDL_Init");
    if (SDL_Init(systems) < 0) {
        ds4Log("SDL_Init failed: %s", SDL_GetError());
        ds4LogClose();
        return 1;
    }
    ds4Log("SDL ready: video driver %s, %d display(s), %d CPU(s), %d MB RAM",
           SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none", SDL_GetNumVideoDisplays(),
           SDL_GetCPUCount(), SDL_GetSystemRAM());
    int result = 1;
    if (TTF_Init() == 0) {
        ds4Log("TTF_Init ok");
        result = run();
        if (result != 0) ds4Log("application returned error: %s", SDL_GetError());
        TTF_Quit();
        ds4Log("TTF_Quit done");
    } else {
        ds4Log("TTF_Init failed: %s", TTF_GetError());
    }
    SDL_Quit();
    ds4Log("shutdown; result=%d", result);
#ifdef DS4_PS4
    if (exitRequested) {
        // The clean way out on PS4: everything is released, so hand control back to the system.
        ds4Log("leaving through sceSystemServiceLoadExec(exit)");
        ds4LogClose();
        ds4SystemServiceLoadExec("exit", nullptr);
        _exit(0);
    }
#endif
    ds4LogClose();
    return result;
}
