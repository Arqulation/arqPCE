/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6272's registers and backgrounds, and the HuC6261, which joins all the pictures

#include "fx.h"

#include <string.h>

enum {
	KING_READ_AT = 0x0C, KING_WRITE_AT = 0x0D, KING_DATA = 0x0E, KING_PAGES = 0x0F, KING_MODES = 0x10, KING_ORDER = 0x12,
	KING_PROGRAM_AT = 0x13, KING_PROGRAM = 0x14, KING_PROGRAM_ON = 0x15, KING_ADDRESSES = 0x20, KING_SIZES = 0x2C,
	KING_SCROLL = 0x30
};

// Bits 0 to 17 of an address count halfwords in a page, 18 to 27 are what's added after each (signed), and
// bit 31 is the page
static uint32_t step(uint32_t* at) {
	uint32_t const a = (*at & 0x3FFFF) | (*at >> 31) << 18;
	int32_t const by = (int32_t) (*at << 4) >> 22;
	*at = (*at & ~0x3FFFFu) | ((*at + (uint32_t) by) & 0x3FFFF);
	return a;
}

uint32_t fxKingRead(struct Fx* f, unsigned a, bool wide) {
	struct FxState* const s = &f->s;
	if (a < 4) {
		return a & 2 ? 0 : s->kingSelect; // 602: the drive's bus, which is free
	}
	unsigned const r = s->kingSelect;
	uint32_t v;
	if (r == KING_DATA) {
		v = s->kram[step(&s->king[KING_READ_AT])];
		return wide ? v | (uint32_t) s->kram[step(&s->king[KING_READ_AT])] << 16 : v;
	}
	v = s->king[r];
	if (r < KING_READ_AT && f->unknown) {
		f->unknown(f, 0x10000 | r, v, false);
	}
	return wide ? v : a & 2 ? v >> 16 : v & 0xFFFF;
}

void fxKingWrite(struct Fx* f, unsigned a, uint32_t value, bool wide) {
	struct FxState* const s = &f->s;
	if (a < 4) {
		s->kingSelect = a & 2 ? s->kingSelect : value & 0x7F;
		return;
	}
	unsigned const r = s->kingSelect;
	if (r == KING_DATA) {
		s->kram[step(&s->king[KING_WRITE_AT])] = (uint16_t) value;
		if (wide) {
			s->kram[step(&s->king[KING_WRITE_AT])] = (uint16_t) (value >> 16);
		}
		return;
	}
	if (r == KING_PROGRAM) {
		s->program[s->programAddress++ & 15] = (uint16_t) value;
		return;
	}
	if (r == KING_PROGRAM_AT) {
		s->programAddress = value & 15;
	}
	uint32_t* const to = &s->king[r];
	*to = wide ? value : a & 2 ? (*to & 0xFFFF) | value << 16 : (*to & 0xFFFF0000) | (value & 0xFFFF);
	if ((r < KING_READ_AT || r > 0x3F) && f->unknown) {
		f->unknown(f, 0x10000 | r, value, true);
	}
}

// --- The backgrounds ---

// A dot: a colour number, or with DIRECT its own Y8U8V8
#define DIRECT 0x80000000u
#define CLEAR 0xFFFFFFFFu

static uint32_t yuv16(uint16_t c) {
	return DIRECT | (uint32_t) (c >> 8) << 16 | (c & 0xF0u) << 8 | (c & 15u) << 4;
}

// One dot of a picture whose rows of eight dots each take so many halfwords
static uint32_t dotAt(const uint16_t* page, uint32_t at, unsigned mode, unsigned x) {
	switch (mode) {
	case 1: {
		unsigned const n = page[at & 0x3FFFF] >> (14 - 2 * x) & 3;
		return n ? n : CLEAR;
	}
	case 2: {
		unsigned const n = page[(at + (x >> 2)) & 0x3FFFF] >> (12 - 4 * (x & 3)) & 15;
		return n ? n : CLEAR;
	}
	case 3: {
		unsigned const n = page[(at + (x >> 1)) & 0x3FFFF] >> (8 - 8 * (x & 1)) & 255;
		return n ? n : CLEAR;
	}
	case 4: {
		uint16_t const c = page[(at + x) & 0x3FFFF];
		return c >> 8 ? yuv16(c) : CLEAR;
	}
	default: {
		// Two dots have their own Y and share U and V
		uint16_t const y = page[(at + (x & ~1u)) & 0x3FFFF], c = page[(at + (x | 1)) & 0x3FFFF];
		unsigned const l = y >> (8 - 8 * (x & 1)) & 255;
		return l ? DIRECT | l << 16 | c : CLEAR;
	}
	}
}

