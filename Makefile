# Compiler
CXX = g++

# Flags
CXXFLAGS = -std=c++23 -Wall -g -Iinclude
RELEASE_CXXFLAGS = -std=c++23 -Wall -O3 -DNDEBUG -Iinclude

# Target
TARGET = simulator

# Directories
SRC_DIR = src
BUILD_DIR = build

# Source files (exclude tests.cpp)
SRC = $(filter-out $(SRC_DIR)/tests.cpp, $(wildcard $(SRC_DIR)/*.cpp))
OBJ = $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SRC))

# Default target
all: $(TARGET)

release: CXXFLAGS = $(RELEASE_CXXFLAGS)
release: clean $(TARGET)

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

TEST_OBJ = build/AS.o build/BGP.o build/DatasetLoader.o build/Graph.o build/ROV.o build/Simulator.o build/parser.o build/tests.o

build/tests.o: src/tests.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) -c src/tests.cpp -o build/tests.o

test_runner: $(TEST_OBJ)
	$(CXX) $(CXXFLAGS) $(TEST_OBJ) -o test_runner

test: test_runner
	./test_runner

# =========================
# CLEAN
# =========================

clean:
	rm -rf $(BUILD_DIR) $(TARGET) test_runner

rebuild: clean all
