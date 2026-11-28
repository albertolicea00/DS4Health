#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_ttf.h>
#include "pad.h"
#include "log.h"
#include "controller3d.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr int Width = 1920;
constexpr int Height = 1080;
constexpr SDL_Color Background{10, 17, 26, 255};
constexpr SDL_Color Card{17, 27, 40, 255};
constexpr SDL_Color Line{43, 62, 80, 255};
constexpr SDL_Color White{235, 245, 251, 255};
constexpr SDL_Color Muted{162, 184, 202, 255};
constexpr SDL_Color Mint{85, 233, 185, 255};
constexpr SDL_Color Blue{95, 190, 255, 255};
constexpr SDL_Color Amber{255, 203, 122, 255};
constexpr SDL_Color Pink{255, 129, 155, 255};
constexpr std::array<SDL_Color, 4> LightColors{{{255, 0, 0, 255}, {0, 255, 0, 255},
                                                {0, 0, 255, 255}, {255, 255, 255, 255}}};
constexpr float Pi = 3.14159265358979323846f;

enum Type { Small, Body, Value, Heading, Title, TypeCount };

std::string format(const char* pattern, ...) {
    char buffer[256];
    va_list args;
    va_start(args, pattern);
    std::vsnprintf(buffer, sizeof(buffer), pattern, args);
    va_end(args);
    return buffer;
}

class Screen {
public:
    explicit Screen(SDL_Renderer* renderer) : renderer(renderer) {}
    ~Screen() {
        for (auto& label : labels) if (label.texture) SDL_DestroyTexture(label.texture);
        for (auto* font : fonts) if (font) TTF_CloseFont(font);
    }

    bool load(const char* path) {
        const int sizes[] = {21, 25, 30, 34, 62};
        for (int i = 0; i < TypeCount; ++i) {
            fonts[i] = TTF_OpenFont(path, sizes[i]);
            if (!fonts[i]) return false;
            if (i >= Heading) TTF_SetFontStyle(fonts[i], TTF_STYLE_BOLD);
        }
        return true;
    }

    void color(SDL_Color c) { SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a); }
    SDL_Renderer* getRenderer() const { return renderer; }

    void fill(int x, int y, int w, int h, SDL_Color c) {
        if (w <= 0 || h <= 0) return;
        const SDL_Rect rect{x, y, w, h};
        color(c);
        SDL_RenderFillRect(renderer, &rect);
    }

    void outline(int x, int y, int w, int h, SDL_Color c) {
        const SDL_Rect rect{x, y, w, h};
        color(c);
        SDL_RenderDrawRect(renderer, &rect);
    }

    void line(int x1, int y1, int x2, int y2, SDL_Color c) {
        color(c);
        SDL_RenderDrawLine(renderer, x1, y1, x2, y2);
    }

    void dot(int x, int y, int radius, SDL_Color c) {
        color(c);
        for (int dy = -radius; dy <= radius; ++dy) {
            const int dx = static_cast<int>(std::sqrt(radius * radius - dy * dy));
            SDL_RenderDrawLine(renderer, x - dx, y + dy, x + dx, y + dy);
        }
    }

    // Keep only the last texture for each field so live numbers cannot grow the cache.
    void text(int x, int y, const std::string& text, Type size = Body,
              SDL_Color tint = White, int limit = 0, bool centered = false) {
        if (text.empty()) return;
        auto* label = &labels.back();
        for (auto& entry : labels) {
            if (!entry.used || (entry.x == x && entry.y == y && entry.size == size)) {
                label = &entry;
                break;
            }
        }
        if (!label->texture || label->value != text || label->size != size) {
            if (label->texture) SDL_DestroyTexture(label->texture);
            label->texture = nullptr;
            if (auto* surface = TTF_RenderUTF8_Blended(fonts[size], text.c_str(), White)) {
                label->texture = SDL_CreateTextureFromSurface(renderer, surface);
                label->w = surface->w;
                label->h = surface->h;
                SDL_FreeSurface(surface);
            }
            label->value = text;
        }
        label->used = true;
        label->x = x;
        label->y = y;
        label->size = size;
        if (!label->texture) return;
        const int w = limit > 0 ? std::min(limit, label->w) : label->w;
        const SDL_Rect target{x - (centered ? w / 2 : 0), y, w, label->h};
        SDL_SetTextureColorMod(label->texture, tint.r, tint.g, tint.b);
        SDL_RenderCopy(renderer, label->texture, nullptr, &target);
    }

    void panel(int x, int y, int w, int h) {
        fill(x, y, w, h, Card);
        outline(x, y, w, h, Line);
    }

