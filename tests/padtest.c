/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// padtest: reads the controllers as programs do, through the port alone: one pad, five on a multitap, a
// six-button pad's two halves, and a mouse.

#include "pce.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Pce* p;
static uint8_t port;
static int32_t now;
static unsigned bad;

static void out(uint8_t value) {
	now += 60;
	pcePadsWrite(p, now, port, value);
	port = value;
}

static uint8_t in(void) {
	return pcePadsRead(p, port) & 15;
}

// Back to the first player, then each player's directions and buttons, as a program that reads five does
static void scan(uint8_t got[5], unsigned players) {
	out(1);
	out(3);
	out(1);
	for (unsigned n = 0; n < players; n++) {
		if (n) {
			out(1);
		}
		got[n] = (uint8_t) (in() << 4);
		out(0);
		got[n] = (uint8_t) ~(got[n] | in());
	}
}

static void check(const char* what, unsigned got, unsigned wanted) {
	bool const ok = got == wanted;
	printf("%-44s %02x, wanted %02x%s\n", what, got, wanted, ok ? "" : " WRONG");
	bad += !ok;
}

// The Memory Base 128, driven as programs do
static void sendBits(uint32_t value, unsigned bits) {
	for (unsigned i = 0; i < bits; i++) {
		uint8_t const b = value >> i & 1;
		out(b);
		out(b | 2);
		out(b);
	}
}

static uint32_t receive(unsigned bits) {
	uint32_t value = 0;
	for (unsigned i = 0; i < bits; i++) {
		out(0);
		out(2);
		value |= i < 32 ? (uint32_t) (in() & 1) << i : 0;
		out(0);
	}
	return value;
}

static unsigned wake(void) {
	sendBits(0xA8, 8);
	sendBits(0, 1);
	unsigned const first = in();
	sendBits(1, 1);
	return first << 4 | in();
}

static void ask(bool reading, uint32_t address, uint32_t bits) {
	sendBits(reading, 1);
	sendBits(address, 10);
	sendBits(bits, 20);
}

static void memoryBase(void) {
	uint8_t got[5];
	p->port[0] = PCE_PAD;
	p->buttons[0] = 0x24;
	out(0);
	check("no memory base: the pad answers", wake() == 4, 0);
	if (!pceAddMemoryBase(p)) {
		bad++;
		return;
	}
	scan(got, 1);
	check("memory base: the pad comes through", got[0], 0x24);
	check("it wakes, and gives both bits back", wake(), 4);
	ask(false, 0x3FF, 12);
	sendBits(0x5A7, 12);
	sendBits(0, 5);
	scan(got, 1);
	check("then the pad again", got[0], 0x24);
	check("the write is in the last 128 bytes", p->base->memory[0x1FF80] | p->base->memory[0x1FF81] << 8, 0x5A7);
	check("it wakes again", wake(), 4);
	ask(true, 0x3FF, 1024 + 32);
	check("read back", receive(12), 0x5A7);
	static uint8_t kept[sizeof(struct MemoryBase)];
	size_t const size = memoryBaseSave(p->base, kept);
	receive(1012);
	check("past the end is the start, its mark", receive(32), 0x630);
	sendBits(0, 3);
	scan(got, 1);
	check("then the pad again", got[0], 0x24);
	memset(p->base->memory, 0, PCE_MEMORY_BASE);
	check("a state fits", memoryBaseFits(kept, size) && !memoryBaseFits(kept, size - 1), 1);
	memoryBaseLoad(p->base, kept, size);
	receive(1012);
	check("a state goes on in the middle of a read", receive(32), 0x630);
	sendBits(0, 3);
	memoryBaseLoad(p->base, kept, 0);
	check("a state without it leaves its saves", p->base->memory[0x1FF80], 0xA7);
	// Spoilt states: whatever they say, it stays inside its memory and goes back to sleep
	uint32_t seed = 1;
	for (unsigned round = 0; round < 20000; round++) {
		for (unsigned i = 0; i < sizeof(struct MemoryBaseState); i++) {
			seed = seed * 1664525 + 1013904223;
			if (i != offsetof(struct MemoryBaseState, present)) {
				kept[i] = (uint8_t) (seed >> (seed >> 30 ? 24 : 29));
			}
		}
		memoryBaseLoad(p->base, kept, size);
		for (unsigned i = 0; i < 200; i++) {
			seed = seed * 1664525 + 1013904223;
			memoryBaseClock(p->base, seed >> 31);
		}
	}
	for (unsigned i = 0; i < 0x100000 + 40; i++) {
		memoryBaseClock(p->base, true);
	}
	check("spoilt states: asleep in the end", p->base->s.step, 0);
}

int main(void) {
	p = calloc(1, sizeof *p);
	if (!p) {
		return 2;
	}
	uint8_t got[5];
	for (unsigned n = 0; n < 5; n++) {
		p->port[n] = PCE_PAD;
		p->buttons[n] = (uint16_t) (0x11 << n & 0xFF);
	}
	scan(got, 1);
	check("one pad", got[0], 0x11);
	scan(got, 5);
	check("no multitap: the second read is the first pad", got[1], 0x11);
	p->tap = true;
	scan(got, 5);
	for (unsigned n = 0; n < 5; n++) {
		check("multitap", got[n], 0x11 << n & 0xFF);
	}
	out(0);
	out(1);
	check("past the fifth pad", in(), 0);

	p->tap = false;
	p->port[0] = PCE_PAD6;
	p->buttons[0] = PCE_UP | PCE_I | PCE_III | PCE_VI;
	uint8_t halves[2];
	scan(got, 1);
	halves[0] = got[0];
	scan(got, 1);
	halves[1] = got[0];
	unsigned const extra = halves[0] >> 4 == 15 ? 0 : 1;
	check("six buttons: the usual half", halves[!extra], 0x11);
	check("the other: every direction, III and VI", halves[extra], 0xF9);

	p->port[0] = PCE_MOUSE;
	p->buttons[0] = PCE_II;
	p->motionX[0] = 0x25;
	p->motionY[0] = -0x12;
	now += PCE_LINE * 200;
	uint8_t nibble[4];
	for (unsigned i = 0; i < 4; i++) {
		out(1);
		out(3);
		out(1);
		nibble[i] = in();
		out(0);
	}
	check("mouse: right is negative", nibble[0] << 4 | nibble[1], (uint8_t) -0x25);
	check("mouse: up is positive", nibble[2] << 4 | nibble[3], 0x12);
	check("mouse: button II", ~in() & 15, 2);
	memoryBase();
	printf(bad ? "%u wrong\n" : "all read right\n", bad);
	free(p->base);
	free(p);
	return bad != 0;
}
