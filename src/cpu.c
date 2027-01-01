/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6280 on this machine's bus

#include "cpubus.h"

#define HUC6280_NAME(x) cpu##x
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
		if (p->rate) {
			pcePartTransfer(p, c, t);
		} else if (p->mode == PCE_FAST) {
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
	if (p->rate) {
		pcePartRun(p, c);
	} else if (p->mode == PCE_FAST) {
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
