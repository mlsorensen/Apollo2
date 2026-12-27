# Micra remote — convenience wrapper over PlatformIO + the sim.
#
# Board targets are named <chip>-<panel>, mirroring the Waveshare product names
# (ESP32-S3-Touch-LCD-4.3C -> s3-4-3c, ESP32-P4-WIFI6-Touch-LCD-4.3 -> p4-4-3).
#
# FOUR boards are RELEASED and advertised (marked [rel] below); the rest build
# fine but are internal-only - kept as the record of how those boards differ,
# and as dev hardware. See the "Support matrix" section of CLAUDE.md before
# promoting one.
#
#   make flash              build + flash the connected board (auto-detect; see below)
#   make flash BOARD=p4-5   flash a specific board (p4-5 | p4-4-3 | s3-4-3c | p4-x-8 | s3-2 | s3-7b | s3-4-3b | p4-x-7 | p4-x-10-1)
#   make flash-p4-5 / flash-p4-4-3 / flash-s3-4-3c / flash-p4-x-8   [rel]
#   make flash-p4-5-rev3 / flash-p4-4-3-rev3   the same boards on rev v3.0+ silicon [rel]
#                           (rarely needed: flash-p4-5 / flash-p4-4-3 read the chip revision
#                            off the chip and pick the right image themselves)
#   make flash-s3-2 / flash-s3-7b / flash-s3-4-3b / flash-p4-x-7 / flash-p4-x-10-1
#   make build-p4-5         compile the P4-WIFI6 5" (DSI 1280x720) firmware      [rel]
#   make build-p4-4-3       compile the P4-WIFI6 4.3" (DSI 800x480) firmware     [rel]
#   make build-p4-5-rev3 / build-p4-4-3-rev3   rev v3.0+ silicon images of the two [rel]
#   make build-s3-4-3c      compile the S3 4.3C (800x480, dimmable + battery)    [rel]
#   make build-p4-x-8       compile the P4-WIFI6 X 8" box (DSI 1280x800)         [rel]
#   make build-release      compile all six released firmwares + the sim
#   make build-all          compile EVERY device env (released + internal) + sim
#   make build              compile the default (s3-2, 2" 320x240) firmware
#   make build-s3-7b        compile the S3 7" (1024x600) firmware
#   make build-s3-4-3b      compile the S3 4.3B (800x480) firmware
#   make build-p4-x-7       compile the P4-WIFI6 X 7" box (DSI 1280x720) firmware
#   make build-p4-x-10-1    compile the P4-WIFI6 X 10.1" box (DSI 1280x800) firmware
#   make monitor            open the serial monitor
#   make sim                build + run the host simulator (writes renders/*.png)
#   make test-schedule      host check of the schedule engine (plain g++, <1 s)
#   make test-battery       host check of the scale battery estimate (plain g++, <1 s)
#   make test-dose          host check of the dose tracker (plain g++, <1 s)
#   make test-chime         host check of the ready-chime latch (plain g++, <1 s)
#   make test-reminder      host check of the paddle-reminder latch (plain g++, <1 s)
#   make test-csv           host check of the shot index row format (plain g++, <1 s)
#   make test-felicita      host check of the Felicita frame decode (plain g++, <1 s)
#   make docs-img           regenerate the manual's annotated screenshots
#                           (docs/img/manual/) from the sim renders
#   make wiring-sheets      rebuild the one-page wiring PDFs (docs/wiring/)
#   make adr-index          regenerate the index in docs/adr/README.md from
#                           the records' headers (fails on a malformed one)
#   make print-previews     render the drip-tray 3MFs to docs/img/drip-tray/
#                           (needs numpy, trimesh, scipy, Pillow)
#   make webapp             rebuild the embedded web app (needs node; every
#                           device build/flash target does this for you)
#   make site-vendor        rebuild the web flasher's esp-web-tools bundle into
#                           site/vendor/ (needs node + git; CI does this on deploy)
#   make lmtoken            build the cloud token tool (tools/lmtoken)
#   make lmtoken-release    cross-compile + zip lmtoken for all OSes (tools/lmtoken/dist/)
#   make lmtoken-publish VERSION=1.0.0   tag lmtoken-v1.0.0 + push it -> CI builds the release
#   make clean
#
# The pre-rename target names (flash-2inch, build-7b, build-p4, ...) still work
# as aliases.

