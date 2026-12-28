# Amiga 500 for the Tanmatsu: esp32ami's Amiga 500.
#
#   make build DEVICE=tanmatsu [RELEASE=1]     patches core/ first (tools/get-core.sh)
#   make build DEVICE=tanmatsu RELEASE=1 TEST=1  a test build beside the released app (test.amiga)
#   make build DEVICE=tanmatsu RELEASE=1 TEST=1 LEAVE=20  the same, and it leaves by itself after 20 s
#   make build DEVICE=tanmatsu RELEASE=1 TEST=1 STATE=1   the save state test: loads a state, notes, leaves
#   make install DEVICE=tanmatsu [RELEASE=1]   into AppFS, over badgelink
#   make install-sd DEVICE=tanmatsu [RELEASE=1]  onto the SD card, over badgelink
#   make uninstall-appfs                       the launcher's AppFS copy away (after install-sd)
#   make run DEVICE=tanmatsu
#   make hosttest                              the PC checks (hosttest/; make build first)
#
# The app goes on the badge over badgelink, not over a serial port.

# Device parameters
DEVICE ?= tanmatsu
PORT ?= /dev/ttyACM0

# Application metadata (see metadata/metadata.json)
APP_SLUG ?= com.annejan.amiga
APP_TITLE ?= Amiga 500
# The revision: metadata/metadata.json's (the launcher keeps an AppFS copy
# of an app from the app repository until its revision changes)
APP_REVISION ?= $(shell sed -n 's/^ *"revision": *\([0-9]*\).*/\1/p' metadata/metadata.json)
APP_EXECUTABLE ?= amiga500.bin
APP_DIR ?= /int/apps/$(APP_SLUG)

# badgelink: a clone of esp32-component-badgelink with its tools installed
# (make badgelink), or BADGELINK=<another clone>
BADGELINK ?= badgelink
BADGELINK_TOOLS := $(abspath $(BADGELINK))/tools

# Build parameters
# RELEASE=1: no log, crash report or other debugging aids (sdkconfigs/release
# and AMIGA_RELEASE in the code), in a build folder of its own.
RELEASE ?= 0
ifeq ($(RELEASE), 1)
VARIANT := -release
VARIANT_SDKCONFIG := ;sdkconfigs/release
endif
# TEST=1: a test build that stands beside the released app: its own name in
# the launcher, and its own folder on the card for what it writes (the last
# choices, save states, the CD machines' memory): /sd/amiga-test. Kickstarts,
# disks and hard disks are read from /sd/amiga as always.
TEST ?= 0
ifeq ($(TEST), 1)
APP_SLUG := test.amiga
APP_TITLE := Amiga menu test
VARIANT := -test$(VARIANT)
endif
# LEAVE=<seconds>, with TEST=1: a test build that leaves by itself. After so
# many seconds the power button's event goes to the question that waits, and
# the app leaves by its own way. A release build has no script, so with
# nobody at the badge this is its only way out without a key. In a build
# folder of its own; never a build for a player.
LEAVE ?= 0
ifneq ($(LEAVE), 0)
ifneq ($(TEST), 1)
$(error LEAVE=$(LEAVE) is for a test build: add TEST=1)
endif
VARIANT := $(VARIANT)-leave
endif
# STATE=1, with TEST=1: the save state test. The build loads the state
# <disk>-1.ast in /sd/amiga-test/state-test by itself (a copy of a state that
# a released version wrote), writes what it found to
# /sd/amiga-test/state-test.txt and the Amiga's picture to state-test.raw,
# and leaves. In a build folder of its own; never a build for a player.
STATE ?= 0
ifneq ($(STATE), 0)
ifneq ($(TEST), 1)
$(error STATE=$(STATE) is for a test build: add TEST=1)
endif
APP_TITLE := Amiga state test
VARIANT := $(VARIANT)-state
endif
IDF_VERSION ?= v6.0.2
BUILD ?= build/$(DEVICE)$(VARIANT)
FAT ?= 0
SDKCONFIG_DEFAULTS ?= sdkconfigs/general;sdkconfigs/$(DEVICE)$(VARIANT_SDKCONFIG)
SDKCONFIG ?= sdkconfig_$(DEVICE)$(VARIANT)

