#pragma once

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

// Diagnostic log. Every line is prefixed with the milliseconds since startup and flushed at
// once, so the last line written before a crash, hang or forced close survives.

inline FILE* ds4LogFile = nullptr;

#ifdef DS4_PS4
inline constexpr const char* Ds4LogPath = "/data/DS4Health/app.log";
inline constexpr const char* Ds4LogOldPath = "/data/DS4Health/app.old.log";
#else
inline constexpr const char* Ds4LogPath = "ds4health.log";
inline constexpr const char* Ds4LogOldPath = "ds4health.old.log";
#endif
// Past this size the log moves to the .old file at startup, keeping one previous generation.
inline constexpr long Ds4LogMaxBytes = 4L * 1024 * 1024;

inline long long ds4LogMs() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

inline void ds4LogOpen() {
    ds4LogMs();
#ifdef DS4_PS4
    mkdir("/data/DS4Health", 0777);  // log and report live together in this folder
#endif
    if (FILE* existing = std::fopen(Ds4LogPath, "rb")) {
        std::fseek(existing, 0, SEEK_END);
        const long size = std::ftell(existing);
        std::fclose(existing);
        if (size > Ds4LogMaxBytes) {
            std::remove(Ds4LogOldPath);
            std::rename(Ds4LogPath, Ds4LogOldPath);
        }
    }
    ds4LogFile = std::fopen(Ds4LogPath, "ab");
    if (ds4LogFile) {
        std::fprintf(ds4LogFile, "\n--- DS4Health session ---\n");
        std::fflush(ds4LogFile);
    }
}

inline void ds4LogClose() {
    if (ds4LogFile) {
        std::fflush(ds4LogFile);
        std::fclose(ds4LogFile);
        ds4LogFile = nullptr;
    }
}

inline void ds4Log(const char* format, ...) {
    char line[1024];
    const int prefix = std::snprintf(line, sizeof(line), "[%8lld] ", ds4LogMs());
    va_list args;
    va_start(args, format);
    std::vsnprintf(line + prefix, sizeof(line) - prefix, format, args);
    va_end(args);
#ifndef DS4_PS4
    // On PS4 stderr goes to the system log, which can be slow; the file is enough there.
    std::fprintf(stderr, "%s\n", line);
#endif
    if (ds4LogFile) {
        std::fprintf(ds4LogFile, "%s\n", line);
        std::fflush(ds4LogFile);
    }
}

// Async-signal-safe: no allocation, no stdio buffering. Used from signal handlers.
inline void ds4LogRaw(const char* text) {
    if (!ds4LogFile) return;
    const int fd = fileno(ds4LogFile);
    if (fd < 0) return;
    ssize_t ignored = write(fd, text, std::strlen(text));
    ignored = write(fd, "\n", 1);
    (void)ignored;
}

#include <map>
#include <string>
#include <string_view>

// Logs only when the text for this key differs from the last one logged under it. For states
// polled every frame or scan, so the log shows each change without repeating itself.
// Called every frame: the unchanged path formats into a stack buffer and compares without
// allocating or touching the file.
inline void ds4LogChanged(const char* key, const char* format, ...) {
    static std::map<std::string, std::string, std::less<>> last;
    char text[900];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    auto found = last.find(std::string_view(key));
    if (found != last.end() && found->second == text) return;
    if (found == last.end()) found = last.emplace(key, std::string()).first;
    found->second = text;
    ds4Log("%s: %s", key, text);
}
