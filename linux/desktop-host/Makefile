# Arctian OS masaüstü kabuğu — Linux host portu (A2)
#
# Kullanım:
#   make                → build/host/arctian-desktop üretir
#   make shot           → ekran görüntüsü kanıtı (headless)
#   make run            → pencereyle çalıştır
#
# SDL2 gerekir: sudo apt install libsdl2-dev

ROOT      := $(abspath $(CURDIR)/../..)
BUILD     := $(ROOT)/build/host
XDGP      := $(shell pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null || echo /usr/share/wayland-protocols)
GEN       := $(BUILD)/gen
XDG_H     := $(GEN)/xdg-shell-server-protocol.h
XDG_C     := $(GEN)/xdg-shell-protocol.c
XDG_C_O   := $(BUILD)/host/xdg-shell-protocol.o
BIN       := $(BUILD)/arctian-desktop

.DEFAULT_GOAL := all

CC        ?= gcc
INC := -I$(ROOT)/include/arctian -I$(ROOT)/main_kernel -I$(ROOT)/kernel_plus/drivers \
       -I$(ROOT)/kernel_plus/net -I$(ROOT)/kernel_plus/tls -I$(ROOT)/kernel_plus/posix \
       -I$(ROOT)/kernel_plus/system -I$(ROOT)/desktop -I$(ROOT)/desktop/port \
       -I$(ROOT)/desktop/theme -I$(ROOT)/install -I$(ROOT)/lib -I$(ROOT)/third_party \
       -I$(ROOT)/third_party/lvgl -I$(ROOT)/third_party/mbedtls/include \
       -DLV_CONF_INCLUDE_SIMPLE -DARCTIAN_VERSION_STR=\"1.4.1\" -DARCTIAN_AUTOUSER -DARCTIAN_HOSTED -DARCTIAN_DEBUG_BOOT

DRM_CFLAGS:= $(shell pkg-config --cflags libdrm 2>/dev/null || echo -I/usr/include/libdrm)
CFLAGS    := $(DRM_CFLAGS) -I$(GEN) -std=gnu11 -O2 -g -Wall -D_GNU_SOURCE -Wno-deprecated-declarations -MMD -MP $(INC)
LDLIBS    := -lSDL2 -ldrm -lwayland-server -lwayland-client -lxkbcommon -lpthread -lm

DESKTOP_C := $(wildcard $(ROOT)/desktop/*.c) $(ROOT)/desktop/port/lv_port.c \
             $(ROOT)/desktop/theme/adl_wolf.c $(ROOT)/lib/png.c $(ROOT)/lib/svg.c
LVGL_C := $(shell find $(ROOT)/third_party/lvgl/src -name '*.c' \
           ! -path '*/osal/lv_linux.c' ! -path '*/osal/lv_pthread.c' ! -path '*/osal/lv_windows.c' ! -path '*/osal/lv_sdl2.c' ! -path '*/osal/lv_freertos.c' ! -path '*/osal/lv_rtthread.c' ! -path '*/osal/lv_cmsis_rtos2.c' ! -path '*/osal/lv_mqx.c' ! -path '*/drivers/*' \
           ! -path '*/draw/nanovg/*' ! -path '*/draw/vg_lite/*' \
           ! -path '*/draw/nema_gfx/*' ! -path '*/draw/opengles/*' \
           ! -path '*/draw/sdl/*' ! -path '*/draw/dma2d/*' \
           ! -path '*/draw/ren/renasm/*' ! -path '*/draw/ren/renvg/*' \
           ! -path '*/libs/thorvg/*' ! -path '*/libs/nanovg/*' \
           ! -path '*/libs/freetype/*' ! -path '*/libs/qrcode/*' \
           ! -path '*/libs/rlottie/*' ! -path '*/libs/fsdrv/*' \
           ! -path '*/libs/bmp/*' ! -path '*/libs/gif/*' \
           ! -path '*/libs/png/*' ! -path '*/libs/jpeg/*' \
           ! -path '*/libs/tjpgd/*' ! -path '*/libs/uri/*' \
           ! -path '*/libs/lodepng/*' ! -path '*/libs/libpng/*' \
          )
APPS      := $(notdir $(wildcard $(ROOT)/desktop/apps/*))
APP_OBJS  := $(addprefix $(BUILD)/apps/,$(addsuffix .o,$(APPS)))
ASSETS    := font_ttf font_arimo font_anton font_abril font_plex \
             $(addprefix font_reader_,400 500 600 700 notice) \
             font_plex_sb font_manrope_thin font_manrope_sb font_manrope_bold \
             wallpaper_png logo_png
ASSET_OBJS:= $(addprefix $(BUILD)/assets/,$(addsuffix .o,$(ASSETS)))
HOST_C    := $(filter-out wltoy.c,$(filter-out gen/%,$(wildcard *.c)))

$(XDG_H): $(XDGP)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(GEN)
	wayland-scanner server-header $< $@

$(XDG_C): $(XDGP)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(GEN)
	wayland-scanner private-code $< $@

$(GEN)/xdg-shell-client-protocol.h: $(XDGP)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(GEN)
	wayland-scanner client-header $< $@

$(BUILD)/wltoy: wltoy.c $(GEN)/xdg-shell-client-protocol.h $(XDG_C)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(GEN) -o $@ $< $(XDG_C) -lwayland-client

$(XDG_C_O): $(XDG_C)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-deprecated-declarations -c -o $@ $<
HOST_OBJS := $(patsubst %.c,$(BUILD)/host/%.o,$(HOST_C))

REGISTRY  := $(BUILD)/desktop/apps_registry.c
REGISTRY_O:= $(BUILD)/desktop/apps_registry.o

ALL_OBJS  := $(XDG_C_O) $(HOST_OBJS) $(patsubst $(ROOT)/%.c,$(BUILD)/%.o,$(DESKTOP_C)) \
             $(patsubst $(ROOT)/third_party/lvgl/src/%.c,$(BUILD)/lvgl/%.o,$(LVGL_C)) \
             $(APP_OBJS) $(ASSET_OBJS) $(REGISTRY_O)

DEPS      := $(ALL_OBJS:.o=.d)

.PHONY: all run shot clean
all: $(BIN) wltoy

$(BIN): $(XDG_H) $(ALL_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wl,--wrap=lv_obj_send_event -o $@ $^ $(LDLIBS)
	@echo "Üretildi: $@"

$(BUILD)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/host/%.o: $(CURDIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/lvgl/%.o: $(ROOT)/third_party/lvgl/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -O2 -c -o $@ $<

$(BUILD)/apps/%.o: $(ROOT)/desktop/apps/%/main.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Dapp_entry=app_$*_entry -c -o $@ $<

$(REGISTRY): $(wildcard $(ROOT)/desktop/apps/*/app.json) $(ROOT)/tools/gen_apps.py
	@mkdir -p $(dir $@)
	ARCTIAN_OBJ=$(BUILD) python3 $(ROOT)/tools/gen_apps.py

