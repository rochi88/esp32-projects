# Convenience wrapper. Firmware builds use ESP-IDF >= 5.4 (idf.py), either
# installed locally or through the official Docker image (no install needed).
IDF_IMAGE ?= espressif/idf:v5.4.1
PORT      ?= /dev/ttyACM0
DOCKER     = docker run --rm -v $(CURDIR):/project -w /project -u $$(id -u):$$(id -g) -e HOME=/tmp $(IDF_IMAGE)

.PHONY: help test build docker-build flash monitor menuconfig clean

help:
	@echo "make test          host unit tests (g++ only)"
	@echo "make build         idf.py build (local ESP-IDF)"
	@echo "make docker-build  idf.py build inside $(IDF_IMAGE)"
	@echo "make flash         idf.py -p $(PORT) flash monitor (local ESP-IDF)"
	@echo "make menuconfig    configure Wi-Fi, pins, thresholds"

test:
	@mkdir -p build-host
	g++ -std=c++17 -Wall -Wextra -O1 -o build-host/host_test \
	  test/host_test.cc main/image_ops.cc main/watcher.cc main/gfx.cc main/status_light.cc
	./build-host/host_test

build:
	idf.py build

docker-build:
	$(DOCKER) idf.py build

flash:
	idf.py -p $(PORT) flash monitor

menuconfig:
	idf.py menuconfig

clean:
	rm -rf build build-host
