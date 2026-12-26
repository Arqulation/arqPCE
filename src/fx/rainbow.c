/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6271 ("Rainbow"), which decodes video that King hands it from its memory. No document describes
// the format. This was worked out from the BIOS's opening animation: all 450 of its strips decode with these
// tables to exactly their last bit.
//
// A picture is strips of 16 lines, and a strip is 16 blocks of 16x16 dots, each of four 8x8 squares of Y
// (down, then across), one of U and one of V. They're coded as JPEG codes them, with tables of the chip's own.

#include "fx.h"

#include <stdlib.h>
#include <string.h>

#define END 0xFF
#define STRIP_DOTS (16 * RAINBOW_WIDTH)

// --- The codes ---

struct Code {
	uint16_t bits;
	uint8_t length, run, size;
};

// The common pairs of a run of zeros and a size. The rest have 12 bits.
static const struct Code shortCodes[2][19] = { {
	{ 0x0, 2, 0, 1 }, { 0x1, 2, 0, 2 }, { 0x4, 3, 0, 3 }, { 0xA, 4, 0, 4 }, { 0x18, 5, 0, 5 }, { 0x36, 6, 0, 6 }, { 0x1DC, 9, 0, 7 },
	{ 0xB, 4, 1, 1 }, { 0x19, 5, 1, 2 }, { 0x74, 7, 1, 3 }, { 0x1A, 5, 2, 1 }, { 0x75, 7, 2, 2 }, { 0x37, 6, 3, 1 },
	{ 0x38, 6, 4, 1 }, { 0x39, 6, 5, 1 }, { 0x76, 7, 6, 1 }, { 0x1DD, 9, 7, 1 }, { 0x1F, 5, END, 0 },
}, {
	{ 0x0, 2, 0, 1 }, { 0x1, 2, 0, 2 }, { 0xA, 4, 0, 3 }, { 0x18, 5, 0, 4 }, { 0x72, 7, 0, 5 },
	{ 0x4, 3, 1, 1 }, { 0x19, 5, 1, 2 }, { 0x73, 7, 1, 3 }, { 0xB, 4, 2, 1 }, { 0x74, 7, 2, 2 }, { 0x1A, 5, 3, 1 }, { 0x1DC, 9, 3, 2 },
	{ 0x1B, 5, 4, 1 }, { 0x38, 6, 5, 1 }, { 0x75, 7, 6, 1 }, { 0x76, 7, 7, 1 }, { 0x1DD, 9, 8, 1 }, { 0x1F, 5, END, 0 },
} };

// Those are in order from F10: for each run, the sizes from this one up to 8
static const uint8_t firstSize[2][16] = {
	{ 8, 4, 3, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1 },
	{ 6, 4, 3, 3, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1 },
};

static void put(uint16_t* table, unsigned bits, unsigned length, unsigned run, unsigned size) {
	for (unsigned i = 0; i < 1u << (12 - length); i++) {
		table[bits << (12 - length) | i] = (uint16_t) (length << 12 | run << 4 | size);
	}
}

void rainbowPowerOn(struct Rainbow* r) {
	memset(r, 0, sizeof *r);
	for (unsigned t = 0; t < 2; t++) {
		for (unsigned i = 0; i < 19 && shortCodes[t][i].length; i++) {
			const struct Code* const c = &shortCodes[t][i];
			put(r->codes[t], c->bits, c->length, c->run, c->size);
		}
		unsigned bits = 0xF10;
		for (unsigned run = 0; run < 16; run++) {
			for (unsigned size = firstSize[t][run]; size < 9; size++) {
				put(r->codes[t], bits++, 12, run, size);
			}
		}
		put(r->codes[t], 0xF7F, 12, 15, 0); // sixteen zeros
	}
}

struct Bits {
	const uint8_t* data;
	unsigned at, end; // in bytes
	uint64_t held;
	unsigned count;
};

