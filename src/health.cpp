#include "health.h"

#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace {
constexpr float Pi = 3.14159265358979323846f;
constexpr int StillFramesForRest = 45;   // About 0.75 s at 60 fps.
constexpr float RestRadius = 0.25f;      // Only a stick this close to center counts as resting.
constexpr float StillDelta = 0.008f;     // Maximum per-frame movement while resting.
constexpr float EdgeRadius = 0.5f;       // Samples beyond this feed the circularity trace.

std::string format(const char* pattern, ...) {
    char buffer[256];
    va_list args;
    va_start(args, pattern);
    std::vsnprintf(buffer, sizeof(buffer), pattern, args);
    va_end(args);
    return buffer;
}

float axis(int raw) { return std::clamp((raw - 128) / 127.0f, -1.0f, 1.0f); }

int popcount(std::uint32_t v) {
    int n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

Status worst(std::initializer_list<Status> values) {
    bool pending = false, warn = false;
    for (Status s : values) {
        if (s == Status::Fail) return Status::Fail;
        warn |= s == Status::Warn;
        pending |= s == Status::Pending;
    }
    return warn ? Status::Warn : pending ? Status::Pending : Status::Pass;
}

Check outputCheck(const char* name, Output result) {
    switch (result) {
        case Output::Accepted: return {"Outputs", name, Status::Pass, "Command accepted"};
        case Output::Failed: return {"Outputs", name, Status::Fail, "Command failed"};
        case Output::Unavailable: return {"Outputs", name, Status::NotAvailable, "Not supported"};
        case Output::Untested: break;
    }
    return {"Outputs", name, Status::Pending, "Press L1 + R1"};
}
}

const char* buttonName(Button b) {
    static constexpr const char* names[ButtonCount] = {
        "Cross", "Circle", "Square", "Triangle", "Up", "Down", "Left", "Right",
        "L1", "R1", "L3", "R3", "Share", "Options", "PS", "Touch click"};
    return b < ButtonCount ? names[b] : "?";
}

const char* lightColorName(int index) {
    static constexpr const char* names[] = {"Red", "Green", "Blue", "White"};
    return index >= 0 && index < 4 ? names[index] : "";
}

const char* statusLabel(Status s) {
    switch (s) {
        case Status::Pass: return "PASS";
        case Status::Warn: return "WARN";
        case Status::Fail: return "FAIL";
        case Status::NotAvailable: return "N/A";
        case Status::Pending: break;
    }
    return "PENDING";
}

SDL_Color statusColor(Status s) {
    switch (s) {
        case Status::Pass: return theme::Mint;
        case Status::Warn: return theme::Amber;
        case Status::Fail: return theme::Pink;
        default: return theme::Muted;
    }
}

std::string formatDuration(Uint32 ms) {
    const Uint32 seconds = ms / 1000;
    if (seconds < 60) return format("%u s", seconds);
    return format("%u min %u s", seconds / 60, seconds % 60);
}

HealthTest::HealthTest() { reset(0); }

void HealthTest::reset(Uint32 now) {
    sticks_ = {};
    triggers_ = {};
    touch_ = {};
    verified_ = available_ = 0;
    touchSupported_ = false;
    invalidTouch_ = 0;
    lastInvalid_ = false;
    gyroSeen_ = accelSeen_ = connectedOnce_ = false;
    startedAt_ = now;
}

