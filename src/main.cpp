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

#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr std::array<SDL_Color, 4> LightColors{{{255, 0, 0, 255}, {0, 255, 0, 255},
                                                {0, 0, 255, 255}, {255, 255, 255, 255}}};

enum Action : unsigned {
    PrevTab = 1u << 0,
    NextTab = 1u << 1,
    OutputTest = 1u << 2,
    Recenter = 1u << 3,
    NextSlot = 1u << 4,
    Restart = 1u << 5,
};

// Controller shortcuts. Options acts as a modifier so plain presses stay free for testing.
unsigned comboActions(const PadState& s) {
    if (!s.connected) return 0;
    unsigned actions = 0;
    if (held(s, Options)) {
        if (held(s, L1)) actions |= PrevTab;
        if (held(s, R1)) actions |= NextTab;
        if (held(s, Square)) actions |= Recenter;
        if (held(s, Triangle)) actions |= NextSlot;
        if (held(s, Cross)) actions |= Restart;
    } else if (held(s, L1) && held(s, R1)) {
        actions |= OutputTest;
    }
    return actions;
}

int run() {
#ifdef DS4_PS4
    SDL_DisplayMode mode{};
    const bool detected = SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0;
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
    ds4Log("window %dx%d", windowWidth, windowHeight);
    auto* window = SDL_CreateWindow("DS4Health", position, position, windowWidth, windowHeight, flags);
    if (!window) {
        ds4Log("window creation failed: %s", SDL_GetError());
        return 1;
    }
#ifdef DS4_PS4
    auto* surface = SDL_GetWindowSurface(window);
    auto* renderer = surface ? SDL_CreateSoftwareRenderer(surface) : nullptr;
#else
    auto* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
#endif
    int result = 1;
    if (!renderer) ds4Log("renderer creation failed: %s", SDL_GetError());
    if (renderer) {
        Screen ui(renderer);
        if (ui.load(fontPath) && SDL_RenderSetLogicalSize(renderer, CanvasWidth, CanvasHeight) == 0) {
            Controller3D model;
            if (!model.load(renderer, modelPath, theme::Background)) ds4Log("3D controller view unavailable; check packaged model files");
            SDL_Texture* icon = nullptr;
            if (SDL_Surface* bitmap = SDL_LoadBMP(iconPath)) {
                icon = SDL_CreateTextureFromSurface(renderer, bitmap);
                SDL_FreeSurface(bitmap);
            } else {
                ds4Log("app icon unavailable: %s", SDL_GetError());
            }

            Pad pad;
            SystemInfo system;
            HealthTest test;
            InputLog log;
            OutputState output;
            int tab = TabLive;
            SaveState saved = SaveState::None;
            int previousSlot = 0;
            int testedSlot = 0;
            unsigned previousActions = 0;
            bool loggedConnected = false;
            int loggedSlot = 0;
            bool running = true;
            result = 0;
            // Frame timing, written to the log every 5 seconds.
            const double tick = 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
            Uint32 perfAt = SDL_GetTicks();
            int perfFrames = 0;
            double perfUpdate = 0, perfDraw = 0, perfPresent = 0;
#ifdef DS4_PS4
            SDL_ShowCursor(SDL_DISABLE);
#else
            const auto frequency = SDL_GetPerformanceFrequency();
            const auto frameTime = frequency / 60;
            auto deadline = SDL_GetPerformanceCounter();
#endif
            while (running) {
                unsigned keyboard = 0;
                int clickedTab = -1;
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (event.type == SDL_QUIT) {
                        ds4Log("SDL_QUIT received");
                        running = false;
                    }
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
                if (!running) break;
                const Uint64 frameStart = SDL_GetPerformanceCounter();
                const Uint32 now = SDL_GetTicks();
                const auto s = pad.read(now);
                if (s.connected != loggedConnected || (s.connected && s.slot != loggedSlot)) {
                    ds4Log("controller %s%s%s", s.connected ? "connected" : "disconnected",
                           s.connected ? "; slot " : "", s.connected ? std::to_string(s.slot).c_str() : "");
                    loggedConnected = s.connected;
                    loggedSlot = s.slot;
                }
                if (previousSlot != s.slot) output = {};
                // A different controller restarts the test; a brief disconnect does not.
                if (s.connected && s.slot != testedSlot) {
                    if (testedSlot != 0) {
                        test.reset(now);
                        saved = SaveState::None;
                    }
                    testedSlot = s.slot;
                }
                const unsigned combos = comboActions(s);
                // Suppress buttons held across a slot change until released.
                const unsigned actions = keyboard | (previousSlot == s.slot ? combos & ~previousActions : 0);
                previousSlot = s.slot;
                previousActions = combos;

                model.update(s);
                test.update(s, now);
                log.update(s, now);
                system.refresh(now);

                const int previousTab = tab;
                if (actions & PrevTab) tab = (tab + TabCount - 1) % TabCount;
                if (actions & NextTab) tab = (tab + 1) % TabCount;
                if (clickedTab >= 0) tab = clickedTab;
                if (actions & NextSlot) {
                    ds4Log("next controller slot requested");
                    pad.next();
                }
                if (actions & Recenter) {
                    model.recenter();
                    log.add(now, "3D view", "recentered", theme::Blue);
                }
                if (actions & Restart) {
                    test.reset(now);
                    output = {};
                    saved = SaveState::None;
                    log.add(now, "Test", "restarted", theme::Amber);
                    ds4Log("test restarted");
                }
                if (s.connected && (actions & OutputTest)) {
                    output.lightIndex = (output.lightIndex + 1) % static_cast<int>(LightColors.size());
                    output.led = pad.light(LightColors[output.lightIndex]);
                    output.rumble = pad.rumble(now);
                    log.add(now, "Output", "lightbar+rumble", theme::Amber);
                    ds4Log("output test: light=%d rumble=%d", static_cast<int>(output.led), static_cast<int>(output.rumble));
                }

                const auto checks = buildChecks(test, s, output);
                const auto summary = verdict(checks);
                if (tab == TabReport && previousTab != TabReport) {
                    saved = writeReport(summary, checks, controllerRows(s), system.console(), now - test.startedAt())
                                ? SaveState::Saved
                                : SaveState::Failed;
                }

                const Uint64 drawStart = SDL_GetPerformanceCounter();
                drawFrame(ui, ViewState{s, test, log, system, output, checks, summary, model, icon, tab, now, saved});
                const Uint64 presentStart = SDL_GetPerformanceCounter();
                SDL_RenderPresent(renderer);
#ifdef DS4_PS4
                // OpenOrbis presents the window surface on the next video flip.
                if (SDL_UpdateWindowSurface(window) < 0) {
                    ds4Log("SDL_UpdateWindowSurface failed: %s", SDL_GetError());
                    result = 1;
                    break;
                }
#endif
                const Uint64 frameEnd = SDL_GetPerformanceCounter();
                perfUpdate += (drawStart - frameStart) * tick;
                perfDraw += (presentStart - drawStart) * tick;
                perfPresent += (frameEnd - presentStart) * tick;
                ++perfFrames;
                if (now - perfAt >= 5000) {
                    ds4Log("perf: %.1f fps; update %.1f ms, draw %.1f ms, present %.1f ms; tab %d",
                           perfFrames * 1000.0 / (now - perfAt), perfUpdate / perfFrames, perfDraw / perfFrames,
                           perfPresent / perfFrames, tab);
                    perfAt = now;
                    perfFrames = 0;
                    perfUpdate = perfDraw = perfPresent = 0;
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
            if (icon) SDL_DestroyTexture(icon);
        } else {
            ds4Log("Could not load %s or set render size: %s", fontPath, SDL_GetError());
        }
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    return result;
}
}

int main(int, char**) {
    SDL_SetMainReady();
    ds4LogOpen();
    ds4Log("startup");
#ifdef DS4_PS4
    constexpr Uint32 systems = SDL_INIT_VIDEO | SDL_INIT_TIMER;
#else
    constexpr Uint32 systems = SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER;
#endif
    if (SDL_Init(systems) < 0) {
        ds4Log("SDL_Init failed: %s", SDL_GetError());
        ds4LogClose();
        return 1;
    }
    int result = 1;
    if (TTF_Init() == 0) {
        result = run();
        if (result != 0) ds4Log("application returned error: %s", SDL_GetError());
        TTF_Quit();
    } else {
        ds4Log("TTF_Init failed: %s", TTF_GetError());
    }
    SDL_Quit();
    ds4Log("shutdown; result=%d", result);
    ds4LogClose();
    return result;
}
