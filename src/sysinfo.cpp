#include "sysinfo.h"

#include "log.h"
#include "ui.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/statvfs.h>

#ifdef DS4_PS4
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

#ifndef DS4_VERSION
#define DS4_VERSION "dev"
#endif
#ifndef DS4_TITLE_ID
#define DS4_TITLE_ID "BREW00437"
#endif

namespace {
std::string format(const char* pattern, ...) {
    char buffer[256];
    va_list args;
    va_start(args, pattern);
    std::vsnprintf(buffer, sizeof(buffer), pattern, args);
    va_end(args);
    return buffer;
}

InfoRow na(const char* label, const char* value = "N/A") { return {label, value, theme::Muted}; }

InfoRow storage(const char* path) {
    struct statvfs s {};
    if (statvfs(path, &s) != 0 || s.f_blocks == 0) return na("Storage");
    const double unit = s.f_frsize ? static_cast<double>(s.f_frsize) : static_cast<double>(s.f_bsize);
    const double gb = 1024.0 * 1024.0 * 1024.0;
    return {"Storage", format("%.0f / %.0f GB free", s.f_bavail * unit / gb, s.f_blocks * unit / gb), theme::White};
}

InfoRow video() {
    SDL_DisplayMode mode{};
    if (SDL_GetCurrentDisplayMode(0, &mode) != 0 || mode.w <= 0) return na("Video output");
    return {"Video output", format("%d × %d", mode.w, mode.h), theme::White};
}
}

std::string appVersion() { return std::string(DS4_VERSION) + " · " + DS4_TITLE_ID; }

SystemInfo::SystemInfo() {
#ifdef DS4_PS4
    const int net = sceNetInit();
    const int ctl = sceNetCtlInit();
    netReady_ = ctl >= 0;
    ds4Log("net init: net=%d netctl=%d", net, ctl);
#endif
    collect();
    for (const auto& row : rows_) {
        if (!row.privateValue) ds4Log("console info: %s = %s", row.label.c_str(), row.value.c_str());
    }
}

SystemInfo::~SystemInfo() {
#ifdef DS4_PS4
    if (netReady_) sceNetCtlTerm();
#endif
}

void SystemInfo::refresh(Uint32 now) {
    if (!SDL_TICKS_PASSED(now, nextAt_)) return;
    collect();
    nextAt_ = now + 5000;
}

void SystemInfo::collect() {
    rows_.clear();
#ifdef DS4_PS4
    // sceKernelIsNeoMode reports whether this app runs in Pro mode; a Pro running the app in
    // base mode cannot be told apart from a standard PS4 through this call.
    rows_.push_back({"Model", sceKernelIsNeoMode() ? "PS4 Pro" : "PS4 (base mode)", theme::White});

    OrbisKernelSwVersion version{};
    version.Size = sizeof(version);
    if (sceKernelGetSystemSwVersion(&version) == 0 && version.Version)
        rows_.push_back({"System software", format("%x.%02x", (version.Version >> 24) & 0xFF, (version.Version >> 16) & 0xFF), theme::White});
    else
        rows_.push_back(na("System software"));

    struct stat st {};
    if (stat("/data/GoldHEN", &st) == 0 && S_ISDIR(st.st_mode))
        rows_.push_back({"GoldHEN", "Detected", theme::Mint});
    else
        rows_.push_back({"GoldHEN", "Not detected", theme::Muted});

    // The common way to block updates is a folder where the update file would be downloaded.
    if (stat("/update/PS4UPDATE.PUP", &st) == 0) {
        rows_.push_back(S_ISDIR(st.st_mode) ? InfoRow{"System updates", "Blocked", theme::Mint}
                                            : InfoRow{"System updates", "Update pending", theme::Amber});
    } else if (errno == ENOENT) {
        rows_.push_back({"System updates", "No block found", theme::Amber});
    } else {
        rows_.push_back(na("System updates", "Unknown"));
    }

    OrbisNetCtlInfo info{};
    std::string ip;
    if (netReady_ && sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) == 0) {
        info.ip_address[sizeof(info.ip_address) - 1] = 0;
        ip = info.ip_address;
    }
    if (!ip.empty() && ip != "0.0.0.0") {
        OrbisNetCtlInfo device{};
        const bool known = sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_DEVICE, &device) == 0;
        const char* kind = !known ? "Online" : device.device == 1 ? "Wi-Fi · online" : "LAN · online";
        rows_.push_back({"Network", kind, theme::Mint});
        rows_.push_back({"IP address", ip, theme::White, true});
    } else {
        rows_.push_back({"Network", netReady_ ? "Offline" : "N/A", theme::Muted});
        rows_.push_back(na("IP address", "—"));
    }

    InfoRow space = storage("/user");
    if (space.value == "N/A") space = storage("/data");
    rows_.push_back(space);
    rows_.push_back(video());

    OrbisUserServiceLoginUserIdList users{};
    if (sceUserServiceGetLoginUserIdList(&users) == 0) {
        int count = 0;
        for (int id : users.userId) count += id != ORBIS_USER_SERVICE_USER_ID_INVALID;
        rows_.push_back({"Users signed in", format("%d", count), theme::White});
    } else {
        rows_.push_back(na("Users signed in"));
    }