private:
    struct Label {
        bool used = false;
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        Type size = Body;
        std::string value;
        SDL_Texture* texture = nullptr;
    };
    SDL_Renderer* renderer;
    std::array<TTF_Font*, TypeCount> fonts{};
    std::array<Label, 160> labels{};
};

struct OutputTest {
    int lightIndex = -1;
    Output led = Output::Untested;
    Output rumble = Output::Untested;
};

void overview(Screen& ui, const PadState& s) {
    ui.text(64, 40, "DS4Health", Title);
    ui.text(66, 113, "DualShock 4  /  Live input monitor", Body, Muted);
    ui.dot(72, 155, 4, s.connected ? Mint : Amber);
    ui.text(88, 142, s.connected ? "Controller connected" : "Waiting for controller", Small,
            s.connected ? Mint : Amber);
}

struct ActiveInput {
    std::string name;
    std::string value;
    SDL_Color accent;
};

void inputs(Screen& ui, const PadState& s) {
    constexpr const char* buttonNames[] = {
        "Cross", "Circle", "Square", "Triangle", "Up", "Down", "Left", "Right",
        "L1", "R1", "L3", "R3", "Share", "Options", "PS", "Touch click"
    };
    constexpr SDL_Color faceColors[] = {Blue, Pink, {217, 169, 250, 255}, Mint};
    std::vector<ActiveInput> active;
    if (s.connected) {
        for (int i = 0; i < ButtonCount; ++i) {
            if (!((s.available & (1u << i)) && held(s, static_cast<Button>(i)))) continue;
            active.push_back({buttonNames[i], "Pressed", i < 4 ? faceColors[i] : Mint});
        }
        for (int i = 0; i < 2; ++i) {
            if (s.triggers[i] >= 8)
                active.push_back({i == 0 ? "L2" : "R2", format("%d%%", (s.triggers[i] * 100 + 127) / 255),
                                  i == 0 ? Mint : Blue});
        }
        for (int i = 0; i < 2; ++i) {
            const float x = (s.sticks[i].x - 128) / 127.0f;
            const float y = (s.sticks[i].y - 128) / 127.0f;
            if (std::sqrt(x * x + y * y) >= 0.12f)
                active.push_back({i == 0 ? "Left stick" : "Right stick",
                                  format("X %+.2f   Y %+.2f", x, y), i == 0 ? Mint : Blue});
        }
        const int fingers = static_cast<int>(s.fingers[0].active) + static_cast<int>(s.fingers[1].active);
        if (fingers) active.push_back({"Touchpad", format("%d finger%s", fingers, fingers == 1 ? "" : "s"), Blue});
    }

    ui.panel(64, 190, 530, 796);
    ui.text(88, 209, "Live inputs", Heading);
    ui.text(88, 255, s.connected ? "Controls currently active" : "Connect a controller to begin", Small, Muted);
    if (active.empty()) {
        ui.dot(96, 316, 4, s.connected ? Line : Amber);
        ui.text(115, 302, s.connected ? "Nothing pressed" : "Waiting for input", Body, Muted);
        return;
    }
    constexpr int firstY = 298;
    constexpr int rowHeight = 42;
    constexpr int maxRows = 15;
    const int shown = std::min(static_cast<int>(active.size()), maxRows);
    for (int i = 0; i < shown; ++i) {
        const int y = firstY + i * rowHeight;
        ui.dot(96, y + 13, 4, active[i].accent);
        ui.text(115, y, active[i].name, Body, White, 224);
        ui.text(365, y + 2, active[i].value, Small, active[i].accent, 200);
    }
    if (static_cast<int>(active.size()) > shown)
        ui.text(115, firstY + shown * rowHeight, format("+ %d more active inputs", static_cast<int>(active.size()) - shown),
                Small, Muted);
}

void controllerView(Screen& ui, const PadState& s, Controller3D& model) {
    model.draw(ui.getRenderer(), s, 618, 190, 1238, 774);
}

void draw(Screen& ui, const PadState& pad, Controller3D& model) {
    ui.fill(0, 0, Width, Height, Background);
    overview(ui, pad);
    inputs(ui, pad);
    controllerView(ui, pad, model);
    ui.text(64, 1011, "L1 + R1  Test lightbar and rumble    /    Options + R1  Next slot",
            Small, Muted, 1196);
}

