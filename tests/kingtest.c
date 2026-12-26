/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// King's backgrounds, and the HuC6230's sound, without a BIOS

#include "fx/fx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Fx fx;
static uint8_t bios[FX_BIOS];
static int wrong;

static void check(const char* what, bool right) {
	printf("%s: %s\n", what, right ? "right" : "WRONG");
	wrong += !right;
}

static void king(unsigned r, uint32_t v) {
	fxKingWrite(&fx, 0, r, false);
	fxKingWrite(&fx, 4, v, true);
}

static uint32_t at(unsigned x, unsigned y) {
	return fx.picture[y * FX_WIDTH + x];
}

static void draw(void) {
	for (unsigned y = 0; y < 64; y++) {
		fxDrawLine(&fx, y);
	}
}

int main(void) {
	if (!fxLoad(&fx, bios, sizeof bios)) {
		return 1;
	}
	struct FxState* const s = &fx.s;
	// The program's reads and writes stay in their half of a page, going either way
	bool stays = true;
	for (uint32_t half = 0; half < 0x80000; half += 0x20000) {
		uint32_t const from = (half & 0x3FFFF) | half >> 18 << 31;
		uint16_t* const k = s->kram + half;
		king(0x0D, from | 0x1FFFE | 1 << 18);
		king(0x0E, 0x22221111);
		king(0x0E, 0x44443333);
		stays = stays && k[0x1FFFE] == 0x1111 && k[0x1FFFF] == 0x2222 && k[0] == 0x3333 && k[1] == 0x4444;
		king(0x0C, from | 0x1FFFF | 1 << 18);
		fxKingWrite(&fx, 0, 0x0E, false);
		stays = stays && fxKingRead(&fx, 4, true) == 0x33332222;
		king(0x0C, from | 1 | 0x3FFu << 18);
		fxKingWrite(&fx, 0, 0x0E, false);
		stays = stays && fxKingRead(&fx, 4, true) == 0x33334444 && fxKingRead(&fx, 4, false) == 0x2222;
		k[0x1FFFE] = k[0x1FFFF] = k[0] = k[1] = 0;
	}
	check("reads and writes stay in half a page", stays);
	// A picture of 256x256 dots and 256 colours: a block of 16x16 of colour 1 at 32,16
	for (unsigned y = 16; y < 32; y++) {
		for (unsigned x = 32; x < 48; x += 2) {
			s->kram[y * 128 + x / 2] = 0x0101;
		}
	}
	s->colours[0] = 0x0088;
	s->colours[1] = 0xFF88;
	fxColour(&fx, 0);
	fxColour(&fx, 1);
	s->mixer[0] = 0x400;
	s->mixer[9] = 1;
	king(0x10, 3);
	king(0x12, 1);
	king(0x2C, 0x88);
	king(0x13, 0);
	for (unsigned i = 0; i < 16; i++) {
		king(0x14, i < 4 ? i : 0x100);
	}
	king(0x15, 1);
	draw();
	check("a background", at(32, 16) == 0xFFFFFF && at(47, 31) == 0xFFFFFF && !at(31, 16) && !at(48, 16) && !at(32, 15) && !at(32, 32));

	king(0x13, 1);
	king(0x14, 0x100);
	draw();
	check("what isn't fetched doesn't show", at(33, 20) == 0xFFFFFF && !at(34, 20) && !at(35, 20) && at(36, 20) == 0xFFFFFF);
	king(0x13, 1);
	king(0x14, 1);

	// Scrolled 240 lines down, the block's next copy is at line 32, if there is one
	king(0x31, 240);
	draw();
	bool const once = !at(32, 32);
	king(0x16, 1);
	draw();
	check("once, and endless", once && at(32, 32) == 0xFFFFFF && at(47, 47) == 0xFFFFFF && !at(32, 31));
	king(0x16, 0);
	king(0x31, 0);

	// The line's interrupt
	king(0x44, 5);
	king(0x40, 2);
	fxKingLine(&fx, 4);
	bool const early = fxKingRead(&fx, 0, false) & 0x800;
	fxKingLine(&fx, 5);
	bool const told = fxKingRead(&fx, 0, false) & 0x800;
	check("the line's interrupt, until it's read", !early && told && !s->kingEvents);

	// Twice as large about 32,16
	king(0x12, 0x1001);
	king(0x38, 0x80);
	king(0x3B, 0x80);
	king(0x3C, 32);
	king(0x3D, 16);
	draw();
	check("scaled", at(32, 16) == 0xFFFFFF && at(63, 47) == 0xFFFFFF && !at(31, 16) && !at(64, 16) && !at(32, 48));

	// A quarter turn about the block's first dot
	king(0x38, 0);
	king(0x39, 0xFF00);
	king(0x3A, 0x100);
	king(0x3B, 0);
	draw();
	check("turned", at(32, 16) == 0xFFFFFF && at(32, 1) == 0xFFFFFF && at(47, 16) == 0xFFFFFF && !at(32, 17) && !at(31, 16) && !at(32, 0));

	// A voice: nibbles that rise, then as many that fall, come back to where they began
	for (unsigned n = 0; n < 8; n++) {
		fxVoiceNibble(s, 0, 7);
	}
	int const top = s->voice[0].level;
	fxSoundWrite(&fx, 0x20, 0x10);
	check("a voice, and its reset", top > 1000 && !s->voice[0].level && !s->voice[0].size);
	return wrong != 0;
}
