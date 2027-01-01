CXX ?= g++
CPPFLAGS := -Wall -Wextra -Wconversion -std=c++17 -O3 -flto -fPIC \
	-Iinclude -I../libretro/include -I../gba/include -I../lib/include -I../../tests/include
# UBSan+ASan spot check (CI and pre-release): make test-gba SANITIZE=1
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
CPPFLAGS += -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
endif
# Transient event-distribution measurement (spec section 9):
# make test-gba EVENT_COUNTERS=1 ; release builds never set this.
EVENT_COUNTERS ?= 0
ifeq ($(EVENT_COUNTERS),1)
CPPFLAGS += -DLOTUSGBA_EVENT_COUNTERS
endif
build_dir ?= build
build_dir_stamp := $(build_dir)/.directory-ready
# Build-config stamp: toggling EVENT_COUNTERS/SANITIZE (or switching
# platform/compiler) only changes CPPFLAGS, which make cannot see, so
# stale objects would silently be reused (issue #54). The stamp content
# is rewritten only when the configuration changes; objects and the
# core depend on it, so a toggle rebuilds and an unchanged config
# stays incremental.
build_config_stamp := $(build_dir)/.build-config
.PHONY: lotus-build-config-force
$(build_config_stamp): lotus-build-config-force | $(build_dir_stamp)
	@tmp="$@.tmp.$$$$"; \
	printf 'EVENT_COUNTERS=%s SANITIZE=%s platform=%s CXX=%s\n' \
		'$(EVENT_COUNTERS)' '$(SANITIZE)' '$(platform)' '$(CXX)' > "$$tmp"; \
	if cmp -s "$$tmp" "$@"; then rm -f "$$tmp"; else mv -f "$$tmp" "$@"; fi
# core_version.mk defines a stamp target; keep `all` as the default goal.
.DEFAULT_GOAL := all
include ../core_version.mk

gba_sources := ../gba/arm7tdmi.cpp ../gba/gba_system.cpp ../gba/gba_audio.cpp \
	../gba/gba_event_counters.cpp \
	../gba/gba_rfu_protocol.cpp \
	../gba/gba_cartridge_rtc.cpp \
	../lib/dmg_apu.cpp
# Test objects only. Packaging uses platform-specific flags and separate builds.
gba_objects := $(addprefix $(build_dir)/test-,$(notdir $(gba_sources:.cpp=.o)))
vpath %.cpp ../gba ../lib
$(build_dir)/test-%.o: %.cpp Makefile $(core_version_stamp) $(build_config_stamp) | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -MMD -MP -c $< -o $@
-include $(gba_objects:.o=.d)

core_info := lotusgba_libretro.info

ifeq ($(shell uname -s),Darwin)
macos_core := $(build_dir)/lotusgba_libretro.dylib
endif

.PHONY: all build test

all: build

ifeq ($(platform),ios-arm64)
core_output := $(build_dir)/lotusgba_libretro_ios.dylib
core_flags := -isysroot "$(shell xcrun --sdk iphoneos --show-sdk-path)" -arch arm64 -miphoneos-version-min=15.0 -dynamiclib
build: $(core_output)
else ifeq ($(platform),android-arm64)
# libretro buildbot (ci-templates android-make): the template runs
# `make -C src/gba_libretro platform=android-arm64` and collects
# lotusgba_libretro_android.so from this directory (build_dir=. via job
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
core_output := $(build_dir)/lotusgba_libretro_android.so
core_flags := -shared
build: $(core_output)
else
core_output := $(build_dir)/lotusgba_libretro.so
core_flags := -shared
build: $(core_output) $(build_dir)/lotusgba_libretro.info $(macos_core)
endif

test: $(build_dir)/gba_pokemon_cable_test $(build_dir)/gba_rfu_ni_test $(build_dir)/gba_bios_sqrt_test $(build_dir)/gba_libretro_core_test $(build_dir)/gba_video_test \
	$(build_dir)/gba_audio_test $(build_dir)/gba_rtc_test \
	$(build_dir)/gba_rfu_protocol_test
	$(build_dir)/gba_pokemon_cable_test
	$(build_dir)/gba_rfu_ni_test
	$(build_dir)/gba_bios_sqrt_test
	$(build_dir)/gba_libretro_core_test
	$(build_dir)/gba_video_test
	$(build_dir)/gba_audio_test
	$(build_dir)/gba_rtc_test
	$(build_dir)/gba_rfu_protocol_test

$(build_dir)/gba_rfu_protocol_test: gba_rfu_protocol_test.cpp \
		$(build_dir)/test-gba_rfu_protocol.o ../gba/include/gba_rfu_protocol.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_rfu_protocol_test.cpp $(build_dir)/test-gba_rfu_protocol.o

assert_tests := gba_audio_test.cpp gba_libretro_core_test.cpp gba_rfu_protocol_test.cpp \
	gba_rtc_test.cpp gba_video_test.cpp ../unit_test/gba_bios_sqrt_test.cpp
