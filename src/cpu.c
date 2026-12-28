/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6280 on this machine's bus

#include "pce.h"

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
	uint8_t const v = pceIoRead(p, c, (uint32_t) bank << 13 | a);
	TRACE_IO(p, bank, a, v, false);
	return v;
}

static inline void busWrite(struct Pce* p, struct HuC6280* c, uint8_t bank, uint16_t a, uint8_t v) {
	uint8_t* const page = p->write[bank];
	p->loop.busy = true;
	if (__builtin_expect(page != NULL, 1)) {
		page[a] = v;
	} else {
		pceIoWrite(p, c, (uint32_t) bank << 13 | a, v);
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

#define HUC6280_NAME(x) cpu##x
#define HUC6280_BUS struct Pce
#define HUC6280_RD(m, c, b, a) busRead(m, c, b, a)
#define HUC6280_WR(m, c, b, a, v) busWrite(m, c, b, a, v)
#define HUC6280_ST(m, c, n, v) pceStore(m, c, n, v)
#define HUC6280_IN(m, c) pcePadsRead(m, (c)->port)
#define HUC6280_OUT(m, c, before, v) pcePadsWrite(m, (c)->clock, before, v)
#define HUC6280_FAST(m) (m)->fastCycle
#define HUC6280_LOOP(m, c) loop(m, c)
#define HUC6280_PSG(m, c, r, v) psg(m, (c)->clock, r, v)
#define HUC6280_STOP(m, c) stop(m, c)
#define HUC6280_KEEP(m, t) ((m)->s.transfer = (t))
#include "cpu/huc6280.inc"

// Fast mode's: an instruction's cycles counted all at once
#undef HUC6280_NAME
#define HUC6280_NAME(x) fast##x
#define HUC6280_WHOLE
#include "cpu/huc6280.inc"

static __attribute__((noinline)) void runExact(struct Pce* p, struct HuC6280* c) {
	while (c->clock < p->limit) {
		TRACE(p);
		cpuStep(p, c);
	}
}

static __attribute__((noinline)) void runFast(struct Pce* p, struct HuC6280* c) {
	while (c->clock < p->limit) {
		TRACE(p);
		fastStep(p, c);
	}
}

void pceCpuRun(struct Pce* p) {
	struct HuC6280* const c = &p->s.cpu;
	if (p->s.transfer.length) {
		struct HuC6280Transfer const t = p->s.transfer;
		p->s.transfer.length = 0;
		if (p->mode == PCE_FAST) {
			fastTransfer(p, c, t);
		} else {
			cpuTransfer(p, c, t);
		}
		if (p->s.transfer.length) {
			return;
		}
	}
	if (c->clock >= c->timerAt) {
		cpuTimer(c);
		pceSetLimit(p);
	}
	if (p->mode == PCE_FAST) {
		runFast(p, c);
	} else {
		runExact(p, c);
	}
}

void pceCpuReset(struct Pce* p) {
	cpuReset(p, &p->s.cpu);
	p->loop.busy = true;
}

// At high speed, at the one it has now. A state always has the console's
void pceCpuSpeed(struct Pce* p) {
	struct HuC6280* const c = &p->s.cpu;
	c->cycle = c->cycle == 12 ? 12 : p->fastCycle;
}

void pceCpuRebase(struct Pce* p, int32_t by) {
	cpuRebase(&p->s.cpu, by);
	p->loop.busy = true;
}

void pceCpuLoaded(struct Pce* p) {
	cpuLoaded(&p->s.cpu);
	p->loop.busy = true;
}

void pceCpuIrq(struct Pce* p, unsigned line, bool active, int32_t at) {
	cpuLine(&p->s.cpu, line, active, at);
}

uint8_t pceCpuHardwareRead(struct Pce* p, uint32_t address) {
	return cpuHardwareRead(p, &p->s.cpu, address);
}

void pceCpuHardwareWrite(struct Pce* p, uint32_t address, uint8_t value) {
	cpuHardwareWrite(p, &p->s.cpu, address, value);
	pceSetLimit(p);
}
