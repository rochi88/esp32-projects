# Convenience wrappers around scripts/, same layout as relay_board_api_server.
#
# PORT passes through to the scripts, e.g.:  PORT=/dev/ttyACM1 make deploy
# (without PORT, the first /dev/ttyACM* found is used: the SuperMini's native USB)

export PATH := $(HOME)/.local/bin:$(PATH)

PORT ?= $(firstword $(wildcard /dev/cu.usbmodem* /dev/ttyACM* /dev/cu.usbserial* /dev/ttyUSB*))
export PORT

ESPTOOL ?= $(shell command -v esptool 2>/dev/null || ls -d $(HOME)/.arduino15/packages/esp32/tools/esptool_py/*/esptool 2>/dev/null | sort -V | tail -1)

.PHONY: help setup-env check-env compile deploy deploy-clean monitor flash id flash-id backup erase check-shared clean

help:
	@echo "Setup:"
	@echo "  make setup-env      check + install the toolchain (arduino-cli, esp32 core,"
	@echo "                       DHT library), report connected boards"
	@echo "  make check-env      same checks, but report only -- installs nothing"
	@echo ""
	@echo "Build / flash (ESP32-C3 SuperMini, 4MB flash):"
	@echo "  make compile        compile into build/"
	@echo "  make deploy         compile -> upload to PORT"
	@echo "  make deploy-clean   erase whole flash -> upload (wipes NH3 calibration)"
	@echo "  make monitor        serial monitor on PORT (115200); type 'info' + Enter"
	@echo "  make flash          deploy + monitor"
	@echo ""
	@echo "Device:"
	@echo "  make id             this board's node ID (its factory MAC), no flashing needed"
	@echo "  make flash-id       chip type + flash size of the board on PORT"
	@echo "  make backup         save the board's full flash to backups/"
	@echo "  make erase          erase the whole flash"
	@echo ""
	@echo "  make check-shared   check node_protocol.* / sensor.* match arduino_freeRTOS/shared/"
	@echo "  make clean          remove build/"
	@echo ""
	@echo "PORT=$(PORT)"

setup-env:
	./scripts/setup_env.sh

check-env:
	./scripts/setup_env.sh --check

compile:
	./scripts/deploy.sh --compile-only

deploy:
	./scripts/deploy.sh

deploy-clean:
	./scripts/deploy.sh --erase

monitor:
	arduino-cli monitor -p $(PORT) --config baudrate=115200

flash: deploy monitor

# The node ID is the chip's factory MAC with the colons removed, lower case.
id:
	@$(ESPTOOL) --port $(PORT) read-mac 2>&1 | awk '/^MAC:/ {mac=$$2} END {if (mac == "") exit 1; id=mac; gsub(":", "", id); print "MAC: " toupper(mac); print "ID:  " tolower(id)}'

flash-id:
	$(ESPTOOL) --port $(PORT) flash-id

backup:
	@mkdir -p backups
	$(ESPTOOL) --port $(PORT) read-flash 0 ALL backups/flash-$$(date +%Y%m%d-%H%M%S).bin

erase:
	$(ESPTOOL) --port $(PORT) erase-flash

check-shared:
	../shared/sync.sh --check

clean:
	rm -rf build
