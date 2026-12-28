/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6270. Written from Hudson's manual; when things happen within a line follows logic analyser
// captures of a console, and what the manual leaves out follows Charles MacDonald's tests on one.
// docs/OPEN.md lists where they differ and what neither says.

#include "vdc.h"

#include <string.h>

enum {
	MAWR = 0, MARR = 1, VWR = 2, CR = 5, RCR = 6, BXR = 7, BYR = 8, MWR = 9, HSR = 10, HDR = 11, VPR = 12, VDW = 13,
	VCR = 14, DCR = 15, SOUR = 16, DESR = 17, LENR = 18, DVSSR = 19
};

enum {
	CR_COLLISION = 1, CR_OVERFLOW = 2, CR_RASTER = 4, CR_BLANK = 8, CR_SPRITES = 0x40, CR_BACKGROUND = 0x80,
	DCR_SAT_IRQ = 1, DCR_COPY_IRQ = 2, DCR_SOURCE_DOWN = 4, DCR_DEST_DOWN = 8, DCR_REPEAT = 16
};

// A copied word takes four dots, either kind
#define COPY_DOTS 4

// The line's settings are taken this many ticks before the dot ahead of its first fetch, and the horizontal
// scroll some ticks after them, by the ticks a dot takes. John Brandwood measured on consoles how late after
// a raster interrupt a write to CR, BXR and BYR still counts for the next line, at each of the three dot
// clocks. These agree with all nine; each has a range of two or three ticks that would.
#define LATCH_EARLY 3
static const uint8_t scrollLate[5] = { 0, 0, 4, 3, 5 };

static const uint16_t steps[4] = { 1, 32, 64, 128 };

static inline int32_t dotTime(const struct Vdc* v, int32_t dot) {
	return v->dot0 + dot * v->dot;
}

static void schedule(struct Vdc* v) {
	int32_t next = v->at[0];
	for (unsigned i = 1; i < VDC_EVENTS; i++) {
		next = v->at[i] < next ? v->at[i] : next;
	}
	v->next = next;
}

static void raise(struct Vdc* v, uint8_t bit, int32_t at) {
	v->status |= bit;
	if (!v->irq) {
		v->irq = true;
		v->irqAt = at;
	}
}

// The upper half of the address space has no memory behind it: a read there gives the lower half's
static inline uint16_t fetch(const struct Vdc* v, uint16_t address) {
	return v->vram[address & (VDC_WORDS - 1)];
}

// --- Drawing ---

// A byte's 8 bits as 8 bytes of 0 or 1, the leftmost (bit 7) first in memory
static uint64_t spreads[256];
#define spread(b) spreads[(uint8_t) (b)]

static void makeSpreads(void) {
	for (unsigned b = 0; b < 256; b++) {
		uint64_t const bits = b * UINT64_C(0x0101010101010101) & UINT64_C(0x0102040810204080);
		spreads[b] = (bits + UINT64_C(0x7F7F7F7F7F7F7F7F)) >> 7 & UINT64_C(0x0101010101010101);
	}
}

static inline uint64_t planes(uint16_t p01, uint16_t p23) {
	return spread((uint8_t) p01) | spread(p01 >> 8) << 1 | spread((uint8_t) p23) << 2 | spread(p23 >> 8) << 3;
}

static inline void drawCharacter(struct Vdc* v, unsigned n, uint16_t name, uint16_t p01, uint16_t p23) {
	if (!(p01 | p23)) {
		memset(v->background + 8 * n, 0, 8);
		return;
	}
	uint64_t dots = planes(p01, p23);
	// The palette goes only on dots that show: colour 0 of every palette is colour 0 of the first
	uint64_t const shows = (dots + UINT64_C(0x0F0F0F0F0F0F0F0F)) >> 4 & UINT64_C(0x0101010101010101);
	dots |= shows * (name >> 12) << 4;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	dots = __builtin_bswap64(dots);
#endif
	memcpy(v->background + 8 * n, &dots, 8);
}

