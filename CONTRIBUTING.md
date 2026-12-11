# Contributing to DS4Health

Thanks for helping improve DS4Health. Keep changes focused, describe the PS4 or desktop behavior they affect, and include clear steps to reproduce and verify fixes. The app is designed and supported for DualShock 4 controllers. Other controllers, including DualSense, may work partially, but are not officially supported or tested.

## Build for PS4

Install the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases), Clang and LLD, and the PS4 SDL2_ttf port with its FreeType dependencies. OpenOrbis supplies SDL2 and the standard packaging tools. For separate portlibs, see [PacBrew PS4 portlibs](https://github.com/PacBrew/ps4-openorbis-portlibs).

From the project root, configure the toolchain and build:

```sh
export OO_PS4_TOOLCHAIN=/absolute/path/to/OpenOrbis/PS4Toolchain
# Set this only when SDL2_ttf is installed outside the toolchain.
# export PS4_PORTLIBS=/absolute/path/to/ps4-portlibs
make -j4
```

The commands are:

| Command | Result |
| --- | --- |
| `make` | Builds the PS4 executable and installable package. |
| `make eboot` | Builds `dist/eboot.bin`. |
| `make pkg` | Builds the installable `.pkg`. |
| `make desktop` | Builds the desktop preview. |
| `make clean` | Removes generated build outputs. |

The PS4 portlibs prefix must contain `include/SDL2/SDL_ttf.h` or `include/SDL_ttf.h` and its libraries under `lib/`. If the port needs different static link flags, override `PS4_TTF_LIBS`. Other tool overrides are documented in [Build and package flow](ARCHITECTURE.md#build-and-package-flow).

### Ubuntu and Windows with WSL

The documented setup uses OpenOrbis v0.5.4 on Ubuntu under WSL 2. On Windows, run these commands inside Ubuntu.

Install host tools:

```sh
sudo apt install build-essential clang lld llvm cmake pkg-config curl
```

OpenOrbis v0.5.4 includes the SDL_ttf header but not `libSDL2_ttf` or `libfreetype`. Build those static libraries into a separate prefix. Put the prefix's FreeType headers before the toolchain's `include/`, which contains Sony's incompatible FreeType headers.

```sh
T=$OO_PS4_TOOLCHAIN; P=/opt/ps4-portlibs
CFLAGS="--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -isysroot $T -isystem $T/include"
# FreeType 2.10.4 (source tag VER-2-10-4), without optional compression/image libraries
cmake -S freetype -B freetype/b -DCMAKE_SYSTEM_NAME=Generic -DCMAKE_C_COMPILER=clang \
  -DCMAKE_C_FLAGS="$CFLAGS" -DCMAKE_AR=$(command -v llvm-ar) -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_PREFIX=$P \
  -DCMAKE_DISABLE_FIND_PACKAGE_ZLIB=ON -DCMAKE_DISABLE_FIND_PACKAGE_BZip2=ON -DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_HarfBuzz=ON -DCMAKE_DISABLE_FIND_PACKAGE_BrotliDec=ON
cmake --build freetype/b && cmake --install freetype/b
# SDL2_ttf 2.0.15 (source tag release-2.0.15), matching the bundled header
clang -isystem $P/include/freetype2 $CFLAGS -isystem $T/include/SDL2 -c SDL_ttf/SDL_ttf.c -o SDL_ttf.o
mkdir -p $P/include/SDL2 && llvm-ar rcs $P/lib/libSDL2_ttf.a SDL_ttf.o && cp SDL_ttf/SDL_ttf.h $P/include/SDL2/
```

`PkgTool.Core` uses .NET Core 3 and on recent Ubuntu versions may fail to load OpenSSL 1.0 or 1.1 because the system provides OpenSSL 3. If you see `No usable version of libssl was found`, place `libssl.so.1.1` and `libcrypto.so.1.1` from Ubuntu 20.04's `libssl1.1` package in a private directory, then point the build at it:

```sh
LD_LIBRARY_PATH=/opt/libssl1.1 make -j4 PS4_PORTLIBS=/opt/ps4-portlibs PS4_TTF_LIBS="-lSDL2_ttf -lfreetype"
```

Keep that legacy OpenSSL copy isolated from system libraries. On Apple Silicon, use publishing tools and a runtime compatible with the host architecture.

### Versioning

The app version is `VERSION` in [`sce_sys/metadata.mk`](sce_sys/metadata.mk). Use the PS4 format `XX.YY` (for example `01.01`), and use the same version for the git tag and release name (`v01.01`). Raise the version before preparing a release, then run `make`.

The package is written to `dist/` as `<CONTENT_ID>-v<VERSION>.pkg`. Keep `CONTENT_ID` and `TITLE_ID` unchanged; the console uses them to identify the app. Releases are full base packages. If the PS4 still shows the previous version after installation, delete the installed app and install the new package again.

### Install on PS4

Copy the generated `.pkg` to the console and install it with the PS4 Package Installer. The console must already be configured to run homebrew packages. `dist/eboot.bin` is the executable and is not the installable package.

## Desktop preview

Install desktop SDL2 2.0.18 or newer, SDL2_ttf, and `pkg-config`. From the project root:

```sh
make desktop
./build/ds4health
```

Desktop controls are **Left** / **Right** (or clicking a tab) to switch tabs, **Space** for lightbar and rumble, **C** to recenter the 3D view, **R** to restart the test, **Tab** to switch controllers, and **Esc** to quit.

### Use a USB controller from Windows in WSL 2

Windows detecting a controller does not automatically make it available to the Linux desktop build in WSL. Pass the USB device through with [usbipd-win](https://learn.microsoft.com/windows/wsl/connect-usb). While the controller is attached to WSL, Windows cannot use it.

Install usbipd-win from an elevated PowerShell:

```powershell
winget install --exact --id dorssel.usbipd-win
```

Keep the Ubuntu WSL distribution running, then list USB devices in PowerShell:

```powershell
usbipd list
```

Find the controller's `BUSID` (a DualShock 4 commonly identifies as Sony VID `054c`, PID `09cc`). Share it once from **Administrator PowerShell**, replacing `<BUSID>` with the value from the list:

```powershell
usbipd bind --busid <BUSID>
```

Attach it to WSL from regular PowerShell:

```powershell
usbipd attach --wsl --busid <BUSID>
```

Verify that WSL can see the device, then launch the desktop app from the project directory:

```sh
sudo apt install usbutils
lsusb
make desktop
ls /dev/input/js*
SDL_JOYSTICK_DEVICE=/dev/input/js0 SDL_JOYSTICK_HIDAPI=0 SDL_JOYSTICK_HIDAPI_PS4=0 ./build/ds4health
```

Use the joystick path shown by `ls /dev/input/js*` if it is not `js0`. In WSL, SDL may need this explicit Linux joystick device path even when the kernel has created `/dev/input/js0`. The HIDAPI variables make SDL use the Linux joystick device path for this setup. For multiple controllers, SDL accepts a comma-separated list such as `SDL_JOYSTICK_DEVICE=/dev/input/js0,/dev/input/js1`. If the device node is missing, check `usbipd list` for the `Attached` state and reconnect the USB cable. To return the controller to Windows, detach it from PowerShell:

This WSL fallback exposes the joystick controls. Motion tracking depends on SDL exposing both gyro and accelerometer sensors; DS4Health logs their availability when it opens the controller. If the log reports `gyro=0` or `accel=0`, that SDL backend cannot provide full motion tracking in this setup.

```powershell
usbipd detach --busid <BUSID>
```

Repeat `usbipd attach` after reconnecting the controller or restarting WSL. Bluetooth pairing with Windows alone does not forward the controller into WSL; this procedure is for a USB connection.

## Runtime logs and FTP

The PS4 build appends log entries to `/data/DS4Health/app.log`; desktop builds write `ds4health.log` in the working directory. Every line starts with the milliseconds since startup and is flushed immediately, so the last line shows what the app was doing before a crash, hang or forced close. The log records each startup and shutdown step, the first frames stage by stage, a heartbeat every second with frame rate and frame timing, frames slower than 400 ms, SDL events, termination signals, the PS4 system status (system menu overlay, background execution and system events), the return code of every PS4 pad call, buffered-read statistics, console details with the raw result and errno behind each value (the IP address only as present or absent), tab changes, shortcuts, every input-log line, check and verdict changes, and report saves. Values polled every frame are logged only when they change. When the log is larger than 4 MB at startup it moves to `DS4Health.old.log` (desktop: `ds4health.old.log`). Opening the Report tab writes `/data/DS4Health-report.txt` (desktop: `ds4health-report.txt` in the working directory).

To retrieve the PS4 log, enable the console's FTP server, connect from a computer using an FTP client, open `/data/DS4Health`, and download `app.log` (the report is `report.txt` in the same folder). FTP availability and connection details depend on the homebrew environment running on the console.

For a second-controller issue, sign in to the user assigned to that controller, launch the app, reproduce the issue, and include the log with the report. The PS4 backend selects controllers associated with signed-in user slots. The log records slot numbers, user IDs and whether a handle was opened or borrowed, plus the button, trigger, stick and touch events shown in the Live tab; it does not record account names or the IP address.

## Assets

Share Tech Mono is bundled as `assets/font.ttf`. If you replace the font, update its license notice in `assets/OFL.txt` before building the package. `assets/icon.bmp` is a 220 × 220 copy of `sce_sys/icon0.png` used on the About tab; regenerate it if the icon changes. `src/qr.h` holds the QR code for the project URL; regenerate it if the URL changes.
