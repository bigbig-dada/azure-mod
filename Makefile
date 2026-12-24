CXX := g++
AR := ar
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj

CORE_SRCS := src/ini_parser.cpp src/mod_store.cpp src/zip_archive.cpp src/mod_packages.cpp src/conflict_checker.cpp src/hash_catalog.cpp \
             src/mod_files.cpp src/mod_index.cpp src/presets.cpp src/dds.cpp src/resident.cpp src/character.cpp \
             src/draw_matcher.cpp src/player_log.cpp src/integrity.cpp src/snapshot_io.cpp
LDLIBS := -lcrypto
CORE_HDRS := $(wildcard include/apmod/*.hpp src/*.hpp)
CORE_OBJS := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS))
CORE_LIB := $(BUILD_DIR)/libapmod.a

CLI_BIN := $(BUILD_DIR)/apmod
CLI_SRCS := apps/apmod_cli/main.cpp apps/apmod_cli/bench.cpp
TEST_BINS := $(BUILD_DIR)/test_core $(BUILD_DIR)/test_dds $(BUILD_DIR)/test_resident $(BUILD_DIR)/test_character $(BUILD_DIR)/test_draw_matcher $(BUILD_DIR)/test_slot_cache

.PHONY: all test clean

all: $(CLI_BIN)

$(OBJ_DIR)/%.o: src/%.cpp $(CORE_HDRS)
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(CORE_LIB): $(CORE_OBJS)
	$(AR) rcs $@ $^

$(CLI_BIN): $(CLI_SRCS) apps/apmod_cli/bench.hpp $(CORE_LIB) $(CORE_HDRS)
	$(CXX) $(CXXFLAGS) $(CLI_SRCS) $(CORE_LIB) $(LDLIBS) -o $@

$(BUILD_DIR)/test_%: tests/test_%.cpp $(CORE_LIB) $(CORE_HDRS)
	$(CXX) $(CXXFLAGS) $< $(CORE_LIB) $(LDLIBS) -o $@

test: $(CLI_BIN) $(TEST_BINS)
	@for suite in $(TEST_BINS); do "$$suite" || exit 1; done
	bash tests/test_cli.sh $(CLI_BIN)
	bash tests/test_bench.sh $(CLI_BIN)
	python3 tests/test_zip.py $(CLI_BIN)
	python3 tests/test_analyze_frames.py

clean:
	rm -rf $(BUILD_DIR)