PIO ?= pio
BOARD ?=

# --- Embedded web app --------------------------------------------------------
# The firmware serves the shot-history browser from a gzipped C array. That
# header is GENERATED, never committed: every device build (and flash) depends
# on it, so the page the device serves can't drift from tools/webapp/src.
# Building it needs node (see README "Developer documentation"); `make sim`
# does not — the simulator has no web server.
WEBAPP_HDR := include/platform_esp32/webapp_dist.h
WEBAPP_SRC := $(wildcard tools/webapp/src/*) \
              tools/webapp/index.html tools/webapp/vite.config.js \
              tools/webapp/package.json tools/webapp/package-lock.json \
              tools/webapp/build.sh tools/webapp/gen_header.py

$(WEBAPP_HDR): $(WEBAPP_SRC)
	@tools/webapp/build.sh

webapp: $(WEBAPP_HDR)

site-vendor:
	@tools/build_esp_web_tools.sh

.DEFAULT_GOAL := build
.PHONY: flash flash-s3-2 flash-s3-7b flash-s3-4-3b flash-s3-4-3c flash-p4-4-3 \
        flash-p4-5 flash-p4-x-7 flash-p4-x-8 flash-p4-x-10-1 \
        flash-p4-4-3-rev3 flash-p4-5-rev3 build-p4-4-3-rev3 build-p4-5-rev3 \
        flash-2inch flash-7b flash-4-3b flash-4-3c flash-p4 \
        build build-s3-7b build-s3-4-3b build-s3-4-3c build-p4-4-3 build-p4-5 \
        build-p4-x-7 build-p4-x-8 build-p4-x-10-1 \
        build-7b build-4-3b build-4-3c build-p4 \
        build-release build-all \
        webapp site-vendor monitor padsense paddrive sim test-schedule test-battery test-dose test-chime test-reminder test-csv test-felicita docs-img wiring-sheets adr-index print-previews lmtoken lmtoken-release lmtoken-publish clean

flash: $(WEBAPP_HDR)
	@tools/flash.sh $(BOARD)

flash-s3-2: $(WEBAPP_HDR)
	@tools/flash.sh s3-2

flash-s3-7b: $(WEBAPP_HDR)
	@tools/flash.sh s3-7b

flash-s3-4-3b: $(WEBAPP_HDR)
	@tools/flash.sh s3-4-3b

flash-s3-4-3c: $(WEBAPP_HDR)
	@tools/flash.sh s3-4-3c

flash-p4-4-3: $(WEBAPP_HDR)
	@tools/flash.sh p4-4-3

flash-p4-5: $(WEBAPP_HDR)
	@tools/flash.sh p4-5

flash-p4-4-3-rev3: $(WEBAPP_HDR)
	@tools/flash.sh p4-4-3-rev3

flash-p4-5-rev3: $(WEBAPP_HDR)
	@tools/flash.sh p4-5-rev3

flash-p4-x-7: $(WEBAPP_HDR)
	@tools/flash.sh p4-x-7

flash-p4-x-8: $(WEBAPP_HDR)
	@tools/flash.sh p4-x-8

flash-p4-x-10-1: $(WEBAPP_HDR)
	@tools/flash.sh p4-x-10-1

build: $(WEBAPP_HDR)
	$(PIO) run -e esp32-s3-micra

build-s3-7b: $(WEBAPP_HDR)
	$(PIO) run -e esp32-s3-micra-7b

build-s3-4-3b: $(WEBAPP_HDR)
	$(PIO) run -e esp32-s3-micra-4-3b

build-s3-4-3c: $(WEBAPP_HDR)
	$(PIO) run -e esp32-s3-micra-4-3c

build-p4-4-3: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-43

build-p4-5: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-5

build-p4-4-3-rev3: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-43-rev3

build-p4-5-rev3: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-5-rev3

# Apollo Link bench tester (internal; no webapp header needed)
build-linktest:
	$(PIO) run -e esp32-p4-linktest

build-linktest-rev3:
	$(PIO) run -e esp32-p4-linktest-rev3

flash-linktest:
	@tools/flash.sh linktest

build-p4-x-7: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-x-7

build-p4-x-8: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-x-8

build-p4-x-10-1: $(WEBAPP_HDR)
	$(PIO) run -e esp32-p4-micra-x-10-1

# --- Sweeps ------------------------------------------------------------------
# build-release compiles exactly what CI publishes (the six released images:
# four products, the two P4 boards in both silicon revisions) plus the sim -
# run it before pushing a platform, bootloader or partition-table change. It
# is NOT a release step: CI's matrix builds the images for every tag.
# build-all adds the internal-only boards, so a refactor that touches shared
# driver/board code can be proven against every env we keep.
build-release: build-p4-5 build-p4-4-3 build-p4-5-rev3 build-p4-4-3-rev3 \
               build-s3-4-3c build-p4-x-8 sim

build-all: build-release build build-s3-7b build-s3-4-3b \
           build-p4-x-7 build-p4-x-10-1

# --- Pre-rename aliases (muscle memory + older docs) -------------------------
flash-2inch: flash-s3-2
flash-7b: flash-s3-7b
flash-4-3b: flash-s3-4-3b
flash-4-3c: flash-s3-4-3c
flash-p4: flash-p4-4-3
build-7b: build-s3-7b
build-4-3b: build-s3-4-3b
build-4-3c: build-s3-4-3c
build-p4: build-p4-4-3

monitor:
	$(PIO) device monitor

# Per-UNIT paddle GPIO overrides (persisted in the device's NVS; survive
# reflashes/upgrades). For a unit with a damaged pad: move the wire, then
#   make padsense PIN=50        (PIN=-1 reverts to the board default)
#   make paddrive PIN=49
padsense:
	@test -n "$(PIN)" || { echo "usage: make padsense PIN=<gpio|-1> [PORT=/dev/...]"; exit 1; }
	@PORT="$(PORT)" tools/padpin.sh sense "$(PIN)"

paddrive:
	@test -n "$(PIN)" || { echo "usage: make paddrive PIN=<gpio|-1> [PORT=/dev/...]"; exit 1; }
	@PORT="$(PORT)" tools/padpin.sh drive "$(PIN)"

sim:
	$(PIO) run -e sim && ./.pio/build/sim/program

# The schedule engine (core/schedule.cpp) is pure logic, so it gets a real
# check: a host binary of asserts, no PlatformIO test env needed.
test-schedule:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/schedule_test.cpp src/core/schedule.cpp \
	    -o .pio/build/schedule_test && ./.pio/build/schedule_test

# The BLE radio arbiter (core/radio_arbiter.cpp) is pure decision logic polled
# by the link tasks; its decision table is checked the same way.
test-radio:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/radio_arbiter_test.cpp src/core/radio_arbiter.cpp \
	    -o .pio/build/radio_arbiter_test && ./.pio/build/radio_arbiter_test

# The frozen-gauge scale battery estimate (core/scale_battery_estimate.cpp).
test-battery:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/scale_battery_test.cpp src/core/scale_battery_estimate.cpp \
	    -o .pio/build/scale_battery_test && ./.pio/build/scale_battery_test

test-chime:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/ready_chime_test.cpp \
	    -o .pio/build/ready_chime_test && ./.pio/build/ready_chime_test

test-reminder:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/paddle_reminder_test.cpp \
	    -o .pio/build/paddle_reminder_test && ./.pio/build/paddle_reminder_test

test-dose:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/dose_test.cpp src/core/dose.cpp \
	    -o .pio/build/dose_test && ./.pio/build/dose_test

test-csv:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/shot_csv_test.cpp \
	    -o .pio/build/shot_csv_test && ./.pio/build/shot_csv_test

# The Felicita driver's frame decode, grams and ounces (issue #17): replays
# frames captured on an Arc, since there is no Felicita on the bench.
test-felicita:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/felicita_test.cpp src/core/scale_driver_felicita.cpp \
	    -o .pio/build/felicita_test && ./.pio/build/felicita_test

# The brew controller's paddle breaker: replays the dying-pad chatter the
# X-8 logged on 2026-11-02 against a manual backflush, quick flicks, a trip
# mid-cleaning and a reset. Plain g++ over the core sources, like the others.
test-paddle:
	@mkdir -p .pio/build
	g++ -std=c++20 -Wall -Wextra -Iinclude tools/paddle_breaker_test.cpp \
	    src/core/brew_controller.cpp src/core/shot_detector.cpp \
	    -o .pio/build/paddle_breaker_test && ./.pio/build/paddle_breaker_test

# Regenerate the manual's annotated screenshots from the sim renders. The
# manifest (docs/img/manual/manifest.json) holds the callout coordinates; see
# tools/annotate_docs.py for the update rules when the UI changes.
docs-img: sim
	python3 tools/annotate_docs.py

# The one-page wiring sheets (docs/wiring/*.pdf + *.png). Both are committed:
# re-run and commit them with any change to tools/wiring_sheets.py. Needs
# Pillow and Chrome or Chromium.
wiring-sheets:
	python3 tools/wiring_sheets.py

adr-index:
	python3 tools/adr_index.py

# Shaded previews of the drip-tray prints for the README (GitHub can't show a
# .3mf). Needs numpy, trimesh, scipy and Pillow.
PREVIEW := python3 tools/render_3mf_preview.py
print-previews:
	$(PREVIEW) hardware/3d-prints/micra-drip-tray.3mf docs/img/drip-tray/drip-tray-preview.png
	$(PREVIEW) hardware/3d-prints/micra-tray-grille-bookoo-mini.3mf \
	  docs/img/drip-tray/grille-bookoo-preview.png --largest
	$(PREVIEW) hardware/3d-prints/micra-tray-grille-acaia-lunar.3mf \
	  docs/img/drip-tray/grille-lunar-preview.png --largest

lmtoken:
	$(MAKE) -C tools/lmtoken build

lmtoken-release:
	$(MAKE) -C tools/lmtoken package  # writes tools/lmtoken/dist/*.zip

# Cut an lmtoken release: tag the current commit `lmtoken-v$(VERSION)` and push
# just that tag, which triggers the lmtoken-release workflow (it builds + publishes
# the binaries). The tag points at the whole repo commit; the `lmtoken-` prefix is
# what scopes it to this tool — firmware releases use the bare `v` prefix below.
lmtoken-publish:
	@test -n "$(VERSION)" || { echo "usage: make lmtoken-publish VERSION=1.0.0"; exit 1; }
	git tag lmtoken-v$(VERSION)
	git push origin lmtoken-v$(VERSION)

# Cut a FIRMWARE release: tag `v$(VERSION)` + push it -> the firmware-release
# workflow builds every board env and publishes the flashable images to a
# GitHub Release + the web flasher (GitHub Pages). Bump include/version.h's
# fw::kVersion to match in the same commit.
release-publish:
	@test -n "$(VERSION)" || { echo "usage: make release-publish VERSION=0.1.0"; exit 1; }
	git tag v$(VERSION)
	git push origin v$(VERSION)

clean:
	$(PIO) run -t clean ; rm -rf .pio/build/sim $(WEBAPP_HDR)
