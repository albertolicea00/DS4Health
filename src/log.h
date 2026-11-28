#pragma once

#include <cstdarg>
#include <cstdio>

inline FILE* ds4LogFile = nullptr;

inline void ds4LogOpen() {
#ifdef DS4_PS4
    ds4LogFile = std::fopen("/data/DS4Health.log", "ab");
#else
    ds4LogFile = std::fopen("ds4health.log", "ab");
#endif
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
    va_list args;
    va_start(args, format);
    std::va_list fileArgs;
    va_copy(fileArgs, args);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    if (ds4LogFile) {
        std::vfprintf(ds4LogFile, format, fileArgs);
        std::fputc('\n', ds4LogFile);
        std::fflush(ds4LogFile);
    }
    va_end(fileArgs);
    va_end(args);
}