.PHONY: check-test-assertions
check-test-assertions:
	@set -e; for source in $(assert_tests); do \
		echo "Checking assertions in $$source"; \
		$(CXX) $(CPPFLAGS) -DNDEBUG -fsyntax-only -include "$$source" ../../tests/gba_assert_probe.cpp; \
	done

.PHONY: test-pokemon-cable
test-pokemon-cable: $(build_dir)/gba_pokemon_cable_test
	$(build_dir)/gba_pokemon_cable_test

$(build_dir)/gba_pokemon_cable_test: gba_pokemon_cable_test.cpp gba_test_header.hpp $(gba_objects) \
        ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp ../gba/include/gba_rfu_protocol.hpp \
        ../gba/include/arm7tdmi.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_pokemon_cable_test.cpp $(gba_objects)

$(core_output): libretro_gba_core.cpp $(gba_sources) $(core_version_stamp) $(build_config_stamp) \
		../gba/include/arm7tdmi.hpp ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp \
		../gba/include/gba_rfu_protocol.hpp \
		../gba/include/gba_cartridge_rtc.hpp \
		../gba/include/gba_audio.hpp ../lib/include/dmg_apu.hpp \
		../libretro/include/libretro.h | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ libretro_gba_core.cpp $(gba_sources) $(core_flags)

$(build_dir)/lotusgba_libretro.dylib: $(build_dir)/lotusgba_libretro.so
	cp $< $@

$(build_dir)/lotusgba_libretro.info: $(core_info) $(core_version_stamp) | $(build_dir_stamp)
	sed 's/^display_version = .*/display_version = "$(LOTUS_CORE_VERSION)"/' $< > $@.tmp
	mv -f $@.tmp $@

$(build_dir)/gba_libretro_core_test: gba_libretro_core_test.cpp gba_test_header.hpp libretro_gba_core.cpp \
		$(gba_objects) ../../tests/include/gba_boot_rom.hpp \
		../../tests/roms/gba-arm-tests/arm.gba \
		../../tests/roms/gba-thumb-tests/thumb.gba \
		../../tests/roms/gba-pong/pong.gba \
		../gba/include/arm7tdmi.hpp ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp \
		../gba/include/gba_rfu_protocol.hpp \
		../gba/include/gba_cartridge_rtc.hpp \
		../gba/include/gba_audio.hpp ../lib/include/dmg_apu.hpp \
		../libretro/include/libretro.h | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -DLOTUSGBA_NETPLAY_TEST -o $@ gba_libretro_core_test.cpp \
		libretro_gba_core.cpp $(gba_objects)

$(build_dir)/gba_video_test: gba_video_test.cpp $(gba_objects) \
		../../tests/include/gba_boot_rom.hpp \
		../gba/include/arm7tdmi.hpp ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp \
		../gba/include/gba_rfu_protocol.hpp \
		../gba/include/gba_cartridge_rtc.hpp \
		../gba/include/gba_audio.hpp ../lib/include/dmg_apu.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_video_test.cpp $(gba_objects)

$(build_dir)/gba_audio_test: gba_audio_test.cpp $(gba_objects) \
		../../tests/roms/gba-audio-check/audio-check.gba \
		../../tests/roms/gba-audio-check/direct-sound-check.gba \
		../gba/include/arm7tdmi.hpp ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp \
		../gba/include/gba_rfu_protocol.hpp \
		../gba/include/gba_cartridge_rtc.hpp \
		../gba/include/gba_audio.hpp ../lib/include/dmg_apu.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_audio_test.cpp $(gba_objects)

../../tests/roms/gba-audio-check/audio-check.gba: \
		../../tests/roms/gba-audio-check/generate.py
	python3 $<

../../tests/roms/gba-audio-check/direct-sound-check.gba: \
		../../tests/roms/gba-audio-check/generate.py
	python3 $<

$(build_dir)/gba_rtc_test: gba_rtc_test.cpp $(gba_objects) | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_rtc_test.cpp $(gba_objects)

$(build_dir_stamp):
	mkdir -p $(build_dir)
	touch $@

$(build_dir)/gba_bios_sqrt_test: ../unit_test/gba_bios_sqrt_test.cpp \
        $(build_dir)/test-arm7tdmi.o ../gba/include/arm7tdmi.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ ../unit_test/gba_bios_sqrt_test.cpp $(build_dir)/test-arm7tdmi.o

# Focused consolidated RFU gate; also included in the ordinary test target.
# Synthetic guest driver, no commercial ROM required.
.PHONY: test-rfu-ni
test-rfu-ni: $(build_dir)/gba_rfu_ni_test
	$(build_dir)/gba_rfu_ni_test

$(build_dir)/gba_rfu_ni_test: gba_rfu_ni_test.cpp gba_test_header.hpp $(gba_objects) \
        ../gba/include/gba_system.hpp ../gba/include/gba_cartridge_profile.hpp ../gba/include/gba_rfu_protocol.hpp \
        ../gba/include/arm7tdmi.hpp ../gba/include/gba_audio.hpp \
        ../gba/include/gba_cartridge_rtc.hpp ../lib/include/dmg_apu.hpp | $(build_dir_stamp)
	$(CXX) $(CPPFLAGS) -o $@ gba_rfu_ni_test.cpp $(gba_objects)
