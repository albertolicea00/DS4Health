#pragma once

#include "pad.h"

#include <SDL.h>

#include <array>
#include <deque>
#include <string>

struct LogLine {
    Uint32 at = 0;
    std::string key;
    std::string value;
    SDL_Color keyColor;
    SDL_Color valueColor;
};

// Turns controller state changes into terminal-style lines for the Live tab.
class InputLog {
public:
    static constexpr std::size_t MaxLines = 20;

    void update(const PadState& pad, Uint32 now);
    void add(Uint32 now, const std::string& key, const std::string& value, SDL_Color color);
    const std::deque<LogLine>& lines() const { return lines_; }

private:
    void push(Uint32 now, const std::string& key, const std::string& value, SDL_Color keyColor, SDL_Color valueColor);

    std::deque<LogLine> lines_;
    PadState last_{};
    bool hasLast_ = false;
    std::array<int, 2> triggerStep_{};
    std::array<bool, 2> stickOut_{};
    std::array<float, 2> stickX_{}, stickY_{};
    std::array<Uint32, 2> stickAt_{};
};

std::string formatClock(Uint32 ms);