void HealthTest::update(const PadState& pad, Uint32) {
    if (!pad.connected) return;
    connectedOnce_ = true;
    available_ |= pad.available;
    verified_ |= pad.buttons & pad.available;
    touchSupported_ |= pad.touch;
    gyroSeen_ |= pad.gyro;
    accelSeen_ |= pad.accel;

    for (int i = 0; i < 2; ++i) {
        Stick& s = sticks_[i];
        const float x = axis(pad.sticks[i].x);
        const float y = axis(pad.sticks[i].y);
        const float magnitude = std::sqrt(x * x + y * y);
        const float delta = std::hypot(x - s.lastX, y - s.lastY);
        if (magnitude < RestRadius && delta < StillDelta) {
            ++s.stillFrames;
            s.sumX += x;
            s.sumY += y;
            if (s.stillFrames >= StillFramesForRest) {
                s.restMeasured = true;
                s.restX = s.sumX / s.stillFrames;
                s.restY = s.sumY / s.stillFrames;
            }
            if (s.stillFrames > 600) {  // Keep the average recent.
                s.stillFrames = 0;
                s.sumX = s.sumY = 0;
            }
        } else {
            s.stillFrames = 0;
            s.sumX = s.sumY = 0;
        }
        s.lastX = x;
        s.lastY = y;
        if (magnitude > EdgeRadius) {
            const int bin = static_cast<int>((std::atan2(y, x) + Pi) / (2 * Pi) * AngleBins) % AngleBins;
            s.radius[bin] = std::max(s.radius[bin], magnitude);
        }
        s.posX = std::max(s.posX, x);
        s.negX = std::max(s.negX, -x);
        s.posY = std::max(s.posY, y);
        s.negY = std::max(s.negY, -y);
    }

    for (int i = 0; i < 2; ++i) {
        Trigger& t = triggers_[i];
        t.seen = true;
        t.min = std::min(t.min, pad.triggers[i]);
        t.max = std::max(t.max, pad.triggers[i]);
    }

    for (const auto& finger : pad.fingers) {
        if (!finger.active) continue;
        float nx = finger.x, ny = finger.y;
#ifdef DS4_PS4
        if (pad.touchWidth > 1 && pad.touchHeight > 1) {
            nx /= static_cast<float>(pad.touchWidth - 1);
            ny /= static_cast<float>(pad.touchHeight - 1);
        }
#endif
        if (!(nx >= 0 && nx <= 1 && ny >= 0 && ny <= 1)) continue;
        const int column = std::min(TouchColumns - 1, static_cast<int>(nx * TouchColumns));
        const int row = std::min(TouchRows - 1, static_cast<int>(ny * TouchRows));
        touch_[row * TouchColumns + column] = true;
    }
    if (pad.touchInvalid && !lastInvalid_) ++invalidTouch_;
    lastInvalid_ = pad.touchInvalid;
}

float HealthTest::rest(int i) const { return std::hypot(sticks_[i].restX, sticks_[i].restY); }

int HealthTest::deadzone(int i) const {
    return std::max(1, static_cast<int>(std::lround((rest(i) * 1.2f + 0.01f) * 100.0f)));
}

int HealthTest::traceCoverage(int i) const {
    const auto& r = sticks_[i].radius;
    return static_cast<int>(std::count_if(r.begin(), r.end(), [](float v) { return v > 0; })) * 100 / AngleBins;
}

float HealthTest::circularityError(int i) const {
    float total = 0;
    int count = 0;
    for (float r : sticks_[i].radius) {
        if (r <= 0) continue;
        total += std::abs(r - 1.0f);
        ++count;
    }
    return count ? total / count * 100.0f : 0.0f;
}

int HealthTest::reachX(int i) const {
    return std::min(100, static_cast<int>(std::lround(std::min(sticks_[i].posX, sticks_[i].negX) * 100.0f)));
}

int HealthTest::reachY(int i) const {
    return std::min(100, static_cast<int>(std::lround(std::min(sticks_[i].posY, sticks_[i].negY) * 100.0f)));
}

int HealthTest::touchCoverage() const {
    return static_cast<int>(std::count(touch_.begin(), touch_.end(), true)) * 100 / static_cast<int>(touch_.size());
}

Status HealthTest::driftStatus(int i) const {
    if (!sticks_[i].restMeasured) return Status::Pending;
    const float r = rest(i);
    return r <= 0.06f ? Status::Pass : r <= 0.20f ? Status::Warn : Status::Fail;
}

Status HealthTest::circularityStatus(int i) const {
    if (traceCoverage(i) < 90) return Status::Pending;
    return circularityError(i) <= 15.0f ? Status::Pass : Status::Warn;
}

Status HealthTest::reachStatus(int i) const {
    const Stick& s = sticks_[i];
    if (std::min({s.posX, s.negX, s.posY, s.negY}) < 0.5f) return Status::Pending;
    return reachX(i) >= 97 && reachY(i) >= 97 ? Status::Pass : Status::Warn;
}

Status HealthTest::stickStatus(int i) const {
    return worst({driftStatus(i), circularityStatus(i), reachStatus(i)});
}

std::string HealthTest::stickLabel(int i) const {
    switch (stickStatus(i)) {
        case Status::Fail: return "FAIL";
        case Status::Warn: return driftStatus(i) == Status::Warn ? "DRIFT" : "WARN";
        case Status::Pass: return "PASS";
        default: return "TESTING";
    }
}

Status HealthTest::triggerStatus(int i) const {
    const Trigger& t = triggers_[i];
    if (!t.seen || t.max < 40) return Status::Pending;
    return t.max >= 250 && t.min <= 5 ? Status::Pass : Status::Warn;
}

std::string HealthTest::triggerLabel(int i) const {
    switch (triggerStatus(i)) {
        case Status::Pass: return "PASS";
        case Status::Warn: return triggers_[i].max < 250 ? "WEAK" : "STUCK";
        default: return "TESTING";
    }
}

Status HealthTest::touchStatus() const {
    if (connectedOnce_ && !touchSupported_) return Status::NotAvailable;
    const int coverage = touchCoverage();
    if (coverage == 0) return Status::Pending;
    return coverage >= 90 ? Status::Pass : Status::Warn;
}