static inline uint32_t peek(struct Bits* b, unsigned n) {
	if (b->count < n && b->at + 4 <= b->end) {
		// Four bytes at once, if none is FF: then one of them inverted is 0
		const uint8_t* const p = b->data + b->at;
		uint32_t const four = (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
		if (!((~four - 0x01010101u) & four & 0x80808080u)) {
			b->held = b->held << 32 | four;
			b->count += 32;
			b->at += 4;
		}
	}
	while (b->count < n) {
		// Past the end are zeros. FF in the data is followed by a 00 that isn't part of it.
		uint8_t const v = b->at < b->end ? b->data[b->at] : 0;
		b->at += v == 0xFF ? 2 : 1;
		b->held = b->held << 8 | v;
		b->count += 8;
	}
	return (uint32_t) (b->held >> (b->count - n)) & ((1u << n) - 1);
}

// A value of so many bits: those that start with 0 are the negative ones
static int value(struct Bits* b, unsigned size) {
	if (!size) {
		return 0;
	}
	int const v = (int) peek(b, size);
	b->count -= size;
	return v >> (size - 1) ? v : v - (1 << size) + 1;
}

// How many bits the change of a square's level has, or -1
static int levelSize(struct Bits* b, bool colour) {
	unsigned const v = peek(b, 9);
	unsigned size, length;
	if (colour) {
		size = 0;
		length = 2;
		if (v >> 7 < 3) {
			size = v >> 7;
		} else {
			for (size = 3; size < 9 && v >> (9 - size) & 1; size++) {}
			length = size;
			if (size > 8) {
				return -1;
			}
		}
	} else if (v >> 6 < 7) {
		size = v >> 6 ? (v >> 6) + 1 : 0;
		length = 3;
	} else if (v >> 5 == 14) {
		size = 1;
		length = 4;
	} else if (v >> 3 == 0x3C) {
		size = 8;
		length = 6;
	} else if (v >> 2 == 0x7A) {
		size = 9;
		length = 7;
	} else {
		return -1;
	}
	b->count -= length;
	return (int) size;
}

// --- The squares ---

static const uint8_t zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

// cos((2x + 1) u pi / 16) / 2 in 8192ths, and with u = 0 divided by the root of 2
static const int16_t wave[8][8] = {
	{ 2896, 4017, 3784, 3406, 2896, 2276, 1567, 799 },
	{ 2896, 3406, 1567, -799, -2896, -4017, -3784, -2276 },
	{ 2896, 2276, -1567, -4017, -2896, 799, 3784, 3406 },
	{ 2896, 799, -3784, -2276, 2896, 3406, -1567, -4017 },
	{ 2896, -799, -3784, 2276, 2896, -3406, -1567, 4017 },
	{ 2896, -2276, -1567, 4017, -2896, -799, 3784, -3406 },
	{ 2896, -3406, 1567, 799, -2896, 4017, -3784, 2276 },
	{ 2896, -4017, 3784, -3406, 2896, -2276, 1567, -799 },
};

// The same, by u first
static const int16_t across[8][8] = {
	{ 2896, 2896, 2896, 2896, 2896, 2896, 2896, 2896 },
	{ 4017, 3406, 2276, 799, -799, -2276, -3406, -4017 },
	{ 3784, 1567, -1567, -3784, -3784, -1567, 1567, 3784 },
	{ 3406, -799, -4017, -2276, 2276, 4017, 799, -3406 },
	{ 2896, -2896, -2896, 2896, 2896, -2896, -2896, 2896 },
	{ 2276, -4017, 799, 3406, -3406, -799, 4017, -2276 },
	{ 1567, -3784, 3784, -1567, -1567, 3784, -3784, 1567 },
	{ 799, -2276, 3406, -4017, 4017, -3406, 2276, -799 },
};

static uint8_t byte(int v) {
	return (uint8_t) (v < 0 ? 0 : v > 255 ? 255 : v);
}

// rows has a bit for each row with anything in it, and all is what its numbers add up to without their signs
static void transform(const int32_t* in, unsigned rows, uint64_t all, uint8_t* out) {
	if (rows == 0) { // the level alone
		memset(out, byte((int) (((int64_t) in[0] * 2896 * 2896 + (1 << 25)) >> 26) + 128), 64);
		return;
	}
	if (all < 68000) {
		// The same sums, which stay within 32 bits then: 68,000 * 4017 / 512 * 4017
		int32_t part[8][8];
		for (unsigned v = 0; v < 8; v++) {
			if (!(rows >> v & 1)) {
				continue;
			}
			int32_t sum[8] = { 0 };
			for (unsigned u = 0; u < 8; u++) {
				int32_t const by = in[v * 8 + u];
				if (by) {
					for (unsigned x = 0; x < 8; x++) {
						sum[x] += by * across[u][x];
					}
				}
			}
			for (unsigned x = 0; x < 8; x++) {
				part[v][x] = sum[x] >> 9;
			}
		}
		// The waves with an even number are the same from the bottom up, and the odd ones the other way round
		for (unsigned y = 0; y < 4; y++) {
			int32_t even[8], odd[8] = { 0 };
			for (unsigned x = 0; x < 8; x++) {
				even[x] = (1 << 16) + (128 << 17);
			}
			for (unsigned v = 0; v < 8; v += 2) {
				if (rows >> v & 1) {
					for (unsigned x = 0; x < 8; x++) {
						even[x] += part[v][x] * wave[y][v];
					}
				}
				if (rows >> v & 2) {
					for (unsigned x = 0; x < 8; x++) {
						odd[x] += part[v + 1][x] * wave[y][v + 1];
					}
				}
			}
			int32_t dots[16];
			for (unsigned x = 0; x < 8; x++) {
				dots[x] = (even[x] + odd[x]) >> 17;
				dots[8 + x] = (even[x] - odd[x]) >> 17;
			}
			uint8_t bytes[16];
			for (unsigned x = 0; x < 16; x++) {
				int32_t const dot = dots[x] < 0 ? 0 : dots[x];
				bytes[x] = (uint8_t) (dot > 255 ? 255 : dot);
			}
			memcpy(out + y * 8, bytes, 8);
			memcpy(out + (7 - y) * 8, bytes + 8, 8);
		}
		return;
	}
	int32_t half[8][8];
	for (unsigned v = 0; v < 8; v++) {
		for (unsigned x = 0; x < 8; x++) {
			int64_t sum = 0;
			for (unsigned u = 0; rows >> v & 1 && u < 8; u++) {
				sum += (int64_t) in[v * 8 + u] * wave[x][u];
			}
			half[v][x] = (int32_t) (sum >> 9);
		}
	}
	for (unsigned y = 0; y < 8; y++) {
		for (unsigned x = 0; x < 8; x++) {
			int64_t sum = 1 << 16;
			for (unsigned v = 0; v < 8; v++) {
				sum += (int64_t) half[v][x] * wave[y][v];
			}
			int64_t const dot = (sum >> 17) + 128;
			out[y * 8 + x] = (uint8_t) (dot < 0 ? 0 : dot > 255 ? 255 : dot);
		}
	}
}

// One square, or false if its codes make no sense
static bool square(const struct Rainbow* r, struct Bits* b, bool colour, int* level, uint8_t* out) {
	int const size = levelSize(b, colour);
	if (size < 0) {
		return false;
	}
	*level += value(b, (unsigned) size);
	int32_t in[64] = { 0 };
	const uint8_t* const table = r->tables[colour];
	int const scale = r->scale;
	// The scale is for all but the level of a colour, and what it makes of a table's number is never below 1
	int const first = colour ? table[0] : table[0] * scale;
	in[0] = *level * (first < 4 ? 4 : first);
	unsigned rows = 0;
	uint64_t all = (uint64_t) llabs(in[0]);
	for (unsigned n = 1; n < 64; n++) { // a full square has no code for its end
		unsigned const code = r->codes[colour][peek(b, 12)];
		if (!code) {
			return false;
		}
		b->count -= code >> 12;
		unsigned const run = code >> 4 & 255;
		if (run == END) {
			break;
		}
		n += run;
		int const v = value(b, code & 15);
		if (n > 63) {
			return false;
		}
		if (v) {
			unsigned const at = zigzag[n];
			int const by = table[at] * scale;
			in[at] = v * (by < 4 ? 4 : by);
			rows |= 1u << (at >> 3);
			all += (uint64_t) llabs(in[at]);
		}
	}
	if (!r->blind) {
		transform(in, rows ? rows | 1 : 0, all, out);
	}
	return true;
}

// The other kinds of strip, F0 to F3, are runs of 16, 32, 64 or 128 colours, along each line and on into the
// next. A byte is a colour and, in the bits below it, how many dots; with none, the next byte is one less.
static bool runs(const uint8_t* p, unsigned at, unsigned end, unsigned kind, bool blind, uint32_t* dots) {
	unsigned const bits = 4 - kind;
	unsigned n = 0;
	while (at < end) {
		uint8_t const v = p[at];
		at += v == 0xFF ? 2 : 1;
		unsigned many = v & ((1u << bits) - 1);
		if (!many) {
			if (at >= end) {
				break;
			}
			many = p[at] + 1u;
			at += p[at] == 0xFF ? 2 : 1;
		}
		unsigned const fit = many < STRIP_DOTS - n ? many : STRIP_DOTS - n;
		for (unsigned i = 0; !blind && i < fit; i++) {
			dots[n + i] = RAINBOW_COLOUR | (uint32_t) v >> bits;
		}
		n += fit;
		if (fit < many) {
			return false;
		}
	}
	return n == STRIP_DOTS;
}

// Decodes a strip at p, which has size bytes after it, into dots of Y8U8V8, or
// RAINBOW_COLOUR and a colour's number. Gives where the next one may
// start, or 0 if there's none here.
unsigned rainbowStrip(struct Rainbow* r, const uint8_t* p, unsigned size, uint32_t* dots) {
	unsigned at = 0;
	while (at + 4 < size && !(p[at] == 0xFF && p[at + 1] >= 0xF0)) {
		at++;
	}
	if (at + 4 >= size) {
		return 0;
	}
	uint8_t const kind = p[at + 1];
	unsigned const end = at + 2 + (p[at + 2] << 8 | p[at + 3]);
	at += 4;
	if (end <= at || end > size) {
		return 0;
	}
	if (kind < 0xF4) {
		r->exact = runs(p, at, end, kind & 3, r->blind, dots);
		return end;
	}
	if (kind != 0xFF && kind != 0xF8) {
		r->unknown = kind;
		return end;
	}
	bool const first = kind == 0xFF;
	if (first) { // a picture's first strip has its tables
		if (end < at + 128) {
			return 0;
		}
		memcpy(r->tables, p + at, 128);
		at += 128;
	}
	struct Bits b = { p, at, end, 0, 0 };
	int level[3] = { 0 };
	for (unsigned block = 0; block < RAINBOW_WIDTH / 16; block++) {
		if (peek(&b, 5) == 0x1F) {
			r->scale = peek(&b, 9) & 15;
			b.count -= 9;
		}
		if (peek(&b, 7) == 0x7B) {
			// Blocks with nothing in them, as many as a run of zeros and the 1 after it
			b.count -= 7;
			unsigned const code = r->codes[0][peek(&b, 12)];
			unsigned const many = (code >> 4 & 255) + 1;
			if ((code & 15) != 1 || block + many > RAINBOW_WIDTH / 16) {
				return end;
			}
			b.count -= (code >> 12) + 1;
			for (unsigned y = 0; !r->blind && y < 16; y++) {
				for (unsigned x = 0; x < many * 16; x++) {
					dots[y * RAINBOW_WIDTH + block * 16 + x] = RAINBOW_COLOUR;
				}
			}
			block += many - 1;
			continue;
		}
		uint8_t s[6][64];
		for (unsigned i = 0; i < 6; i++) {
			if (!square(r, &b, i > 3, &level[i > 3 ? i - 3 : 0], s[i])) {
				return end;
			}
		}
		uint32_t colours[16] = { 0 };
		for (unsigned y = 0; !r->blind && y < 16; y++) {
			if (!(y & 1)) { // each is for four dots
				const uint8_t* const u = &s[4][y * 4];
				const uint8_t* const v = &s[5][y * 4];
				for (unsigned x = 0; x < 8; x++) {
					colours[x * 2] = colours[x * 2 + 1] = (uint32_t) u[x] << 8 | v[x];
				}
			}
			uint8_t light[16];
			memcpy(light, &s[y >> 3][(y & 7) * 8], 8);
			memcpy(light + 8, &s[2 + (y >> 3)][(y & 7) * 8], 8);
			uint32_t* const to = &dots[y * RAINBOW_WIDTH + block * 16];
			for (unsigned x = 0; x < 16; x++) {
				to[x] = (uint32_t) light[x] << 16 | colours[x];
			}
		}
	}
	// What's left over is filling: one film's encoder leaves up to six bytes
	r->exact = b.at * 8 - b.count <= end * 8;
	return end;
}