# SDK
IDF_PATH ?= $(shell if [ -f .IDF_PATH ]; then cat .IDF_PATH; elif [ -d "`pwd`/esp-idf" ]; then echo "`pwd`/esp-idf"; else echo '$(HOME)/.espressif/$(IDF_VERSION)/esp-idf'; fi)
IDF_TOOLS_PATH ?= $(shell if [ -f .IDF_TOOLS_PATH ]; then cat .IDF_TOOLS_PATH; elif [ -d "`pwd`/esp-idf-tools" ]; then echo "`pwd`/esp-idf-tools"; else echo '$(HOME)/.espressif/tools'; fi)
IDF_SOURCE ?= $(shell if [ -f .IDF_PATH ] || [ -d "`pwd`/esp-idf" ]; then echo '$(IDF_PATH)/export.sh'; else echo '$(HOME)/.espressif/tools/activate_idf_$(IDF_VERSION).sh'; fi)
IDF_EXPORT_QUIET ?= 1
IDF_GITHUB_ASSETS ?= dl.espressif.com/github_assets
IDF_INSTALL_PATH ?= $(shell echo `pwd`/esp-idf)
IDF_INSTALL_TOOLS_PATH ?= $(shell echo `pwd`/esp-idf-tools)

MAKEFLAGS += --silent
SHELL := /usr/bin/env bash


####

# Set IDF_TARGET based on device name

ifeq ($(DEVICE), tanmatsu)
IDF_TARGET ?= esp32p4
else
$(error "The Amiga emulator only runs on the Tanmatsu: DEVICE=tanmatsu")
endif

IDF_PARAMS := -B $(BUILD) -DDEVICE=$(DEVICE) -DSDKCONFIG_DEFAULTS="$(SDKCONFIG_DEFAULTS)" -DSDKCONFIG=$(SDKCONFIG) -DIDF_TARGET=$(IDF_TARGET) -DFAT=$(FAT) -DAMIGA_RELEASE=$(RELEASE) -DAMIGA_TEST=$(TEST) -DAMIGA_TEST_LEAVE=$(LEAVE) -DAMIGA_TEST_STATE=$(STATE)

#####

export IDF_TOOLS_PATH
export IDF_GITHUB_ASSETS

# General targets

.PHONY: all
all: build

# The emulator: copies of the submodules' components with patches/ applied
.PHONY: core
core:
	tools/get-core.sh

# Badgelink
.PHONY: badgelink
badgelink:
	rm -rf badgelink
	git clone https://github.com/badgeteam/esp32-component-badgelink.git badgelink
	cd badgelink/tools; ./install.sh

.PHONY: check-badgelink
check-badgelink:
	if [ ! -x "$(BADGELINK_TOOLS)/badgelink.sh" ]; then \
		echo "No badgelink in $(BADGELINK): run make badgelink, or give BADGELINK=<a clone>" >&2; exit 1; \
	fi

.PHONY: install
install: build install-metadata
	cd "$(BADGELINK_TOOLS)"; ./badgelink.sh appfs upload $(APP_SLUG) "$(APP_TITLE)" $(APP_REVISION) $(abspath $(BUILD))/application.bin

# Install on the SD card instead of in AppFS. The launcher lists the app from
# $(SD_APP_DIR) and copies the binary into AppFS when it starts; with
# "Auto-cleanup AppFS" on, it makes room by removing such a copy of another
# app. BIN= names another binary, such as a release download. "fs mkdir" on
# a folder that exists makes badgelink time out, hence "fs stat" first.
# The launcher does not replace a copy that is in AppFS already: after a new
# binary on the card, make uninstall-appfs, or the launcher starts the old
# copy.
SD_APP_DIR ?= /sd/apps/$(APP_SLUG)
BIN ?= $(BUILD)/application.bin
.PHONY: install-sd
install-sd: $(if $(filter $(BUILD)/application.bin,$(BIN)),build) check-badgelink
	cd "$(BADGELINK_TOOLS)"; \
	for dir in /sd/apps $(SD_APP_DIR); do \
		./badgelink.sh fs stat $$dir > /dev/null 2>&1 || ./badgelink.sh fs mkdir $$dir; \
	done; \
	for f in metadata.json icon16.png icon32.png icon64.png; do \
		./badgelink.sh fs upload $(SD_APP_DIR)/$$f $(CURDIR)/metadata/$$f; \
	done; \
	./badgelink.sh fs upload $(SD_APP_DIR)/$(APP_EXECUTABLE) $(abspath $(BIN))

