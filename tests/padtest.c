/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// padtest: reads the controllers as programs do, through the port alone: one pad, five on a multitap, a
// six-button pad's two halves, and a mouse.

#include "pce.h"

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
	printf(bad ? "%u wrong\n" : "all read right\n", bad);
	free(p);
	return bad != 0;
}
