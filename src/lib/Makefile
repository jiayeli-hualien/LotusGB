CC := g++
CPPFLAGS := -Wall -Wextra -fPIC --std=c++17 -O2
# UBSan+ASan spot check: make test-gb SANITIZE=1
# Drop release optimization/LTO if present so reports stay readable; -O1 below wins over earlier -O flags.
SANITIZE ?= 0
ifeq ($(SANITIZE),1)
CPPFLAGS := $(filter-out -O3 -flto,$(CPPFLAGS)) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
endif
LDFLAGS := -shared
lotus_gb_lib_build_path := $(build_dir)/liblotusgb.so
mooneye_runner := $(build_dir)/mooneye_rom_runner
obj_build_dir := $(build_dir)/obj

SRCS := $(wildcard *.cpp)
OBJS := $(patsubst %.cpp,$(obj_build_dir)/%.o,$(SRCS))
ifneq ($(filter MINGW% MSYS% UCRT%,$(shell uname -s)),)
runner_dependencies := $(OBJS)
runner_link := $(OBJS)
else
runner_dependencies := $(lotus_gb_lib_build_path)
runner_link = -L$(build_dir) -llotusgb -Wl,-rpath,'$$ORIGIN'
endif

include_path = $(CURDIR)/include
generated_tables := $(include_path)/generated_decode_tables.hpp
csv_sources := $(wildcard $(include_path)/*.csv)
core_headers := $(wildcard $(include_path)/*.hpp)

all: $(lotus_gb_lib_build_path)

.PHONY: mooneye-runner
mooneye-runner: $(mooneye_runner)

$(obj_build_dir) $(build_dir):
	mkdir -p $@

$(generated_tables): $(csv_sources) $(CURDIR)/../../tools/generate_decode_tables.py
	python3 $(CURDIR)/../../tools/generate_decode_tables.py

$(obj_build_dir)/%.o: %.cpp $(core_headers) $(generated_tables) | $(obj_build_dir)
	$(CC) $(CPPFLAGS) -c $< -o $@

$(lotus_gb_lib_build_path): $(OBJS)
	$(CC) $(CPPFLAGS) -o $@ $^ $(LDFLAGS)

$(mooneye_runner): ../integration_test/mooneye_rom_runner.cpp $(runner_dependencies)
	$(CC) $(CPPFLAGS) -Iinclude -o $@ $< $(runner_link)

.PHONY: ppu-frame-runner
ppu-frame-runner: $(build_dir)/ppu_frame_runner

$(build_dir)/ppu_frame_runner: ../integration_test/ppu_frame_runner.cpp $(runner_dependencies)
	$(CC) $(CPPFLAGS) -Iinclude -o $@ $< $(runner_link)
