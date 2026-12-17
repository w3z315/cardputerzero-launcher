# make              host build: build/cardputerzero-launcher (simulator, checks, screenshots)
# make cross        arm64 build with aarch64-linux-gnu-gcc: build/arm64/cardputerzero-launcher
# make deb          .deb natively on the device (gcc there); ./build.sh cross-builds it in a container
# make check        build, font check, layout and hint checks, scripted flows (tools/check.py)
#                   against an AddressSanitizer/UBSan build
# make fuzz         mutation fuzzer for the config and .desktop parsers, under ASan/UBSan
#                   (FUZZ_ROUNDS=10000 by default, about a minute)
# make clean
#
# One list of sources and one set of flags for every build; VERSION comes from src/main.c.
CC ?= gcc
CFLAGS ?= -O2 -g
WARN = -Wall -Wextra -std=gnu11 -funsigned-char
SRC = src/main.c src/fb.c src/display.c src/draw.c src/grid.c src/search.c src/menu.c src/help.c src/quick.c src/launch.c \
      src/checks.c src/settings.c src/net.c src/system.c src/bt.c src/gfx.c src/apps.c src/wall.c src/sys.c src/pkg.c
DEPS = $(SRC) $(wildcard src/*.h)
LIBS = -lm -lpthread
VERSION ?= $(shell sed -n 's/^\#define VERSION "\(.*\)"/\1/p' src/main.c)
BUILD ?= build

$(BUILD)/cardputerzero-launcher: $(DEPS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(WARN) -o $@ $(SRC) $(LIBS)

# sanitizer builds; truncating snprintf into fixed buffers is deliberate throughout, and -O1 reports it more
SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -Wno-format-truncation
export ASAN_OPTIONS ?= detect_leaks=0:abort_on_error=1
export UBSAN_OPTIONS ?= print_stacktrace=1
FUZZ_ROUNDS ?= 10000

build/asan/cardputerzero-launcher: $(DEPS)
	@mkdir -p build/asan
	$(CC) $(SAN) $(WARN) -o $@ $(SRC) $(LIBS)

build/fuzz/fuzz: tools/fuzz/fuzz.c src/apps.c src/launcher.h
	@mkdir -p build/fuzz
	$(CC) $(SAN) $(WARN) -o $@ tools/fuzz/fuzz.c src/apps.c $(LIBS)

check: $(BUILD)/cardputerzero-launcher build/asan/cardputerzero-launcher
	python3 tools/check_chars.py
	python3 tools/check.py --bin $(BUILD)/cardputerzero-launcher --asan build/asan/cardputerzero-launcher

fuzz: build/fuzz/fuzz
	@build/fuzz/fuzz tools/fuzz/seeds $(FUZZ_ROUNDS) 2> build/fuzz/stderr.log || { tail -n 40 build/fuzz/stderr.log; false; }

cross:
	$(MAKE) BUILD=build/arm64 CC=aarch64-linux-gnu-gcc CFLAGS=-O2

deb:
	CC=gcc STRIP=strip sh packaging/build-deb.sh $(VERSION)

version:
	@echo $(VERSION)

clean:
	rm -rf build dist
.PHONY: check fuzz cross deb version clean