static inline uint16_t nameAddress(const struct Vdc* v, unsigned n) {
	unsigned const wide = v->access >> 4 & 3;
	unsigned const columns = wide == 0 ? 32 : wide == 1 ? 64 : 128;
	unsigned const rows = v->access & 0x40 ? 64 : 32;
	return (uint16_t) ((v->lineRow >> 3 & (rows - 1)) * columns + (((v->scrollX >> 3) + n) & (columns - 1)));
}

// The background's fetches up to dot (counted from the line's start). A character takes eight dots: its
// name, then two words of its dots; MWR says at which dots, for slower memory.
static void fetchBackground(struct Vdc* v, int32_t dot) {
	if (v->fetched >= v->characters) {
		return;
	}
	int32_t const elapsed = dot - v->start;
	if (elapsed <= 0) {
		return;
	}
	unsigned const mode = v->access & 3;
	unsigned const whole = (unsigned) elapsed >> 3;
	if (mode != 3) {
		if (v->part && v->fetched < whole) {
			if (v->part == 1) {
				v->planes01 = fetch(v, (uint16_t) ((v->name & 0xFFF) << 4 | (v->lineRow & 7)));
			}
			drawCharacter(v, v->fetched, v->name, v->planes01, fetch(v, (uint16_t) ((v->name & 0xFFF) << 4 | 8 | (v->lineRow & 7))));
			v->fetched++;
			v->part = 0;
		}
		unsigned const to = whole < v->characters ? whole : v->characters;
		for (unsigned n = v->fetched; n < to; n++) {
			uint16_t const name = fetch(v, nameAddress(v, n));
			uint16_t const a = (uint16_t) ((name & 0xFFF) << 4 | (v->lineRow & 7));
			drawCharacter(v, n, name, fetch(v, a), fetch(v, a | 8));
		}
		if (v->fetched < to) {
			v->fetched = (uint16_t) to;
		}
		if (v->fetched < v->characters) {
			unsigned const within = elapsed & 7;
			if (v->part == 0 && within >= 2) {
				v->name = fetch(v, nameAddress(v, v->fetched));
				v->part = 1;
			}
			if (v->part == 1 && within >= 6) {
				v->planes01 = fetch(v, (uint16_t) ((v->name & 0xFFF) << 4 | (v->lineRow & 7)));
				v->part = 2;
			}
		}
		return;
	}
	// Four dots an access: only half of the planes are fetched, as MWR's CG bit picks, and the rest are 0
	while (v->fetched < v->characters) {
		unsigned const at = v->fetched * 8;
		if (v->part == 0) {
			if ((unsigned) elapsed < at + 4) {
				break;
			}
			v->name = fetch(v, nameAddress(v, v->fetched));
			v->part = 1;
		}
		if ((unsigned) elapsed < at + 8) {
			break;
		}
		bool const upper = v->reg[MWR] & 0x80;
		uint16_t const p = fetch(v, (uint16_t) ((v->name & 0xFFF) << 4 | (upper ? 8 : 0) | (v->lineRow & 7)));
		drawCharacter(v, v->fetched, v->name, upper ? 0 : p, upper ? p : 0);
		v->fetched++;
		v->part = 0;
	}
}

enum { CELL_FLIP = 1, CELL_FRONT = 2, CELL_ZERO = 4, CELL_UPPER = 8 };

static inline void cellPlanes(const struct Vdc* v, const struct VdcCell* c, uint16_t p[4]) {
	if (v->cellDots == 4 && (v->access & 0xC) == 4) {
		// Two planes only, which the pattern code's low bit picks
		unsigned const upper = c->flags & CELL_UPPER ? 2 : 0;
		p[upper ^ 2] = p[(upper ^ 2) + 1] = 0;
		p[upper] = fetch(v, (uint16_t) (c->address + 16 * upper));
		p[upper + 1] = fetch(v, (uint16_t) (c->address + 16 * upper + 16));
	} else {
		for (unsigned i = 0; i < 4; i++) {
			p[i] = fetch(v, (uint16_t) (c->address + 16 * i));
		}
	}
}

static inline unsigned cellColour(const struct VdcCell* c, const uint16_t p[4], unsigned i) {
	unsigned const bit = c->flags & CELL_FLIP ? i : 15 - i;
	return (p[0] >> bit & 1) | (p[1] >> bit & 1) << 1 | (p[2] >> bit & 1) << 2 | (p[3] >> bit & 1) << 3;
}

