#include "pad.h"
#include "log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef DS4_PS4
#include <orbis/Pad.h>
#include <orbis/UserService.h>

// OpenOrbis v0.5.x declares this export as void f() in its placeholder header.
extern "C" int enablePadMotion(int handle, bool state) __asm__("scePadSetMotionSensorState");

namespace {
// The v0.5.4 release header names the motion fields vel and acell; master names them
// acceleration and angularVelocity. Same layout: vel holds acceleration, acell angular velocity.
template <class T> auto padAccel(const T& d, int) -> decltype((d.acceleration)) { return d.acceleration; }
template <class T> auto padAccel(const T& d, long) -> decltype((d.vel)) { return d.vel; }
template <class T> auto padGyro(const T& d, int) -> decltype((d.angularVelocity)) { return d.angularVelocity; }
template <class T> auto padGyro(const T& d, long) -> decltype((d.acell)) { return d.acell; }
template <class T>
auto padAttitude(const T& d, std::array<float, 4>& out, int) -> decltype((void)d.orientation, bool()) {
    out = {{d.orientation.x, d.orientation.y, d.orientation.z, d.orientation.w}};
    return true;
}
template <class T> bool padAttitude(const T&, std::array<float, 4>&, long) { return false; }

// Share and PS are not reported by the standard scePadReadState button mask.
constexpr std::array<std::uint32_t, ButtonCount> padButtons{
    ORBIS_PAD_BUTTON_CROSS, ORBIS_PAD_BUTTON_CIRCLE, ORBIS_PAD_BUTTON_SQUARE,
    ORBIS_PAD_BUTTON_TRIANGLE, ORBIS_PAD_BUTTON_UP, ORBIS_PAD_BUTTON_DOWN,
    ORBIS_PAD_BUTTON_LEFT, ORBIS_PAD_BUTTON_RIGHT, ORBIS_PAD_BUTTON_L1, ORBIS_PAD_BUTTON_R1,
    ORBIS_PAD_BUTTON_L3, ORBIS_PAD_BUTTON_R3, 0, ORBIS_PAD_BUTTON_OPTIONS, 0,
    ORBIS_PAD_BUTTON_TOUCH_PAD
};

template <std::size_t N> bool finite(const std::array<float, N>& values) {
    return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
}

int findUser(const OrbisUserServiceLoginUserIdList& users, int id) {
    for (int i = 0; i < ORBIS_USER_SERVICE_MAX_LOGIN_USERS; ++i) {
        if (users.userId[i] == id) return i;
    }
    return -1;
}
}

Pad::Pad() {
    const int userResult = sceUserServiceInitialize(nullptr);
    const int padResult = scePadInit();
    ds4Log("pad init: user service=%d pad=%d", userResult, padResult);
}

Pad::~Pad() { close(); }

void Pad::stopOutputs() {
    if (handle < 0) return;
    if (buzzing) {
        const OrbisPadVibeParam stop{};
        if (scePadSetVibration(handle, &stop) == 0) buzzing = false;
    }
    if (lightSet && scePadResetLightBar(handle) == 0) lightSet = false;
}

void Pad::close() {
    if (handle >= 0) ds4Log("closing pad handle; slot=%d owned=%d", slot + 1, ownsHandle ? 1 : 0);
    stopOutputs();
    if (handle >= 0 && ownsHandle) {
        if (motion) enablePadMotion(handle, false);
        scePadClose(handle);
    }
    handle = -1;
    user = -1;
    ownsHandle = motion = wasConnected = lightSet = buzzing = false;
    info = {};
    rateSamples = rate = 0;
    sampleStamp = 0;
    scanAt = infoAt = SDL_GetTicks();
}

void Pad::next() {
    preferredSlot = (slot + 1) % ORBIS_USER_SERVICE_MAX_LOGIN_USERS;
    scanAt = SDL_GetTicks();
}

