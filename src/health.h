#pragma once

#include "pad.h"

#include <SDL.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

enum class Status { Pending, Pass, Warn, Fail, NotAvailable };

struct OutputState {
    int lightIndex = -1;
    unsigned lightSent = 0;  // Bit i set once light color i has been sent.
    Output led = Output::Untested;
    Output rumble = Output::Untested;
    Output speaker = Output::Untested;
};

// Collects everything the Device test tab measures. Feed it one PadState per frame.
class HealthTest {
public:
    static constexpr int AngleBins = 72;
    static constexpr int TouchColumns = 16;
    static constexpr int TouchRows = 8;

    struct Stick {
        // Rest (drift) measurement: averaged while the stick sits still near the center.
        bool restMeasured = false;
        float restX = 0, restY = 0;
        int stillFrames = 0;
        float sumX = 0, sumY = 0;
        float lastX = 0, lastY = 0;
        // Edge trace: the largest radius seen in each angular bin.
        std::array<float, AngleBins> radius{};
        float posX = 0, negX = 0, posY = 0, negY = 0;
    };
    struct Trigger {
        bool seen = false;
        int min = 255;
        int max = 0;
    };

    HealthTest();
    void reset(Uint32 now);
    void update(const PadState& pad, Uint32 now);

    const Stick& stick(int i) const { return sticks_[i]; }
    const Trigger& trigger(int i) const { return triggers_[i]; }
    bool touchCell(int column, int row) const { return touch_[row * TouchColumns + column]; }
    std::uint32_t verified() const { return verified_; }
    std::uint32_t available() const { return available_; }
    bool touchSupported() const { return touchSupported_; }
    int invalidTouch() const { return invalidTouch_; }
    bool gyroSeen() const { return gyroSeen_; }
    bool accelSeen() const { return accelSeen_; }
    bool connectedOnce() const { return connectedOnce_; }
    Uint32 startedAt() const { return startedAt_; }

    // Derived measurements.
    float rest(int i) const;              // Offset magnitude at rest, 0..1.
    int deadzone(int i) const;            // Suggested deadzone in percent.
    int traceCoverage(int i) const;       // Percent of angle bins traced at the edge.
    float circularityError(int i) const;  // Percent.
    int reachX(int i) const;              // Percent, weakest direction.
    int reachY(int i) const;
    int touchCoverage() const;            // Percent of cells touched.

    Status driftStatus(int i) const;
    Status circularityStatus(int i) const;
    Status reachStatus(int i) const;
    Status stickStatus(int i) const;
    std::string stickLabel(int i) const;  // PASS, DRIFT, WARN, FAIL or TESTING
    Status triggerStatus(int i) const;
    std::string triggerLabel(int i) const;
    Status touchStatus() const;
    Status motionStatus() const;

private:
    std::array<Stick, 2> sticks_{};
    std::array<Trigger, 2> triggers_{};
    std::array<bool, TouchColumns * TouchRows> touch_{};
    std::uint32_t verified_ = 0;
    std::uint32_t available_ = 0;
    bool touchSupported_ = false;
    int invalidTouch_ = 0;
    bool lastInvalid_ = false;
    bool gyroSeen_ = false;
    bool accelSeen_ = false;
    bool connectedOnce_ = false;
    Uint32 startedAt_ = 0;
};

struct Check {
    std::string area;
    std::string check;
    Status status = Status::Pending;
    std::string detail;
};

struct Verdict {
    std::string title;
    SDL_Color color;
    std::string summary;
};

const char* buttonName(Button b);
const char* lightColorName(int index);
const char* statusLabel(Status s);
SDL_Color statusColor(Status s);

std::vector<Check> buildChecks(const HealthTest& test, const PadState& pad, const OutputState& output);
Verdict verdict(const std::vector<Check>& checks);
std::string formatDuration(Uint32 ms);