// The sprite cells fetched by now, into the next line's dots. An earlier sprite's dots stay.
static void fetchSprites(struct Vdc* v, int32_t now) {
	while (v->cellsFetched < v->cellCount && now - v->cellsAt >= (v->cellsFetched + 1) * v->cellDots * v->dot) {
		const struct VdcCell* const c = &v->cells[v->cellsFetched++];
		uint16_t p[4];
		cellPlanes(v, c, p);
		if (!(p[0] | p[1] | p[2] | p[3])) {
			continue;
		}
		uint16_t const base = (uint16_t) (VDC_SPRITE | (c->flags & CELL_FRONT ? 0x200 : 0) | (c->flags & CELL_ZERO ? 0x400 : 0) |
			c->colour << 4);
		for (unsigned i = 0; i < 16; i++) {
			int const x = c->x + (int) i;
			unsigned const colour = cellColour(c, p, i);
			if (!colour || x < 0 || x >= VDC_MAX_DOTS) {
				continue;
			}
			if (!v->spritesNext[x]) {
				v->spritesNext[x] = (uint16_t) (base | colour);
			} else if (v->spritesNext[x] & 0x400 && !(c->flags & CELL_ZERO) && (v->hitX < 0 || x < v->hitX)) {
				v->hitX = (int16_t) x;
			}
		}
		v->nextHasSprites = true;
	}
}

// The cells of the table's entry i on the line raster: none, one or two
static inline unsigned cellsOf(const struct Vdc* v, unsigned i, uint16_t raster, struct VdcCell cell[2]) {
	const uint16_t* const s = v->sat + 4 * i;
	unsigned const rows = s[3] >> 12 & 3;
	unsigned const height = rows == 0 ? 16 : rows == 1 ? 32 : 64;
	unsigned row = (uint16_t) (raster - (s[0] & 0x3FF)) & 0x3FF;
	if (row >= height) {
		return 0;
	}
	if (s[3] & 0x8000) {
		row = height - 1 - row;
	}
	unsigned const wide = s[3] >> 8 & 1;
	unsigned code = s[2] >> 1 & 0x3FF;
	code &= ~(wide | (rows == 0 ? 0 : rows == 1 ? 2 : 6));
	code |= row >> 4 << 1;
	bool const flip = s[3] & 0x800;
	for (unsigned half = 0; half <= wide; half++) {
		cell[half] = (struct VdcCell) {
			.address = (uint16_t) ((code | (half ^ (flip && wide))) << 6 | (row & 15)),
			.x = (int16_t) ((s[1] & 0x3FF) - 32 + 16 * half),
			.colour = s[3] & 15,
			.flags = (uint8_t) ((flip ? CELL_FLIP : 0) | (s[3] & 0x80 ? CELL_FRONT : 0) | (i == 0 ? CELL_ZERO : 0) |
				(s[2] & 1 ? CELL_UPPER : 0)),
		};
	}
	return wide + 1;
}

// A narrow display ends before the whole table is looked at
static inline unsigned entriesSeen(const struct Vdc* v) {
	unsigned const looked = v->width / 4 + 1;
	return looked < 64 ? looked : 64;
}

// Finds the sprites of the line raster, one table entry every four dots from the line's first fetch
static void findSprites(struct Vdc* v, uint16_t raster) {
	static const uint8_t cellDots[4] = { 4, 4, 8, 16 };
	v->cellCount = v->cellsFetched = 0;
	v->cellDots = cellDots[v->access >> 2 & 3];
	unsigned const entries = entriesSeen(v);
	for (unsigned i = 0; i < entries; i++) {
		struct VdcCell cell[2];
		unsigned const cells = cellsOf(v, i, raster, cell);
		for (unsigned n = 0; n < cells; n++) {
			if (v->cellCount == 16) {
				if (v->reg[CR] & CR_OVERFLOW) {
					v->at[VDC_OVER] = dotTime(v, v->start + 4 * (int32_t) i + 4);
				}
				return;
			}
			v->cells[v->cellCount++] = cell[n];
		}
	}
}