Status HealthTest::motionStatus() const {
    if (!connectedOnce_) return Status::Pending;
    return gyroSeen_ && accelSeen_ ? Status::Pass : Status::Warn;
}

std::vector<Check> buildChecks(const HealthTest& test, const PadState& pad, const OutputState& output) {
    std::vector<Check> checks;
    const std::uint32_t available = test.available();
    const int readable = popcount(available);
    const int pressed = popcount(test.verified() & available);
    if (readable == 0) {
        checks.push_back({"Buttons", "Readable buttons", Status::Pending, "Connect a controller"});
    } else {
        const bool all = pressed == readable;
        checks.push_back({"Buttons", format("%d readable buttons", readable), all ? Status::Pass : Status::Pending,
                          all ? "All pressed at least once" : format("%d / %d pressed", pressed, readable)});
        std::string missing;
        for (int b = 0; b < ButtonCount; ++b) {
            if (available & (1u << b)) continue;
            if (!missing.empty()) missing += ", ";
            missing += buttonName(static_cast<Button>(b));
        }
        if (!missing.empty()) {
#ifdef DS4_PS4
            const char* why = "Not readable on PS4";
#else
            const char* why = "Not reported";
#endif
            checks.push_back({"Buttons", missing, Status::NotAvailable, why});
        }
    }

    for (int i = 0; i < 2; ++i) {
        const char* area = i == 0 ? "Left stick" : "Right stick";
        const Status drift = test.driftStatus(i);
        std::string detail = "Release the stick";
        if (drift != Status::Pending) {
            detail = format("%.3f", test.rest(i));
            if (drift != Status::Pass) detail += format(" · deadzone %d%%", test.deadzone(i));
        }
        checks.push_back({area, "Drift at rest", drift, detail});
        const int coverage = test.traceCoverage(i);
        checks.push_back({area, "Circularity", test.circularityStatus(i),
                          coverage < 90 ? format("Rotate along the edge (%d%%)", coverage)
                                        : format("%.1f%% error", test.circularityError(i))});
        checks.push_back({area, "Reach", test.reachStatus(i),
                          test.reachStatus(i) == Status::Pending
                              ? "Push to every edge"
                              : format("X %d%% · Y %d%%", test.reachX(i), test.reachY(i))});
    }

    for (int i = 0; i < 2; ++i) {
        const auto& t = test.trigger(i);
        const Status s = test.triggerStatus(i);
        std::string detail = "Press fully, then release";
        if (s != Status::Pending) {
            detail = format("%d – %d", t.min, t.max);
            if (t.max < 250) detail += format(" (%d%%)", t.max * 100 / 255);
            else if (t.min > 5) detail += " · does not release";
        }
        checks.push_back({"Triggers", i == 0 ? "L2 range" : "R2 range", s, detail});
    }

    const Status touch = test.touchStatus();
    checks.push_back({"Touchpad", "Coverage", touch,
                      touch == Status::NotAvailable ? "No touchpad reported"
                      : touch == Status::Pending   ? "Slide a finger over it"
                                                   : format("%d%%, %d invalid samples", test.touchCoverage(), test.invalidTouch())});

    std::string motion = "Connect a controller";
    if (test.connectedOnce()) {
        motion = test.gyroSeen() && test.accelSeen() ? "Data received"
                 : test.gyroSeen()                   ? "Accelerometer missing"
                 : test.accelSeen()                  ? "Gyro missing"
                                                     : "No motion data";
    }
    checks.push_back({"Motion", "Gyro + accelerometer", test.motionStatus(), motion});

    checks.push_back(outputCheck("Lightbar", output.led));
    checks.push_back(outputCheck("Rumble", output.rumble));
    checks.push_back(outputCheck("Speaker", output.speaker));
    (void)pad;
    return checks;
}

Verdict verdict(const std::vector<Check>& checks) {
    int pass = 0, warn = 0, fail = 0, pending = 0;
    for (const auto& c : checks) {
        pass += c.status == Status::Pass;
        warn += c.status == Status::Warn;
        fail += c.status == Status::Fail;
        pending += c.status == Status::Pending;
    }
    std::string summary;
    auto add = [&](const std::string& part) { summary += (summary.empty() ? "" : " · ") + part; };
    if (fail) add(format("%d failed", fail));
    if (warn) add(format("%d warning%s", warn, warn == 1 ? "" : "s"));
    add(format("%d checks passed", pass));
    if (pending) add(format("%d pending", pending));
    if (fail) return {"Faulty", theme::Pink, summary};
    if (warn) return {"Needs attention", theme::Amber, summary};
    if (pending) return {"Incomplete", theme::Blue, summary};
    return {"Healthy", theme::Mint, summary};
}
