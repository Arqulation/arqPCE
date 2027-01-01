/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6280 at a speed whose cycle is no whole number of ticks. It's built by itself (see CMakeLists.txt): with cpu.c's
// two, the compiler would put less of the bus into each, and the console's own speed would pay for it.

// (by other names, since a function that's called from here too isn't put into cpu.c's loops either)
#define PCE_BUS(name) name##Part
#include "cpubus.h"

#define HUC6280_TICKS(m, c, n) pceTicks(m, c, n)
#define HUC6280_NAME(x) part##x
#include "cpu/huc6280.inc"
#undef HUC6280_NAME
#define HUC6280_NAME(x) partFast##x
#define HUC6280_WHOLE
#include "cpu/huc6280.inc"

void pcePartTransfer(struct Pce* p, struct HuC6280* c, struct HuC6280Transfer t) {
	if (p->mode == PCE_FAST) {
		partFastTransfer(p, c, t);
	} else {
		partTransfer(p, c, t);
	}
}

void pcePartRun(struct Pce* p, struct HuC6280* c) {
	if (p->mode == PCE_FAST) {
		while (c->clock < p->limit) {
			TRACE(p);
			partFastStep(p, c);
		}
	} else {
		while (c->clock < p->limit) {
			TRACE(p);
			partStep(p, c);
		}
	}
}