PadState Pad::read(Uint32 now) {
    if (SDL_TICKS_PASSED(now, scanAt)) {
        OrbisUserServiceLoginUserIdList users{};
        if (sceUserServiceGetLoginUserIdList(&users) == 0) {
            if (handle >= 0 && findUser(users, user) < 0) close();
            int initial = ORBIS_USER_SERVICE_USER_ID_INVALID;
            sceUserServiceGetInitialUser(&initial);
            const int initialSlot = initial == ORBIS_USER_SERVICE_USER_ID_INVALID ? -1 : findUser(users, initial);
            const int first = preferredSlot >= 0 ? preferredSlot : std::max(initialSlot, 0);
            if (handle < 0 || preferredSlot >= 0 || !wasConnected) {
                for (int offset = 0; offset < ORBIS_USER_SERVICE_MAX_LOGIN_USERS; ++offset) {
                    const int i = (first + offset) % ORBIS_USER_SERVICE_MAX_LOGIN_USERS;
                    const int id = users.userId[i];
                    if (id == ORBIS_USER_SERVICE_USER_ID_INVALID) continue;
                    if (id == user) {
                        slot = i;
                        if (wasConnected) break;
                        continue;
                    }
                    int candidate = scePadGetHandle(id, ORBIS_PAD_PORT_TYPE_STANDARD, 0);
                    const bool opening = candidate < 0;
                    if (opening) candidate = scePadOpen(id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, nullptr);
                    if (candidate < 0) continue;
                    OrbisPadData probe{};
                    if (scePadReadState(candidate, &probe) != 0 || !probe.connected) {
                        if (opening) scePadClose(candidate);
                        continue;
                    }
                    close();
                    handle = candidate;
                    ownsHandle = opening;
                    user = id;
                    slot = i;
                    ds4Log("selected connected pad for login slot %d; handle=%d owned=%d", slot + 1, handle, ownsHandle ? 1 : 0);
                    infoAt = now;
                    break;
                }
            } else {
                slot = findUser(users, user);
            }
        } else {
            ds4Log("sceUserServiceGetLoginUserIdList failed");
        }
        preferredSlot = -1;
        scanAt = now + 500;
    }
    if (handle < 0) return {};

    if (buzzing && SDL_TICKS_PASSED(now, stopAt)) {
        const OrbisPadVibeParam stop{};
        if (scePadSetVibration(handle, &stop) == 0) buzzing = false;
    }

    OrbisPadData data{};
    if (scePadReadState(handle, &data) != 0 || !data.connected) {
        if (wasConnected) {
            ds4Log("pad read failed or pad disconnected; handle=%d", handle);
            stopOutputs();
        }
        wasConnected = false;
        return {};
    }

    if (!wasConnected) {
        motion = enablePadMotion(handle, true) == 0;
        infoAt = now;
        rateAt = now;
        rateSamples = rate = 0;
        sampleStamp = 0;
        sampleReadAt = now;
    }
    wasConnected = true;

    // scePadRead drains the buffered reports since the last call; counting them gives the
    // controller's report rate. The displayed state still comes from scePadReadState.
    static OrbisPadData buffered[MaxMotionSamples];
    const int count = scePadRead(handle, buffered, MaxMotionSamples);
    static bool loggedReadResult = false;
    if (!loggedReadResult && count != 0) {
        // Logged once: tells whether buffered reads (report rate, gyro samples) work on this console.
        ds4Log("scePadRead returned %d (0x%08x)", count, static_cast<unsigned>(count));
        loggedReadResult = true;
    }
    if (count > 0) rateSamples += count;
    std::array<MotionSample, MaxMotionSamples> samples{};
    int sampleCount = 0;
    float sampleSeconds = 0;
    for (int i = 0; motion && i < count; ++i) {
        const auto& report = buffered[i];
        const auto& gyro = padGyro(report, 0);
        const std::array<float, 3> angular{{gyro.x, gyro.y, gyro.z}};
        if (!report.connected || !finite(angular)) continue;
        // Report timestamps are in microseconds.
        float seconds = 0;
        if (sampleStamp && report.timestamp > sampleStamp)
            seconds = std::min(0.05f, static_cast<float>(report.timestamp - sampleStamp) * 1e-6f);
        sampleStamp = report.timestamp;
        samples[sampleCount++] = {angular, seconds};
        sampleSeconds += seconds;
    }
    // If the timestamps disagree with the real time between reads by more than 2x, spread
    // the real time evenly over the reports instead.
    const float elapsed = std::min(0.5f, (now - sampleReadAt) / 1000.0f);
    sampleReadAt = now;
    if (sampleCount > 0 && elapsed > 0 && (sampleSeconds < elapsed * 0.5f || sampleSeconds > elapsed * 2.0f)) {
        for (int i = 0; i < sampleCount; ++i) samples[i].seconds = elapsed / sampleCount;
    }
    if (now - rateAt >= 1000) {
        rate = rateSamples > 0 ? static_cast<int>(rateSamples * 1000LL / (now - rateAt)) : 0;
        rateSamples = 0;
        rateAt = now;
    }
    if (SDL_TICKS_PASSED(now, infoAt)) {
        OrbisPadInformation metadata{};
        info = {};
        if (scePadGetControllerInformation(handle, &metadata) == 0) {
            info.deviceClass = metadata.deviceClass;
            info.portType = metadata.connectionType;
            info.touchWidth = metadata.touchResolutionX;
            info.touchHeight = metadata.touchResolutionY;
            if (info.portType == ORBIS_PAD_CONNECTION_TYPE_REMOTE) info.transport = "Remote Play";
        }
        infoAt = now + 1000;
    }

    PadState s = info;
    s.connected = true;
    s.slot = slot + 1;
    for (std::size_t i = 0; i < padButtons.size(); ++i) {
        if (padButtons[i]) s.available |= 1u << i;
        if (data.buttons & padButtons[i]) s.buttons |= 1u << i;
    }
    s.sticks = {{{data.leftStick.x, data.leftStick.y}, {data.rightStick.x, data.rightStick.y}}};
    s.triggers = {{data.analogButtons.l2, data.analogButtons.r2}};
    s.touch = (s.touchWidth > 0 && s.touchHeight > 0) || data.touch.fingers > 0;
    s.touchInvalid = data.touch.fingers > s.fingers.size();
    for (std::size_t i = 0; i < std::min<std::size_t>(data.touch.fingers, s.fingers.size()); ++i) {
        const auto& sample = data.touch.touch[i];
        s.fingers[i] = {true, static_cast<float>(sample.x), static_cast<float>(sample.y)};
        if (s.touchWidth > 0 && s.touchHeight > 0)
            s.touchInvalid |= sample.x >= s.touchWidth || sample.y >= s.touchHeight;
    }
    const auto& g = padGyro(data, 0);
    const auto& a = padAccel(data, 0);
    s.angular = {{g.x, g.y, g.z}};
    s.acceleration = {{a.x, a.y, a.z}};
    const bool hasAttitude = padAttitude(data, s.attitude, 0);
    const float attitudeLength = std::sqrt(s.attitude[0] * s.attitude[0] + s.attitude[1] * s.attitude[1] +
                                           s.attitude[2] * s.attitude[2] + s.attitude[3] * s.attitude[3]);
    s.attitudeValid = motion && hasAttitude && finite(s.attitude) && attitudeLength > 0.5f;
    s.gyro = motion && finite(s.angular);
    // An all-zero acceleration vector can be returned when the port supplies no motion samples.
    s.accel = motion && finite(s.acceleration) && (a.x != 0 || a.y != 0 || a.z != 0);
    s.gyro = s.gyro && (s.accel || g.x != 0 || g.y != 0 || g.z != 0);
    s.stamp = data.timestamp;
    s.reportRate = rate;
    if (s.gyro) {
        s.motionSamples = samples;
        s.motionSampleCount = sampleCount;
    }
    return s;
}

