#include "sysinfo.h"

#include "log.h"
#include "ui.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifdef DS4_PS4
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

// Not declared by the OpenOrbis headers; 0 disconnected, 1 connecting, 2 IP obtaining, 3 IP obtained.
extern "C" int ds4NetCtlGetState(int* state) __asm__("sceNetCtlGetState");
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
    errno = 0;
    const int r = statvfs(path, &s);
    const int error = errno;
    char key[48];
    std::snprintf(key, sizeof(key), "sysinfo statvfs %s", path);
    ds4LogChanged(key, "-> %d errno %d (%s); blocks %llu frsize %lu bsize %lu avail %llu", r, error,
                  r == 0 ? "ok" : std::strerror(error), static_cast<unsigned long long>(s.f_blocks),
                  static_cast<unsigned long>(s.f_frsize), static_cast<unsigned long>(s.f_bsize),
                  static_cast<unsigned long long>(s.f_bavail));
    if (r != 0 || s.f_blocks == 0) return na("Storage");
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
    resumeNetwork();
    collect();
    for (const auto& row : rows_) {
        if (!row.privateValue) ds4Log("console info: %s = %s", row.label.c_str(), row.value.c_str());
    }
}

SystemInfo::~SystemInfo() { releaseNetwork(); }

void SystemInfo::resumeNetwork() {
#ifdef DS4_PS4
    if (netReady_ || netInit_) return;
    const int net = sceNetInit();
    const int ctl = sceNetCtlInit();
    netInit_ = net >= 0;
    netReady_ = ctl >= 0;
    ds4Log("net init: net=%d netctl=%d", net, ctl);
#endif
}

void SystemInfo::releaseNetwork() {
#ifdef DS4_PS4
    if (netReady_) {
        ds4Log("sysinfo: sceNetCtlTerm");
        sceNetCtlTerm();
        ds4Log("sysinfo: sceNetCtlTerm done");
        netReady_ = false;
    }
    if (netInit_) {
        ds4Log("sysinfo: sceNetTerm");
        sceNetTerm();
        ds4Log("sysinfo: sceNetTerm done");
        netInit_ = false;
    }
#endif
}

void SystemInfo::refresh(Uint32 now) {
    if (!SDL_TICKS_PASSED(now, nextAt_)) return;
    collect();
    nextAt_ = now + 5000;
}

void SystemInfo::collect() {
    const std::vector<InfoRow> previous = rows_;
    collectRows();
    // Log every value that changed since the last refresh (the IP only as present or absent).
    for (const auto& row : rows_) {
        bool changed = true;
        for (const auto& old : previous) {
            if (old.label == row.label) changed = old.value != row.value;
        }
        if (!changed || previous.empty()) continue;
        ds4Log("console info changed: %s = %s", row.label.c_str(), row.privateValue ? "(private)" : row.value.c_str());
    }
}

void SystemInfo::collectRows() {
    rows_.clear();
#ifdef DS4_PS4
    // sceKernelIsNeoMode reports whether this app runs in Pro mode; a Pro running the app in
    // base mode cannot be told apart from a standard PS4 through this call.
    rows_.push_back({"Model", sceKernelIsNeoMode() ? "PS4 Pro" : "PS4 (base mode)", theme::White});

    OrbisKernelSwVersion version{};
    version.Size = sizeof(version);
    const int versionResult = sceKernelGetSystemSwVersion(&version);
    ds4LogChanged("sysinfo sw version", "-> 0x%08x version 0x%08x neo %d", static_cast<unsigned>(versionResult),
                  static_cast<unsigned>(version.Version), sceKernelIsNeoMode());
    if (versionResult == 0 && version.Version)
        rows_.push_back({"System software", format("%x.%02x", (version.Version >> 24) & 0xFF, (version.Version >> 16) & 0xFF), theme::White});
    else
        rows_.push_back(na("System software"));

    struct stat st {};
    errno = 0;
    const int goldhen = stat("/data/GoldHEN", &st);
    ds4LogChanged("sysinfo stat /data/GoldHEN", "-> %d errno %d mode 0%o", goldhen, goldhen ? errno : 0,
                  goldhen ? 0u : static_cast<unsigned>(st.st_mode));
    if (goldhen == 0 && S_ISDIR(st.st_mode))
        rows_.push_back({"GoldHEN", "Detected", theme::Mint});
    else
        rows_.push_back({"GoldHEN", "Not detected", theme::Muted});

    // The common way to block updates is a folder where the update file would be downloaded.
    errno = 0;
    const int update = stat("/update/PS4UPDATE.PUP", &st);
    const int updateErrno = errno;
    ds4LogChanged("sysinfo stat /update/PS4UPDATE.PUP", "-> %d errno %d (%s) mode 0%o", update,
                  update ? updateErrno : 0, update ? std::strerror(updateErrno) : "ok",
                  update ? 0u : static_cast<unsigned>(st.st_mode));
    errno = updateErrno;
    if (update == 0) {
        rows_.push_back(S_ISDIR(st.st_mode) ? InfoRow{"System updates", "Blocked", theme::Mint}
                                            : InfoRow{"System updates", "Update pending", theme::Amber});
    } else if (errno == ENOENT) {
        rows_.push_back({"System updates", "No block found", theme::Amber});
    } else {
        rows_.push_back(na("System updates", "Unknown"));
    }

    OrbisNetCtlInfo info{};
    std::string ip;
    int netState = -1;
    const int stateResult = netReady_ ? ds4NetCtlGetState(&netState) : -1;
    const int ipResult = netReady_ ? sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_IP_ADDRESS, &info) : -1;
    if (netReady_ && ipResult == 0) {
        info.ip_address[sizeof(info.ip_address) - 1] = 0;
        ip = info.ip_address;
    }
    ds4LogChanged("sysinfo net", "ready %d; getState -> 0x%08x state %d; getInfo(ip) -> 0x%08x ip %s",
                  netReady_ ? 1 : 0, static_cast<unsigned>(stateResult), netState, static_cast<unsigned>(ipResult),
                  ip.empty() || ip == "0.0.0.0" ? "none" : "present");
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
    const int usersResult = sceUserServiceGetLoginUserIdList(&users);
    ds4LogChanged("sysinfo users", "-> 0x%08x", static_cast<unsigned>(usersResult));
    if (usersResult == 0) {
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
    {
        utsname kernel{};
        if (uname(&kernel) == 0) {
            std::string release = kernel.release;
            release = release.substr(0, release.find('-'));  // "9.0-RELEASE" -> "9.0"
            rows_.push_back({"Kernel", format("%s %s", kernel.sysname, release.c_str()), theme::White});
        }
        else rows_.push_back(na("Kernel"));
        const long cores = sysconf(_SC_NPROCESSORS_ONLN);
        rows_.push_back(cores > 0 ? InfoRow{"CPU cores", format("%ld", cores), theme::White} : na("CPU cores"));
    }
    rows_.push_back({"DS4Health", appVersion(), theme::White});
}

std::vector<InfoRow> controllerRows(const PadState& pad) {
    std::vector<InfoRow> rows;
    if (!pad.connected) {
        for (const char* label : {"Connection", "Device class", "Buttons readable", "Slot", "Report rate", "Touchpad", "Motion", "Battery"})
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
    {
        int readable = 0;
        for (int i = 0; i < ButtonCount; ++i) readable += (pad.available >> i) & 1u;
        rows.push_back({"Buttons readable", format("%d / %d", readable, static_cast<int>(ButtonCount)),
                        readable == ButtonCount ? theme::White : theme::Amber});
    }
    rows.push_back({"Slot", format("%d", pad.slot), theme::White});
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
