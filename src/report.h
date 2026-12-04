#pragma once

#include "health.h"
#include "sysinfo.h"

#include <vector>

#ifdef DS4_PS4
inline constexpr const char* ReportPath = "/data/DS4Health-report.txt";
#else
inline constexpr const char* ReportPath = "ds4health-report.txt";
#endif

// Writes a plain-text report. Private values (such as the IP address) are left out.
bool writeReport(const Verdict& result, const std::vector<Check>& checks, const std::vector<InfoRow>& controller,
                 const std::vector<InfoRow>& console, Uint32 durationMs);
