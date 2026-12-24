SHELL := /bin/bash
FIELDWORK ?= $(HOME)/code/Fieldwork
PIN := 6a0d8463d3ef0033d3e8fceb0477cf4c79a964c9
FW := build/fw
SDK := $(FW)/build/release
M := $(FIELDWORK)/.sdk/mbedtls-Linux
CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Werror=implicit-function-declaration -I$(SDK)/include -Isrc -MMD -MP
LIBS := $(SDK)/libfieldwork_net.a $(SDK)/libfieldwork.a $(FIELDWORK)/.sdk/lib/libSDL3.a $(M)/lib/libmbedx509.a $(M)/lib/libmbedcrypto.a -pthread -ldl -lm -lz
OBJS = $(patsubst src/%.c,build/%.o,$(wildcard src/*.c))
.PHONY: all run test package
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
build/grenville: $(OBJS) build/sdk.ready $(wildcard assets/* assets/fx/*.wav)
	cp -r assets/. build/assets/
	$(CC) $(OBJS) $(LIBS) -o $@
run: all
	cd build && ./grenville
test: all
	cd build && ./grenville --test
	cd build && ./grenville --test --threaded
	cd build && ./grenville --defense
package: all
	mkdir -p dist/Grenville
	cp -r build/{assets,grenville,shaders} README.md Play.sh dist/Grenville/
	mkdir -p dist/Grenville/licenses
	(cd $(FW)/vendor && cp --parents picoquic/LICENSE opus/COPYING stb/LICENSE.txt ltc/LICENSE.txt pcg/LICENSE.txt qu3e/LICENSE.txt recastnavigation/License.txt picoquic_mbedtls/{LICENSE,MBEDTLS-LICENSE} "$(abspath dist/Grenville/licenses)")
	sed -n '/cgltf is distributed under MIT license/,$$p' $(FW)/vendor/cgltf/cgltf.h > dist/Grenville/licenses/cgltf.txt
	sed -n '1,/^ \*\//p' $(FW)/vendor/picotls/include/picotls.h > dist/Grenville/licenses/picotls.txt
	cp -r "$(FIELDWORK)/build/release/licenses/SDL3" dist/Grenville/licenses/
	tar -C dist -czf dist/Grenville-linux-x86_64.tar.gz Grenville
-include $(OBJS:.o=.d)
