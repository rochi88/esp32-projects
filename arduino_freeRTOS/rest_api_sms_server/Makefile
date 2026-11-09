# Convenience wrappers around scripts/, same layout as relay_board_api_server.
#
# PORT passes through to the scripts, e.g.:  PORT=/dev/ttyUSB1 make deploy
# (without PORT, the first /dev/ttyUSB* / /dev/ttyACM* found is used)
#
# API targets take IP, TO, ID and MS, e.g.:  make sms IP=192.168.1.50 TO=+8801700000000

export PATH := $(HOME)/.local/bin:$(PATH)

PORT ?= $(firstword $(wildcard /dev/cu.usbmodem* /dev/cu.usbserial* /dev/ttyACM* /dev/ttyUSB*))
export PORT

# Board address (printed on the serial monitor at boot)
IP ?=
TO ?=
ID ?= 1
MS ?= 1000
NODE ?=
CURL := curl -sS -w '\n'
JSON := -H 'Content-Type: application/json'

ESPTOOL ?= $(shell command -v esptool 2>/dev/null || ls -d $(HOME)/.arduino15/packages/esp32/tools/esptool_py/*/esptool 2>/dev/null | sort -V | tail -1)

.PHONY: help setup-env check-env compile deploy deploy-clean monitor flash flash-id backup erase sms status need-ip relays relay-on relay-off relay-toggle relay-pulse all-off sensors rules alerts nodes node check-shared clean

help:
	@echo "Setup:"
	@echo "  make setup-env      check + install the toolchain (arduino-cli, esp32 core,"
	@echo "                       libraries), report connected boards"
	@echo "  make check-env      same checks, but report only -- installs nothing"
	@echo ""
	@echo "Build / flash (ESP32-WROVER-B, 4MB flash, partitions.csv):"
	@echo "  make compile        compile into build/"
	@echo "  make deploy         compile -> upload to PORT"
	@echo "  make deploy-clean   erase whole flash -> upload (needed after changing"
	@echo "                       partitions.csv; wipes saved data on the board)"
	@echo "  make monitor        serial monitor on PORT (115200); shows PSRAM size at boot"
	@echo "  make flash          deploy + monitor"
	@echo ""
	@echo "Device:"
	@echo "  make flash-id       chip type + flash size of the board on PORT"
	@echo "  make backup         save the board's full flash to backups/"
	@echo "  make erase          erase the whole flash"
	@echo ""
	@echo "API:"
	@echo "  make sms            queue a real SMS, e.g. make sms IP=<device-ip> TO=+8801700000000"
	@echo "  make status         queued/sent/failed counts + ESP-NOW link, e.g. make status IP=<device-ip>"
	@echo ""
	@echo "Relay board over ESP-NOW (all take IP=<this board's ip>):"
	@echo "  make relays         last reported relay states"
	@echo "  make relay-on       turn relay ID on (also relay-off, relay-toggle)"
	@echo "  make relay-pulse    relay ID on, then off after MS milliseconds"
	@echo "  make all-off        turn all relays off"
	@echo "  make sensors        DHT22 readings from both boards"
	@echo "  make rules          relay rules (set with POST /rule, see README)"
	@echo "  make alerts         SMS alert settings (set with POST /alerts, see README)"
	@echo ""
	@echo "Weather nodes over ESP-NOW (IP=<this board's ip>):"
	@echo "  make nodes          every node: ID, location, online, last reading"
	@echo "  make node NODE=<id> one node, e.g. make node NODE=246f28aabbcc"
	@echo ""
	@echo "  make check-shared   check the shared files match arduino_freeRTOS/shared/"
	@echo ""
	@echo "  make clean          remove build/"
	@echo ""
	@echo "PORT=$(PORT)  IP=$(IP)  TO=$(TO)  ID=$(ID)  MS=$(MS)"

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

flash-id:
	$(ESPTOOL) --port $(PORT) flash-id

backup:
	@mkdir -p backups
	$(ESPTOOL) --port $(PORT) --baud 921600 read-flash 0 ALL backups/flash-$$(date +%Y%m%d-%H%M%S).bin

erase:
	$(ESPTOOL) --port $(PORT) erase-flash

sms:
	@test -n "$(IP)" && test -n "$(TO)" || { echo "usage: make sms IP=<device-ip> TO=<phone number>" >&2; exit 1; }
	curl -sS -w '\n' -X POST http://$(IP)/data -H 'Content-Type: application/json' -d '{"sensor": "$(TO)"}'

status:
	@test -n "$(IP)" || { echo "usage: make status IP=<device-ip>" >&2; exit 1; }
	curl -sS -w '\n' http://$(IP)/status

need-ip:
	@test -n "$(IP)" || { echo "set IP=<device-ip>" >&2; exit 1; }

relays: need-ip
	$(CURL) http://$(IP)/relays

relay-on: need-ip
	$(CURL) -X POST http://$(IP)/relay $(JSON) -d '{"id": $(ID), "state": "on"}'

relay-off: need-ip
	$(CURL) -X POST http://$(IP)/relay $(JSON) -d '{"id": $(ID), "state": "off"}'

relay-toggle: need-ip
	$(CURL) -X POST http://$(IP)/relay $(JSON) -d '{"id": $(ID), "state": "toggle"}'

relay-pulse: need-ip
	$(CURL) -X POST http://$(IP)/relay $(JSON) -d '{"id": $(ID), "pulse_ms": $(MS)}'

all-off: need-ip
	$(CURL) -X POST http://$(IP)/relays $(JSON) -d '{"state": "off"}'

sensors: need-ip
	$(CURL) http://$(IP)/sensors

rules: need-ip
	$(CURL) http://$(IP)/rules

alerts: need-ip
	$(CURL) http://$(IP)/alerts

nodes: need-ip
	$(CURL) http://$(IP)/nodes

node: need-ip
	@test -n "$(NODE)" || { echo "usage: make node IP=<device-ip> NODE=<node id>" >&2; exit 1; }
	$(CURL) "http://$(IP)/node?id=$(NODE)"

check-shared:
	../shared/sync.sh --check

clean:
	rm -rf build
