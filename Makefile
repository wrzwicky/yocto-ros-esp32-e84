
# physical cores
NPROCS ?= $(shell lscpu -b -p=Core,Socket | grep '^[0-9]' | sort -u | wc -l)

USB ?= /dev/serial/by-id/usb-Cypress_Semiconductor_KitProg3_CMSIS-DAP_13150D98012D2400-if02
 
# every rule named word-word in this file
TARGETS := $(shell sed -n 's/^\([[:alnum:]_]*-[[:alnum:]_]*\):.*/\1/p' $(firstword $(MAKEFILE_LIST)))
PIO ?= $(HOME)/.platformio/penv/bin/pio

check-e84: mtb_shared/core-make e84_robot/build/.e84_check_passed

mtb_shared/core-make:
	# download libs for E84 subproject
	$(MAKE) -C e84_robot getlibs

# 'make check' fails if getlibs hasn't been run yet, so we must
# hope installation is sufficient for that.
e84_robot/build/.e84_check_passed:
	$(MAKE) -C e84_robot/proj_cm33_s check
	$(MAKE) -C e84_robot/proj_cm33_ns check
	$(MAKE) -C e84_robot/proj_cm55 check
	touch $@

build-e84: check-e84 e84_robot/proj_cm33_ns/source/network_credentials.h
	$(MAKE) -C e84_robot build -j$(NPROCS)

e84_robot/proj_cm33_ns/source/network_credentials.h:
	$(error $@ is missing; see example file in that dir for instructions.)

clean-e84:
	$(MAKE) -C e84_robot clean

program-e84:
	$(MAKE) -C e84_robot program

watch-e84:
	@echo 'caption always "Quit: Ctrl-A K y | log: pse84-serial.log"' > .screenrc-serial
	screen -c .screenrc-serial -L -Logfile ./pse84-serial.log $(USB) 115200

libs-e84:
	$(MAKE) -C e84_robot modlibs

config-e84:
	$(MAKE) -C e84_robot config

ai-e84:
	$(MAKE) -C e84_robot ai-configurator

build-esp32:
	$(PIO) run -d esp32_robot

program-esp32:
	$(PIO) run -d esp32_robot -t upload

watch-esp32:
	$(PIO) device monitor -d esp32_robot



# ---- two-word dispatch: no edits needed below ----
W1 := $(word 1,$(MAKECMDGOALS))
W2 := $(word 2,$(MAKECMDGOALS))
MATCH := $(filter $(W1)-$(W2) $(W2)-$(W1),$(TARGETS))

ifeq ($(MAKECMDGOALS),)
.DEFAULT_GOAL := help
else
ifneq ($(words $(MAKECMDGOALS))/$(words $(MATCH)),2/1)
$(error No single target for "$(MAKECMDGOALS)". Available: $(TARGETS))
endif
$(W1): $(MATCH)
	@:
$(W2):
	@:
endif

define USAGE
Weird little helper for working sub-projects. Give two words in any order to run that task.

Usage: make <verb> <noun>
  verbs: build, program, watch, config, ai, check, libs
  nouns: e84, esp32
Available combos: $(TARGETS)
  make e84 serial    open the serial console (Ctrl-A K to quit)
endef

help:
	$(info $(USAGE))
	@:

.PHONY: help $(TARGETS) $(MAKECMDGOALS)
