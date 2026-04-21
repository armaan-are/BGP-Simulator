# Compiler
CXX = g++

# Flags
DEBUG_CXXFLAGS = -std=c++23 -Wall -g -Iinclude
RELEASE_CXXFLAGS = -std=c++23 -Wall -O3 -ffast-math -march=native -mtune=native -flto -fno-rtti -DNDEBUG -Iinclude
CXXFLAGS ?= $(RELEASE_CXXFLAGS)
TEST_CXXFLAGS ?= $(DEBUG_CXXFLAGS)

# Target
TARGET = simulator

# Directories
SRC_DIR = src
BUILD_DIR = build

# Source files (exclude tests.cpp)
SRC = $(filter-out $(SRC_DIR)/tests.cpp, $(wildcard $(SRC_DIR)/*.cpp))
OBJ = $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SRC))

# Default target
all: release

release: CXXFLAGS = $(RELEASE_CXXFLAGS)
release: clean $(TARGET)

debug: CXXFLAGS = $(DEBUG_CXXFLAGS)
debug: clean $(TARGET)

# Link main program
$(TARGET): $(OBJ)
	$(CXX) $(CXXFLAGS) $(OBJ) -o $(TARGET)

# Compile rule
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp
	mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Run
run: $(TARGET)
	./$(TARGET)

# Debug
print:
	@echo "SRC files: $(SRC)"
	@echo "OBJ files: $(OBJ)"

# =========================
# TEST BUILD
# =========================

TEST_BUILD_DIR = build/test
TEST_SRC = $(filter-out $(SRC_DIR)/main.cpp, $(wildcard $(SRC_DIR)/*.cpp))
TEST_OBJ = $(patsubst $(SRC_DIR)/%.cpp,$(TEST_BUILD_DIR)/%.o,$(TEST_SRC))

$(TEST_BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp
	mkdir -p $(TEST_BUILD_DIR)
	$(CXX) $(TEST_CXXFLAGS) -c $< -o $@

test_runner: $(TEST_OBJ)
	$(CXX) $(TEST_CXXFLAGS) $(TEST_OBJ) -o test_runner

test: test_runner
	./test_runner

test_many: $(TARGET)
	mkdir -p tests
	./$(TARGET) "bench/many" tests/bench_many_regression.csv
	bash "bench/compare_output.sh" "bench/many/ribs.csv" tests/bench_many_regression.csv
	rm -f tests/bench_many_regression.csv

# =========================
# CLEAN
# =========================

clean:
	rm -rf $(BUILD_DIR) $(TARGET) test_runner

rebuild: clean all
