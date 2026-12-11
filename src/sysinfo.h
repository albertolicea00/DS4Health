#pragma once

#include "pad.h"

#include <SDL.h>

#include <string>
#include <vector>

struct InfoRow {
    std::string label;
    std::string value;
    SDL_Color color;
    bool privateValue = false;  // Shown on screen but left out of the saved report.
};

// Console and environment details for the Report tab. Values that cannot be read show N/A.
class SystemInfo {
public:
    SystemInfo();
    ~SystemInfo();
    SystemInfo(const SystemInfo&) = delete;
    SystemInfo& operator=(const SystemInfo&) = delete;

    // Refreshes network, storage and similar values at most every few seconds.
    void refresh(Uint32 now);
    // The network stack is only needed while the app is in front; the system closes a
    // backgrounded app abruptly, so it is released then and set up again on return.
    void releaseNetwork();
    void resumeNetwork();
    const std::vector<InfoRow>& console() const { return rows_; }

private:
    void collect();
    void collectRows();
    std::vector<InfoRow> rows_;
    Uint32 nextAt_ = 0;
    bool netReady_ = false;
    bool netInit_ = false;
};

std::vector<InfoRow> controllerRows(const PadState& pad);
std::string appVersion();