Output Pad::light(SDL_Color color) {
    if (handle < 0 || !wasConnected) return Output::Unavailable;
    OrbisPadColor value{color.r, color.g, color.b, 0};
    if (scePadSetLightBar(handle, &value) != 0) return Output::Failed;
    lightSet = true;
    return Output::Accepted;
}

Output Pad::rumble(Uint32 now) {
    if (handle < 0 || !wasConnected) return Output::Unavailable;
    const OrbisPadVibeParam value{140, 165};
    if (scePadSetVibration(handle, &value) != 0) return Output::Failed;
    buzzing = true;
    stopAt = now + 230;
    return Output::Accepted;
}

#else
namespace {
int axisByte(Sint16 v) { return (static_cast<int>(v) + 32768) / 256; }
int triggerByte(Sint16 v) { return (std::max(0, static_cast<int>(v)) * 255 + 16383) / 32767; }

constexpr std::array<SDL_GameControllerButton, ButtonCount> sdlButtons{
    // SDL face buttons are named by Xbox position: south/east/west/north.
    // Translate those positions to the DS4's Cross/Circle/Square/Triangle labels.
    SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X,
    SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN,
    SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
    SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
    SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_BACK,
    SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_GUIDE, SDL_CONTROLLER_BUTTON_TOUCHPAD
};
}

Pad::Pad() = default;
Pad::~Pad() { open(-1); }

