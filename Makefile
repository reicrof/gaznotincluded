SHELL := /bin/bash
FIELDWORK ?= $(HOME)/code/Fieldwork
PIN := 1a104fcf2a2c0de57c6dc6a80e0f0838154477f6
UNITY_ASSETS ?= $(HOME)/code/BatteriesNotInvited/Assets
FW := build/fw
SDK := $(FW)/build/release
M := $(FIELDWORK)/.sdk/mbedtls-Linux
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Werror=implicit-function-declaration -I$(SDK)/include -Isrc -MMD -MP
LIBS := $(SDK)/libfieldwork_net.a $(SDK)/libfieldwork.a $(FIELDWORK)/.sdk/lib/libSDL3.a $(M)/lib/libmbedx509.a $(M)/lib/libmbedcrypto.a -pthread -ldl -lm -lz
OBJS = $(patsubst src/%.c,build/%.o,$(wildcard src/*.c))
# Live sessions lack F12 game panels. Bind the two lighting editor
# callbacks only in Grenville's executable, leaving libfieldwork intact.
EDITOR_FLAGS := -Wl,--wrap=editor_event,--wrap=editor_panel_draw
build/lighting_editor.o build/editor_test.o: CFLAGS := -DNDEBUG -I$(FW)/src -I$(FW)/vendor/cgltf -I$(FIELDWORK)/.sdk/include $(CFLAGS)
.PHONY: all run test test-editor package reimport check-import test-rigs
all: build/grenville
build/sdk.ready: Makefile engine/fieldwork.patch
	mkdir -p $(FW)
	set -o pipefail; git -C "$(FIELDWORK)" archive $(PIN) | tar -xmf - -C $(FW)
	ln -sfn "$(abspath $(FIELDWORK))/.sdk" $(FW)/.sdk
	patch -s -d $(FW) -p1 <engine/fieldwork.patch
	+$(MAKE) -s -C $(FW) -j6 MODE=release DHOP=0 MBEDTLS_ROOT=$(M) fieldwork network
	cp -r $(SDK)/shaders build/
	mkdir -p build/assets/{network,audio,ui}
	cp -r $(SDK)/assets/{ui,audio} build/assets/
	cp $(FIELDWORK)/assets/network/directory.pem build/assets/network/
	touch $@
build/%.o: src/%.c build/sdk.ready
	$(CC) $(CFLAGS) -c $< -o $@
# Only source builds get an authoring directory. Link the directory so
# atomic saves replace the tracked file and never a link to that file.
build/map-source:
	mkdir -p build
	ln -s ../maps $@
build/grenville: $(OBJS) build/sdk.ready $(wildcard assets/* assets/fx/*.wav) | build/map-source
	cp -r assets/. build/assets/
	$(CC) $(OBJS) $(EDITOR_FLAGS) $(LIBS) -o $@
run: all
	cd build && ./grenville
reimport: build/grenville
	python3 -B tools/reimport.py "$(UNITY_ASSETS)"
	+$(MAKE) -s all
check-import: build/grenville
	python3 -B tools/reimport.py "$(UNITY_ASSETS)" --check
test-rigs: build/grenville
	./build/grenville --check-assets assets
test: all test-rigs
	cd build && ./grenville --test
	cd build && ./grenville --test --threaded
	cd build && ./grenville --defense
build/editor_test.o: tests/editor.c build/sdk.ready
	$(CC) $(CFLAGS) -c $< -o $@
build/editor_test: build/grenville build/editor_test.o
	$(CC) $(OBJS) build/editor_test.o $(EDITOR_FLAGS) -Wl,--wrap=fw_game_run $(LIBS) -o $@
test-editor: build/editor_test
	python3 -B tests/editor.py
package: all
	mkdir -p dist/Grenville
	install -Dm644 maps/grenville.lighting dist/Grenville/maps/grenville.lighting
	./build/grenville --check-lighting dist/Grenville/maps/grenville.lighting
	cp -r build/{grenville,shaders} README.md ENGINE_NOTES.md ASSET_IMPORT.md Play.sh dist/Grenville/
	mkdir -p dist/Grenville/assets
	cp -r build/assets/{ui,audio,network} assets/. dist/Grenville/assets/
	mkdir -p dist/Grenville/licenses
	(cd $(FW)/vendor && cp --parents picoquic/LICENSE opus/COPYING stb/LICENSE.txt ltc/LICENSE.txt pcg/LICENSE.txt qu3e/LICENSE.txt recastnavigation/License.txt picoquic_mbedtls/{LICENSE,MBEDTLS-LICENSE} "$(abspath dist/Grenville/licenses)")
	sed -n '/cgltf is distributed under MIT license/,$$p' $(FW)/vendor/cgltf/cgltf.h > dist/Grenville/licenses/cgltf.txt
	sed -n '1,/^ \*\//p' $(FW)/vendor/picotls/include/picotls.h > dist/Grenville/licenses/picotls.txt
	cp -r "$(FIELDWORK)/build/release/licenses/SDL3" dist/Grenville/licenses/
	tar --exclude=Grenville/assets/motion.glb -C dist -czf dist/Grenville-linux-x86_64.tar.gz Grenville
-include $(OBJS:.o=.d) build/editor_test.d