// everySprite: the line's cells that the chip left out, all but the first ones, as the line starts. They come behind
// the others, take no time and meet nothing, so a program can't tell.
static void drawOthers(struct Vdc* v, unsigned first) {
	unsigned const entries = entriesSeen(v);
	unsigned count = 0;
	for (unsigned i = 0; i < entries; i++) {
		struct VdcCell cell[2];
		unsigned const cells = cellsOf(v, i, v->raster, cell);
		for (unsigned n = 0; n < cells; n++) {
			if (count++ < first) {
				continue;
			}
			uint16_t p[4];
			cellPlanes(v, &cell[n], p);
			uint16_t const base = (uint16_t) (VDC_SPRITE | (cell[n].flags & CELL_FRONT ? 0x200 : 0) | cell[n].colour << 4);
			for (unsigned k = 0; k < 16; k++) {
				int const x = cell[n].x + (int) k;
				unsigned const colour = cellColour(&cell[n], p, k);
				if (colour && x >= 0 && x < VDC_MAX_DOTS && !v->sprites[x]) {
					v->sprites[x] = (uint16_t) (base | colour);
					v->hasSprites = true;
				}
			}
		}
	}
}

void vdcDots(const struct Vdc* v, unsigned from, unsigned to, uint16_t* out) {
	const uint8_t* const b = v->background + (v->scrollX & 7);
	bool const background = v->control & CR_BACKGROUND;
	if (!v->hasSprites || !(v->control & CR_SPRITES)) {
		if (background) {
			for (unsigned x = from; x < to; x++) {
				out[x - from] = b[x];
			}
		} else {
			memset(out, 0, (to - from) * sizeof(*out));
		}
		return;
	}
	for (unsigned x = from; x < to; x++) {
		uint16_t const back = background ? b[x] : 0;
		uint16_t const s = v->sprites[x];
		out[x - from] = s && ((s & 0x200) || !(back & 15)) ? s & 0x1FF : back;
	}
}

// --- Copies ---

static void copySat(struct Vdc* v, int32_t now) {
	int32_t const step = COPY_DOTS * v->dot;
	while (v->satRuns && v->satNext <= now) {
		v->sat[v->satWord] = fetch(v, (uint16_t) (v->reg[DVSSR] + v->satWord));
		v->satNext += step;
		if (++v->satWord == 256) {
			v->satRuns = false;
		}
	}
}

static void copyMemory(struct Vdc* v, int32_t now) {
	int32_t const step = COPY_DOTS * v->dot;
	while (v->copyRuns && v->copyNext <= now) {
		uint16_t const word = fetch(v, v->reg[SOUR]);
		if (!(v->reg[DESR] & ~(VDC_WORDS - 1))) {
			v->vram[v->reg[DESR]] = word;
		}
		v->reg[SOUR] += v->reg[DCR] & DCR_SOURCE_DOWN ? 0xFFFF : 1;
		v->reg[DESR] += v->reg[DCR] & DCR_DEST_DOWN ? 0xFFFF : 1;
		v->copyNext += step;
		if (v->reg[LENR]-- == 0) {
			v->copyRuns = false;
		}
	}
}

static void startCopy(struct Vdc* v, int32_t now) {
	v->copyWanted = false;
	v->copyRuns = true;
	v->copyNext = now + COPY_DOTS * v->dot;
	v->at[VDC_COPY_DONE] = now + (v->reg[LENR] + 1) * COPY_DOTS * v->dot;
}

// --- Time ---

static inline bool nextIsFirst(const struct Vdc* v) {
	return v->phase == VDC_ABOVE && v->left == 1;
}

