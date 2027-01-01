/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What the HuC6280 is given of this machine: for cpu.c and cpupart.c, which include cpu/huc6280.inc after it

#ifndef PCE_CPUBUS_H
#define PCE_CPUBUS_H

#include "pce.h"

// Under which name the bus's functions are called
#ifndef PCE_BUS
#define PCE_BUS(name) name
#endif

// The tests' tracing build looks at every instruction before it runs, and at what it reads and writes of the chips
#ifdef PCE_TRACE
#define TRACE(p) pceTrace(p)
#define TRACE_IO(p, bank, a, v, write) traceIo(p, (uint32_t) (bank) << 13 | (a), v, write)
#else
#define TRACE(p) ((void) 0)
#define TRACE_IO(p, bank, a, v, write) ((void) 0)
#endif

static inline uint8_t busRead(struct Pce* p, struct HuC6280* c, uint8_t bank, uint16_t a) {
	const uint8_t* const page = p->read[bank];
	if (__builtin_expect(page != NULL, 1)) {
		return page[a];
	}
	p->loop.busy = true;
	uint8_t const v = PCE_BUS(pceIoRead)(p, c, (uint32_t) bank << 13 | a);
	TRACE_IO(p, bank, a, v, false);
	return v;
}

static inline void busWrite(struct Pce* p, struct HuC6280* c, uint8_t bank, uint16_t a, uint8_t v) {
	uint8_t* const page = p->write[bank];
	p->loop.busy = true;
	if (__builtin_expect(page != NULL, 1)) {
		page[a] = v;
	} else {
		PCE_BUS(pceIoWrite)(p, c, (uint32_t) bank << 13 | a, v);
		TRACE_IO(p, bank, a, v, true);
	}
}

// A program that waits runs the same few instructions again and again until an interrupt. When a loop comes
// round with every register as it was, having written nothing and read only memory, it will do so until
// something outside happens, so as many turns as fit before that are taken at once. The time is the same as
// if each had run.
static inline void loop(struct Pce* p, struct HuC6280* c) {
	struct PceLoop* const l = &p->loop;
	uint32_t const registers = c->a | c->x << 8 | c->y << 16 | (uint32_t) c->p << 24;
	if (l->pc == c->pc && !l->busy && l->registers == registers && l->s == c->s && !c->changed && !c->nmi) {
		int32_t const turn = c->clock - l->at;
		if (turn > 0 && p->limit > c->clock) {
			c->clock += (p->limit - c->clock) / turn * turn;
		}
	}
	*l = (struct PceLoop) { .registers = registers, .at = c->clock, .pc = c->pc, .s = c->s };
}

// A block transfer can take longer than a frame, and stops at the frame's end. The next frame's lines would be drawn
// over this one's otherwise, before it's shown and without a state made between the two knowing of them.
static inline bool stop(const struct Pce* p, const struct HuC6280* c) {
	return c->clock >= p->limit && pceFrameOver(p, c->clock);
}

static void psg(struct Pce* p, int32_t now, unsigned r, uint8_t v) {
	psgWrite(&p->s.psg, &p->psgFast, &p->s.mixer, (now + p->s.soundOffset) / 6, r, v);
}

#define HUC6280_BUS struct Pce
#define HUC6280_RD(m, c, b, a) busRead(m, c, b, a)
#define HUC6280_WR(m, c, b, a, v) busWrite(m, c, b, a, v)
#define HUC6280_ST(m, c, n, v) PCE_BUS(pceStore)(m, c, n, v)
#define HUC6280_IN(m, c) pcePadsRead(m, (c)->port)
#define HUC6280_OUT(m, c, before, v) pcePadsWrite(m, (c)->clock, before, v)
#define HUC6280_FAST(m) (m)->fastCycle
#define HUC6280_LOOP(m, c) loop(m, c)
#define HUC6280_PSG(m, c, r, v) psg(m, (c)->clock, r, v)
#define HUC6280_STOP(m, c) stop(m, c)
#define HUC6280_KEEP(m, t) ((m)->s.transfer = (t))

#endif