# Removes the AppFS copy and the metadata in $(APP_DIR) of "make install" (or
# of an older version). The app on the SD card stays; the launcher copies
# it into AppFS again when it starts it.
.PHONY: uninstall-appfs
uninstall-appfs: check-badgelink
	cd "$(BADGELINK_TOOLS)"; \
	./badgelink.sh appfs delete $(APP_SLUG) || true; \
	for f in metadata.json icon16.png icon32.png icon64.png; do \
		./badgelink.sh fs delete $(APP_DIR)/$$f || true; \
	done; \
	./badgelink.sh fs rmdir $(APP_DIR) || true

.PHONY: install-metadata
install-metadata: check-badgelink
	cd "$(BADGELINK_TOOLS)"; \
	./badgelink.sh fs mkdir $(APP_DIR) || true; \
	for f in metadata.json icon16.png icon32.png icon64.png; do \
		./badgelink.sh fs upload $(APP_DIR)/$$f $(CURDIR)/metadata/$$f; \
	done

.PHONY: run
run: check-badgelink
	cd "$(BADGELINK_TOOLS)"; ./badgelink.sh start $(APP_SLUG)

# The PC checks of the core, the port's plain-C parts and the menu (hosttest/).
# They use PAX as an ESP-IDF build fetched it into managed_components/.
.PHONY: hosttest
hosttest: core
	if [ ! -d managed_components/robotman2412__pax-gfx ]; then \
		echo "No managed_components/robotman2412__pax-gfx: make build DEVICE=tanmatsu first (it fetches PAX)" >&2; \
		exit 1; \
	fi
	$(MAKE) -C hosttest -j8

# Preparation

.PHONY: prepare
prepare: sdk

.PHONY: submodules
submodules: 
	if [ ! -f .submodules_update_done ]; then \
		echo "Updating submodules"; \
		git submodule update --init --recursive; \
		touch .submodules_update_done; \
	fi

.PHONY: sdk
sdk:
	if test -d "$(IDF_INSTALL_PATH)"; then echo -e "ESP-IDF target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	if test -d "$(IDF_INSTALL_TOOLS_PATH)"; then echo -e "ESP-IDF tools target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	git clone --recursive --branch "$(IDF_VERSION)" https://github.com/espressif/esp-idf.git "$(IDF_INSTALL_PATH)" --depth=1 --shallow-submodules
	cd "$(IDF_INSTALL_PATH)"; git submodule update --init --recursive
	cd "$(IDF_INSTALL_PATH)"; bash install.sh all

.PHONY: eim-sdk
eim-sdk:
	eim install --do-not-track true -i $(IDF_VERSION)

.PHONY: check-sdk
check-sdk:
	@if test -d $(IDF_PATH); then \
		printf '%s\n' "ESP-IDF $(IDF_VERSION) found!"; \
	else \
		printf 'ESP-IDF SDK not found. %s\n' "Please install ESP-IDF $(IDF_VERSION), either by running 'make prepare' (installs to this folder) or 'make eim-sdk' (installs using Espressif installation manager) or if manually installed set the IDF_PATH and IDF_TOOLS_PATH environment variables or create files .IDF_PATH and .IDF_TOOLS_PATH in this folder containing the paths." >&2; \
		exit 1; \
	fi

.PHONY: print-sdk
print-sdk:
	echo "ESP-IDF path:               $(IDF_PATH)"
	echo "ESP-IDF tools:              $(IDF_TOOLS_PATH)"
	echo "ESP-IDF source command:     $(IDF_SOURCE)"
	echo "ESP-IDF installation path:  $(IDF_INSTALL_PATH)"
	echo "ESP-IDF installation tools: $(IDF_INSTALL_TOOLS_PATH)"

.PHONY: reinstallsdk
reinstallsdk:
	cd "$(IDF_PATH)"; bash install.sh all

.PHONY: removesdk
removesdk:
	rm -rf "$(IDF_PATH)"
	rm -rf "$(IDF_TOOLS_PATH)"

.PHONY: refreshsdk
refreshsdk: removesdk sdk

.PHONY: menuconfig
menuconfig:
	source "$(IDF_SOURCE)" && idf.py menuconfig -DDEVICE=$(DEVICE) -DSDKCONFIG_DEFAULTS="$(SDKCONFIG_DEFAULTS)" -DSDKCONFIG=$(SDKCONFIG) -DIDF_TARGET=$(IDF_TARGET)
	
# Cleaning

.PHONY: clean
clean:
	rm -rf $(BUILD)
	rm -f .submodules_update_done
	rm -rf managed_components
	rm -f sdkconfig_*

.PHONY: fullclean
fullclean: clean
	rm -rf build core hosttest/build
	rm -f sdkconfig_*
	rm -f sdkconfig
	rm -f sdkconfig.old
	rm -f sdkconfig.ci
	rm -f sdkconfig.defaults

