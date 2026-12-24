/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Memory Base 128 (and the Save-kun, which works alike): 128 KiB of battery-backed memory between the
// console and its controller. It takes a bit from SEL each time CLR rises, lowest first. A pad is read
// with SEL high there, so a byte of $A8 wakes it, and then the controller is cut off until it's done:
// 2 bits it echoes, 1 to read or 0 to write, 10 of address in 128 bytes, 20 of length in bits, the data,
// 2 more after a write, and 3 more.

#include "pce.h"

#include <stdlib.h>
#include <string.h>

enum { ASLEEP, ECHO, REQUEST, ADDRESS, LENGTH, DATA, TAIL };

// As the games leave an empty one: the sum of the rest of its list, how much is used, and its name
static void format(uint8_t* memory) {
	static const uint8_t empty[] = { 0x30, 0x06, 0, 0, 0xD2, 0xD3, 0xD8, 0xCD, 0xDE, 0xB0, 0xBD, '1', '2', '8', 0, 0 };
	memset(memory, 0, PCE_MEMORY_BASE);
	memcpy(memory, empty, sizeof empty);
}

bool pceAddMemoryBase(struct Pce* p) {
	if (!p->base) {
		p->base = calloc(1, sizeof *p->base);
		if (p->base) {
			p->base->s.present = 1;
			format(p->base->memory);
		}
	}
	return p->base;
}

unsigned memoryBaseWoken; // for the tests

static void next(struct MemoryBaseState* s, uint8_t step, uint32_t bits) {
	s->step = step;
	s->left = bits;
}

void memoryBaseClock(struct MemoryBase* m, bool bit) {
	struct MemoryBaseState* const s = &m->s;
	s->out = 0;
	switch (s->step) {
	case ASLEEP:
		s->shift = (uint8_t) (s->shift >> 1 | bit << 7);
		if (s->shift == 0xA8) {
			next(s, ECHO, 2);
			memoryBaseWoken++;
			s->shift = 0xFF;
		}
		return;
	case ECHO:
		s->out = (uint8_t) (bit << 2);
		if (!--s->left) {
			next(s, REQUEST, 1);
		}
		return;
	case REQUEST:
		s->reading = bit;
		s->at = s->length = 0;
		next(s, ADDRESS, 10);
		return;
	case ADDRESS:
		s->at |= (uint32_t) bit << (20 - s->left);
		if (!--s->left) {
			next(s, LENGTH, 20);
		}
		return;
	case LENGTH:
		s->length |= (uint32_t) bit << (20 - s->left);
		if (--s->left) {
			return;
		}
		if (s->length) {
			next(s, DATA, s->length);
		} else {
			next(s, TAIL, s->reading ? 3 : 5);
		}
		return;
	case DATA: {
		uint8_t* const byte = &m->memory[s->at >> 3];
		unsigned const n = s->at & 7;
		if (s->reading) {
			s->out = *byte >> n & 1;
		} else {
			*byte = (uint8_t) ((*byte & ~(1 << n)) | bit << n);
		}
		s->at = (s->at + 1) % (PCE_MEMORY_BASE * 8);
		if (!--s->left) {
			next(s, TAIL, s->reading ? 3 : 5);
		}
		return;
	}
	default:
		if (!--s->left) {
			next(s, ASLEEP, 0);
		}
	}
}

size_t memoryBaseSave(const struct MemoryBase* m, uint8_t* data) {
	memcpy(data, &m->s, sizeof m->s);
	memcpy(data + sizeof m->s, m->memory, sizeof m->memory);
	return sizeof m->s + sizeof m->memory;
}

// Whether what's there can be loaded; a state from before this was plugged in has nothing there
bool memoryBaseFits(const uint8_t* data, size_t size) {
	struct MemoryBaseState s;
	if (size < sizeof s) {
		return true;
	}
	memcpy(&s, data, sizeof s);
	return s.present != 1 || size - sizeof s >= PCE_MEMORY_BASE;
}

void memoryBaseLoad(struct MemoryBase* m, const uint8_t* data, size_t size) {
	struct MemoryBaseState s = { 0 };
	if (size >= sizeof s) {
		memcpy(&s, data, sizeof s);
	}
	if (s.present != 1) {
		// Its saves stay as they are
		next(&m->s, ASLEEP, 0);
		m->s.out = 0;
		m->s.shift = 0xFF;
		return;
	}
	memcpy(m->memory, data + sizeof s, sizeof m->memory);
	s.at %= PCE_MEMORY_BASE * 8;
	static const uint32_t most[] = { 0, 2, 1, 10, 20, 0xFFFFF, 5 };
	if (s.step > TAIL || s.left > most[s.step] || (s.step && !s.left)) {
		next(&s, ASLEEP, 0);
	}
	s.out &= 5;
	s.reading = s.reading != 0;
	s.length &= 0xFFFFF;
	m->s = s;
}
