/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The controller port: two lines out (SEL and CLR) and four in. A pad gives its directions while SEL is
// high and its buttons while it's low, each low when held. A multitap moves to the next pad each time SEL
// rises, and goes back to the first while CLR and SEL are both high.

#include "pce.h"

enum { SEL = 1, CLR = 2 };

// A mouse gives its motion in four halves; left alone this long, it starts again from the first
#define MOUSE_REST (PCE_LINE * 40)

static uint8_t pad(const struct Pce* p, unsigned n, bool sel) {
	uint16_t const b = p->buttons[n];
	switch (p->port[n]) {
	case PCE_PAD6:
		if (p->s.scan & 1) {
			// The other half: no real pad holds every direction at once, which tells them apart
			return sel ? 0 : ~(b >> 8) & 15;
		}
		// fall through
	case PCE_PAD:
		return ~(sel ? b >> 4 : b) & 15;
	case PCE_MOUSE: {
		if (!sel) {
			return ~b & 15;
		}
		uint8_t const motion = (uint8_t) (p->s.mouseStep & 2 ? p->s.mouseY[n] : p->s.mouseX[n]);
		return p->s.mouseStep & 1 ? motion & 15 : motion >> 4;
	}
	default:
		return 15;
	}
}

uint8_t pcePadsRead(struct Pce* p, uint8_t port) {
	// The lines nothing drives read 1: 4 and 5, and 7, which a CD-ROM² unit pulls down. Bit 6 tells a
	// PC Engine from a TurboGrafx-16, for games that run on one only.
	uint8_t const fixed = (p->model == PCE_TURBOGRAFX ? 0x30 : 0x70) | (p->cd ? 0 : 0x80);
	if (p->base && p->base->s.step) {
		return fixed | p->base->s.out;
	}
	unsigned const n = p->tap ? p->s.player : 0;
	if (port & CLR) {
		uint8_t lines = 0;
		if (p->link) {
			pceLinkRead(p, p->s.cpu.clock, &lines);
		}
		return fixed | lines;
	}
	return fixed | (n < PCE_PLAYERS ? pad(p, n, port & SEL) : 0);
}

void pcePadsWrite(struct Pce* p, int32_t now, uint8_t before, uint8_t value) {
	struct PceState* const s = &p->s;
	if (p->link && ((before ^ value) & 3)) {
		pceLinkWrite(p, now, value);
	}
	bool const clear = !(before & CLR) && (value & CLR);
	if (clear && p->base) {
		memoryBaseClock(p->base, value & SEL);
	}
	if (clear) {
		s->scan ^= 1;
		if (now - s->mouseAt > MOUSE_REST || now < s->mouseAt) {
			s->mouseStep = 3;
		}
		s->mouseAt = now;
		s->mouseStep = (s->mouseStep + 1) & 3;
		if (s->mouseStep == 0) {
			for (unsigned n = 0; n < PCE_PLAYERS; n++) {
				// Left and up count up
				int const x = p->motionX[n], y = p->motionY[n];
				s->mouseX[n] = (int8_t) (x < -127 ? 127 : x > 127 ? -127 : -x);
				s->mouseY[n] = (int8_t) (y < -127 ? 127 : y > 127 ? -127 : -y);
				p->motionX[n] = p->motionY[n] = 0;
			}
		}
	}
	if (value & CLR) {
		if (value & SEL) {
			s->player = 0;
		}
	} else if (!(before & SEL) && (value & SEL) && s->player < PCE_PLAYERS) {
		s->player++;
	}
}