static void event(struct Vdc* v, enum VdcEvent which, int32_t at) {
	v->at[which] = VDC_NEVER;
	switch (which) {
	case VDC_LATCH: {
		bool const full = v->cellCount == 16;
		// Sprites still to be fetched as the line starts aren't shown, and count as too many
		fetchSprites(v, at);
		bool const late = v->cellsFetched < v->cellCount;
		if (late) {
			v->cellCount = v->cellsFetched;
			if (v->reg[CR] & CR_OVERFLOW) {
				raise(v, VDC_OVERFLOW, at);
			}
		}
		if (v->hasSprites || v->nextHasSprites) {
			memcpy(v->sprites, v->spritesNext, sizeof v->sprites);
			if (v->nextHasSprites) {
				memset(v->spritesNext, 0, sizeof v->spritesNext);
			}
			v->hasSprites = v->nextHasSprites;
			v->nextHasSprites = false;
		}
		if (v->everySprite && (full || late) && v->shown) {
			drawOthers(v, v->cellCount);
		}
		v->control = v->reg[CR];
		if (v->first) {
			v->burst = !(v->control & (CR_SPRITES | CR_BACKGROUND));
			v->row = v->reg[BYR];
			if (v->copyRuns && !v->burst) {
				// The display starts: a copy still running is given up, and never says it's done
				v->copyRuns = false;
				v->at[VDC_COPY_DONE] = VDC_NEVER;
			}
		} else {
			v->row++;
		}
		v->lineRow = v->row & 0x1FF;
		if (v->shown && !v->burst) {
			v->characters = (v->control & CR_BACKGROUND) ? v->width / 8 + 1 : 0;
			if (v->hitX >= 0 && v->hitX < v->width && (v->control & CR_SPRITES)) {
				v->at[VDC_HIT] = dotTime(v, (int32_t) vdcLeft(v) + v->hitX);
			}
		}
		v->hitX = -1;
		if (v->blanking) {
			v->access = (uint8_t) v->reg[MWR];
			if (v->control & CR_BLANK) {
				raise(v, VDC_BLANK, at + LATCH_EARLY + v->dot);
			}
			if (v->satWanted || (v->reg[DCR] & DCR_REPEAT)) {
				v->satWanted = false;
				v->satRuns = true;
				v->satWord = 0;
				v->satNext = at + COPY_DOTS * v->dot;
				v->at[VDC_SAT_DONE] = at + 256 * COPY_DOTS * v->dot;
			}
			if (v->copyWanted) {
				startCopy(v, at);
			}
		}
		break;
	}
	case VDC_SCROLL: {
		v->scrollX = v->reg[BXR] & 0x3FF;
		bool const nextShown = (v->phase == VDC_DISPLAY && v->left > 1) || nextIsFirst(v);
		v->cellCount = v->cellsFetched = 0;
		if (nextShown && (v->control & CR_SPRITES) && !(v->burst && v->shown)) {
			findSprites(v, nextIsFirst(v) ? 64 : (uint16_t) (v->raster + 1));
		}
		break;
	}
	case VDC_LINE_END:
		fetchBackground(v, (at - v->dot0) / v->dot);
		v->raster = nextIsFirst(v) ? 64 : (uint16_t) (v->raster + 1);
		if (v->raster == (v->reg[RCR] & 0x3FF) && (v->reg[CR] & CR_RASTER)) {
			raise(v, VDC_RASTER, at);
		}
		v->cellsAt = at;
		break;
	case VDC_OVER:
		raise(v, VDC_OVERFLOW, at);
		break;
	case VDC_HIT:
		if (v->reg[CR] & CR_COLLISION) {
			raise(v, VDC_COLLISION, at);
		}
		break;
	case VDC_SAT_DONE:
		copySat(v, at);
		if (v->reg[DCR] & DCR_SAT_IRQ) {
			raise(v, VDC_SPRITES_COPIED, at);
		}
		break;
	case VDC_COPY_DONE:
		copyMemory(v, at);
		if (v->reg[DCR] & DCR_COPY_IRQ) {
			raise(v, VDC_COPIED, at);
		}
		break;
	case VDC_EVENTS:
		break;
	}
}

static void fetches(struct Vdc* v, int32_t now) {
	// Past Exact, a line's fetches wait for its end
	if (!v->pace) {
		if (v->fetched < v->characters) {
			fetchBackground(v, (now - v->dot0) / v->dot);
		}
		if (v->cellsFetched < v->cellCount && v->at[VDC_LINE_END] == VDC_NEVER) {
			fetchSprites(v, now);
		}
	}
	if (v->satRuns) {
		copySat(v, now);
	}
	if (v->copyRuns) {
		copyMemory(v, now);
	}
}

void vdcRun(struct Vdc* v, int32_t now) {
	while (v->next <= now) {
		int32_t const at = v->next;
		for (unsigned i = 0; i < VDC_EVENTS; i++) {
			if (v->at[i] == at) {
				fetches(v, at);
				event(v, (enum VdcEvent) i, at);
				break;
			}
		}
		schedule(v);
	}
	fetches(v, now);
}

