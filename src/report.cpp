#include "report.h"

#include "log.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace {
void section(FILE* f, const char* title, const std::vector<InfoRow>& rows) {
    std::fprintf(f, "\n[%s]\n", title);
    for (const auto& row : rows) {
        if (row.privateValue) continue;
        std::fprintf(f, "%-18s %s\n", row.label.c_str(), row.value.c_str());
    }
}
}

bool writeReport(const Verdict& result, const std::vector<Check>& checks, const std::vector<InfoRow>& controller,
                 const std::vector<InfoRow>& console, Uint32 durationMs) {
    ds4Log("report: writing %s", ReportPath);
#ifdef DS4_PS4
    mkdir("/data/DS4Health", 0777);
#endif
    FILE* f = std::fopen(ReportPath, "wb");
    if (!f) {
        ds4Log("report save failed: %s (errno %d, %s)", ReportPath, errno, std::strerror(errno));
        return false;
    }
    std::fprintf(f, "DS4Health report (%s)\n", appVersion().c_str());
    std::fprintf(f, "Result: %s\n%s\nTest duration: %s\n", result.title.c_str(), result.summary.c_str(),
                 formatDuration(durationMs).c_str());
    section(f, "Controller", controller);
    section(f, "Console", console);
    std::fprintf(f, "\n[Checks]\n");
    for (const auto& c : checks) {
        std::fprintf(f, "%-12s %-26s %-8s %s\n", c.area.c_str(), c.check.c_str(), statusLabel(c.status), c.detail.c_str());
    }
    const bool ok = std::fclose(f) == 0;
    ds4Log("report %s: %s (%s; %d checks)", ok ? "saved" : "write failed", ReportPath, result.title.c_str(),
           static_cast<int>(checks.size()));
    return ok;
}
