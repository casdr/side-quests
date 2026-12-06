# PS4 Home Assistant dashboard.
#   ./build.sh          the PS4 package, in the OpenOrbis Docker image
#   make mac            a Mac build of the same code, for trying it out
#   make icon           sce_sys/icon0.png, drawn by the Mac build

TITLE       := Home Assistant
VERSION     := 1.06
TITLE_ID    := HASS00001
CONTENT_ID  := IV0000-HASS00001_00-HADASHBOARD00000

SOURCES     := source/main.c source/gfx.c source/net.c source/embed.c source/dash.c \
               source/ws.c source/image.c source/mjpeg.c \
               source/config.c source/ha.c source/yaml.c
PS4_SOURCES := $(SOURCES) source/platform_ps4.c
MAC_SOURCES := $(SOURCES) source/platform_sdl.c
HEADERS     := $(wildcard source/*.h)

# The built-in fallback config: config.ini when there is one.
CONFIG_INI  := $(if $(wildcard config.ini),config.ini,config.example.ini)

WARN        := -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
               -Wno-missing-field-initializers
INCLUDES    := -Isource
EMBED       := -DCONFIG_INI=$(CONFIG_INI) -DDASHBOARD_YAML=dashboard.yaml

# ---- PS4 ------------------------------------------------------------------

TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
BUILD       := build/ps4
OBJS        := $(patsubst %.c,$(BUILD)/%.o,$(notdir $(PS4_SOURCES)))
ASSETS      := $(wildcard assets/fonts/*)
LIBMODULES  := sce_module/libc.prx sce_module/libSceFios2.prx
PS4_LIBS    := -lc -lkernel -lc++ -lSceUserService -lSceVideoOut -lScePad \
               -lSceSysmodule -lSceSystemService -lSceNet -lSceFreeType

PS4_CFLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -DPS4 \
               -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include $(WARN) $(INCLUDES)
PS4_LDFLAGS := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr \
               -L$(TOOLCHAIN)/lib $(PS4_LIBS) $(TOOLCHAIN)/lib/crt1.o

vpath %.c source

.PHONY: all mac icon clean

all: $(CONTENT_ID).pkg

$(CONTENT_ID).pkg: pkg.gp4
	PkgTool.Core pkg_build $< .

pkg.gp4: eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png $(LIBMODULES) $(ASSETS)
	create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

# The runtime modules and the about file every OpenOrbis package carries.
sce_module/%.prx: $(TOOLCHAIN)/samples/SDL2/sce_module/%.prx
	@mkdir -p $(dir $@)
	cp $< $@

sce_sys/about/right.sprx: $(TOOLCHAIN)/samples/SDL2/sce_sys/about/right.sprx
	@mkdir -p $(dir $@)
	cp $< $@

sce_sys/param.sfo: Makefile
	@mkdir -p $(dir $@)
	PkgTool.Core sfo_new $@
	PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS)
	ld.lld $(OBJS) -o $(BUILD)/ha-dashboard.elf $(PS4_LDFLAGS)
	create-fself -in=$(BUILD)/ha-dashboard.elf -out=$(BUILD)/ha-dashboard.oelf \
		--eboot "eboot.bin" --paid 0x3800000000000011

$(BUILD)/embed.o: source/embed.c $(CONFIG_INI) dashboard.yaml
	@mkdir -p $(BUILD)
	clang $(PS4_CFLAGS) $(EMBED) -c -o $@ $<

$(BUILD)/%.o: %.c $(HEADERS)
	@mkdir -p $(BUILD)
	clang $(PS4_CFLAGS) -c -o $@ $<

# ---- Mac ------------------------------------------------------------------

MAC_CFLAGS   = -O2 -g $(WARN) $(INCLUDES) $(shell pkg-config --cflags sdl2 freetype2)
MAC_LIBS     = $(shell pkg-config --libs sdl2 freetype2) -lpthread

mac: build/mac/ha-dashboard

build/mac/ha-dashboard: $(MAC_SOURCES) $(HEADERS) $(CONFIG_INI) dashboard.yaml
	@mkdir -p build/mac
	cc $(MAC_CFLAGS) $(EMBED) -o $@ $(MAC_SOURCES) $(MAC_LIBS)

icon: build/mac/ha-dashboard
	@mkdir -p sce_sys
	build/mac/ha-dashboard --icon build/mac/icon0.bmp
	sips -s format png build/mac/icon0.bmp --out sce_sys/icon0.png >/dev/null

clean:
	rm -rf build eboot.bin pkg.gp4 sce_sys/param.sfo sce_sys/about sce_module $(CONTENT_ID).pkg