void vdcLine(struct Vdc* v, int32_t now, uint8_t dot, bool sync) {
	v->dot0 = now;
	v->dot = dot;
	v->first = v->blanking = false;
	if (v->cut) {
		v->cut = false;
		v->blanking = true;
	}
	if (sync) {
		v->cut = v->phase == VDC_DISPLAY && v->left > 1;
		v->blanking |= v->phase == VDC_DISPLAY && v->left <= 1;
		v->phase = VDC_SYNC;
		v->left = (v->reg[VPR] & 31) + 1;
	} else if (--v->left == 0) {
		switch (v->phase) {
		case VDC_SYNC:
			v->phase = VDC_ABOVE;
			v->left = (v->reg[VPR] >> 8) + 2;
			break;
		case VDC_ABOVE:
			v->phase = VDC_DISPLAY;
			v->left = (v->reg[VDW] & 0x1FF) + 1;
			v->first = true;
			break;
		case VDC_DISPLAY:
			v->blanking = true;
			v->phase = VDC_BELOW;
			v->left = v->reg[VCR] & 0xFF;
			if (v->left) {
				break;
			}
			// No lines below: straight on to the sync
			// fall through
		default:
			v->phase = VDC_SYNC;
			v->left = (v->reg[VPR] & 31) + 1;
			break;
		}
	}
	v->shown = v->phase == VDC_DISPLAY;

	unsigned const length = 1365 / dot;
	unsigned const start = 8 * ((v->reg[HSR] & 31) + (v->reg[HSR] >> 8 & 127) + 2) - 6;
	v->start = (uint16_t) start;
	v->width = (uint16_t) (8 * ((v->reg[HDR] & 127) + 1));
	unsigned end = start + v->width + 16;
	end = end < length - 1 ? end : length - 1;
	v->end = (uint16_t) end;
	v->characters = v->fetched = 0;
	v->part = 0;
	if (start < end) {
		v->at[VDC_LATCH] = dotTime(v, (int32_t) start - 1) - LATCH_EARLY;
		v->at[VDC_SCROLL] = v->at[VDC_LATCH] + scrollLate[dot];
	} else {
		v->at[VDC_LATCH] = dotTime(v, (int32_t) end - 2);
		v->at[VDC_SCROLL] = dotTime(v, (int32_t) end - 1);
		v->shown = false;
	}
	v->at[VDC_LINE_END] = dotTime(v, (int32_t) end);
	schedule(v);
}

void vdcSetDot(struct Vdc* v, int32_t now, uint8_t dot) {
	if (dot == v->dot) {
		return;
	}
	vdcRun(v, now);
	// What is still to come is as many dots away as it was, at the new rate
#define AGAIN(t) ((t) == VDC_NEVER ? VDC_NEVER : now + ((t) - now) / v->dot * dot)
	for (unsigned i = 0; i < VDC_EVENTS; i++) {
		v->at[i] = AGAIN(v->at[i]);
	}
	v->satNext = AGAIN(v->satNext);
	v->copyNext = AGAIN(v->copyNext);
	v->cellsAt = AGAIN(v->cellsAt);
	v->dot0 = AGAIN(v->dot0);
#undef AGAIN
	v->dot = dot;
	schedule(v);
}

// --- The processor's side ---

// When a memory access asked for at now is done: the display's own fetches come first, and what they leave
// free is every other dot of the background's (or two dots of eight, or none, with slower memory), none
// while sprites are fetched, and any at other times.
static int32_t accessDone(const struct Vdc* v, int32_t now) {
	int32_t dot = (now - v->dot0 + v->dot - 1) / v->dot;
	if (v->characters && dot >= v->start && dot < v->end) {
		int32_t const within = dot - v->start;
		switch (v->access & 3) {
		case 0:
			return dotTime(v, v->start + (within + 1) / 2 * 2 + 1);
		case 3:
			dot = v->end;
			break;
		default:
			dot = v->start + (within <= 2 ? 0 : (within + 5) / 8 * 8) + 4;
			if (dot < v->end) {
				return dotTime(v, dot);
			}
			dot = v->end;
			break;
		}
	}
	int32_t t = dotTime(v, dot);
	if (v->cellCount && t >= (v->at[VDC_LINE_END] == VDC_NEVER ? v->cellsAt : v->at[VDC_LINE_END])) {
		int32_t const from = v->at[VDC_LINE_END] == VDC_NEVER ? v->cellsAt : v->at[VDC_LINE_END];
		int32_t const until = from + v->cellCount * v->cellDots * v->dot;
		t = t < until ? until : t;
	}
	return t + v->dot;
}

