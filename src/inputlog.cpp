#include "inputlog.h"

#include "log.h"

#include "health.h"
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
float axis(int raw) { return std::clamp((raw - 128) / 127.0f, -1.0f, 1.0f); }

SDL_Color buttonColor(int b) {
    switch (b) {
        case Cross: return theme::Blue;
        case Circle: return theme::Pink;
        case Square: return theme::Purple;
        case Triangle: return theme::Mint;
        default: return theme::Blue;
    }
}

int triggerStep(int value) { return value >= 250 ? 4 : value * 4 / 255; }

std::string stickText(float x, float y) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "x%+.2f y%+.2f", x, y);
    return buffer;
}
}

std::string formatClock(Uint32 ms) {
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%02u:%02u.%03u", (ms / 60000) % 100, (ms / 1000) % 60, ms % 1000);
    return buffer;
}

void InputLog::push(Uint32 now, const std::string& key, const std::string& value, SDL_Color keyColor, SDL_Color valueColor) {
    lines_.push_back({now, key, value, keyColor, valueColor});
    ds4Log("input: %s %s", key.c_str(), value.c_str());
    while (lines_.size() > MaxLines) lines_.pop_front();
}

void InputLog::add(Uint32 now, const std::string& key, const std::string& value, SDL_Color color) {
    push(now, key, value, color, color);
}

void InputLog::update(const PadState& pad, Uint32 now) {
    if (!pad.connected) {
        if (hasLast_ && last_.connected) push(now, "Pad", "disconnected", theme::Amber, theme::Amber);
        last_ = pad;
        hasLast_ = true;
        return;
    }
    if (!hasLast_ || !last_.connected || last_.slot != pad.slot) {
        push(now, "Pad", "connected · slot " + std::to_string(pad.slot), theme::Mint, theme::Mint);
        for (int i = 0; i < 2; ++i) {
            triggerStep_[i] = triggerStep(pad.triggers[i]);
            stickOut_[i] = false;
        }
        last_ = pad;
        hasLast_ = true;
        return;
    }

    const std::uint32_t changed = (pad.buttons ^ last_.buttons) & pad.available;
    for (int b = 0; b < ButtonCount; ++b) {
        if (!(changed & (1u << b))) continue;
        if (held(pad, static_cast<Button>(b)))
            push(now, buttonName(static_cast<Button>(b)), "down", buttonColor(b), buttonColor(b));
        else
            push(now, buttonName(static_cast<Button>(b)), "up", theme::White, theme::Muted);
    }

    for (int i = 0; i < 2; ++i) {
        const int step = triggerStep(pad.triggers[i]);
        if (step == triggerStep_[i]) continue;
        triggerStep_[i] = step;
        const std::string value = std::to_string((pad.triggers[i] * 100 + 127) / 255) + "%";
        if (step == 0) push(now, i == 0 ? "L2" : "R2", value, theme::White, theme::Muted);
        else push(now, i == 0 ? "L2" : "R2", value, theme::Blue, theme::Blue);
    }

    for (int i = 0; i < 2; ++i) {
        const float x = axis(pad.sticks[i].x), y = axis(pad.sticks[i].y);
        const float magnitude = std::sqrt(x * x + y * y);
        const char* name = i == 0 ? "L-stick" : "R-stick";
        if (!stickOut_[i] && magnitude >= 0.3f) {
            stickOut_[i] = true;
        } else if (stickOut_[i] && magnitude < 0.2f) {
            stickOut_[i] = false;
            push(now, name, "center", theme::White, theme::Muted);
            continue;
        } else if (!stickOut_[i] || std::hypot(x - stickX_[i], y - stickY_[i]) < 0.35f || now - stickAt_[i] < 120) {
            continue;
        }
        stickX_[i] = x;
        stickY_[i] = y;
        stickAt_[i] = now;
        push(now, name, stickText(x, y), theme::Mint, theme::Mint);
    }

    for (int i = 0; i < 2; ++i) {
        const auto& f = pad.fingers[i];
        if (f.active == last_.fingers[i].active) continue;
        if (f.active) {
            char buffer[48];
#ifdef DS4_PS4
            std::snprintf(buffer, sizeof(buffer), "finger %d %d,%d", i + 1, static_cast<int>(f.x), static_cast<int>(f.y));
#else
            std::snprintf(buffer, sizeof(buffer), "finger %d %.2f,%.2f", i + 1, f.x, f.y);
#endif
            push(now, "Touchpad", buffer, theme::Blue, theme::Blue);
        } else {
            push(now, "Touchpad", "released", theme::White, theme::Muted);
        }
    }
    last_ = pad;
}
