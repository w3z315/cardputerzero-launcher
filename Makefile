# make              host build: build/cardputerzero-launcher (simulator, checks, screenshots)
# make cross        arm64 build with aarch64-linux-gnu-gcc: build/arm64/cardputerzero-launcher
# make deb          .deb natively on the device (gcc there); ./build.sh cross-builds it in a container
# make clean
#
# One list of sources and one set of flags for every build; VERSION comes from src/main.c.
CC ?= gcc
CFLAGS ?= -O2 -g
WARN = -Wall -Wextra -std=gnu11 -funsigned-char
SRC = src/main.c src/gfx.c src/apps.c src/wall.c src/sys.c src/pkg.c
DEPS = $(SRC) $(wildcard src/*.h src/*.inc)
LIBS = -lm
VERSION ?= $(shell sed -n 's/^\#define VERSION "\(.*\)"/\1/p' src/main.c)
BUILD ?= build

$(BUILD)/cardputerzero-launcher: $(DEPS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(WARN) -o $@ $(SRC) $(LIBS)

cross:
	$(MAKE) BUILD=build/arm64 CC=aarch64-linux-gnu-gcc CFLAGS=-O2

deb:
	CC=gcc STRIP=strip sh packaging/build-deb.sh $(VERSION)

version:
	@echo $(VERSION)

clean:
	rm -rf build dist
.PHONY: cross deb version clean