static void hold(struct Vdc* v, int32_t* now) {
	if (*now < v->busyUntil) {
		*now = v->busyUntil;
		vdcRun(v, *now);
	}
}

static void ask(struct Vdc* v, int32_t now) {
	if (v->pace == 2) {
		return;
	}
	v->busyUntil = accessDone(v, now);
	// The fetches before it see the memory as it was
	fetches(v, v->busyUntil < v->next ? v->busyUntil : v->next - 1);
}

uint8_t vdcRead(struct Vdc* v, int32_t* now, unsigned address) {
	vdcRun(v, *now);
	switch (address) {
	case 0: {
		uint8_t const status = (uint8_t) (v->status | (*now < v->busyUntil ? VDC_BUSY : 0));
		v->status = 0;
		if (v->irq) {
			v->irq = false;
			v->irqAt = *now;
		}
		return status;
	}
	case 2:
		hold(v, now);
		return (uint8_t) v->readBuffer;
	case 3: {
		hold(v, now);
		uint8_t const high = v->readBuffer >> 8;
		if (v->select == VWR) {
			v->reg[MARR] += steps[v->reg[CR] >> 11 & 3];
			ask(v, *now);
			v->readBuffer = fetch(v, v->reg[MARR]);
		}
		return high;
	}
	default:
		return 0;
	}
}

void vdcWrite(struct Vdc* v, int32_t* now, unsigned address, uint8_t value) {
	if (address == 1) {
		return;
	}
	if (address == 0) {
		v->select = value & 31;
		return;
	}
	vdcRun(v, *now);
	unsigned const r = v->select;
	bool const high = address == 3;
	if (r == VWR) {
		if (!high) {
			v->latch = value;
			return;
		}
		hold(v, now);
		ask(v, *now);
		if (!(v->reg[MAWR] & ~(VDC_WORDS - 1))) {
			v->vram[v->reg[MAWR]] = (uint16_t) (v->latch | value << 8);
		}
		v->reg[MAWR] += steps[v->reg[CR] >> 11 & 3];
		return;
	}
	if (r > DVSSR || r == 3 || r == 4) {
		return;
	}
	if (r <= MARR) {
		hold(v, now);
	}
	v->reg[r] = (uint16_t) (high ? (v->reg[r] & 0xFF) | value << 8 : (v->reg[r] & 0xFF00) | value);
	switch (r) {
	case MARR:
		if (high) {
			ask(v, *now);
			v->readBuffer = fetch(v, v->reg[MARR]);
		}
		break;
	case BYR:
		// It loads the counter at once, and the next line counts on from there
		v->row = v->reg[BYR] & 0x1FF;
		break;
	case LENR:
		if (high) {
			if (v->burst || !(v->phase == VDC_DISPLAY || v->first)) {
				startCopy(v, *now);
				schedule(v);
			} else {
				v->copyWanted = true;
			}
		}
		break;
	case DVSSR:
		v->satWanted |= high;
		break;
	default:
		break;
	}
}

void vdcReset(struct Vdc* v) {
	v->select = v->status = 0;
	v->reg[CR] = v->reg[DCR] = 0;
	v->satWanted = v->satRuns = v->copyWanted = v->copyRuns = false;
	v->at[VDC_SAT_DONE] = v->at[VDC_COPY_DONE] = VDC_NEVER;
	v->irq = false;
	v->burst = true;
	schedule(v);
}

