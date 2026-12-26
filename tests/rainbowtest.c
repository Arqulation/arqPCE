/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6271's decoder, with strips made here

#include "fx/fx.h"

#include <stdio.h>
#include <string.h>

static uint8_t strip[0x4000];
static unsigned bytes, filled;
static struct Rainbow rainbow;
static uint32_t dots[16 * RAINBOW_WIDTH];
static int wrong;

static void check(const char* what, bool right) {
	printf("%s: %s\n", what, right ? "right" : "WRONG");
	wrong += !right;
}

static void byte(uint8_t v) {
	strip[bytes++] = v;
	if (v == 0xFF) {
		strip[bytes++] = 0;
	}
}

static uint8_t part;
static void code(const char* bits) {
	for (; *bits; bits++) {
		if (*bits == ' ') {
			continue;
		}
		part = (uint8_t) (part << 1 | (*bits == '1'));
		if (++filled == 8) {
			byte(part);
			filled = 0;
		}
	}
}

static void start(uint8_t kind) {
	memset(strip, 0, sizeof strip);
	strip[0] = 0xFF;
	strip[1] = kind;
	bytes = 4;
	filled = 0;
}

static unsigned finish(void) {
	while (filled) {
		code("0");
	}
	strip[2] = (uint8_t) ((bytes - 2) >> 8);
	strip[3] = (uint8_t) (bytes - 2);
	rainbow.exact = false;
	return rainbowStrip(&rainbow, strip, sizeof strip, dots);
}

static bool all(uint32_t want) {
	for (unsigned i = 0; i < sizeof dots / sizeof *dots; i++) {
		if (dots[i] != want) {
			return false;
		}
	}
	return true;
}

int main(void) {
	rainbowPowerOn(&rainbow);

	// A picture's first strip: tables of 8, a scale of 4, and Y one step up from grey, which stays
	start(0xFF);
	memset(strip + 4, 8, 128);
	bytes = 132;
	code("11111 0100");
	for (unsigned block = 0; block < 16; block++) {
		code(block ? "000 11111" : "1110 1 11111");
		code("000 11111 000 11111 000 11111 00 11111 00 11111");
	}
	unsigned const end = finish();
	check("a flat picture", end == bytes && rainbow.exact && all(0x848080));

	// The scale halves the step of Y, and not of a colour's level
	start(0xFF);
	memset(strip + 4, 8, 128);
	bytes = 132;
	code("11111 0010");
	for (unsigned block = 0; block < 16; block++) {
		code(block ? "000 11111" : "1110 1 11111");
		code("000 11111 000 11111 000 11111");
		code(block ? "00 11111 00 11111" : "01 1 11111 01 0 11111");
	}
	finish();
	check("the scale", rainbow.exact && all(0x82817F));

	// The next strip keeps the tables, and starts from grey again
	start(0xF8);
	for (unsigned block = 0; block < 16; block++) {
		code("000 11111 000 11111 000 11111 000 11111 00 11111 00 11111");
	}
	finish();
	check("the next strip", rainbow.exact && all(0x808080));

	// Six bytes of filling after its codes don't matter
	start(0xF8);
	for (unsigned block = 0; block < 16; block++) {
		code("000 11111 000 11111 000 11111 000 11111 00 11111 00 11111");
	}
	while (filled) {
		code("0");
	}
	for (unsigned i = 0; i < 6; i++) {
		byte(0);
	}
	check("a strip with filling", finish() == bytes && rainbow.exact && all(0x808080));

	// but codes that go on past its end do
	start(0xF8);
	code("000 11111 000 11111");
	finish();
	check("a strip cut short", !rainbow.exact);

	// Blocks left out: one, then 15 after a new scale, as games have at a picture's edge
	start(0xF8);
	code("1111011 00 1 11111 0100 1111011 111101101111 1");
	finish();
	check("a strip with nothing in it", rainbow.exact && all(RAINBOW_COLOUR));
	start(0xF8);
	code("1111011 111101110111 1");
	finish();
	check("sixteen blocks left out", rainbow.exact && all(RAINBOW_COLOUR));
	start(0xF8);
	code("1111011 00 1 1111011 111101110111 1");
	finish();
	check("one too many", !rainbow.exact);

	// Runs: 16 colours. A run of 3, one of 256, and one that goes on into the next line
	start(0xF0);
	byte(0x53);
	byte(0x70);
	byte(0xFF);
	for (unsigned left = 4096 - 259; left;) {
		unsigned const n = left > 256 ? 256 : left;
		byte(0x20);
		byte((uint8_t) (n - 1));
		left -= n;
	}
	finish();
	check("runs of 16 colours", rainbow.exact && dots[2] == (RAINBOW_COLOUR | 5) && dots[3] == (RAINBOW_COLOUR | 7)
		&& dots[258] == (RAINBOW_COLOUR | 7) && dots[259] == (RAINBOW_COLOUR | 2) && dots[4095] == (RAINBOW_COLOUR | 2));

	// 128 colours, where FF is one dot of the last
	start(0xF3);
	for (unsigned i = 0; i < 4096; i++) {
		byte(0xFF);
	}
	finish();
	check("runs of 128 colours", rainbow.exact && all(RAINBOW_COLOUR | 127));

	start(0xF8);
	for (unsigned i = 0; i < 40; i++) {
		code("1111 1111"); // no level's code
	}
	unsigned const after = finish();
	check("nonsense", after == bytes && !rainbow.exact);
	return wrong != 0;
}
