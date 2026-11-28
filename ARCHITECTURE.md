# DS4Health architecture

DS4Health is a single-process C++17 application. Both builds share one SDL2 dashboard and select the controller backend at compile time with `DS4_PS4`.

## Source layout

| Path | Responsibility |
| --- | --- |
| [`src/main.cpp`](src/main.cpp) | SDL2 and SDL2_ttf lifecycle, frame loop, controller shortcuts, stick measurements, and dashboard rendering. |
| [`src/pad.h`](src/pad.h) | Controller interface and shared types for buttons, axes, sensors, metadata, and output results. |
| [`src/pad.cpp`](src/pad.cpp) | Controller discovery, selection, input sampling, and hardware outputs for each platform. |
| [`src/controller3d.cpp`](src/controller3d.cpp) | Loads the attributed OBJ parts and rasterizes the live, animated controller into an SDL texture. |
| [`assets/dualshock4/`](assets/dualshock4/) | Separate controller meshes and the model's CC BY 4.0 attribution. |
| [`assets/`](assets/) | Bundled Lato font and its license. |
| [`sce_sys/`](sce_sys/) | Package metadata template and PS4 home screen icon. |
| [`Makefile`](Makefile) | Desktop compilation, PS4 cross-compilation, and package assembly. |

## Runtime flow

```mermaid
flowchart LR
    PS4["PS4: libScePad and UserService"] --> Pad["Pad::read"]
    Desktop["Desktop: SDL_GameController"] --> Pad
    Pad --> State["PadState snapshot"]
    State --> Exam["Exam: sweep, drift, and diagnostics"]
    State --> UI["Screen: SDL2 and SDL2_ttf"]
    State --> Model["Controller3D: OBJ software rasterizer"]
    Exam --> UI
    Model --> UI
    State --> Actions["Controller combos"]
    Keys["Desktop shortcuts"] --> Actions
    Actions --> Exam
    Actions --> Outputs["Pad: slot selection, LED, and rumble"]
```

Each frame polls SDL events, reads one controller snapshot, handles newly pressed combos, updates the current exam, and renders the 1920 × 1080 logical canvas. The controller preview transforms the separated button, stick, trigger, and touchpad meshes from that snapshot, rasterizes them into a 640 × 400 SDL texture, and displays the texture in the dashboard. PS4 draws to the SDL window surface and presents it through the OpenOrbis video driver. Desktop uses a vsynced renderer when available and falls back to software rendering. The renderer keeps the most recent text texture for each field in a bounded cache.

### Controller backends

- **PS4.** `Pad` selects a signed-in user's standard pad handle and reads raw 8-bit sticks and triggers, button flags, touch coordinates, motion, timestamps, and available controller information. It distinguishes handles opened by DS4Health from borrowed handles. The backend sends lightbar and vibration commands through `libScePad`, stops the vibration pulse after about 230 ms, and attempts output cleanup when leaving the controller.
- **Desktop.** `Pad` opens an SDL-mapped game controller, scales sticks and triggers to 0–255, and reads battery, VID/PID, touch, and motion where SDL exposes them. SDL handles vibration duration. Both backends populate `PadState` with availability flags or unknown values for fields they cannot read.

### Measurements and diagnostics

- **Resting drift.** `Exam` averages each axis during a 600 ms capture. The capture requires at least 10 samples and rejects motion exceeding six raw counts on any axis relative to the first sample. The dashboard displays the averaged offset from center 128.
- **Circularity.** Each `StickRange` tracks per-axis extrema and the farthest normalized radius in each of 36 angular sectors. Once every sector is covered, the dashboard shows the mean absolute radial deviation from the unit circle as a percentage.
- **Authenticity.** The badge combines known DS4 IDs, observed touch and motion, controller class, and malformed touch samples. Output command results and the app-sampled rate of fresh pad timestamps appear as diagnostic context. Physical output responses are checked by the user.
- **Session state.** The active slot's measurements and diagnostic history live in memory. They reset when the active slot changes or disconnects.

## Build and package flow

1. The PS4 target cross-compiles the C++ sources into `build/ps4/`. LLD links the ELF with the OpenOrbis linker script and startup object.
2. `create-fself` converts that ELF into `eboot.bin`.
3. `PkgTool.Core` creates `param.sfo` using values from [`sce_sys/metadata.mk`](sce_sys/metadata.mk). The Makefile stages the executable, icon, font, attributed controller meshes, and OpenOrbis sample modules under `build/package/`.
4. `create-gp4` describes the staged files, then `PkgTool.Core` assembles the `.pkg` in `dist/`.

Set `OO_PS4_TOOLCHAIN` to the SDK root and `PS4_PORTLIBS` if the portlibs use a separate prefix. Use `PS4_TTF_LIBS` to override the static font-library link flags. The Makefile also accepts `PS4_CXX`, `PS4_LD`, `PS4_BIN`, `CREATE_FSELF`, `CREATE_GP4`, `PKG_TOOL`, `RIGHT_SPRX`, and `MODULE_DIR`. Use absolute paths for publishing-tool overrides and run `make clean` before switching SDKs or link flags.

The desktop target compiles the same sources with the host compiler and obtains the SDL2 and SDL2_ttf flags from pkg-config. It writes `build/ds4health`.
