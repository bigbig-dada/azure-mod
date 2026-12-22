CXX := g++
AR := ar
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Wpedantic -Iinclude

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj

CORE_SRCS := src/ini_parser.cpp src/mod_store.cpp src/conflict_checker.cpp src/hash_catalog.cpp src/mod_index.cpp
CORE_HDRS := $(wildcard include/apmod/*.hpp) src/text_util.hpp
CORE_OBJS := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS))
CORE_LIB := $(BUILD_DIR)/libapmod.a

CLI_BIN := $(BUILD_DIR)/apmod
TEST_BIN := $(BUILD_DIR)/test_core

.PHONY: all test clean

all: $(CLI_BIN)

$(OBJ_DIR)/%.o: src/%.cpp $(CORE_HDRS)
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(CORE_LIB): $(CORE_OBJS)
	$(AR) rcs $@ $^

$(CLI_BIN): apps/apmod_cli/main.cpp $(CORE_LIB) $(CORE_HDRS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< $(CORE_LIB) -o $@

$(TEST_BIN): tests/test_core.cpp $(CORE_LIB) $(CORE_HDRS)
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< $(CORE_LIB) -o $@

test: $(CLI_BIN) $(TEST_BIN)
	./$(TEST_BIN)
	bash tests/test_cli.sh ./$(CLI_BIN)

clean:
	rm -rf $(BUILD_DIR)