#else
    rows_.push_back({"Model", "Desktop preview", theme::Muted});
    rows_.push_back({"System software", SDL_GetPlatform(), theme::White});
    rows_.push_back(na("GoldHEN"));
    rows_.push_back(na("System updates"));
    rows_.push_back(na("Network"));
    rows_.push_back(na("IP address"));
    rows_.push_back(storage("."));
    rows_.push_back(video());
    rows_.push_back(na("Users signed in"));
#endif
    rows_.push_back({"DS4Health", appVersion(), theme::White});
}

std::vector<InfoRow> controllerRows(const PadState& pad) {
    std::vector<InfoRow> rows;
    if (!pad.connected) {
        for (const char* label : {"Connection", "Device class", "Report rate", "Touchpad", "Motion", "Battery"})
            rows.push_back({label, "—", theme::Muted});
        return rows;
    }
    const bool restricted = std::strcmp(pad.transport, Restricted) == 0;
#ifdef DS4_PS4
    rows.push_back({"Connection", restricted ? "Local" : pad.transport, theme::White});
    rows.push_back(pad.deviceClass < 0 ? na("Device class")
                   : pad.deviceClass == 0 ? InfoRow{"Device class", "Standard pad", theme::White}
                                          : InfoRow{"Device class", format("Class %d", pad.deviceClass), theme::White});
#else
    rows.push_back(restricted ? na("Connection", "Unknown") : InfoRow{"Connection", pad.transport, theme::White});
    rows.push_back({"Device class", pad.name, theme::White});
#endif
    rows.push_back(pad.reportRate > 0 ? InfoRow{"Report rate", format("%d Hz", pad.reportRate), theme::White}
                                      : na("Report rate"));
    if (pad.touchWidth > 0 && pad.touchHeight > 0)
        rows.push_back({"Touchpad", format("%d × %d", pad.touchWidth, pad.touchHeight), theme::White});
    else
        rows.push_back(pad.touch ? InfoRow{"Touchpad", "Present", theme::White} : na("Touchpad", "None"));
    if (pad.gyro && pad.accel) rows.push_back({"Motion", "Gyro + Accel", theme::Mint});
    else if (pad.gyro) rows.push_back({"Motion", "Gyro only", theme::Amber});
    else if (pad.accel) rows.push_back({"Motion", "Accel only", theme::Amber});
    else rows.push_back(na("Motion", "None"));
#ifdef DS4_PS4
    rows.push_back(na("Battery", "N/A on PS4"));
#else
    switch (pad.battery) {
        case SDL_JOYSTICK_POWER_EMPTY: rows.push_back({"Battery", "Empty", theme::Pink}); break;
        case SDL_JOYSTICK_POWER_LOW: rows.push_back({"Battery", "Low", theme::Amber}); break;
        case SDL_JOYSTICK_POWER_MEDIUM: rows.push_back({"Battery", "Medium", theme::White}); break;
        case SDL_JOYSTICK_POWER_FULL:
        case SDL_JOYSTICK_POWER_MAX: rows.push_back({"Battery", "Full", theme::Mint}); break;
        case SDL_JOYSTICK_POWER_WIRED: rows.push_back({"Battery", "Wired", theme::White}); break;
        default: rows.push_back(na("Battery", "Unknown")); break;
    }
#endif
    return rows;
}