# Check if build environment is set up correctly
.PHONY: checkbuildenv
checkbuildenv:
	if [ -z "$(IDF_PATH)" ]; then echo "IDF_PATH is not set!"; exit 1; fi
	if [ -z "$(IDF_TOOLS_PATH)" ]; then echo "IDF_TOOLS_PATH is not set!"; exit 1; fi

# Building

.PHONY: build
build: check-sdk icons checkbuildenv core sdkconfig-fresh
	source "$(IDF_SOURCE)" >/dev/null && idf.py $(IDF_PARAMS) build
	python3 -I tools/check-page-tail.py $(BUILD)/application.bin

# An sdkconfig older than one of its defaults files goes: ESP-IDF reads the
# defaults only when it makes the sdkconfig, so a changed sdkconfigs/* would
# not reach a build that has one (0.6.0's local release build kept the
# 68000 fixed that way)
.PHONY: sdkconfig-fresh
sdkconfig-fresh:
	@for d in $(subst ;, ,$(SDKCONFIG_DEFAULTS)); do \
		if [ -f "$(SDKCONFIG)" ] && [ "$$d" -nt "$(SDKCONFIG)" ]; then \
			echo "$$d is newer than $(SDKCONFIG): made again"; rm -f "$(SDKCONFIG)"; break; \
		fi; \
	done

.PHONY: reconfigure
reconfigure: check-sdk checkbuildenv core
	source "$(IDF_SOURCE)" >/dev/null && idf.py $(IDF_PARAMS) reconfigure

# Hardware

.PHONY: flash
flash: build
	source "$(IDF_SOURCE)" && \
	idf.py $(IDF_PARAMS) flash -p $(PORT)

.PHONY: flashmonitor
flashmonitor: build
	source "$(IDF_SOURCE)" && \
	idf.py $(IDF_PARAMS) flash -p $(PORT) monitor

.PHONY: prepappfs
prepappfs:
	source "$(IDF_SOURCE)" && \
	python3 managed_components/badgeteam__appfs/tools/appfs_generate.py \
	8192000 \
	appfs.bin

.PHONY: erase
erase:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) erase-flash -p $(PORT)

.PHONY: monitor
monitor:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) monitor -p $(PORT)

.PHONY: openocd
openocd:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) openocd

.PHONY: openocdftdi
openocdftdi:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) openocd --openocd-commands "-f board/esp32p4-ftdi.cfg"

.PHONY: gdb
gdb:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdb

.PHONY: gdbgui
gdbgui:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdbgui

.PHONY: gdbtui
gdbtui:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) gdbtui

# Tools

.PHONY: size
size:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size

.PHONY: size-components
size-components:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size-components

.PHONY: size-files
size-files:
	source "$(IDF_SOURCE)" && idf.py $(IDF_PARAMS) size-files

.PHONY: efuse
efuse:
	$(IDF_PATH)/components/efuse/efuse_table_gen.py --idf_target esp32p4 $(IDF_PATH)/components/efuse/esp32p4/esp_efuse_table.csv main/esp_efuse_custom_table.csv

# Formatting

.PHONY: format
format:
	find main/ -iname '*.h' -o -iname '*.c' -o -iname '*.cpp' | xargs clang-format -i

# Re-compile protobuf files
# If you are an end user, you do not need to run this;
# the output files are already there in the repository.

.PHONY: compile-protobuf
compile-protobuf:
	protoc --pyi_out=tools --python_out=tools badgelink.proto
	python3 main/badgelink/nanopb/generator/nanopb_generator.py -D main/badgelink -f badgelink.options badgelink.proto

# Take all svg files from main/static/icons and put them in main/fat/icons as png using tools/connvert.sh
ICONS_SRC := $(wildcard main/static/icons/*.svg)
ICONS_DST := $(patsubst main/static/icons/%.svg,main/fat/icons/%.png,$(ICONS_SRC))

.PHONY: icons
icons: $(ICONS_DST)

main/fat/icons/%.png: main/static/icons/%.svg
	mkdir -p main/fat/icons
	tools/convert.sh $< $@
	
# Build all targets
.PHONY: buildall
buildall:
	$(MAKE) build DEVICE=tanmatsu
	$(MAKE) build DEVICE=tanmatsu RELEASE=1

# Vscode
.PHONY: vscode
vscode:
	rm -rf .vscode
	cp -r .vscode.template .vscode
