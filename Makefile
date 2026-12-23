SHELL := /bin/sh
VITASDK ?= /usr/local/vitasdk
VCC := $(VITASDK)/bin/arm-vita-eabi-gcc
VTOOLS := $(VITASDK)/bin
NAME := LVPortLab
CFLAGS := -std=c99 -O2 -Wall -Wextra -Werror -Isrc
# VitaSDK linker-native reserved headroom for vita-elf-create SCE metadata.
# VitaSDK requires emit-relocs: loader places RX/RW at independent runtime addresses.
VITA_LDFLAGS ?= -Wl,-q -Wl,--defsym,__sce_headroom=0x1000
CORE := src/language_picker.c src/subtitle.c src/startup_probe.c src/archive.c src/about.c src/menu_art.c src/title.c src/title_draw.c src/site.c src/site_nav.c src/site_session.c src/special.c src/credits.c src/end_dialog.c src/idle.c src/media_view.c src/voice_name.c src/sskn.c src/gate.c src/hub.c src/hub_gpu_mask.c src/motion.c src/app.c src/pad_map.c src/engine.c src/render.c src/touch.c src/clip.c src/lz4_frame.c src/sound.c
HDR := $(wildcard src/*.h src/vendor/*.h)
GPU_CORE := vendor/libvita2d/source/vita2d.c vendor/libvita2d/source/vita2d_texture.c vendor/libvita2d/source/vita2d_draw.c vendor/libvita2d/source/utils.c
GPU_OBJS := $(patsubst vendor/libvita2d/source/%.c,build/gpu_%.o,$(GPU_CORE))
GPU_SHADERS := $(wildcard vendor/libvita2d/shader/compiled/*_gxp.o)
STUBS := -lSceTouch_stub -lSceCtrl_stub -lSceDisplay_stub -lSceSysmem_stub -lSceIofilemgr_stub -lSceProcessmgr_stub -lSceAudio_stub -lScePower_stub -lSceKernelThreadMgr_stub -lSceGxm_stub -lSceSysmodule_stub -lSceCommonDialog_stub -lSceAppMgr_stub
.PHONY: all host test vita
all: vita
build:
	mkdir -p build
build/gpu_%.o: vendor/libvita2d/source/%.c Makefile | build
	$(VCC) -std=gnu99 -O3 -Wall -Ivendor/libvita2d/include -c $< -o $@
build/$(NAME).elf: $(CORE) src/vita_main.c src/vita_touch.c src/gpu_backend.c $(GPU_OBJS) $(GPU_SHADERS) $(HDR) Makefile | build
	$(VCC) $(CFLAGS) -Ivendor/libvita2d/include $(VITA_LDFLAGS) $(CORE) src/vita_main.c src/vita_touch.c src/gpu_backend.c $(GPU_OBJS) $(GPU_SHADERS) -o $@ $(STUBS) -lm
build/eboot.bin: build/$(NAME).elf tests/verify_vita_relocations.py
	$(VTOOLS)/vita-elf-create $< build/main.velf
	python3 tests/verify_vita_relocations.py $< build/main.velf
	$(VTOOLS)/vita-make-fself -s build/main.velf $@
build/param.sfo: Makefile | build
	$(VTOOLS)/vita-mksfoex -s TITLE_ID=LVLAB0030 -s APP_VER=00.45 "Vita Port Lab - QA" $@
data/content.tsv: tools/import_content.py $(wildcard tools/demo/*.json tools/demo/*.vtt)
	python3 -c "import sys;sys.path.insert(0,'tools');from import_content import compile_manifest;from pathlib import Path as P;P('$@').write_bytes(compile_manifest(P('tools/demo/manifest.json'))) "
build/$(NAME).vpk: build/eboot.bin build/param.sfo data/content.tsv $(wildcard data/audio/*.wav data/video/*.lvc packaging/sce_sys/*.png packaging/sce_sys/livearea/contents/*)
	$(VTOOLS)/vita-pack-vpk -s build/param.sfo -b build/eboot.bin -a FONT-LICENSE.txt=FONT-LICENSE.txt -a vendor/libvita2d/LICENSE=LIBVITA2D-LICENSE.txt -a vendor/LICENSE.open-shacccg=OPEN-SHACCCG-LICENSE.txt -a data=data -a packaging/sce_sys/icon0.png=sce_sys/icon0.png -a packaging/sce_sys/livearea=sce_sys/livearea $@
build/catalog.sfo: Makefile | build
	$(VTOOLS)/vita-mksfoex -s TITLE_ID=LVPRT0030 -s APP_VER=00.45 "Private Site Archive" $@
build/LVPrivateSite.vpk: build/eboot.bin build/catalog.sfo $(wildcard packaging/catalog/sce_sys/*.png packaging/catalog/sce_sys/livearea/contents/*)
	$(VTOOLS)/vita-pack-vpk -s build/catalog.sfo -b build/eboot.bin -a FONT-LICENSE.txt=FONT-LICENSE.txt -a vendor/libvita2d/LICENSE=LIBVITA2D-LICENSE.txt -a vendor/LICENSE.open-shacccg=OPEN-SHACCCG-LICENSE.txt -a packaging/catalog/sce_sys/icon0.png=sce_sys/icon0.png -a packaging/catalog/sce_sys/livearea=sce_sys/livearea $@
vita: build/$(NAME).vpk build/LVPrivateSite.vpk
host: build/host
build/host: src/host.c $(CORE) $(HDR) | build
	$(CC) $(CFLAGS) src/host.c $(CORE) -o $@ -lm
test: host data/content.tsv
	python3 -m unittest discover -s tests -p 'test_*.py'
	python3 tests/session.py
	python3 tests/components.py
