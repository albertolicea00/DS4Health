#pragma once

#include "controller3d.h"
#include "health.h"
#include "inputlog.h"
#include "pad.h"
#include "sysinfo.h"
#include "ui.h"

#include <SDL.h>
#include <vector>

enum Tab { TabLive, TabDevice, TabReport, TabAbout, TabCount };

enum class SaveState { None, Saved, Failed };

struct ViewState {
    const PadState& pad;
    const HealthTest& test;
    const InputLog& log;
    const SystemInfo& system;
    const OutputState& output;
    const std::vector<Check>& checks;
    const Verdict& result;
    Controller3D& model;
    SDL_Texture* icon;
    int tab;
    Uint32 now;
    SaveState saved;
};

constexpr int CanvasWidth = 1920;
constexpr int CanvasHeight = 1080;

void drawFrame(Screen& ui, const ViewState& view);
// Returns the tab under a point in canvas coordinates, or -1.
int tabAt(Screen& ui, int activeTab, int x, int y);
