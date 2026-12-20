# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
#
#   make build                   build with a local ESP-IDF (IDF_EXPORT)
#   make docker-build            build in the espressif/idf image (rootless docker:
#                                files keep your ownership)
#   make docker-sbom             SPDX SBOM of the last build: build/shieldled_s3.spdx.json
#                                (esp-idf-sbom, installed in the container each run)
#   make flash PORT=/dev/ttyACM0
#   make monitor PORT=/dev/ttyACM0
#   make host-test               .slr codec and tool, SD upload replace, recorder, LED tail, login throttle, Host checks, boot path, ShieldNet start-up, Wi-Fi password rule, button gestures, captive DNS reply tests (host cc + python3; ShieldNet also libsodium >= 1.0.19)

SHELL := /bin/bash

IDF_EXPORT ?= $(HOME)/esp/esp-idf-v6.0/export.sh
IDF_IMAGE  ?= espressif/idf:v6.0
SBOM_TOOL  ?= esp-idf-sbom==1.5.0
BUILD_DIR  ?= build
PORT       ?= /dev/ttyACM0

IDF_ENV = if [ -f "$(IDF_EXPORT)" ]; then . "$(IDF_EXPORT)" >/dev/null 2>&1; fi;

.DEFAULT_GOAL := build
.PHONY: build docker-build docker-sbom flash monitor clean submodules host-test

submodules:
	@test -f components/shieldnet/libshieldnet/shieldnet.cmake || git submodule update --init

build: submodules
	@$(IDF_ENV) idf.py -B "$(BUILD_DIR)" build

docker-build: submodules
	docker run --rm -v "$(CURDIR)":/project -w /project \
		$(IDF_IMAGE) idf.py -B "$(BUILD_DIR)" build

docker-sbom:
	@test -f "$(BUILD_DIR)/project_description.json" || { echo "build first: make docker-build"; exit 1; }
	docker run --rm -v "$(CURDIR)":/project -w /project $(IDF_IMAGE) bash -c \
		'pip install -q "$(SBOM_TOOL)" && python -m esp_idf_sbom create --rem-unused --format spdx-json \
		-o "$(BUILD_DIR)/shieldled_s3.spdx.json" "$(BUILD_DIR)/project_description.json"'

flash: build
	@$(IDF_ENV) idf.py -B "$(BUILD_DIR)" -p "$(PORT)" flash

monitor:
	@$(IDF_ENV) idf.py -B "$(BUILD_DIR)" -p "$(PORT)" monitor

clean:
	rm -rf "$(BUILD_DIR)"

host-test: submodules
	PYTHONDONTWRITEBYTECODE=1 ASAN_OPTIONS=detect_leaks=0 python3 -m unittest discover -s tools -p 'test_*.py' -v
