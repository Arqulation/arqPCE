/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// HES music files: a game's sound program and its data, which the console itself runs. Written from Mamiya's "HES
// Music Format Spec" 1.00. A file is a header (the song to start with, the address to call with a song's number in A,
// and the eight mapping registers), then blocks of data, each with the physical address it goes to. What plays
// the music afterwards is the file's own handlers of the display's and the timer's interrupts.

#include "pce.h"

#include <stdlib.h>
#include <string.h>

#define HES_ROM 0x100000

static uint32_t word(const uint8_t* d) {
	return d[0] | d[1] << 8 | d[2] << 16 | (uint32_t) d[3] << 24;
}

bool hesIs(const uint8_t* data, size_t size) {
	return size >= 0x20 && !memcmp(data, "HESM", 4);
}

bool hesLoad(struct Pce* p, const uint8_t* data, size_t size) {
	if (!hesIs(data, size)) {
		return false;
	}
	uint8_t* const rom = calloc(1, HES_ROM);
	if (!rom) {
		return false;
	}
	bool any = false;
	for (size_t at = 0x10; size - at >= 0x10 && !memcmp(data + at, "DATA", 4);) {
		uint32_t length = word(data + at + 4);
		uint32_t const to = word(data + at + 8);
		at += 0x10;
		// (some files end before their data should)
		length = length > size - at ? (uint32_t) (size - at) : length;
		if (to < HES_ROM) {
			memcpy(rom + to, data + at, length < HES_ROM - to ? length : HES_ROM - to);
			any |= length != 0;
		}
		at += length;
	}
	struct PceHes h = { .on = true, .request = (uint16_t) (data[6] | data[7] << 8) };
	memcpy(h.mpr, data + 8, 8);
	bool const ok = any && pceLoadPlain(p, rom, HES_ROM, PCE_TURBOGRAFX);
	free(rom);
	if (ok) {
		p->hes = h;
		hesPlay(p, data[5]);
	}
	return ok;
}

void hesPlay(struct Pce* p, uint8_t song) {
	p->hes.song = song;
	pceReset(p);
}

// What runs once the song's start has returned: interrupts on, and round and round. It's where the console has nothing
static const uint8_t waitLoop[4] = { 0x58, 0x80, 0xFE, 0xEA }; // CLI, BRA to itself
#define WAIT_AT 0x1C00

uint8_t hesWait(uint32_t address) {
	return waitLoop[address & 3];
}

// After a reset: the processor as the file's header has it, about to start the song
void hesStart(struct Pce* p) {
	struct HuC6280* const c = &p->s.cpu;
	memset(p->s.ram, 0, sizeof p->s.ram);
	memcpy(c->mpr, p->hes.mpr, sizeof c->mpr);
	c->mpr[0] = 0xFF; // where what's above is
	c->cycle = p->fastCycle;
	c->a = p->hes.song;
	c->x = c->y = 0;
	c->pc = p->hes.request;
	// It returns with RTS, which adds one
	p->s.ram[0x1FF] = (WAIT_AT - 1) >> 8;
	p->s.ram[0x1FE] = (WAIT_AT - 1) & 0xFF;
	c->s = 0xFD;
	p->loop.busy = true;
}
