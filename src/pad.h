#pragma once

#include <SDL.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

inline constexpr char Restricted[] = "N/A (OS Restricted)";

enum Button {
    Cross, Circle, Square, Triangle, Up, Down, Left, Right,
    L1, R1, L3, R3, Share, Options, PS, TouchClick, ButtonCount
};

enum class Output { Untested, Accepted, Failed, Unavailable };

struct Point {
    int x = 128;
    int y = 128;
};

struct Finger {
    bool active = false;
    float x = 0;
    float y = 0;
};

// One buffered gyro report and the time since the report before it.
struct MotionSample {
    std::array<float, 3> angular{};
    float seconds = 0;
};

inline constexpr int MaxMotionSamples = 64;

struct PadState {
    bool connected = false;
    int slot = 0;
    std::uint32_t buttons = 0;
    std::uint32_t available = 0;
    std::array<Point, 2> sticks{};
    std::array<int, 2> triggers{};
    std::array<Finger, 2> fingers{};
    int touchWidth = 0;
    int touchHeight = 0;
    bool touch = false;
    bool touchInvalid = false;
    bool gyro = false;
    bool accel = false;
    std::array<float, 3> angular{};
    std::array<float, 3> acceleration{};
    bool attitudeValid = false;
    std::array<float, 4> attitude{{0, 0, 0, 1}}; // x, y, z, w
    const char* gyroUnit = "";
    const char* accelUnit = "";
    int deviceClass = -1;
    int portType = -1;
    const char* name = Restricted;
    const char* transport = Restricted;
    const char* charging = Restricted;
    SDL_JoystickPowerLevel battery = SDL_JOYSTICK_POWER_UNKNOWN;
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
    std::uint64_t stamp = 0;
    int reportRate = 0; // Input reports per second; 0 when the backend cannot count them.
    // Every gyro report since the previous read, oldest first (PS4). Integrating all of them
    // keeps the 3D view's rotation complete even when frames are slow.
    std::array<MotionSample, MaxMotionSamples> motionSamples{};
    int motionSampleCount = 0;
};

inline bool held(const PadState& s, Button b) { return (s.buttons & (1u << b)) != 0; }

class Pad {
public:
    Pad();
    ~Pad();
    Pad(const Pad&) = delete;
    Pad& operator=(const Pad&) = delete;
    PadState read(Uint32 now);
    void next();
    Output light(SDL_Color color);
    Output rumble(Uint32 now);
    // Plays a short two-note tone on the controller speaker (PS4 only; Unavailable elsewhere).
    Output speaker();
    // Ends a vibration and melody started by rumble()/speaker() once the buttons are released. A
    // quick tap still gets a full 230 ms pulse and the first note. Both also stop on their own after 30 s.
    void stopHold(Uint32 now);
    void stopOutputs();
    // Closes the pad handle; the next read() opens it again.
    void release() {
#ifdef DS4_PS4
        close();
#endif
    }

private:
#ifdef DS4_PS4
    int handle = -1;
    int user = -1;
    int slot = 0;
    int preferredSlot = -1;
    bool ownsHandle = false;
    bool motion = false;
    bool wasConnected = false;
    bool lightSet = false;
    bool buzzing = false;
    Uint32 stopAt = 0;
    Uint32 scanAt = 0;
    Uint32 infoAt = 0;
    Uint32 rateAt = 0;
    int rateSamples = 0;
    int rate = 0;
    std::uint64_t sampleStamp = 0;
    Uint32 sampleReadAt = 0;
    // Buffered-read counters for the periodic "pad stats" log line.
    int readCalls = 0;
    int readReports = 0;
    int readErrors = 0;
    int lastReadError = 0;
    Uint32 statsAt = 0;
    PadState info{};
    Uint32 holdStart = 0;
    std::thread toneThread;
    std::atomic<bool> toneStop{false};
    void stopTone();
    void closeSpeaker();
    int speakerPort = -1;  // Kept open between tones: the system does not hand ports back on close.
    int speakerUser = -1;
    void close();
#else
    SDL_GameController* controller = nullptr;
    int slot = 0;
    int selection = -1;
    bool gyroEnabled = false;
    bool accelEnabled = false;
    void open(int index);
#endif
};
