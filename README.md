# DS4Health

DS4Health is a PlayStation 4 homebrew app for testing DualShock 4 controllers. Check stick drift, verify buttons and triggers, and test the touchpad, motion sensors, lightbar, and rumble from a single 1080p dashboard.

[Build for PS4](#build-for-ps4) · [Controller tests](#controller-tests) · [Desktop preview](#desktop-preview) · [Architecture](ARCHITECTURE.md)

## Screenshots

<!--
Save your screenshots under docs/screenshots/ and uncomment one line for each file you add.

![DS4Health dashboard with a connected controller](docs/screenshots/dashboard.png)
![Completed stick sweeps and live touchpad readings](docs/screenshots/sticks-and-touch.png)
-->

## Controller tests

| Input | Action |
| --- | --- |
| **Options + Triangle** | Capture the resting stick positions over 600 ms. Leave both sticks untouched. |
| **Options + Square** | Clear the stick sweep history. |
| **L1 + R1** | Cycle red, green, blue, and white and pulse both rumble motors for about 230 ms. |
| **Options + R1** | Select the next connected signed-in user slot. |

After capturing the resting center, rotate each stick slowly along its outer rim. The plots show the raw axis range and how closely each sweep follows a circle. To check touch and motion, place up to two fingers on the touchpad and tilt the controller. When an output command is accepted, check the lightbar and motors on the controller itself.

The **Authenticity clues** panel explains each badge. **Likely Original** requires a known Sony DS4 VID/PID and observed touch and motion. **Suspect / Third-Party** flags unexpected IDs, a nonstandard pad class, or repeated malformed touch data. **Limited Telemetry** covers sessions with insufficient evidence, including a standard PS4 controller whose IDs are unavailable. These are heuristics, and reported IDs can be copied.

On the stock PS4 backend, battery level, charging state, USB versus Bluetooth, VID/PID, and the Share and PS buttons display as `N/A (OS Restricted)` when a controller is connected. The desktop preview shows the values SDL exposes, including battery bars where supported. [OpenOrbis pad types](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/_types/pad.h) · [OpenOrbis SDL controller driver](https://github.com/OpenOrbis/SDL-PS4/blob/master/src/joystick/ps4/SDL_sysjoystick.c)

## Build for PS4

Install the OpenOrbis PS4 Toolchain, Clang and LLD, and the PS4 port of SDL2_ttf with its FreeType dependencies. OpenOrbis supplies SDL2 and the standard packaging tools. On Apple Silicon, use publishing tools and a runtime compatible with their architecture. [OpenOrbis releases](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases) · [PacBrew PS4 portlibs](https://github.com/PacBrew/ps4-openorbis-portlibs)

Run from the project root:

```sh
export OO_PS4_TOOLCHAIN=/absolute/path/to/OpenOrbis/PS4Toolchain
# Uncomment if the PS4 portlibs are installed separately.
# export PS4_PORTLIBS=/absolute/path/to/ps4-portlibs
make -j4
```

The build writes `eboot.bin` and `IV0000-BREW00437_00-DS4HEALTH0000000-v<VERSION>.pkg` (for example `-v01.00.pkg`) to `dist/`. Install the package through the Package Installer on a PS4 already configured to run homebrew packages.

| Command | Output |
| --- | --- |
| `make` | PS4 executable and installable package |
| `make eboot` | PS4 executable |
| `make pkg` | Installable package |
| `make clean` | Removes generated build outputs |

The portlibs prefix should contain `include/SDL2/SDL_ttf.h` or `include/SDL_ttf.h` and its PS4 libraries under `lib/`. If the port needs different static link flags, override `PS4_TTF_LIBS`. See the [build architecture](ARCHITECTURE.md#build-and-package-flow) for the available tool and module overrides.

### Recent Ubuntu or Windows with WSL

This setup is tested with OpenOrbis v0.5.4 (`toolchain-llvm-18.tar.gz`) on Ubuntu 26.04 under WSL 2. On Windows, run each command inside the Ubuntu shell.

Install the host tools:

```sh
sudo apt install build-essential clang lld llvm cmake pkg-config curl
```

OpenOrbis v0.5.4 ships only the `SDL_ttf.h` header. It does not include `libSDL2_ttf` or `libfreetype`. Build both as static libraries into a separate prefix. Put the prefix's FreeType headers ahead of the toolchain's `include/`, because the toolchain bundles Sony's incompatible FreeType headers.

```sh
T=$OO_PS4_TOOLCHAIN; P=/opt/ps4-portlibs
CFLAGS="--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -isysroot $T -isystem $T/include"
# FreeType 2.10.4 (source tag VER-2-10-4), without zlib, bzip2, png, harfbuzz, or brotli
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

`PkgTool.Core` runs on .NET Core 3, which loads only OpenSSL 1.0 or 1.1. Ubuntu 22.04 and later ship OpenSSL 3, which causes `pkg_build` to abort with `No usable version of libssl was found`. To fix this, extract `libssl.so.1.1` and `libcrypto.so.1.1` from Ubuntu 20.04's `libssl1.1` package into a private directory. Point the build at that directory, and leave the system-wide OpenSSL as it is. OpenSSL 1.1 no longer receives security updates.

```sh
LD_LIBRARY_PATH=/opt/libssl1.1 make -j4 PS4_PORTLIBS=/opt/ps4-portlibs PS4_TTF_LIBS="-lSDL2_ttf -lfreetype"
```

Lato is bundled as `assets/font.ttf`. To change the typeface, replace that file with your `.ttf` and update the accompanying license notice before running `make pkg`.

## Desktop preview

Install desktop SDL2 2.0.18 or newer, SDL2_ttf, and pkg-config. Run from the project root so the app can find the bundled font:

```sh
make desktop
./build/ds4health
```

Use **Space** for the lightbar and rumble test, **C** to capture the stick centers, **R** to clear the sweep, **Tab** to switch controllers, and **Esc** to quit.

### Runtime log

The PS4 build appends startup, shutdown, SDL errors, controller connection/slot changes, and output-test results to `/data/DS4Health.log`. Each entry is flushed immediately so the last events usually remain available after a crash. With the console's FTP server enabled, connect from a computer and download `DS4Health.log` from `/data`. Desktop builds write the same log beside the executable as `ds4health.log`.

The PS4 backend selects controllers associated with signed-in user slots. To diagnose a second controller, sign in the user assigned to that controller, launch DS4Health, then retrieve the log after reproducing the issue. The log records slot numbers and handle ownership, not account names or controller input samples.

## License

DS4Health is released under the [MIT License](LICENSE). The bundled Lato font is distributed under the [SIL Open Font License 1.1](assets/OFL.txt).
