.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

include sce_sys/metadata.mk

# Versioning and releases
# - The PS4 reads the app version from VERSION in sce_sys/metadata.mk, which is written to
#   param.sfo as APP_VER and VERSION. The format must be XX.YY (01.00, 01.01, 01.10).
#   Semantic versions such as 1.0.0 are not accepted. Use the same XX.YY number for git
#   tags and GitHub releases, for example v01.01.
# - CONTENT_ID is stored inside the package and stays the same for every version.
#   Never change CONTENT_ID or TITLE_ID. The console uses them to identify the app.
# - To release, raise VERSION and run make. The package is written to dist/ as
#   <CONTENT_ID>-v<VERSION>.pkg (for example ...DS4HEALTH0000000-v01.01.pkg). Upload it as is.
# - Each release ships as a new base package (CATEGORY gd), not a patch package (gp).
#   If the console still shows the old version after installing, delete the app from the
#   home screen and install the package again.

BUILD := build
STAGE := $(BUILD)/package
DIST := dist
EBOOT := $(DIST)/eboot.bin
SOURCES := src/main.cpp src/pad.cpp src/controller3d.cpp src/ui.cpp src/health.cpp src/sysinfo.cpp \
	src/report.cpp src/inputlog.cpp src/views.cpp
HEADERS := $(wildcard src/*.h)
OBJECTS := $(patsubst src/%.cpp,$(BUILD)/ps4/%.o,$(SOURCES))
PACKAGE := $(DIST)/$(CONTENT_ID)-v$(VERSION).pkg

TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
HOST_OS := $(shell uname -s)
ifeq ($(HOST_OS),Darwin)
PS4_BIN ?= $(TOOLCHAIN)/bin/macos
BREW_PREFIX ?= $(shell brew --prefix 2>/dev/null)
PS4_CXX ?= $(if $(wildcard $(BREW_PREFIX)/opt/llvm/bin/clang++),$(BREW_PREFIX)/opt/llvm/bin/clang++,clang++)
PS4_LD ?= $(if $(wildcard $(BREW_PREFIX)/opt/lld/bin/ld.lld),$(BREW_PREFIX)/opt/lld/bin/ld.lld,ld.lld)
else
PS4_BIN ?= $(TOOLCHAIN)/bin/linux
PS4_CXX ?= clang++
PS4_LD ?= ld.lld
endif

CREATE_FSELF ?= $(shell if test -x "$(PS4_BIN)/create-fself"; then printf '%s' "$(PS4_BIN)/create-fself"; else printf '%s' "$(PS4_BIN)/create-fself-macos"; fi)
CREATE_GP4 ?= $(PS4_BIN)/create-gp4
PKG_TOOL ?= $(PS4_BIN)/PkgTool.Core
# PkgTool.Core aborts on hosts whose ICU version its .NET runtime does not recognize.
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT ?= 1
PS4_PORTLIBS ?= $(TOOLCHAIN)
PS4_TTF_LIBS ?= -lSDL2_ttf -lfreetype -lpng -lbz2 -lz
SAMPLE := $(TOOLCHAIN)/samples/SDL2
RIGHT_SPRX ?= $(SAMPLE)/sce_sys/about/right.sprx
MODULE_DIR ?= $(SAMPLE)/sce_module
COMMON_CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -DDS4_VERSION='"$(VERSION)"' -DDS4_TITLE_ID='"$(TITLE_ID)"'
PS4_CXXFLAGS := $(COMMON_CXXFLAGS) --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -DDS4_PS4 -D_GNU_SOURCE \
	-isysroot "$(TOOLCHAIN)" -isystem "$(TOOLCHAIN)/include/c++/v1" \
	-isystem "$(PS4_PORTLIBS)/include" -isystem "$(PS4_PORTLIBS)/include/SDL2" \
	-isystem "$(TOOLCHAIN)/include" -isystem "$(TOOLCHAIN)/include/SDL2"
PS4_LIBS := $(PS4_TTF_LIBS) -lSDL2 -lc++ -lSceUserService -lSceVideoOut \
	-lSceAudioOut -lScePad -lSceNet -lSceNetCtl -lSceSystemService -lSceSysmodule -lm -lc -lkernel
MODEL_FILES := $(wildcard assets/dualshock4/*.obj) $(wildcard assets/dualshock4/*.bmp) assets/dualshock4/info.txt assets/dualshock4/ATTRIBUTION.txt
PKG_FILES := eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/about/right.sprx \
	sce_module/libc.prx sce_module/libSceFios2.prx assets/font.ttf assets/OFL.txt assets/icon.bmp $(MODEL_FILES)

.PHONY: all eboot pkg desktop clean check-ps4 check-pkg check-desktop
all: $(EBOOT) $(PACKAGE)
eboot: $(EBOOT)
pkg: $(PACKAGE)

check-ps4:
	@test -n "$(TOOLCHAIN)" && test -f "$(TOOLCHAIN)/link.x" || { \
		printf '%s\n' 'Set OO_PS4_TOOLCHAIN to the OpenOrbis SDK directory containing link.x.' >&2; exit 1; }
	@command -v "$(PS4_CXX)" >/dev/null && command -v "$(PS4_LD)" >/dev/null || { \
		printf '%s\n' 'Install LLVM clang++ and lld, or set PS4_CXX and PS4_LD.' >&2; exit 1; }
	@test -x "$(CREATE_FSELF)" || { printf 'Missing create-fself at %s\n' "$(CREATE_FSELF)" >&2; exit 1; }
	@test -f "$(PS4_PORTLIBS)/include/SDL2/SDL_ttf.h" || test -f "$(PS4_PORTLIBS)/include/SDL_ttf.h" || { \
		printf 'Install the PS4 SDL2_ttf port and set PS4_PORTLIBS to its prefix. Current prefix %s\n' "$(PS4_PORTLIBS)" >&2; exit 1; }

check-pkg: check-ps4
	@test -x "$(PKG_TOOL)" && test -x "$(CREATE_GP4)" || { \
		printf '%s\n' 'Install the OpenOrbis PkgTool.Core and create-gp4 tools, or set PKG_TOOL and CREATE_GP4.' >&2; exit 1; }
	@test -f "$(RIGHT_SPRX)" && test -f "$(MODULE_DIR)/libc.prx" && test -f "$(MODULE_DIR)/libSceFios2.prx" || { \
		printf '%s\n' 'Missing the OpenOrbis sample right.sprx or sce_module files. Set RIGHT_SPRX and MODULE_DIR.' >&2; exit 1; }

$(BUILD)/ps4/%.o: src/%.cpp Makefile sce_sys/metadata.mk | check-ps4
	@mkdir -p "$(@D)"
	"$(PS4_CXX)" $(PS4_CXXFLAGS) -MMD -MP -c "$<" -o "$@"

-include $(OBJECTS:.o=.d)

$(EBOOT): $(OBJECTS) | check-ps4
	@mkdir -p "$(@D)"
	"$(PS4_LD)" -m elf_x86_64 -pie --script "$(TOOLCHAIN)/link.x" --eh-frame-hdr \
		-L"$(PS4_PORTLIBS)/lib" -L"$(TOOLCHAIN)/lib" -o "$(BUILD)/ps4/DS4Health.elf" \
		$(OBJECTS) "$(TOOLCHAIN)/lib/crt1.o" $(PS4_LIBS)
	"$(CREATE_FSELF)" -in="$(BUILD)/ps4/DS4Health.elf" -out="$(BUILD)/ps4/DS4Health.oelf" --eboot "$@" --paid 0x3800000000000011

$(STAGE)/sce_sys/param.sfo: sce_sys/metadata.mk Makefile | check-pkg
	@mkdir -p "$(@D)"
	@rm -f "$@"
	"$(PKG_TOOL)" sfo_new "$@"
	"$(PKG_TOOL)" sfo_setentry "$@" APP_TYPE --type Integer --maxsize 4 --value 1
	"$(PKG_TOOL)" sfo_setentry "$@" APP_VER --type Utf8 --maxsize 8 --value "$(VERSION)"
	"$(PKG_TOOL)" sfo_setentry "$@" ATTRIBUTE --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" CATEGORY --type Utf8 --maxsize 4 --value gd
	"$(PKG_TOOL)" sfo_setentry "$@" CONTENT_ID --type Utf8 --maxsize 48 --value "$(CONTENT_ID)"
	"$(PKG_TOOL)" sfo_setentry "$@" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" SYSTEM_VER --type Integer --maxsize 4 --value 0
	"$(PKG_TOOL)" sfo_setentry "$@" TITLE --type Utf8 --maxsize 128 --value "$(TITLE)"
	"$(PKG_TOOL)" sfo_setentry "$@" TITLE_ID --type Utf8 --maxsize 12 --value "$(TITLE_ID)"
	"$(PKG_TOOL)" sfo_setentry "$@" VERSION --type Utf8 --maxsize 8 --value "$(VERSION)"

$(PACKAGE): $(EBOOT) $(STAGE)/sce_sys/param.sfo sce_sys/icon0.png assets/font.ttf assets/OFL.txt assets/icon.bmp $(MODEL_FILES) | check-pkg
	@mkdir -p "$(STAGE)/sce_sys/about" "$(STAGE)/sce_module" "$(STAGE)/assets/dualshock4"
	cp "$(EBOOT)" "$(STAGE)/eboot.bin"
	cp sce_sys/icon0.png "$(STAGE)/sce_sys/icon0.png"
	cp assets/font.ttf assets/OFL.txt assets/icon.bmp "$(STAGE)/assets/"
	cp $(MODEL_FILES) "$(STAGE)/assets/dualshock4/"
	cp "$(RIGHT_SPRX)" "$(STAGE)/sce_sys/about/right.sprx"
	cp "$(MODULE_DIR)/libc.prx" "$(MODULE_DIR)/libSceFios2.prx" "$(STAGE)/sce_module/"
	cd "$(STAGE)" && "$(CREATE_GP4)" -out DS4Health.gp4 --content-id="$(CONTENT_ID)" --files "$(PKG_FILES)"
	@awk '/<dir targ_name="misc" \/>/ { print; print "\t\t\t<dir targ_name=\"dualshock4\" />"; next } { print }' \
		"$(STAGE)/DS4Health.gp4" > "$(STAGE)/DS4Health.gp4.tmp"
	@mv "$(STAGE)/DS4Health.gp4.tmp" "$(STAGE)/DS4Health.gp4"
	rm -f "$(STAGE)/$(CONTENT_ID).pkg"
	"$(PKG_TOOL)" pkg_build "$(STAGE)/DS4Health.gp4" "$(STAGE)"
	@mkdir -p "$(@D)"
	mv "$(STAGE)/$(CONTENT_ID).pkg" "$@"

check-desktop:
	@pkg-config --exists 'sdl2 >= 2.0.18' SDL2_ttf || { \
		printf '%s\n' 'Install desktop SDL2 (2.0.18 or newer), SDL2_ttf, and pkg-config.' >&2; exit 1; }

desktop: $(BUILD)/ds4health
$(BUILD)/ds4health: $(SOURCES) $(HEADERS) sce_sys/metadata.mk Makefile | check-desktop
	@mkdir -p "$(@D)"
	$(CXX) $(COMMON_CXXFLAGS) $$(pkg-config --cflags sdl2 SDL2_ttf) $(SOURCES) \
		-o "$@" $$(pkg-config --libs sdl2 SDL2_ttf)

clean:
	rm -rf "$(BUILD)"
	rm -f "$(EBOOT)" "$(DIST)/$(CONTENT_ID)"*.pkg