static void background(const struct FxState* s, unsigned n, unsigned row, unsigned width, uint32_t* out) {
	static const uint8_t halfwords[8] = { 0, 1, 2, 4, 8, 8, 8, 8 };
	unsigned const whole = s->king[KING_MODES] >> 4 * n & 15, mode = whole & 7;
	bool const table = whole & 8;
	for (unsigned x = 0; x < width; x++) {
		out[x] = CLEAR;
	}
	if (!mode || !(s->king[KING_PROGRAM_ON] & 1)) {
		return;
	}
	const uint16_t* const page = s->kram + (s->king[KING_PAGES] >> 8 & 1 ? 0x40000 : 0);
	unsigned const base = KING_ADDRESSES + (n ? 2 * n + 2 : 0);
	uint32_t const sizes = s->king[KING_SIZES + n];
	unsigned const high = 1u << (sizes & 15), wide = 1u << (sizes >> 4 & 15);
	unsigned const across = wide >> 3 ? wide >> 3 : 1, words = halfwords[mode];
	unsigned const y = (row + s->king[KING_SCROLL + 2 * n + 1]) & (high - 1);
	uint32_t const cells = (s->king[base] & 0x1FF) << 10, picture = (s->king[base + 1] & 0x1FF) << 10;
	for (unsigned i = 0; i < width; i++) {
		unsigned const x = (i + s->king[KING_SCROLL + 2 * n]) & (wide - 1);
		if (table) {
			uint16_t const cell = page[(cells + (y >> 3) * across + (x >> 3)) & 0x3FFFF];
			uint32_t const dot = dotAt(page, picture + ((cell & 0xFFFu) * 8 + (y & 7)) * words, mode, x & 7);
			out[i] = dot == CLEAR || dot & DIRECT || mode > 2 ? dot : dot | (unsigned) (cell >> 12) << (mode == 1 ? 2 : 4);
		} else {
			out[i] = dotAt(page, picture + (y * across + (x >> 3)) * words, mode, x & 7);
		}
	}
}

// --- Tetsu ---

static uint32_t rgb(unsigned y, unsigned u, unsigned v) {
	int const l = (int) y << 10, cb = (int) u - 128, cr = (int) v - 128;
	int const c[3] = { l + 1436 * cr, l - 352 * cb - 731 * cr, l + 1815 * cb };
	uint32_t all = 0;
	for (unsigned i = 0; i < 3; i++) {
		int const n = (c[i] + 512) >> 10;
		all = all << 8 | (uint32_t) (n < 0 ? 0 : n > 255 ? 255 : n);
	}
	return all;
}

void fxColour(struct Fx* f, unsigned n) {
	uint16_t const c = f->s.colours[n];
	f->rgb[n] = rgb(c >> 8, c & 0xF0, (c & 15) << 4);
}

// Where the picture starts, in ticks from the line's start
#define PICTURE_LEFT 268

static void display(const struct Vdc* v, unsigned width, unsigned dot, uint16_t* out) {
	int const left = (int) vdcLeft(v), from = PICTURE_LEFT / (int) dot;
	memset(out, 0, width * sizeof *out);
	if (!vdcShown(v)) {
		return;
	}
	uint16_t dots[VDC_MAX_DOTS];
	vdcDots(v, 0, v->width, dots);
	for (unsigned x = 0; x < width; x++) {
		int const at = (int) x + from - left;
		out[x] = at >= 0 && at < v->width ? dots[at] : 0;
	}
}

void fxDrawLine(struct Fx* f, unsigned row) {
	struct FxState* const s = &f->s;
	uint16_t const mode = s->mixer[0];
	unsigned const width = mode & 8 ? 341 : 256;
	f->width = width;
	uint32_t* const out = f->picture + row * FX_WIDTH;
	uint32_t best[FX_WIDTH];
	uint8_t rank[FX_WIDTH] = { 0 };
	for (unsigned x = 0; x < width; x++) {
		best[x] = 0;
	}
	for (unsigned n = 0; n < 4; n++) {
		unsigned const priority = s->mixer[9] >> 4 * n & 7;
		if (mode >> (10 + n) & 1 && s->king[KING_ORDER] >> 3 * n & 7) {
			uint32_t dots[FX_WIDTH];
			background(s, n, row, width, dots);
			unsigned const first = (s->mixer[5 + n / 2] >> 8 * (n & 1) & 255) * 2;
			for (unsigned x = 0; x < width; x++) {
				if (dots[x] != CLEAR && priority >= rank[x]) {
					best[x] = dots[x] & DIRECT ? dots[x] : (dots[x] + first) & 511;
					rank[x] = (uint8_t) priority;
				}
			}
		}
	}
	if (mode & 0x300) {
		uint16_t one[FX_WIDTH], two[FX_WIDTH];
		unsigned const dot = mode & 8 ? 3 : 4;
		display(&s->vdc[0], width, dot, one);
		display(&s->vdc[1], width, dot, two);
		for (unsigned x = 0; x < width; x++) {
			// The second display is in front: the BIOS puts its cursor and text there, over the first's buttons
			uint16_t const a = two[x] & 15 ? two[x] : one[x] & 15 ? one[x] : 0;
			bool const sprite = a & VDC_SPRITE;
			unsigned const priority = s->mixer[8] >> (sprite ? 4 : 0) & 7;
			if (a && mode >> (sprite ? 9 : 8) & 1 && priority >= rank[x]) {
				best[x] = ((a & 255u) + (s->mixer[4] >> (sprite ? 8 : 0) & 255) * 2) & 511;
				rank[x] = (uint8_t) priority;
			}
		}
	}
	for (unsigned x = 0; x < width; x++) {
		uint32_t const c = best[x];
		out[x] = c & DIRECT ? rgb(c >> 16 & 255, c >> 8 & 255, c & 255) : f->rgb[c];
	}
}
