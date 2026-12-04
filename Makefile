# make: build for the host. ./build.sh <version>: arm64 cross build and .deb.
# make deb VERSION=x: build the .deb natively on the device.
CC ?= gcc
CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -std=gnu11 -funsigned-char
SRC = src/main.c src/gfx.c src/apps.c src/wall.c src/sys.c src/pkg.c
VERSION ?= 0.5.1

build/cardputerzero-launcher: $(SRC) src/launcher.h src/font_data.h src/settings.inc src/net.inc src/system.inc src/bt.inc
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRC) -lm

deb:
	CC=gcc STRIP=strip sh packaging/build-deb.sh $(VERSION)

clean:
	rm -rf build dist
.PHONY: deb clean