int run() {
#ifdef DS4_PS4
    SDL_DisplayMode mode{};
    const bool detected = SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0;
    const int windowWidth = detected ? mode.w : Width;
    const int windowHeight = detected ? mode.h : Height;
    constexpr int position = 0;
    constexpr Uint32 flags = 0;
    constexpr const char* fontPath = "/app0/assets/font.ttf";
    constexpr const char* modelPath = "/app0/assets/dualshock4";
#else
    constexpr int windowWidth = 1280;
    constexpr int windowHeight = 720;
    constexpr int position = SDL_WINDOWPOS_CENTERED;
    constexpr Uint32 flags = SDL_WINDOW_RESIZABLE;
    constexpr const char* fontPath = "assets/font.ttf";
    constexpr const char* modelPath = "assets/dualshock4";
#endif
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
        if (ui.load(fontPath) && SDL_RenderSetLogicalSize(renderer, Width, Height) == 0) {
            Controller3D model;
            if (!model.load(renderer, modelPath)) ds4Log("3D controller view unavailable; check packaged model files");
            Pad pad;
            OutputTest output;
            int previousSlot = 0;
            unsigned previousActions = 0;
            bool running = true;
            result = 0;
            SDL_ShowCursor(SDL_DISABLE);
#ifndef DS4_PS4
            const auto frequency = SDL_GetPerformanceFrequency();
            const auto frameTime = frequency / 60;
            auto deadline = SDL_GetPerformanceCounter();
#endif
            while (running) {
                constexpr unsigned Next = 1, Test = 2;
                unsigned keyboard = 0;
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (event.type == SDL_QUIT) {
                        ds4Log("SDL_QUIT received");
                        running = false;
                    }
                    if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                        switch (event.key.keysym.sym) {
                            case SDLK_ESCAPE: running = false; break;
                            case SDLK_TAB: keyboard |= Next; break;
                            case SDLK_SPACE: keyboard |= Test; break;
                        }
                    }
                }
                if (!running) break;
                const Uint32 now = SDL_GetTicks();
                const auto s = pad.read(now);
                static bool loggedConnected = false;
                static int loggedSlot = 0;
                if (s.connected != loggedConnected || (s.connected && s.slot != loggedSlot)) {
                    ds4Log("controller %s%s%s", s.connected ? "connected" : "disconnected",
                           s.connected ? "; slot " : "", s.connected ? std::to_string(s.slot).c_str() : "");
                    loggedConnected = s.connected;
                    loggedSlot = s.slot;
                }
                if (previousSlot != s.slot) output = {};
                unsigned combos = 0;
                if (s.connected) {
                    if (held(s, Options)) {
                        if (held(s, R1)) combos |= Next;
                    } else if (held(s, L1) && held(s, R1)) {
                        combos |= Test;
                    }
                }
                // Suppress buttons held across a slot change until released.
                const unsigned actions = keyboard | (previousSlot == s.slot ? combos & ~previousActions : 0);
                previousSlot = s.slot;
                previousActions = combos;
                if (actions & Next) {
                    ds4Log("next controller slot requested");
                    pad.next();
                }
                if (s.connected) {
                    if (actions & Test) {
                        output.lightIndex = (output.lightIndex + 1) % static_cast<int>(LightColors.size());
                        output.led = pad.light(LightColors[output.lightIndex]);
                        output.rumble = pad.rumble(now);
                        ds4Log("output test: light=%d rumble=%d", static_cast<int>(output.led), static_cast<int>(output.rumble));
                    }
                }

                draw(ui, s, model);
                SDL_RenderPresent(renderer);
#ifdef DS4_PS4
                // OpenOrbis presents the window surface on the next video flip.
                if (SDL_UpdateWindowSurface(window) < 0) {
                    ds4Log("SDL_UpdateWindowSurface failed: %s", SDL_GetError());
                    result = 1;
                    break;
                }
#else
                deadline += frameTime;
                const auto counter = SDL_GetPerformanceCounter();
                if (counter < deadline) {
                    SDL_Delay(static_cast<Uint32>((deadline - counter) * 1000 / frequency));
                } else if (counter - deadline > frameTime) {
                    deadline = counter;
                }
#endif
            }
        } else {
            std::fprintf(stderr, "Could not load %s or set render size: %s\n", fontPath, SDL_GetError());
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
