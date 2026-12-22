/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6280 on this machine's bus

#include "pce.h"

static inline uint8_t busRead(struct Pce* p, struct HuC6280* c, uint32_t a) {
	const uint8_t* const page = p->read[a >> 13];
	return __builtin_expect(page != NULL, 1) ? page[a & 0x1FFF] : pceIoRead(p, c, a);
}

static inline void busWrite(struct Pce* p, struct HuC6280* c, uint32_t a, uint8_t v) {
	uint8_t* const page = p->write[a >> 13];
	if (__builtin_expect(page != NULL, 1)) {
		page[a & 0x1FFF] = v;
	} else {
		pceIoWrite(p, c, a, v);
	}
}

static void psg(struct Pce* p, int32_t now, unsigned r, uint8_t v) {
	psgWrite(&p->s.psg, &p->s.mixer, (now + p->s.soundOffset) / 6, r, v);
}

#define HUC6280_NAME(x) cpu##x
#define HUC6280_BUS struct Pce
#define HUC6280_RD(m, c, a) busRead(m, c, a)
#define HUC6280_WR(m, c, a, v) busWrite(m, c, a, v)
#define HUC6280_ST(m, c, n, v) pceStore(m, c, n, v)
#define HUC6280_IN(m, c) pcePadsRead(m, (c)->port)
#define HUC6280_OUT(m, c, before, v) pcePadsWrite(m, (c)->clock, before, v)
#define HUC6280_PSG(m, c, r, v) psg(m, (c)->clock, r, v)
#include "cpu/huc6280.inc"

void pceCpuRun(struct Pce* p) {
	struct HuC6280* const c = &p->s.cpu;
	while (c->clock < p->limit) {
		cpuStep(p, c);
	}
}

void pceCpuReset(struct Pce* p) {
	cpuReset(p, &p->s.cpu);
}

void pceCpuRebase(struct Pce* p, int32_t by) {
	cpuRebase(&p->s.cpu, by);
}

void pceCpuLoaded(struct Pce* p) {
	cpuLoaded(&p->s.cpu);
}

void pceCpuIrq(struct Pce* p, bool active, int32_t at) {
	cpuLine(&p->s.cpu, HUC6280_IRQ1, active, at);
}

uint8_t pceCpuHardwareRead(struct Pce* p, uint32_t address) {
	return cpuHardwareRead(p, &p->s.cpu, address);
}

void pceCpuHardwareWrite(struct Pce* p, uint32_t address, uint8_t value) {
	cpuHardwareWrite(p, &p->s.cpu, address, value);
}
