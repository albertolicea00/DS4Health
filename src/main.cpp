#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_ttf.h>
#include "pad.h"
#include "log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

constexpr int Width = 1920;
constexpr int Height = 1080;
constexpr SDL_Color Background{10, 17, 26, 255};
constexpr SDL_Color Card{17, 27, 40, 255};
constexpr SDL_Color Tile{24, 38, 54, 255};
constexpr SDL_Color Line{43, 62, 80, 255};
constexpr SDL_Color White{235, 245, 251, 255};
constexpr SDL_Color Muted{162, 184, 202, 255};
constexpr SDL_Color Mint{85, 233, 185, 255};
constexpr SDL_Color Blue{95, 190, 255, 255};
constexpr SDL_Color Amber{255, 203, 122, 255};
constexpr SDL_Color Pink{255, 129, 155, 255};
constexpr SDL_Color Trail{48, 129, 114, 255};
constexpr std::array<SDL_Color, 4> LightColors{{{255, 0, 0, 255}, {0, 255, 0, 255},
                                                {0, 0, 255, 255}, {255, 255, 255, 255}}};
constexpr const char* LightNames[] = {"Red", "Green", "Blue", "White"};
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

    void ring(int x, int y, int radius, SDL_Color c) {
        std::array<SDL_Point, 65> points{};
        for (std::size_t i = 0; i < points.size(); ++i) {
            const float a = static_cast<float>(i) * (2 * Pi / (points.size() - 1));
            points[i] = {x + static_cast<int>(std::round(std::cos(a) * radius)),
                         y + static_cast<int>(std::round(std::sin(a) * radius))};
        }
        color(c);
        SDL_RenderDrawLines(renderer, points.data(), static_cast<int>(points.size()));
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

float axis(int value) {
    return (value - 128) / (value >= 128 ? 127.0f : 128.0f);
}

struct StickRange {
    static constexpr int Sectors = 36;
    std::array<float, Sectors> peak{};
    Point low{255, 255};
    Point high{0, 0};

    void add(Point point) {
        low.x = std::min(low.x, point.x);
        low.y = std::min(low.y, point.y);
        high.x = std::max(high.x, point.x);
        high.y = std::max(high.y, point.y);
        const float x = axis(point.x);
        const float y = axis(point.y);
        const float radius = std::sqrt(x * x + y * y);
        if (radius < 0.25f) return;
        const float turn = std::atan2(y, x) / (2 * Pi);
        const int index = (static_cast<int>(std::round(turn * Sectors)) + Sectors) % Sectors;
        peak[index] = std::max(peak[index], radius);
    }
};

struct Exam {
    std::array<StickRange, 2> range{};
    std::array<Point, 2> rest{};
    std::array<Point, 2> first{};
    std::array<Point, 2> sum{{{0, 0}, {0, 0}}};
    Uint32 captureAt = 0;
    int samples = 0;
    bool capturing = false;
    bool steady = true;
    const char* restStatus = "Release both sticks, then capture center";
    bool restValid = false;
    bool touchSeen = false;
    bool gyroMoved = false;
    bool accelSeen = false;
    int invalidTouches = 0;
    std::uint64_t lastStamp = 0;
    Uint32 cadenceStart = 0;
    int fresh = 0;
    float hz = -1;
    int lightIndex = -1;
    Output led = Output::Untested;
    Output rumble = Output::Untested;

    void capture(Uint32 now, const PadState& s) {
        captureAt = now;
        capturing = true;
        steady = true;
        samples = 0;
        sum = {{{0, 0}, {0, 0}}};
        first = s.sticks;
        restValid = false;
        restStatus = "Capturing center - release both sticks";
    }

    void sample(Uint32 now, const PadState& s) {
        for (std::size_t i = 0; i < range.size(); ++i) {
            const auto p = s.sticks[i];
            range[i].add(p);
            if (capturing) {
                steady &= std::abs(p.x - first[i].x) <= 6 && std::abs(p.y - first[i].y) <= 6;
                sum[i].x += p.x;
                sum[i].y += p.y;
            }
        }
        if (capturing) {
            ++samples;
            if (now - captureAt >= 600) {
                capturing = false;
                restValid = steady && samples >= 10;
                restStatus = restValid ? "Center captured" : "Center unstable - release both sticks and retry";
                if (restValid) {
                    for (std::size_t i = 0; i < rest.size(); ++i) {
                        rest[i] = {(sum[i].x + samples / 2) / samples, (sum[i].y + samples / 2) / samples};
                    }
                }
            }
        }
        if (s.touchInvalid && (s.stamp == 0 || s.stamp != lastStamp))
            invalidTouches = std::min(invalidTouches + 1, 3);
        if (!s.touchInvalid) touchSeen |= s.fingers[0].active || s.fingers[1].active;
        if (s.gyro) {
            gyroMoved |= std::any_of(s.angular.begin(), s.angular.end(), [](float x) { return std::abs(x) > 0.03f; });
        }
        if (s.accel) accelSeen = true;
        if (s.stamp != 0) {
            if (cadenceStart == 0) cadenceStart = now;
            if (s.stamp != lastStamp) ++fresh;
            lastStamp = s.stamp;
            const Uint32 span = now - cadenceStart;
            if (span >= 1000) {
                hz = 1000.0f * fresh / span;
                fresh = 0;
                cadenceStart = now;
            }
        } else {
            cadenceStart = 0;
            fresh = 0;
            hz = -1;
            lastStamp = 0;
        }
    }
};

const char* outputText(Output result) {
    switch (result) {
        case Output::Accepted: return "Command accepted";
        case Output::Failed: return "Command rejected";
        case Output::Unavailable: return Restricted;
        default: return "Ready";
    }
}

void overview(Screen& ui, const PadState& s) {
    ui.text(64, 40, "DS4Health", Title);
    ui.text(66, 113, "DualShock 4  /  Controller diagnostics", Body, Muted);
    ui.dot(1593, 82, 6, s.connected ? Mint : Amber);
    ui.text(1611, 65, s.connected ? "Controller connected" : "Waiting for controller", Body, s.connected ? Mint : Amber);

    ui.panel(64, 167, 1792, 109);
    for (int x : {386, 747, 1117, 1515}) ui.line(x, 184, x, 257, Line);
    ui.text(87, 180, "ACTIVE SLOT", Small, Muted);
    ui.text(87, 215, s.connected ? format("Slot %d", s.slot) : "Disconnected", Value);
    ui.text(409, 180, "CONNECTION", Small, Muted);
    ui.text(409, 215, s.connected ? s.transport : "--", Body);
    ui.text(771, 180, "BATTERY", Small, Muted);
    const char* battery = Restricted;
    int bars = 0;
    switch (s.battery) {
        case SDL_JOYSTICK_POWER_EMPTY: battery = "Empty"; break;
        case SDL_JOYSTICK_POWER_LOW: battery = "Low"; bars = 1; break;
        case SDL_JOYSTICK_POWER_MEDIUM: battery = "Medium"; bars = 2; break;
        case SDL_JOYSTICK_POWER_FULL: battery = "Full"; bars = 3; break;
        default: break;
    }
    ui.text(771, 215, s.connected ? battery : "--", Body);
    if (s.connected && s.battery >= SDL_JOYSTICK_POWER_EMPTY && s.battery <= SDL_JOYSTICK_POWER_FULL) {
        for (int i = 0; i < 3; ++i) ui.fill(920 + 47 * i, 222, 37, 17, i < bars ? Mint : Line);
    }
    ui.text(1141, 180, "DEVICE", Small, Muted);
    const auto device = s.deviceClass >= 0 ? format("Pad class %d", s.deviceClass) : std::string(s.name);
    ui.text(1141, 215, s.connected ? device : "--", Body, White, 347);
    ui.text(1539, 180, "CHARGING", Small, Muted);
    ui.text(1539, 215, s.connected ? s.charging : "--", Body);
}

void buttons(Screen& ui, const PadState& s, const Exam& exam) {
    constexpr const char* names[] = {
        "Cross", "Circle", "Square", "Triangle", "Up", "Down", "Left", "Right",
        "L1", "R1", "L3", "R3", "Share", "Options", "PS", "Touch click"
    };
    constexpr SDL_Color faceColors[] = {Blue, Pink, {217, 169, 250, 255}, Mint};
    ui.panel(64, 300, 530, 686);
    ui.text(88, 319, "Buttons", Heading);
    ui.text(88, 365, "Unavailable buttons   N/A (OS Restricted)", Small, Muted);
    for (int i = 0; i < ButtonCount; ++i) {
        const int x = 88 + (i % 4) * 121;
        const int y = 406 + (i / 4) * 54;
        const bool available = s.connected && (s.available & (1u << i));
        const bool unavailable = s.connected && !available;
        const bool pressed = available && held(s, static_cast<Button>(i));
        const SDL_Color accent = i < 4 ? faceColors[i] : Mint;
        ui.fill(x, y, 116, 47, pressed ? accent : Tile);
        if (available) ui.outline(x, y, 116, 47, pressed ? accent : Line);
        ui.text(x + 58, y + (unavailable ? 3 : 8), names[i], Small,
                pressed ? Background : (available ? White : Muted), 110, true);
        if (unavailable) ui.text(x + 58, y + 21, "N/A", Small, Amber, 0, true);
    }

    ui.text(88, 636, "Triggers", Heading);
    for (int i = 0; i < 2; ++i) {
        const int y = 691 + i * 52;
        ui.text(88, y - 6, i == 0 ? "L2" : "R2");
        ui.fill(137, y, 343, 21, Tile);
        if (s.connected) ui.fill(137, y, 343 * s.triggers[i] / 255, 21, i == 0 ? Mint : Blue);
        ui.text(527, y - 9, s.connected ? format("%03d", s.triggers[i]) : "--", Value, White, 0, true);
    }

    ui.line(88, 784, 570, 784, Line);
    ui.text(88, 801, "Lightbar & rumble", Heading);
    ui.text(88, 849, "L1 + R1", Body, Mint);
    ui.text(206, 849, "Cycle color and pulse motors", Body, Muted);
    const auto light = exam.lightIndex >= 0 ? format("%s  /  %s", LightNames[exam.lightIndex], outputText(exam.led))
                                           : std::string(outputText(exam.led));
    ui.text(88, 890, "LED", Small, Muted);
    ui.text(173, 887, s.connected ? light : "--", Body, exam.led == Output::Failed ? Amber : White);
    if (exam.led == Output::Accepted) ui.fill(543, 896, 17, 17, LightColors[exam.lightIndex]);
    ui.text(88, 928, "Rumble", Small, Muted);
    ui.text(173, 925, s.connected ? outputText(exam.rumble) : "--", Body, exam.rumble == Output::Failed ? Amber : White);
}

void stick(Screen& ui, int x, int i, const PadState& s, const Exam& exam) {
    const int cx = x + 164;
    constexpr int cy = 494;
    constexpr int radius = 90;
    const auto& history = exam.range[i];
    const SDL_Color accent = i == 0 ? Mint : Blue;
    ui.text(cx, 373, i == 0 ? "LEFT" : "RIGHT", Small, accent, 0, true);
    ui.line(cx - 122, cy, cx + 122, cy, Line);
    ui.line(cx, cy - 122, cx, cy + 122, Line);
    ui.ring(cx, cy, radius / 2, Line);
    ui.ring(cx, cy, radius, Muted);
    int covered = 0;
    float error = 0;
    for (int j = 0; j < StickRange::Sectors; ++j) {
        const float r = history.peak[j];
        if (r == 0) continue;
        const float a = j * (2 * Pi / StickRange::Sectors);
        ui.dot(cx + static_cast<int>(std::lround(radius * r * std::cos(a))),
               cy + static_cast<int>(std::lround(radius * r * std::sin(a))), 3, Trail);
        ++covered;
        error += std::abs(r - 1);
    }
    const auto p = s.sticks[i];
    const auto r = exam.rest[i];
    const int px = cx + static_cast<int>(std::lround(radius * axis(p.x)));
    const int py = cy + static_cast<int>(std::lround(radius * axis(p.y)));
    if (s.connected) {
        ui.line(px - 10, py, px + 10, py, accent);
        ui.line(px, py - 10, px, py + 10, accent);
        ui.ring(px, py, 5, accent);
    }
    ui.text(cx, 615, s.connected ? format("X %03d    Y %03d", p.x, p.y) : "X ---    Y ---", Value, White, 0, true);
    ui.text(cx, 657, exam.restValid ? format("Drift  X %+d   Y %+d", r.x - 128, r.y - 128) : "Drift  --",
            Body, Muted, 0, true);
    ui.text(cx, 691, s.connected ? format("Range  X %d-%d  Y %d-%d", history.low.x, history.high.x,
                                         history.low.y, history.high.y) : "Range  --",
            Small, Muted, 306, true);
    const auto circularity = covered == StickRange::Sectors ? format("Circularity error  %.1f%%", 100 * error / covered)
                                                           : format("Sweep coverage  %d / %d", covered, StickRange::Sectors);
    ui.text(cx, 720, circularity, Small, accent, 0, true);
}

void sticksAndTouch(Screen& ui, const PadState& s, const Exam& exam) {
    ui.panel(618, 300, 692, 686);
    ui.text(642, 319, "Sticks", Heading);
    stick(ui, 636, 0, s, exam);
    stick(ui, 964, 1, s, exam);
    ui.line(642, 764, 1286, 764, Line);
    ui.text(642, 781, "Touchpad", Heading);
    const char* touchStatus = !s.connected ? "Waiting for controller" : s.touch ? "" : Restricted;
    ui.text(835, 787, touchStatus, Small, Muted);
    const int x = 642, y = 834, w = 354, h = 126;
    ui.fill(x, y, w, h, Tile);
    ui.outline(x, y, w, h, Line);
    ui.line(x + w / 2, y + 1, x + w / 2, y + h - 2, Line);
    const bool raw = s.touchWidth > 0 && s.touchHeight > 0;
    for (std::size_t i = 0; i < s.fingers.size(); ++i) {
        const auto f = s.fingers[i];
        const SDL_Color accent = i == 0 ? Mint : Blue;
        auto reading = std::string("--");
        if (f.active) {
#ifdef DS4_PS4
            reading = format("%.0f, %.0f", f.x, f.y);
#else
            reading = format("%.3f, %.3f", f.x, f.y);
#endif
            const float nx = raw ? f.x / std::max(s.touchWidth - 1, 1) : f.x;
            const float ny = raw ? f.y / std::max(s.touchHeight - 1, 1) : f.y;
#ifdef DS4_PS4
            const bool positioned = raw;
#else
            const bool positioned = true;
#endif
            if (positioned && nx >= 0 && nx <= 1 && ny >= 0 && ny <= 1) {
                ui.dot(x + 9 + static_cast<int>(nx * (w - 18)), y + 9 + static_cast<int>(ny * (h - 18)), 7, accent);
            }
        }
        ui.text(1020, 838 + static_cast<int>(i) * 52, format("Finger %d", static_cast<int>(i) + 1), Small, accent);
        ui.text(1141, 835 + static_cast<int>(i) * 52, reading, Body, White, 145);
    }
    if (raw) ui.text(1020, 936, format("%d x %d coordinates", s.touchWidth, s.touchHeight), Small, Muted);
}

void diagnostics(Screen& ui, const PadState& s, const Exam& exam) {
    ui.panel(1334, 300, 522, 686);
    ui.text(1358, 319, "Authenticity clues", Heading);
    const bool ids = s.vendor != 0 && s.product != 0;
    const bool sony = ids && s.vendor == 0x054c && (s.product == 0x05c4 || s.product == 0x09cc);
    const bool remote = std::strcmp(s.transport, "Remote Play") == 0;
    const bool suspect = !remote && s.connected &&
                         ((ids && !sony) || s.deviceClass > 0 || exam.invalidTouches >= 3);
    const bool likely = !remote && s.connected && sony && exam.touchSeen && exam.gyroMoved && exam.accelSeen;
    ui.fill(1358, 373, 474, 50, Tile);
    ui.text(1375, 380, suspect ? "Suspect / Third-Party" : likely ? "Likely Original" : "Limited Telemetry",
            Value, suspect ? Pink : likely ? Mint : Amber);
    ui.text(1358, 432, "Heuristic assessment", Small, Muted);

    int y = 474;
    auto bullet = [&](const std::string& text, SDL_Color color = Mint) {
        ui.dot(1364, y + 14, 3, color);
        ui.text(1378, y, text, Small, White, 454);
        y += 32;
    };

    if (!s.connected) {
        bullet("Connect a controller to begin", Amber);
    } else {
        if (ids) bullet(format("VID/PID %04X:%04X (%s)", s.vendor, s.product, sony ? "known DS4 IDs" : "other IDs"),
                        sony ? Mint : Pink);
        else bullet(std::string("VID/PID  ") + Restricted, Amber);
        if (remote) bullet("Remote Play stream", Amber);
        else if (s.deviceClass > 0) bullet(format("Non-standard pad class (%d)", s.deviceClass), Pink);
        if (exam.invalidTouches >= 3) bullet("Repeated invalid touch coordinates or count", Pink);
        else if (exam.touchSeen) bullet("Touch samples observed");
        else bullet(s.touch ? "Touch the pad to verify input" : "Touch telemetry unavailable", Amber);
        if (exam.gyroMoved && exam.accelSeen) bullet("Gyro movement and acceleration observed");
        else bullet(s.gyro || s.accel ? "Tilt the controller to verify motion" : "Motion telemetry unavailable", Amber);
        if (exam.led == Output::Failed || exam.rumble == Output::Failed) bullet("An output command was rejected", Pink);
        else if (exam.led == Output::Accepted || exam.rumble == Output::Accepted) bullet("Confirm the light and motors physically");
        if (exam.hz >= 0) bullet(format("Fresh Pad states  %.0f/s  (app sampled)", exam.hz), Muted);
    }

    ui.line(1358, 713, 1832, 713, Line);
    ui.text(1358, 733, "Motion", Heading);
    const auto sensor = [&](int y, const char* label, bool valid, const std::array<float, 3>& data, const char* unit) {
        ui.text(1358, y, label, Body, Muted);
        const auto value = valid ? format("X %+.3f    Y %+.3f    Z %+.3f  %s", data[0], data[1], data[2], unit)
                                 : std::string(s.connected ? Restricted : "--");
        ui.text(1358, y + 32, value, Body, White, 474);
    };
    sensor(788, "Gyroscope", s.gyro, s.angular, s.gyroUnit);
    sensor(871, "Accelerometer", s.accel, s.acceleration, s.accelUnit);
    if (s.connected && s.portType >= 0) ui.text(1358, 951, format("Pad connection class  %d", s.portType), Small, Muted);
}

void draw(Screen& ui, const PadState& pad, const Exam& exam) {
    ui.fill(0, 0, Width, Height, Background);
    overview(ui, pad);
    buttons(ui, pad, exam);
    sticksAndTouch(ui, pad, exam);
    diagnostics(ui, pad, exam);
    ui.text(64, 1011, "Options + Triangle  Capture center    /    Options + Square  Clear sweep    /    Options + R1  Next slot",
            Small, Muted, 1196);
    ui.text(1334, 1011, pad.connected ? exam.restStatus : "Connect a controller to start testing",
            Small, exam.restValid ? Mint : Muted, 522);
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
#else
    constexpr int windowWidth = 1280;
    constexpr int windowHeight = 720;
    constexpr int position = SDL_WINDOWPOS_CENTERED;
    constexpr Uint32 flags = SDL_WINDOW_RESIZABLE;
    constexpr const char* fontPath = "assets/font.ttf";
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
            Pad pad;
            Exam exam;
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
                constexpr unsigned Capture = 1, Clear = 2, Next = 4, Test = 8;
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
                            case SDLK_c: keyboard |= Capture; break;
                            case SDLK_r: keyboard |= Clear; break;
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
                if (previousSlot != s.slot) exam = {};
                unsigned combos = 0;
                if (s.connected) {
                    if (held(s, Options)) {
                        if (held(s, Triangle)) combos |= Capture;
                        if (held(s, Square)) combos |= Clear;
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
                    if (actions & Capture) exam.capture(now, s);
                    if (actions & Clear) exam.range = {};
                    if (actions & Test) {
                        exam.lightIndex = (exam.lightIndex + 1) % static_cast<int>(LightColors.size());
                        exam.led = pad.light(LightColors[exam.lightIndex]);
                        exam.rumble = pad.rumble(now);
                        ds4Log("output test: light=%d rumble=%d", static_cast<int>(exam.led), static_cast<int>(exam.rumble));
                    }
                    exam.sample(now, s);
                }

                draw(ui, s, exam);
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
