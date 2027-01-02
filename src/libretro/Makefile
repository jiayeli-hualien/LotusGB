CXX ?= g++
CPPFLAGS := -Wall -Wextra -Wconversion -std=c++17 -O3 -flto -fPIC -Iinclude -I../lib/include
# UBSan+ASan spot check: make test-gb SANITIZE=1
# Drop -O3/-flto so reports stay readable; -O1 below wins over earlier -O flags.
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
CPPFLAGS := $(filter-out -O3 -flto,$(CPPFLAGS)) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
endif
build_dir ?= build
build_dir_stamp := $(build_dir)/.directory-ready
# core_version.mk defines a stamp target; keep `all` as the default goal.
.DEFAULT_GOAL := all
include ../core_version.mk

libretro_header := include/libretro.h
libretro_headers := $(wildcard include/*.hpp)
generated_tables := ../lib/include/generated_decode_tables.hpp
core_info := lotusgb_libretro.info
csv_sources := $(wildcard ../lib/include/*.csv)
core_headers := $(wildcard ../lib/include/*.hpp)
core_sources := $(filter-out ../lib/GBITCPU.cpp ../lib/lotusGBIT.cpp \
	../lib/lotus_gbit_c_wrapper.cpp ../lib/memoryGBIT.cpp,$(wildcard ../lib/*.cpp))
asset_dir := ../../tests/roms
test_fixtures := $(wildcard ../../tests/include/*.hpp)

ifeq ($(shell uname -s),Darwin)
macos_core := $(build_dir)/lotusgb_libretro.dylib
endif
ifneq ($(filter MINGW% MSYS% UCRT%,$(shell uname -s)),)
netpacket_test_libs := -lws2_32
else
rom_runner_libs := -ldl
endif

.PHONY: all build test test-vblank test-fixed-input rom-test-runner

all: build

ifeq ($(platform),ios-arm64)
core_output := $(build_dir)/lotusgb_libretro_ios.dylib
core_flags := -isysroot "$(shell xcrun --sdk iphoneos --show-sdk-path)" -arch arm64 -miphoneos-version-min=15.0 -dynamiclib
build: $(core_output)
else ifeq ($(platform),android-arm64)
# libretro buildbot (ci-templates android-make): the template runs
# `make -C src/libretro platform=android-arm64` and collects
# lotusgb_libretro_android.so from this directory (build_dir=. via job
# variables). It exports ANDROID_NDK_ROOT; ANDROID_NDK_HOME is the
# fallback for local runs. API level and link flags match the top-level
# `make android-arm64` release build.
ANDROID_API ?= 24
android_ndk_root := $(if $(ANDROID_NDK_ROOT),$(ANDROID_NDK_ROOT),$(ANDROID_NDK_HOME))
ifeq ($(android_ndk_root),)
$(error platform=android-arm64 needs ANDROID_NDK_ROOT or ANDROID_NDK_HOME set to the NDK directory)
endif
android_host := $(if $(filter Darwin,$(shell uname -s)),darwin,linux)-x86_64
CXX := $(android_ndk_root)/toolchains/llvm/prebuilt/$(android_host)/bin/clang++ --target=aarch64-linux-android$(ANDROID_API) -static-libstdc++ -Wl,--no-undefined -Wl,-z,max-page-size=16384
core_output := $(build_dir)/lotusgb_libretro_android.so
core_flags := -shared
build: $(core_output)
else
core_output := $(build_dir)/lotusgb_libretro.so
core_flags := -shared
build: $(core_output) $(build_dir)/lotusgb_libretro.info $(macos_core)
endif

.PHONY: test-exchange
test: test-exchange
test-exchange: $(build_dir)/serial_exchange_test
	$<

$(build_dir)/serial_exchange_test: serial_exchange_test.cpp include/serial_exchange.hpp include/serial_byte.hpp include/serial_limits.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ $<

# Separate targets let make -j schedule both suites and track each exit status.
# Under SANITIZE=1 the fixed-input suite is skipped: its 4096-byte netpacket
# jitter case has a 3-minute wall-clock endpoint budget that ASan-instrumented
# child processes cannot meet (4685/8194 packets, no sanitizer report).
# The vblank suite runs the same core tests and is the sanitizer coverage.
ifeq ($(SANITIZE),1)
test: test-vblank
else
test: test-vblank test-fixed-input
endif

test-vblank: $(build_dir)/libretro_core_test
	$< $(GB_LIBRETRO_TEST_ARGS)

.PHONY: test-pair-dmg test-pair-cgb test-pair-long
test-pair-dmg test-pair-cgb test-pair-long: test-pair-%: $(build_dir)/libretro_core_test
	$< --pair-$*

test-fixed-input: $(build_dir)/libretro_fixed_input_test
	$<

rom-test-runner: $(build_dir)/libretro_rom_runner

$(generated_tables): $(csv_sources) ../../tools/generate_decode_tables.py
	python3 ../../tools/generate_decode_tables.py

$(core_output): libretro_core.cpp $(core_sources) \
		$(core_headers) $(libretro_header) $(libretro_headers) $(generated_tables) \
		$(core_version_stamp) | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ libretro_core.cpp $(core_sources) $(core_flags)

$(build_dir)/lotusgb_libretro.dylib: $(build_dir)/lotusgb_libretro.so
	cp $< $@

$(build_dir)/lotusgb_libretro.info: $(core_info) $(core_version_stamp) | $(build_dir_stamp)
	sed 's/^display_version = .*/display_version = "$(LOTUS_CORE_VERSION)"/' $< > $@.tmp
	mv -f $@.tmp $@

# Both test executables use the same GB core sources. Compile those sources
# once, and keep the adapter/test objects separate for the fixed-step variant.
# The build configuration stamp invalidates objects when compiler flags change.
test_object_dir := $(build_dir)/libretro-test-obj
test_core_objects := $(patsubst ../lib/%.cpp,$(test_object_dir)/%.o,$(core_sources))
test_config_stamp := $(test_object_dir)/.config
test_defines := -DLOTUSGB_LIBRETRO_TEST_TIMEOUT_MS=250 -DLOTUSGB_LIBRETRO_TEST_ASSET_DIR=\"$(asset_dir)\"
.PHONY: libretro-test-config-force
$(test_config_stamp): libretro-test-config-force | $(build_dir_stamp)
	@mkdir -p $(test_object_dir)
	@tmp="$@.tmp.$$$$"; \
	printf '%s\n' '$(CXX)' '$(CPPFLAGS)' > "$$tmp"; \
	if cmp -s "$$tmp" "$@"; then rm -f "$$tmp"; else mv -f "$$tmp" "$@"; fi

$(test_object_dir)/%.o: ../lib/%.cpp $(core_headers) $(generated_tables) Makefile $(test_config_stamp)
	$(CXX) $(CPPFLAGS) -c $< -o $@

$(test_object_dir)/vblank-%.o: %.cpp $(core_headers) $(libretro_header) $(libretro_headers) $(generated_tables) $(test_fixtures) Makefile $(test_config_stamp)
	$(CXX) $(CPPFLAGS) $(test_defines) -c $< -o $@

$(test_object_dir)/fixed-%.o: %.cpp $(core_headers) $(libretro_header) $(libretro_headers) $(generated_tables) $(test_fixtures) Makefile $(test_config_stamp)
	$(CXX) $(CPPFLAGS) $(test_defines) -DLOTUSGB_TEST_FIXED_FRAME_STEP -c $< -o $@

$(build_dir)/libretro_core_test: $(test_object_dir)/vblank-libretro_core_test.o $(test_object_dir)/vblank-libretro_core.o $(test_core_objects)
	$(CXX) $(CPPFLAGS) -o $@ $^ $(netpacket_test_libs)

# Fixed-step diagnostic executable, never installed as the ordinary core.
$(build_dir)/libretro_fixed_input_test: $(test_object_dir)/fixed-libretro_core_test.o $(test_object_dir)/fixed-libretro_core.o $(test_core_objects)
	$(CXX) $(CPPFLAGS) -o $@ $^ $(netpacket_test_libs)

$(build_dir)/libretro_rom_runner: libretro_rom_runner.cpp $(libretro_header) include/dynamic_library.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ libretro_rom_runner.cpp $(rom_runner_libs)

$(build_dir_stamp):
	mkdir -p $(build_dir)
	touch $@
