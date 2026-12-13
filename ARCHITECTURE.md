# DS4Health architecture

DS4Health is a single-process C++17 application. Both builds share one SDL2 dashboard and select the controller backend at compile time with `DS4_PS4`.

## Source layout

| Path | Responsibility |
| --- | --- |
| [`src/main.cpp`](src/main.cpp) | SDL2 and SDL2_ttf lifecycle, frame loop, controller and keyboard shortcuts, tab state, and report saving. |
| [`src/pad.h`](src/pad.h) | Controller interface and shared types for buttons, axes, sensors, metadata, and output results. |
| [`src/pad.cpp`](src/pad.cpp) | Controller discovery, selection, input sampling, report-rate counting, and hardware outputs for each platform. |
| [`src/controller3d.cpp`](src/controller3d.cpp) | Loads the attributed OBJ parts and their BMP textures, tracks orientation (with recentering), and rasterizes the animated controller into an SDL texture. |
| [`src/health.cpp`](src/health.cpp) | Device test measurements (drift, circularity, reach, trigger range, touch coverage, buttons, motion), the checks list, and the verdict. |
| [`src/inputlog.cpp`](src/inputlog.cpp) | Turns controller state changes into the Live tab's terminal lines. |
| [`src/sysinfo.cpp`](src/sysinfo.cpp) | Controller and console information rows (system software, GoldHEN, update block, network, storage, video, users). |
| [`src/report.cpp`](src/report.cpp) | Writes the plain-text report, leaving out values marked private. |
| [`src/ui.cpp`](src/ui.cpp) | Theme colors and drawing primitives: cached text with letter spacing, word wrap, thick lines, polygons, discs and rings. |
| [`src/views.cpp`](src/views.cpp) | Layout and drawing of the header, tabs, footer and the Live, Device test, Report and About screens. |
| [`src/qr.h`](src/qr.h) | Pre-generated QR code for the project URL. |
| [`assets/dualshock4/`](assets/dualshock4/) | Separate controller meshes and the model's CC BY 4.0 attribution. |
| [`assets/`](assets/) | Bundled Share Tech Mono font and its license, and the About tab icon (`icon.bmp`, because the PS4 SDL build only loads BMP). |
| [`sce_sys/`](sce_sys/) | Package metadata template and PS4 home screen icon. |
| [`Makefile`](Makefile) | Desktop compilation, PS4 cross-compilation, and package assembly. |

## Runtime flow

```mermaid
flowchart LR
    PS4["PS4: libScePad and UserService"] --> Pad["Pad::read"]
    Desktop["Desktop: SDL_GameController"] --> Pad
    Pad --> State["PadState snapshot"]
    State --> Test["HealthTest and InputLog"]
    State --> Model["Controller3D: OBJ software rasterizer"]
    Test --> Views["Views: four tabs on Screen (SDL2 and SDL2_ttf)"]
    Model --> Views
    Info["SystemInfo: console details"] --> Views
    State --> Actions["Controller combos"]
    Keys["Desktop keys and tab clicks"] --> Actions
    Actions --> Outputs["Tabs, recenter, restart, slot selection, LED, and rumble"]
```

Each frame polls SDL events, reads one controller snapshot, handles newly pressed combos, feeds the snapshot to the test, the input log and the 3D orientation tracker (all three run on every tab), and renders the 1920 × 1080 logical canvas for the active tab. Panel colors from the design are pre-blended over the background so the software renderer draws solid fills. The 3D view transforms separated button, stick, trigger, and touchpad meshes from the current snapshot, rotates the full model from the baseline-relative motion-sensor attitude (or fused gyro and gravity data), rasterizes it into a transparent 800 × 500 SDL texture, and composites that texture over the dashboard background. PS4 draws to the SDL window surface and presents it through the OpenOrbis video driver. Desktop uses a vsynced renderer when available and falls back to software rendering. The renderer keeps the most recent text texture for each screen position in a bounded cache.

### Controller backends

- **PS4.** `Pad` selects a signed-in user's standard pad handle and reads raw 8-bit sticks and trigger pressure, button flags, touch coordinates, motion, timestamps, and available controller information. It distinguishes handles opened by DS4Health from borrowed handles. The standard `scePadReadState` button mask does not expose Share or PS, so those controls are unavailable on PS4. The backend sends lightbar and vibration commands through `libScePad`, stops the vibration pulse after about 230 ms, and attempts output cleanup when leaving the controller.
- **Desktop.** `Pad` opens an SDL-mapped game controller, scales sticks and triggers to 0–255, and reads battery, VID/PID, touch, and motion where SDL exposes them. SDL handles vibration duration. Both backends populate `PadState` with availability flags or unknown values for fields they cannot read.

The PS4 backend also calls `scePadRead` each frame only to count buffered reports, which gives the report rate; the displayed state still comes from `scePadReadState`.

### Tabs

- **Live.** The 3D model and a terminal log. Button presses and releases, trigger changes in 25% steps, sticks leaving and returning to center (and large moves while out), touch contacts, output tests and connection changes each add a line; the last 20 are kept.
- **Device test.** A stick counts as resting after about 0.75 s near center and still; its average offset is the drift (pass ≤ 0.06, warn ≤ 0.20, fail above). Samples past half deflection fill 72 angle bins for the circularity trace (measured once 90% of bins are filled; warn above 15% average error). Reach uses the weakest direction on each axis. Triggers pass when they reach 250 and return to 5 or less. The touchpad is a 16 × 8 coverage grid. Buttons are checked off when first pressed.
- **Report.** Controller rows, console rows, the verdict (Faulty, Needs attention, Incomplete or Healthy) and every check. Entering the tab writes the report file.
- **About.** Icon, version, description, QR code, link and credits.

## Build and package flow

1. The PS4 target cross-compiles the C++ sources into `build/ps4/`. LLD links the ELF with the OpenOrbis linker script and startup object.
2. `create-fself` converts that ELF into `eboot.bin`.
3. `PkgTool.Core` creates `param.sfo` using values from [`sce_sys/metadata.mk`](sce_sys/metadata.mk). The Makefile stages the executable, icon, font, attributed controller meshes, and OpenOrbis sample modules under `build/package/`.
4. `create-gp4` describes the staged files, then `PkgTool.Core` assembles the `.pkg` in `dist/`.

Set `OO_PS4_TOOLCHAIN` to the SDK root and `PS4_PORTLIBS` if the portlibs use a separate prefix. Use `PS4_TTF_LIBS` to override the static font-library link flags. The Makefile also accepts `PS4_CXX`, `PS4_LD`, `PS4_BIN`, `CREATE_FSELF`, `CREATE_GP4`, `PKG_TOOL`, `RIGHT_SPRX`, and `MODULE_DIR`. Use absolute paths for publishing-tool overrides and run `make clean` before switching SDKs or link flags.

The desktop target compiles the same sources with the host compiler and obtains the SDL2 and SDL2_ttf flags from pkg-config. It writes `build/ds4health`.
