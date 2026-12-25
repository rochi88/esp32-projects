# Convenience wrapper around idf.py (ESP-IDF >= 5.4).
#
# Every firmware target runs idf.py through the first of these that works:
#   1. idf.py already on PATH (you ran `. $IDF_PATH/export.sh`)
#   2. a local ESP-IDF checkout: $(IDF_EXPORT) is sourced automatically
#   3. the official Docker image $(IDF_IMAGE): no install needed
# Force one with USE_DOCKER=1 (or USE_DOCKER=0 to fail if there is no local IDF).
SHELL      := /bin/bash
IDF_IMAGE  ?= espressif/idf:v5.4.1
PORT       ?= /dev/ttyACM0
BAUD       ?= 921600
TARGET     := esp32s3
IDF_EXPORT ?= $(firstword $(wildcard $(IDF_PATH)/export.sh $(HOME)/esp/esp-idf/export.sh $(HOME)/esp/v5.4*/esp-idf/export.sh))

# Docker: pass the serial port through (with its group) when it exists, and
# a TTY when there is one (needed by monitor and menuconfig).
DOCKER_DEV  = $(if $(wildcard $(PORT)),--device $(PORT) --group-add $$(stat -c %g $(PORT)))
DOCKER      = docker run --rm $$([ -t 0 ] && echo -it) $(DOCKER_DEV) \
              -v $(CURDIR):/project -w /project -u $$(id -u):$$(id -g) -e HOME=/tmp $(IDF_IMAGE)

ifeq ($(USE_DOCKER),1)
  IDF_MODE := docker
else ifneq ($(shell command -v idf.py 2>/dev/null),)
  IDF_MODE := path
else ifneq ($(IDF_EXPORT),)
  IDF_MODE := export
else ifeq ($(USE_DOCKER),0)
  $(error No local ESP-IDF found: source export.sh, set IDF_PATH, or drop USE_DOCKER=0)
else
  IDF_MODE := docker
endif

IDF_path   := idf.py
IDF_export := . $(IDF_EXPORT) >/dev/null && idf.py
IDF_docker := $(DOCKER) idf.py
IDF        := $(IDF_$(IDF_MODE))
IDF_PORT   := -p $(PORT) -b $(BAUD)

.DEFAULT_GOAL := help
.PHONY: help info test set-target build docker-build flash app-flash monitor \
        flash-monitor menuconfig size erase fullclean clean

help:
	@echo "ESP32-S3 CAM person watcher (idf.py via: $(IDF_MODE))"
	@echo ""
	@echo "  make test           host unit tests (g++ only, no ESP-IDF)"
	@echo "  make set-target     idf.py set-target $(TARGET) (first time / after fullclean)"
	@echo "  make menuconfig     configure Wi-Fi, webhook, pins, thresholds"
	@echo "  make build          build firmware"
	@echo "  make flash          build + flash bootloader, partitions, app to $(PORT)"
	@echo "  make app-flash      flash only the app partition (faster)"
	@echo "  make monitor        serial monitor on $(PORT) (Ctrl+] to quit)"
	@echo "  make flash-monitor  flash then monitor"
	@echo "  make size           firmware size summary"
	@echo "  make erase          erase the whole flash (wipes NVS / Wi-Fi settings)"
	@echo "  make fullclean      idf.py fullclean (drops build/, keeps sdkconfig)"
	@echo "  make clean          remove build/ and build-host/"
	@echo "  make info           show which ESP-IDF / port will be used"
	@echo ""
	@echo "  Vars: PORT=$(PORT) BAUD=$(BAUD) USE_DOCKER=1|0 IDF_IMAGE=$(IDF_IMAGE)"

info:
	@echo "mode:       $(IDF_MODE)"
	@echo "idf.py:     $(IDF)"
	@echo "IDF_EXPORT: $(or $(IDF_EXPORT),-)"
	@echo "port:       $(PORT) $(if $(wildcard $(PORT)),(present),(not found))"
	@$(IDF) --version

test:
	@mkdir -p build-host
	g++ -std=c++17 -Wall -Wextra -O1 -o build-host/host_test \
	  test/host_test.cc main/image_ops.cc main/watcher.cc main/gfx.cc main/status_light.cc
	./build-host/host_test

# First build: create sdkconfig from sdkconfig.defaults for $(TARGET).
# (Not `set-target`: it forces a fullclean, which refuses a half-made build/.)
sdkconfig:
	$(IDF) -DIDF_TARGET=$(TARGET) reconfigure

set-target:
	$(IDF) set-target $(TARGET)

build: sdkconfig
	$(IDF) build

# Kept for compatibility: same as `make build USE_DOCKER=1`.
docker-build:
	$(MAKE) build USE_DOCKER=1

flash: sdkconfig
	$(IDF) $(IDF_PORT) flash

app-flash: sdkconfig
	$(IDF) $(IDF_PORT) app-flash

monitor:
	$(IDF) -p $(PORT) monitor

flash-monitor: sdkconfig
	$(IDF) $(IDF_PORT) flash monitor

menuconfig: sdkconfig
	$(IDF) menuconfig

size: sdkconfig
	$(IDF) size

erase:
	$(IDF) $(IDF_PORT) erase-flash

fullclean:
	$(IDF) fullclean

clean:
	rm -rf build build-host
