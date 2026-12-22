/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Arcade Card: 2 MiB that a program reaches a byte at a time through four ports. Each has the address
// to use next, and can move it by itself after every byte. Written from Tomaitheous's notes on its registers.

#include "cd/cd.h"

// A port's control register
enum { MOVES = 1, INDEXED = 2, STEP_SIGNED = 4, OFFSET_SIGNED = 8, MOVES_BASE = 0x10, TRIGGER = 0x60, ON_LOW = 0x20, ON_HIGH = 0x40 };

static uint32_t widened(uint16_t v, bool isSigned) {
	return isSigned && v & 0x8000 ? v | 0xFF0000u : v;
}

static void addOffset(struct ArcadePort* p) {
	p->base = (p->base + widened(p->offset, p->control & OFFSET_SIGNED)) & 0xFFFFFF;
}

uint8_t arcadeData(struct Cd* c, unsigned port, bool write, uint8_t value) {
	struct ArcadePort* const p = &c->arcade.port[port & 3];
	uint32_t const offset = p->control & INDEXED ? widened(p->offset, p->control & OFFSET_SIGNED) : 0;
	uint32_t const at = (p->base + offset) & (ARCADE_RAM - 1);
	if (write) {
		c->arcadeRam[at] = value;
		c->arcade.top = at >= c->arcade.top ? at + 1 : c->arcade.top;
	} else {
		value = c->arcadeRam[at];
	}
	if (p->control & MOVES) {
		if (p->control & MOVES_BASE) {
			p->base = (p->base + widened(p->step, p->control & STEP_SIGNED)) & 0xFFFFFF;
		} else {
			p->offset = (uint16_t) (p->offset + p->step);
		}
	}
	return value;
}

uint8_t arcadeRead(struct Cd* c, unsigned address) {
	const struct ArcadeState* const a = &c->arcade;
	address &= 0xFF;
	if (address < 0x40) {
		const struct ArcadePort* const p = &a->port[address >> 4];
		switch (address & 15) {
		case 0:
		case 1:
			return arcadeData(c, address >> 4, false, 0);
		case 2:
		case 3:
		case 4:
			return (uint8_t) (p->base >> 8 * ((address & 15) - 2));
		case 5:
			return (uint8_t) p->offset;
		case 6:
			return p->offset >> 8;
		case 7:
			return (uint8_t) p->step;
		case 8:
			return p->step >> 8;
		case 9:
			return p->control;
		default:
			return 0;
		}
	}
	switch (address) {
	case 0xE0:
	case 0xE1:
	case 0xE2:
	case 0xE3:
		return (uint8_t) (a->shift >> 8 * (address & 3));
	case 0xE4:
		return a->shiftBy;
	case 0xE5:
		return a->rotateBy;
	case 0xEC:
	case 0xED:
		return 0;
	case 0xFE:
		return 0x10; // its version
	case 0xFF:
		return 0x51; // what says it's here
	default:
		return 0xFF;
	}
}

void arcadeWrite(struct Cd* c, unsigned address, uint8_t value) {
	struct ArcadeState* const a = &c->arcade;
	address &= 0xFF;
	if (address < 0x40) {
		struct ArcadePort* const p = &a->port[address >> 4];
		unsigned const by = 8 * ((address & 15) - 2);
		switch (address & 15) {
		case 0:
		case 1:
			arcadeData(c, address >> 4, true, value);
			break;
		case 2:
		case 3:
		case 4:
			p->base = (p->base & ~(0xFFu << by)) | (uint32_t) value << by;
			break;
		case 5:
			p->offset = (uint16_t) ((p->offset & 0xFF00) | value);
			if ((p->control & TRIGGER) == ON_LOW) {
				addOffset(p);
			}
			break;
		case 6:
			p->offset = (uint16_t) ((p->offset & 0xFF) | value << 8);
			if ((p->control & TRIGGER) == ON_HIGH) {
				addOffset(p);
			}
			break;
		case 7:
			p->step = (uint16_t) ((p->step & 0xFF00) | value);
			break;
		case 8:
			p->step = (uint16_t) ((p->step & 0xFF) | value << 8);
			break;
		case 9:
			p->control = value & 0x7F;
			break;
		case 10:
			addOffset(p);
			break;
		default:
			break;
		}
		return;
	}
	// The low four bits say how far, 8 to 15 for the other way
	unsigned const n = value & 15;
	switch (address) {
	case 0xE0:
	case 0xE1:
	case 0xE2:
	case 0xE3:
		a->shift = (a->shift & ~(0xFFu << 8 * (address & 3))) | (uint32_t) value << 8 * (address & 3);
		break;
	case 0xE4:
		a->shiftBy = value;
		a->shift = n < 8 ? a->shift << n : a->shift >> (16 - n);
		break;
	case 0xE5:
		a->rotateBy = value;
		if (n) {
			a->shift = n < 8 ? a->shift << n | a->shift >> (32 - n) : a->shift >> (16 - n) | a->shift << (16 + n);
		}
		break;
	default:
		break;
	}
}

void arcadeLoaded(struct Cd* c) {
	for (unsigned i = 0; i < 4; i++) {
		c->arcade.port[i].base &= 0xFFFFFF;
		c->arcade.port[i].control &= 0x7F;
	}
	c->arcade.top = c->arcade.top > ARCADE_RAM ? ARCADE_RAM : c->arcade.top;
}
