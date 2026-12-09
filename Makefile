# Makefile for the membrane contact solver (zero external dependencies).
#
# Targets:
#   all          build library, service, CLI, tests and link example
#   lib          build static library build/libmembrane_contact.a
#   service      build build/membrane-service
#   cli          build build/membrane-cli
#   test         build and run the numerical/contact test suite
#   example      build build/tooling-link-example
#   run          start the HTTP service on ports 8080 and 8000
#   static       build fully static service/CLI binaries
#   check        build everything and run tests + API smoke + RSS probe
#   clean        remove build/

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -D_GNU_SOURCE -fPIC
LDFLAGS  ?=

INC := -Iinclude -Isrc
BUILD := build

LIB_SRC := src/contact_solver.cpp src/crush_solver.cpp src/json_api.cpp src/membrane_c.cpp src/trial_runner.cpp src/crush_runner.cpp
LIB_OBJ := $(LIB_SRC:src/%.cpp=$(BUILD)/src/%.o)
LIB      := $(BUILD)/libmembrane_contact.a
SHLIB    := $(BUILD)/libmembrane_contact.so

SRV_SRC  := src/server_main.cpp src/http_server.cpp
SRV_OBJ  := $(SRV_SRC:src/%.cpp=$(BUILD)/src/%.o)
SRV_BIN  := $(BUILD)/membrane-service

CLI_SRC  := src/cli_main.cpp
CLI_OBJ  := $(CLI_SRC:src/%.cpp=$(BUILD)/src/%.o)
CLI_BIN  := $(BUILD)/membrane-cli
HTTP_OBJ := $(BUILD)/src/http_server.o

TEST_SRC := tests/test_main.cpp
TEST_OBJ := $(TEST_SRC:tests/%.cpp=$(BUILD)/tests/%.o)
TEST_BIN := $(BUILD)/membrane-tests

EX_SRC   := examples/tooling_link.cpp
EX_OBJ   := $(EX_SRC:examples/%.cpp=$(BUILD)/examples/%.o)
EX_BIN   := $(BUILD)/tooling-link-example

.PHONY: all lib shared service cli test example run static check clean ctypes

all: lib shared service cli test example

$(BUILD)/src/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

$(BUILD)/tests/%.o: tests/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

$(BUILD)/examples/%.o: examples/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

$(LIB): $(LIB_OBJ)
	ar rcs $@ $^

$(SHLIB): $(LIB_OBJ)
	$(CXX) -shared $(LIB_OBJ) -o $@

$(SRV_BIN): $(SRV_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) $(SRV_OBJ) $(LIB) $(LDFLAGS) -o $@

$(CLI_BIN): $(CLI_OBJ) $(HTTP_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) $(CLI_OBJ) $(HTTP_OBJ) $(LIB) $(LDFLAGS) -o $@

$(TEST_BIN): $(TEST_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) $(TEST_OBJ) $(LIB) $(LDFLAGS) -lm -o $@

$(EX_BIN): $(EX_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) $(EX_OBJ) $(LIB) $(LDFLAGS) -o $@

lib: $(LIB)
shared: $(SHLIB)
service: $(SRV_BIN)
cli: $(CLI_BIN)
example: $(EX_BIN)

ctypes: $(SHLIB)
	python3 -I examples/ctypes_client.py "$(SHLIB)"

test: $(TEST_BIN)
	./$(TEST_BIN)

static: $(SRV_BIN).static $(CLI_BIN).static

$(SRV_BIN).static: $(SRV_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) -static $(SRV_OBJ) $(LIB) -o $@

$(CLI_BIN).static: $(CLI_OBJ) $(HTTP_OBJ) $(LIB)
	$(CXX) $(CXXFLAGS) -static $(CLI_OBJ) $(HTTP_OBJ) $(LIB) -o $@

run: $(SRV_BIN)
	MEMBRANE_DATA_DIR=data ./$(SRV_BIN)

check: all
	./$(TEST_BIN)
	scripts/check_rss.sh
	scripts/api_smoke.sh

clean:
	rm -rf $(BUILD)