$(REGISTRY_O): $(REGISTRY)
	$(CC) $(CFLAGS) -c -o $@ $<

# Gömülü varlıklar (bin2c)
define ASSET_RULE
$(BUILD)/assets/$(1).c: $(ROOT)/$(2) $(ROOT)/tools/bin2c.py
	@mkdir -p $$(@D)
	python3 $(ROOT)/tools/bin2c.py $$< $$@ $(1)

$(BUILD)/assets/$(1).o: $(BUILD)/assets/$(1).c
	$$(CC) $$(CFLAGS) -c -o $$@ $$<
endef

$(eval $(call ASSET_RULE,font_ttf,design/font/Inter.ttf))
$(eval $(call ASSET_RULE,font_arimo,design/font/ArimoBold.ttf))
$(eval $(call ASSET_RULE,font_anton,design/font/Anton-Regular.ttf))
$(eval $(call ASSET_RULE,font_abril,design/font/AbrilFatface-Regular.ttf))
$(foreach w,400 500 600 700,$(eval $(call ASSET_RULE,font_reader_$(w),design/font/newsreader/$(w).ttf)))
$(eval $(call ASSET_RULE,font_reader_notice,design/font/newsreader/OFL.txt))
$(eval $(call ASSET_RULE,font_plex,design/font/IBMPlexSans-Regular.ttf))
$(eval $(call ASSET_RULE,font_plex_sb,design/font/IBMPlexSans-SemiBold.ttf))
$(eval $(call ASSET_RULE,font_manrope_thin,design/font/Manrope-Thin.ttf))
$(eval $(call ASSET_RULE,font_manrope_sb,design/font/Manrope-SemiBold.ttf))
$(eval $(call ASSET_RULE,font_manrope_bold,design/font/Manrope-Bold.ttf))
$(eval $(call ASSET_RULE,wallpaper_png,design/wallpaper/back.png))
$(eval $(call ASSET_RULE,logo_png,design/logo/logo.png))

run: $(BIN)
	$(BIN)

shot: $(BIN)
	mkdir -p $(BUILD)/shots
	$(BIN) --headless --frames 400 --shot $(BUILD)/shots/desktop.bmp --shot-after 300

wltoy: $(BUILD)/wltoy
	@echo "Üretildi: $(BUILD)/wltoy"

clean:
	rm -rf $(BUILD)

-include $(DEPS)
