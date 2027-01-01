######################################################################
# MSX PICOVERSE 2350 multiROM - Aggregate Makefile                   #
# (c) 2026 Cristiano Goncalves										 #
# The Retro Hacker													 #
#                                                                    #
# Invokes the individual build systems for each multiROM component.  #
# Build order matters because later stages embed artifacts produced  #
# by earlier ones, so the tool target always runs last.              #
######################################################################

# Shared version (can be overridden on the command line)
VERSION ?= v2.67

# Sub-project locations
MSX_DIR       := msx
PICO_DIR      := pico/multirom
PICO_BUILD    := $(PICO_DIR)/build
PICO_CONFIG   := $(PICO_BUILD)/CMakeCache.txt
TOOL_DIR      := tool

# CMake options
CMAKE ?= c:/Users/Cristiano/.pico-sdk/cmake/v3.29.9/bin/cmake
# Use Ninja on Windows to avoid NMake and missing MinGW make.
ifeq ($(OS),Windows_NT)
	CMAKE_GENERATOR ?= Ninja
	CMAKE_MAKE_PROGRAM ?= C:/Users/Cristiano/.pico-sdk/ninja/v1.12.1/ninja.exe
else
	CMAKE_GENERATOR ?=
endif
CMAKE_GENERATOR_FLAG := $(if $(CMAKE_GENERATOR),-G "$(CMAKE_GENERATOR)",)
CMAKE_BUILD_TYPE ?= Release
CMAKE_MAKE_PROGRAM_FLAG := $(if $(CMAKE_MAKE_PROGRAM),-DCMAKE_MAKE_PROGRAM="$(CMAKE_MAKE_PROGRAM)",)

# ROM database generator (downloads the latest softwaredb from Vampier's ROM DB)
PYTHON ?= python
ROMDB_GEN := ../tools/gen_romdb.py

.PHONY: all msx pico tool romupdate clean

# The ROM database is refreshed first (a failed download only warns and the
# committed romdb.h is used), then the stages are built in order.
all:
	-"$(MAKE)" romupdate
	"$(MAKE)" tool

# Refresh the ROM mapper SHA1 database (tool/src/romdb.h)
romupdate:
	$(PYTHON) $(ROMDB_GEN) -o $(TOOL_DIR)/src/romdb.h

msx:
	"$(MAKE)" -C $(MSX_DIR) VERSION=$(VERSION)

pico: msx $(PICO_CONFIG)
	$(CMAKE) --build $(PICO_BUILD)

$(PICO_CONFIG):
	$(CMAKE) $(CMAKE_GENERATOR_FLAG) $(CMAKE_MAKE_PROGRAM_FLAG) -S $(PICO_DIR) -B $(PICO_BUILD) -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE)

tool: pico
	"$(MAKE)" -C $(TOOL_DIR) VERSION=$(VERSION)

clean:
	-"$(MAKE)" -C $(MSX_DIR) clean VERSION=$(VERSION)
	-@$(CMAKE) --build $(PICO_BUILD) --target clean
	-"$(MAKE)" -C $(TOOL_DIR) clean VERSION=$(VERSION)
	-@$(CMAKE) -E rm -rf $(PICO_BUILD)