void vdcPowerOn(struct Vdc* v) {
	makeSpreads();
	memset(v, 0, sizeof(*v));
	for (unsigned i = 0; i < VDC_EVENTS; i++) {
		v->at[i] = VDC_NEVER;
	}
	v->next = VDC_NEVER;
	v->dot = 4;
	v->phase = VDC_BELOW;
	v->left = 1;
	v->hitX = -1;
	// A small display until a program sets its own
	v->reg[HSR] = 0x0202;
	v->reg[HDR] = 0x031F;
	v->reg[VPR] = 0x0F02;
	v->reg[VDW] = 0x00EF;
	v->reg[VCR] = 3;
	v->reg[RCR] = 0;
	vdcReset(v);
}

static int32_t back(int32_t t, int32_t by) {
	return t == VDC_NEVER ? t : t < INT32_MIN / 2 + by ? INT32_MIN / 2 : t - by;
}

void vdcRebase(struct Vdc* v, int32_t by) {
	for (unsigned i = 0; i < VDC_EVENTS; i++) {
		v->at[i] = back(v->at[i], by);
	}
	v->next = back(v->next, by);
	v->irqAt = back(v->irqAt, by);
	v->busyUntil = back(v->busyUntil, by);
	v->dot0 = back(v->dot0, by);
	v->cellsAt = back(v->cellsAt, by);
	v->satNext = back(v->satNext, by);
	v->copyNext = back(v->copyNext, by);
}

static void flag(bool* b) {
	unsigned char c;
	memcpy(&c, b, 1);
	*b = c != 0;
}

// After a state is put back: what a crafted one could leave outside this file's arrays or loops is brought
// back in. One the chip saved stays as it was.
void vdcLoaded(struct Vdc* v, int32_t now) {
	bool* const flags[] = { &v->irq, &v->first, &v->blanking, &v->cut, &v->burst, &v->shown, &v->nextHasSprites,
		&v->hasSprites, &v->satWanted, &v->satRuns, &v->copyWanted, &v->copyRuns };
	for (unsigned i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
		flag(flags[i]);
	}
	int32_t const early = now - 16 * 1365, late = now + 0x10000 * 4 * 4 + 1365;
#define WITHIN(t) ((t) == VDC_NEVER ? VDC_NEVER : (t) < early ? early : (t) > late ? late : (t))
	for (unsigned i = 0; i < VDC_EVENTS; i++) {
		v->at[i] = WITHIN(v->at[i]);
	}
	v->busyUntil = v->busyUntil < now ? v->busyUntil : WITHIN(v->busyUntil);
	v->busyUntil = v->busyUntil == VDC_NEVER ? now : v->busyUntil;
	v->satNext = WITHIN(v->satNext);
	v->copyNext = WITHIN(v->copyNext);
	v->dot0 = v->dot0 == VDC_NEVER ? now : WITHIN(v->dot0);
	v->cellsAt = v->cellsAt == VDC_NEVER ? now : WITHIN(v->cellsAt);
#undef WITHIN
	v->dot = v->dot == 4 || v->dot == 3 || v->dot == 2 ? v->dot : 4;
	v->select &= 31;
	v->pace = 0;
	v->everySprite = false;
	v->phase &= 3;
	v->left = v->left ? v->left : 1;
	v->scrollX &= 0x3FF;
	v->lineRow &= 0x1FF;
	v->start = v->start > 8 * 162 ? 8 * 162 : v->start;
	v->width = v->width > VDC_MAX_DOTS ? VDC_MAX_DOTS : v->width & ~7;
	v->characters = v->characters > VDC_MAX_DOTS / 8 + 1 ? VDC_MAX_DOTS / 8 + 1 : v->characters;
	v->fetched = v->fetched > v->characters ? v->characters : v->fetched;
	v->part = v->part > 2 ? 0 : v->part;
	v->cellCount = v->cellCount > 16 ? 16 : v->cellCount;
	v->cellsFetched = v->cellsFetched > v->cellCount ? v->cellCount : v->cellsFetched;
	v->cellDots = v->cellDots == 8 || v->cellDots == 16 ? v->cellDots : 4;
	for (unsigned i = 0; i < 16; i++) {
		v->cells[i].colour &= 15;
	}
	v->hitX = v->hitX < 0 || v->hitX >= VDC_MAX_DOTS ? -1 : v->hitX;
	v->satWord &= 255;
	schedule(v);
}
