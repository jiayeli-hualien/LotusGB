CXX ?= g++
CPPFLAGS := -Wall -Wextra -std=c++17 -O2 -I../lib/include
# UBSan+ASan spot check: make test-gb SANITIZE=1
# Drop release optimization/LTO if present so reports stay readable; -O1 below wins over earlier -O flags.
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
CPPFLAGS := $(filter-out -O3 -flto,$(CPPFLAGS)) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
endif
build_dir ?= build

test_source := cpu_cycle_test.cpp
test_headers := $(wildcard ../lib/include/*.hpp)
cpu_objects := $(build_dir)/unit-GBCPU.o $(build_dir)/unit-decoder.o $(build_dir)/unit-instruction.o \
	$(build_dir)/unit-instSubFunc.o $(build_dir)/unit-instSubFuncCB.o $(build_dir)/unit-instSubFuncCommon.o \
	$(build_dir)/unit-interrupt_registers.o
generated_tables := ../lib/include/generated_decode_tables.hpp
csv_sources := $(wildcard ../lib/include/*.csv)
test_executables := $(build_dir)/save_state_test  $(build_dir)/cpu_interface_test $(build_dir)/cpu_instruction_test \
	$(build_dir)/adapter_lifetime_test $(build_dir)/system_clock_test \
	$(build_dir)/address_bus_test $(build_dir)/game_boy_system_test \
	$(build_dir)/timer_test $(build_dir)/dmg_serial_test \
	$(build_dir)/joypad_test $(build_dir)/dmg_ppu_test \
	$(build_dir)/dmg_oam_dma_test \
	$(build_dir)/dmg_apu_test \
	$(build_dir)/dmg_acid2_test $(build_dir)/cgb_memory_test $(build_dir)/cgb_boot_test \
	$(build_dir)/ppu_video_memory_test $(build_dir)/cgb_system_test $(build_dir)/cgb_compatibility_test $(build_dir)/cgb_hardware_test $(build_dir)/cgb_ir_test $(build_dir)/mbc30_test

acid2_asset_dir := ../../tests/roms/dmg-acid2
acid2_assets := $(wildcard ../../tests/roms/dmg-acid2/*)

.PHONY: test

test: $(test_executables)
	$(build_dir)/save_state_test
	$(build_dir)/cpu_interface_test
	$(build_dir)/cpu_instruction_test
	$(build_dir)/adapter_lifetime_test
	$(build_dir)/system_clock_test
	$(build_dir)/address_bus_test
	$(build_dir)/game_boy_system_test
	$(build_dir)/timer_test
	$(build_dir)/dmg_serial_test
	$(build_dir)/joypad_test
	$(build_dir)/dmg_ppu_test
	$(build_dir)/dmg_oam_dma_test
	$(build_dir)/dmg_apu_test
	$(build_dir)/dmg_acid2_test
	$(build_dir)/cgb_memory_test
	$(build_dir)/cgb_boot_test
	$(build_dir)/ppu_video_memory_test
	$(build_dir)/cgb_system_test
	$(build_dir)/cgb_compatibility_test
	$(build_dir)/cgb_hardware_test
	$(build_dir)/cgb_ir_test
	$(build_dir)/mbc30_test

all_objects := $(patsubst ../lib/%.cpp,$(build_dir)/unit-%.o,$(wildcard ../lib/*.cpp))

$(build_dir)/unit-%.o: ../lib/%.cpp $(test_headers) $(generated_tables) Makefile | $(build_dir)
	$(CXX) $(CPPFLAGS) -c $< -o $@

$(build_dir)/cpu_interface_test: cpu_cycle_test.cpp $(build_dir)/unit-GBCPU.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_memory_test: cgb_memory_test.cpp $(build_dir)/unit-cgb_memory.o \
		$(build_dir)/unit-address_bus.o $(build_dir)/unit-cartridge.o $(build_dir)/unit-memory_region.o \
		$(build_dir)/unit-system_clock.o $(cpu_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(generated_tables): $(csv_sources) ../../tools/generate_decode_tables.py
	python3 ../../tools/generate_decode_tables.py

$(build_dir)/cpu_instruction_test: cpu_instruction_test.cpp $(cpu_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/adapter_lifetime_test: adapter_lifetime_test.cpp $(all_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/system_clock_test: system_clock_test.cpp $(build_dir)/unit-system_clock.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/address_bus_test: address_bus_test.cpp $(build_dir)/unit-address_bus.o \
		$(build_dir)/unit-cartridge.o $(build_dir)/unit-memory_region.o $(test_headers) ../../tests/include/mbc1_multicart_rom.hpp | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/game_boy_system_test: game_boy_system_test.cpp $(all_objects) $(test_headers) $(generated_tables) $(wildcard ../../tests/include/*.hpp) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/timer_test: timer_test.cpp $(build_dir)/unit-timer.o \
		$(build_dir)/unit-interrupt_registers.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/dmg_serial_test: dmg_serial_test.cpp $(build_dir)/unit-dmg_serial.o \
		$(build_dir)/unit-interrupt_registers.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/joypad_test: joypad_test.cpp $(build_dir)/unit-joypad.o \
		$(build_dir)/unit-interrupt_registers.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/dmg_ppu_test: dmg_ppu_test.cpp $(build_dir)/unit-dmg_ppu.o \
		$(build_dir)/unit-interrupt_registers.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/dmg_oam_dma_test: dmg_oam_dma_test.cpp $(build_dir)/unit-dmg_oam_dma.o \
		$(build_dir)/unit-dmg_ppu.o $(build_dir)/unit-cgb_memory.o $(build_dir)/unit-address_bus.o $(build_dir)/unit-interrupt_registers.o \
		$(build_dir)/unit-memory_region.o $(build_dir)/unit-system_clock.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/dmg_apu_test: dmg_apu_test.cpp $(build_dir)/unit-dmg_apu.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/dmg_acid2_test: dmg_acid2_test.cpp $(all_objects) \
		$(test_headers) $(generated_tables) $(acid2_assets) | $(build_dir)
	$(CXX) $(CPPFLAGS) -DLOTUSGB_ACID2_ASSET_DIR=\"$(acid2_asset_dir)\" $< $(filter %.o,$^) -o $@

$(build_dir):
	mkdir -p $@

$(build_dir)/save_state_test: save_state_test.cpp $(all_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_boot_test: cgb_boot_test.cpp $(all_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/ppu_video_memory_test: ppu_video_memory_test.cpp $(build_dir)/unit-dmg_ppu.o \
        $(build_dir)/unit-cgb_memory.o $(build_dir)/unit-address_bus.o $(build_dir)/unit-interrupt_registers.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_system_test: cgb_system_test.cpp $(all_objects) $(test_headers) $(generated_tables) $(wildcard ../../tests/include/*.hpp) $(wildcard ../../tests/roms/cgb-acid2/*) | $(build_dir)
	$(CXX) $(CPPFLAGS) -DLOTUSGB_CGB_ACID2_ASSET_DIR=\"../../tests/roms/cgb-acid2\" $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_hardware_test: cgb_hardware_test.cpp $(build_dir)/unit-cgb_hardware.o $(build_dir)/unit-boot_rom.o $(build_dir)/unit-cartridge.o $(build_dir)/unit-dmg_ppu.o $(build_dir)/unit-dmg_oam_dma.o $(build_dir)/unit-cgb_memory.o $(build_dir)/unit-address_bus.o $(build_dir)/unit-memory_region.o $(build_dir)/unit-interrupt_registers.o $(build_dir)/unit-timer.o $(build_dir)/unit-dmg_serial.o $(build_dir)/unit-system_clock.o $(test_headers) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_ir_test: cgb_ir_test.cpp $(all_objects) $(test_headers) $(generated_tables) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/mbc30_test: mbc30_test.cpp $(all_objects) $(test_headers) $(generated_tables) $(wildcard ../../tests/include/*.hpp) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@

$(build_dir)/cgb_compatibility_test: cgb_compatibility_test.cpp $(all_objects) $(test_headers) $(generated_tables) $(wildcard ../../tests/include/*.hpp) | $(build_dir)
	$(CXX) $(CPPFLAGS) $< $(filter %.o,$^) -o $@