void Pad::open(int index) {
    if (controller) {
        stopOutputs();
        SDL_GameControllerClose(controller);
    }
    controller = index >= 0 ? SDL_GameControllerOpen(index) : nullptr;
    slot = index;
    gyroEnabled = controller && SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_GYRO, SDL_TRUE) == 0;
    accelEnabled = controller && SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_ACCEL, SDL_TRUE) == 0;
    if (controller) {
        char* mapping = SDL_GameControllerMapping(controller);
        ds4Log("SDL controller mapping: %s", mapping ? mapping : "unavailable");
        SDL_free(mapping);
        ds4Log("SDL controller sensors: gyro=%d accel=%d", gyroEnabled ? 1 : 0, accelEnabled ? 1 : 0);
    }
}

void Pad::stopOutputs() {
    if (controller && SDL_GameControllerHasRumble(controller)) SDL_GameControllerRumble(controller, 0, 0, 0);
    // The SDL2 API has no portable lightbar reset command.
}

void Pad::next() { selection = slot + 1; }

PadState Pad::read(Uint32) {
    if (controller && !SDL_GameControllerGetAttached(controller)) open(-1);
    const int count = SDL_NumJoysticks();
    if (controller) {
        const auto id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller));
        for (int i = 0; i < count; ++i) {
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                slot = i;
                break;
            }
        }
    }
    if ((!controller || selection >= 0) && count > 0) {
        for (int offset = 0; offset < count; ++offset) {
            const int index = (std::max(selection, 0) + offset) % count;
            if (!SDL_IsGameController(index)) continue;
            if (controller && index == slot) break;
            open(index);
            if (controller) break;
        }
    }
    selection = -1;
    if (!controller) return {};

    PadState s;
    s.connected = true;
    s.slot = slot + 1;
    auto* joystick = SDL_GameControllerGetJoystick(controller);
    if (const char* name = SDL_GameControllerName(controller)) s.name = name;
    s.vendor = SDL_GameControllerGetVendor(controller);
    s.product = SDL_GameControllerGetProduct(controller);
    s.battery = SDL_JoystickCurrentPowerLevel(joystick);
    if (s.battery == SDL_JOYSTICK_POWER_WIRED) s.transport = "Wired (SDL)";

    for (std::size_t i = 0; i < sdlButtons.size(); ++i) {
        if (SDL_GameControllerHasButton(controller, sdlButtons[i])) s.available |= 1u << i;
        if (SDL_GameControllerGetButton(controller, sdlButtons[i])) s.buttons |= 1u << i;
    }
    const auto axis = [this](SDL_GameControllerAxis a) { return SDL_GameControllerGetAxis(controller, a); };
    s.sticks = {{{axisByte(axis(SDL_CONTROLLER_AXIS_LEFTX)), axisByte(axis(SDL_CONTROLLER_AXIS_LEFTY))},
                 {axisByte(axis(SDL_CONTROLLER_AXIS_RIGHTX)), axisByte(axis(SDL_CONTROLLER_AXIS_RIGHTY))}}};
    s.triggers = {{triggerByte(axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT)), triggerByte(axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT))}};
    s.touch = SDL_GameControllerGetNumTouchpads(controller) > 0;
    if (s.touch) {
        for (int i = 0; i < static_cast<int>(s.fingers.size()); ++i) {
            Uint8 touching = 0;
            auto& finger = s.fingers[i];
            if (SDL_GameControllerGetTouchpadFinger(controller, 0, i, &touching, &finger.x, &finger.y, nullptr) == 0) {
                finger.active = touching != 0;
                s.touchInvalid |= finger.active && !(finger.x >= 0 && finger.x <= 1 && finger.y >= 0 && finger.y <= 1);
            }
        }
    }
    s.gyroUnit = "rad/s";
    s.accelUnit = "m/s2";
    s.gyro = gyroEnabled && SDL_GameControllerGetSensorData(controller, SDL_SENSOR_GYRO, s.angular.data(), 3) == 0;
    s.accel = accelEnabled && SDL_GameControllerGetSensorData(controller, SDL_SENSOR_ACCEL, s.acceleration.data(), 3) == 0;
    return s;
}

Output Pad::light(SDL_Color color) {
    if (!controller || !SDL_GameControllerHasLED(controller)) return Output::Unavailable;
    return SDL_GameControllerSetLED(controller, color.r, color.g, color.b) == 0 ? Output::Accepted : Output::Failed;
}

Output Pad::rumble(Uint32) {
    if (!controller || !SDL_GameControllerHasRumble(controller)) return Output::Unavailable;
    return SDL_GameControllerRumble(controller, 36000, 42000, 230) == 0 ? Output::Accepted : Output::Failed;
}
#endif
