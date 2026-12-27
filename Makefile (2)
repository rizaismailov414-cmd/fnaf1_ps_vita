.SUFFIXES:

# FNaF 1 PS3 — PSL1GHT build configuration.
# This is a PS3 build target, not a Vita build target.

ifndef PS3DEV
$(error PS3DEV is not set. GitHub Actions configures it automatically.)
endif
ifndef PSL1GHT
$(error PSL1GHT is not set. Set it to the PS3DEV SDK directory.)
endif

TITLE       := Five Nights at Freddy's 1
APPID       := FNAF10001
CONTENTID   := UP0001-$(APPID)_00-0000000000000000
TARGET      := fnaf1_ps3
BUILD       := build/ps3
ICON0       := $(CURDIR)/assets/icon0.png
SFOXML      ?= $(PS3DEV)/bin/sfo.xml
PKGFILES    := $(CURDIR)/package

include $(PSL1GHT)/ppu_rules

PPU_CC      := $(PS3DEV)/ppu/bin/ppu-gcc
PPU_CFLAGS  := -O2 -Wall -Wextra -mcpu=cell -D__PS3__ -D__PSL1GHT__
PPU_CFLAGS  += -I$(CURDIR)/include -I$(CURDIR)/src -I$(CURDIR)/src/ps3
PPU_CFLAGS  += -I$(CURDIR)/build -I$(PSL1GHT)/ppu/include
PPU_CFLAGS  += -I$(PS3DEV)/portlibs/ppu/include
PPU_LDFLAGS := -mcpu=cell -L$(PS3DEV)/portlibs/ppu/lib
PPU_LIBS    := -lrsx -lgcm_sys -laudio -lsysutil -lsysmodule -lio -lrt -llv2 -lvorbisfile -lvorbis -logg -lz -lm

# Platform-neutral game code from the Vita port.
# Vita-only frontends/renderers/audio files are intentionally NOT compiled.
CORE_SOURCES := \
	src/game.c \
	src/game_events.c \
	src/game_view.c \
	src/scene_engine.c \
	src/camera_map.c \
	src/caption_index.c \
	src/data_files.c \
	src/audio_cache.c \
	src/audio_mix.c \
	src/perspective_mesh.c \
	src/raster.c \
	src/scare_animation.c \
	src/touch_input.c \
	src/android_menu.c

# These files must be implemented for PS3. They are not part of the Vita source.
PS3_SOURCES := \
	src/ps3/ps3_main.c \
	src/ps3/platform_ps3.c \
	src/ps3/gpu_renderer_ps3.c \
	src/ps3/game_audio_ps3.c \
	src/ps3/asset_stream_ps3.c

SOURCES := $(CORE_SOURCES) $(PS3_SOURCES)
OBJECTS := $(patsubst %.c,$(BUILD)/%.o,$(SOURCES))

.PHONY: all pkg clean check-ps3 check-assets stage-assets

all: check-ps3 check-assets $(TARGET).elf

# Stage the user's locally prepared game data into the package tree.
# These files are not included in this repository or CI configuration.
stage-assets: check-assets
	rm -rf package/USRDIR/data/fnaf1
	mkdir -p package/USRDIR/data/fnaf1
	cp -a prepared/fnaf1/. package/USRDIR/data/fnaf1/

# PSL1GHT's standard packaging rules turn the ELF into SELF and PKG.
pkg: check-ps3 stage-assets $(TARGET).pkg

check-ps3:
	@missing=0; \
	for f in $(PS3_SOURCES); do \
		if [ ! -f "$$f" ]; then echo "MISSING PS3 PORT FILE: $$f"; missing=1; fi; \
	done; \
	if [ $$missing -ne 0 ]; then \
		echo ""; \
		echo "The supplied repository is a PS Vita port. The PS3 platform layer has not been written yet."; \
		echo "Add the missing PS3 files before expecting a working PS3 ELF/PKG."; \
		exit 2; \
	fi

check-assets:
	@test -f build/generated_game_rules.h || (echo "Missing generated game headers. Run prepare_assets.py with your own Android 2.0.7 APK first."; exit 2)
	@test -f build/generated_scene_data.h || (echo "Missing generated scene data. Run prepare_assets.py first."; exit 2)
	@test -d prepared/fnaf1 || (echo "Missing prepared/fnaf1 game data. Prepare your own local game data first."; exit 2)
	@test -f "$(ICON0)" || (echo "Missing assets/icon0.png"; exit 2)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(PPU_CC) $(PPU_CFLAGS) -MMD -MP -c $< -o $@

$(TARGET).elf: $(OBJECTS)
	$(PPU_CC) $(PPU_LDFLAGS) -o $@ $(OBJECTS) $(PPU_LIBS)

# Include generated dependency files.
-include $(OBJECTS:.o=.d)

clean:
	rm -rf build/ps3 $(TARGET).elf $(TARGET).self $(TARGET).pkg $(TARGET).gnpdrm.pkg
