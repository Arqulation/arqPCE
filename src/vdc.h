/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Hudson's HuC6270 video display controller. It makes a stream of dots, each a colour number for the
// HuC6260: one background of 8x8 characters and 64 sprites, out of 64 KiB of its own memory.
//
// Nothing here runs dot by dot. The chip is brought up to a time (vdcRun) when the processor touches it or
// when it has something to do (Vdc.next), and what it fetched from its memory by then is drawn, so a write
// in the middle of a line changes just the dots it would on the chip.
//
// Times are the machine's, in ticks of the 21.48 MHz crystal; dots are counted from the start of the
// horizontal sync.

#define VDC_NEVER INT32_MAX
// The memory beside it, in words: 64 KiB in a PC Engine, twice that in a PC-FX (fx/fx.h)
#ifndef VDC_WORDS
#define VDC_WORDS 0x8000
#endif
#define VDC_MAX_DOTS 1024
#define VDC_SPRITE 0x100 // in a dot: from a sprite, not the background

enum {
	VDC_COLLISION = 1, VDC_OVERFLOW = 2, VDC_RASTER = 4, VDC_SPRITES_COPIED = 8, VDC_COPIED = 16, VDC_BLANK = 32,
	VDC_BUSY = 64
};

// What the chip does at set times
enum VdcEvent {
	VDC_LATCH,    // just before the background is fetched: the line's settings are taken
	VDC_SCROLL,   // the horizontal scroll is taken
	VDC_LINE_END, // the line's background is all fetched: the raster compare, and sprites start to be fetched
	VDC_OVER,     // the 17th sprite of a line is found
	VDC_HIT,      // sprite 0 meets another
	VDC_SAT_DONE, // the sprite table is copied
	VDC_COPY_DONE,
	VDC_EVENTS
};

enum VdcPhase { VDC_SYNC, VDC_ABOVE, VDC_DISPLAY, VDC_BELOW };

struct VdcCell { // 16 dots of a sprite, on one line
	uint16_t address; // its first word
	int16_t x;        // on the display
	uint8_t colour;   // its palette
	uint8_t flags;
};

struct Vdc {
	uint16_t reg[20];
	uint8_t pace;   // the mode, as it was given: 0 exact, 1 lines drawn whole, 2 and memory never waited for
	uint8_t select; // which of them $0002 and $0003 are
	uint8_t status;
	uint8_t latch; // a word's low byte, until its high byte is written
	uint16_t readBuffer;
	// The interrupt output, and when it last changed
	bool irq;
	bool everySprite; // given like pace: a line's sprites past the 16th are drawn too
	int32_t irqAt;
	// When the memory access that the processor last asked for is done
	int32_t busyUntil;

	int32_t next; // the soonest of at
	int32_t at[VDC_EVENTS];

	// Where the line is: the time of its dot 0 and the ticks a dot
	int32_t dot0;
	uint8_t dot;

	// Vertical: what part of the frame this line is in, and how many lines of it are left, this one too
	uint8_t phase;
	uint16_t left;
	bool first;    // the display's first line
	bool blanking; // the first line after the display: the vertical blank starts on it
	bool cut;      // the vertical sync cut the display short: the next line is that one
	bool burst;    // the display was off as the frame started, and stays off
	uint16_t raster;
	uint16_t row;  // the background's row that this line shows

	// The line's own settings, as latched
	uint16_t control, scrollX, lineRow;
	uint8_t access;  // MWR's low byte, taken as the vertical blank starts, but for its CG bit
	uint16_t start;  // the dot at which its background starts to be fetched
	uint16_t end;    // and the one after its last fetch
	uint16_t width;  // in dots
	bool shown;      // it's one of the display's

	// The background: characters fetched, and how far the one being fetched has got
	uint16_t characters, fetched;
	uint8_t part;
	uint16_t name, planes01;
	uint8_t background[VDC_MAX_DOTS + 32];

	// Sprites: the ones found for the next line, how many are fetched, and the dots they make. sprites is
	// the line shown, spritesNext the one being fetched.
	struct VdcCell cells[16];
	uint8_t cellCount, cellsFetched, cellDots;
	int32_t cellsAt; // when the first starts to be fetched
	bool nextHasSprites, hasSprites;
	int16_t hitX;
	uint16_t sprites[VDC_MAX_DOTS], spritesNext[VDC_MAX_DOTS];
	uint16_t sat[256]; // the sprite table, as last copied

	// Copies: whether one is wanted or runs, and its next word's number and time
	bool satWanted, satRuns, copyWanted, copyRuns;
	uint16_t satWord;
	int32_t satNext, copyNext;

	uint16_t vram[VDC_WORDS];
};

void vdcPowerOn(struct Vdc* v);
void vdcReset(struct Vdc* v);
// Brings the chip up to now
void vdcRun(struct Vdc* v, int32_t now);
// A line starts, its horizontal sync falling at now. sync: the vertical sync falls with it.
void vdcLine(struct Vdc* v, int32_t now, uint8_t dot, bool sync);
// The dot clock changes, now
void vdcSetDot(struct Vdc* v, int32_t now, uint8_t dot);
// The processor's reads and writes, address 0 to 3. They may hold it, which moves *now on.
uint8_t vdcRead(struct Vdc* v, int32_t* now, unsigned address);
void vdcWrite(struct Vdc* v, int32_t* now, unsigned address, uint8_t value);
// A write that needs nothing brought up to date, if this is one: a data word's low byte, or in the fastest
// mode all of it. False, and nothing done, if not.
static inline bool vdcQuickWrite(struct Vdc* v, unsigned address, uint8_t value) {
	if (v->select != 2 || address < 2) {
		return false;
	}
	if (address == 2) {
		v->latch = value;
		return true;
	}
	if (v->pace < 2 || v->satRuns || v->copyRuns) {
		return false;
	}
	static const uint16_t steps[4] = { 1, 32, 64, 128 };
	if (!(v->reg[0] & ~(VDC_WORDS - 1))) {
		v->vram[v->reg[0]] = (uint16_t) (v->latch | value << 8);
	}
	v->reg[0] += steps[v->reg[5] >> 11 & 3];
	return true;
}
// The dots from from to to, counted from the display's left edge, once they are fetched
void vdcDots(const struct Vdc* v, unsigned from, unsigned to, uint16_t* out);
// The dot of the line at which the display's left edge comes out
static inline unsigned vdcLeft(const struct Vdc* v) {
	return v->start + 25;
}
static inline bool vdcShown(const struct Vdc* v) {
	return v->shown && !v->burst;
}
// Whether the line has a background and no sprites
static inline bool vdcPlain(const struct Vdc* v) {
	return (v->control & 0x80) && (!v->hasSprites || !(v->control & 0x40));
}
void vdcRebase(struct Vdc* v, int32_t by);
void vdcLoaded(struct Vdc* v, int32_t now);
