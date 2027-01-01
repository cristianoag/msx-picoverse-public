######################################################################
# MSX PICOVERSE 2350 Explorer - Aggregate Makefile                   #
#                                                                    #
# Invokes the individual build systems for each Explorer component.  #
# Build order matters because later stages embed artifacts produced  #
# by earlier ones, so the tool target always runs last. The openMSX  #
# add-on does not depend on the other stages.                        #
######################################################################

# Shared version (can be overridden on the command line)
VERSION ?= v2.71

# Sub-project locations
MSX_DIR       := msx
PICO_DIR      := pico/explorer
PICO_BUILD    := $(PICO_DIR)/build
PICO_CONFIG   := $(PICO_BUILD)/CMakeCache.txt
TOOL_DIR      := tool
OPENMSX_DIR   := openmsx
WIFI_CONFIG_DIR := ../wifi/config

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

# Host tests: run by tests/run_tests.ps1, which also writes the test report
# (tests/report/test-report.md, test-report.html and junit.xml).
ifeq ($(OS),Windows_NT)
	POWERSHELL ?= powershell
else
	POWERSHELL ?= pwsh
endif
TEST_DIR    := tests
REPORT_DIR  := $(TEST_DIR)/report

.PHONY: all msx pico wifi-config tool openmsx romupdate smsjoydb test clean

# The ROM database is refreshed first (a failed download only warns and the
# committed romdb.h files are used), then the stages are built in order.
all:
	-"$(MAKE)" romupdate
	"$(MAKE)" tool openmsx

# Compile reviewed joystick metadata offline.
smsjoydb:
	$(PYTHON) -B sms/gen_smsjoydb.py

# Refresh the ROM mapper SHA1 database (pico/explorer/src/romdb/romdb.h, tool/src/romdb.h)
# and the openMSX add-on table derived from the firmware header (romdb.txt)
romupdate:
	$(PYTHON) $(ROMDB_GEN) -o $(PICO_DIR)/src/romdb/romdb.h -o $(TOOL_DIR)/src/romdb.h
	"$(MAKE)" -C $(OPENMSX_DIR) VERSION=$(VERSION) PYTHON=$(PYTHON)

msx:
	"$(MAKE)" -C $(MSX_DIR) VERSION=$(VERSION)

pico: msx
	$(CMAKE) $(CMAKE_GENERATOR_FLAG) $(CMAKE_MAKE_PROGRAM_FLAG) -S $(PICO_DIR) -B $(PICO_BUILD) -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DEXPLORER_VERSION:STRING="$(VERSION)"
	$(CMAKE) --build $(PICO_BUILD)

$(PICO_CONFIG):
	$(CMAKE) $(CMAKE_GENERATOR_FLAG) $(CMAKE_MAKE_PROGRAM_FLAG) -S $(PICO_DIR) -B $(PICO_BUILD) -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DEXPLORER_VERSION:STRING="$(VERSION)"

wifi-config:
	"$(MAKE)" -C $(WIFI_CONFIG_DIR)

tool: pico wifi-config
	"$(MAKE)" -C $(TOOL_DIR) VERSION=$(VERSION)

# openMSX add-on (Tcl script + extension); independent of the other stages.
openmsx:
	"$(MAKE)" -C $(OPENMSX_DIR) VERSION=$(VERSION)

# Runs every host test and writes the report. Tests that inspect build output
# (menu size, MP3 memory budget, PicoAmp image) are skipped when it is missing:
# run "make pico" first for full coverage. Fails if any test fails.
test:
	$(POWERSHELL) -NoProfile -ExecutionPolicy Bypass -File $(TEST_DIR)/run_tests.ps1 -ReportDir $(REPORT_DIR)

clean:
	-"$(MAKE)" -C $(MSX_DIR) clean VERSION=$(VERSION)
	-@$(CMAKE) --build $(PICO_BUILD) --target clean
	-"$(MAKE)" -C $(WIFI_CONFIG_DIR) clean
	-"$(MAKE)" -C $(TOOL_DIR) clean VERSION=$(VERSION)
	-@$(CMAKE) -E rm -rf $(PICO_BUILD)
