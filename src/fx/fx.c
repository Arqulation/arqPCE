/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The PC-FX: its bus, and what happens when

#include "jit.h"

#include <string.h>

#define FX_NEVER INT32_MAX
#define TOP 22 // the picture's first line
#define TIMER_STEP 15
#define PAD_TIME 2600 // a pad's 32 bits: about 120 microseconds, a guess

static void lineTo(struct Fx* f, int32_t now);

// --- Interrupts ---

static uint8_t waiting(const struct FxState* s) {
	return (uint8_t) (s->vdc[1].irq << FX_IRQ_VDC_B | (s->kingEvents != 0) << FX_IRQ_KING | s->vdc[0].irq << FX_IRQ_VDC_A | (s->pad[0].done || s->pad[1].done) << FX_IRQ_PAD |
		s->timerIrq << FX_IRQ_TIMER);
}

static void updateIrq(struct Fx* f) {
	struct FxState* const s = &f->s;
	unsigned const active = waiting(s) & ~s->mask & 0x7F;
	int level = -1;
	if (!active) {
		s->cpu.level = -1;
		return;
	}
	for (unsigned n = 0; active >> n; n++) {
		// Each source has the level its priority gives it, over 8
		int const own = 8 + (s->priority[n >> 2] >> 3 * (n & 3) & 7);
		level = active >> n & 1 && own > level ? own : level;
	}
	s->cpu.level = (int8_t) level;
}

static void setLimit(struct Fx* f) {
	const struct FxState* const s = &f->s;
	int32_t limit = s->lineAt + FX_LINE;
	limit = s->vdc[0].next < limit ? s->vdc[0].next : limit;
	limit = s->vdc[1].next < limit ? s->vdc[1].next : limit;
	// (With its interrupt off, or asked for already, the timer running out changes nothing: five games leave it going
	// round every 15 clocks)
	limit = s->timerControl & 1 && !s->timerIrq && s->timerAt < limit ? s->timerAt : limit;
	for (unsigned n = 0; n < 2; n++) {
		limit = s->pad[n].busy && s->pad[n].at < limit ? s->pad[n].at : limit;
	}
	f->others = s->frameDone ? INT32_MIN : limit;
	f->driveAt = driveNext(&f->cd.s);
	int32_t const drive = fxKingNext(f);
	f->limit = drive < f->others ? drive : f->others;
}

// --- At another speed ---

static inline bool otherSpeed(const struct Fx* f) {
	return __builtin_expect(f->speed.times != f->speed.over, 0);
}

// The first of the processor's clocks that's at or after one of the console's
static int32_t ownClock(const struct Fx* f, int32_t at) {
	int64_t const n = (int64_t) at * f->speed.times;
	int64_t const own = (n > 0 ? n + f->speed.over - 1 : n) / f->speed.over;
	return at == INT32_MIN ? at : own > INT32_MAX ? INT32_MAX : (int32_t) own;
}

static void toConsole(struct Fx* f) {
	struct FxSpeed* const p = &f->speed;
	p->own = f->s.cpu.clock;
	p->was = f->s.cpu.clock = (int32_t) ((int64_t) p->own * p->over / p->times);
	f->limit = p->due;
}

static void toOwn(struct Fx* f) {
	struct FxSpeed* const p = &f->speed;
	f->s.cpu.clock = p->own + ownClock(f, f->s.cpu.clock - p->was); // (a chip may have made it wait)
	p->due = f->limit;
	f->limit = ownClock(f, p->due);
}

void fxSetSpeed(struct Fx* f, unsigned times, unsigned over) {
	f->speed.times = (int32_t) times;
	f->speed.over = (int32_t) over;
}

// A program that takes the disc's bytes itself has the drive's next one due every few loads. While nothing else is,
// only the drive has to go on.
static bool driveOnly(struct Fx* f) {
	const struct FxState* const s = &f->s;
	int32_t const now = s->cpu.clock;
	if (f->stale || now < f->driveAt || now >= f->others || now >= f->cd.s.partAt || s->sending) {
		return false;
	}
	fxKingRun(f, now);
	updateIrq(f);
	setLimit(f);
	return true;
}

static void catchUp(struct Fx* f) {
	f->stale = false;
	lineTo(f, f->s.cpu.clock);
	updateIrq(f);
	setLimit(f);
}

// --- Ports ---

static void unknown(struct Fx* f, uint32_t a, uint32_t v, bool write) {
	if (f->unknown) {
		f->unknown(f, a, v, write);
	}
}

static uint32_t mixerRead(struct Fx* f, uint32_t a) {
	struct FxState* const s = &f->s;
	if (!(a & 4)) {
		bool const shown = s->line >= TOP && s->line < TOP + FX_HEIGHT && s->cpu.clock - s->lineAt >= 268 && s->cpu.clock - s->lineAt < 1292;
		return s->mixerSelect | s->line << 5 | shown << 15;
	}
	return s->mixerSelect == 2 ? s->colours[s->colourAddress++ & 511] : s->mixer[s->mixerSelect];
}

static void mixerWrite(struct Fx* f, uint32_t a, uint16_t v) {
	struct FxState* const s = &f->s;
	if (!(a & 4)) {
		s->mixerSelect = v & 31;
		return;
	}
	s->mixer[s->mixerSelect] = v;
	if (s->mixerSelect == 1) {
		s->colourAddress = v & 511;
	} else if (s->mixerSelect == 2) {
		s->colours[s->colourAddress] = v;
		fxColour(f, s->colourAddress);
		s->colourAddress = (s->colourAddress + 1) & 511;
	}
}

static uint32_t displayRead(struct Fx* f, unsigned n, uint32_t a) {
	struct FxState* const s = &f->s;
	uint32_t const lo = vdcRead(&s->vdc[n], &s->cpu.clock, a >> 1 & 2);
	return lo | (uint32_t) vdcRead(&s->vdc[n], &s->cpu.clock, (a >> 1 & 2) + 1) << 8;
}

static void displayWrite(struct Fx* f, unsigned n, uint32_t a, uint32_t v) {
	struct FxState* const s = &f->s;
	vdcWrite(&s->vdc[n], &s->cpu.clock, a >> 1 & 2, (uint8_t) v);
	if (a & 4) {
		vdcWrite(&s->vdc[n], &s->cpu.clock, 3, (uint8_t) (v >> 8));
	}
}

static uint32_t chipRead(struct Fx* f, uint32_t a) {
	return a >> 8 == 3 ? mixerRead(f, a) & 0xFFFF : displayRead(f, a >> 8 & 1, a);
}

static void chipWrite(struct Fx* f, uint32_t a, uint32_t v) {
	if (a >> 8 == 3) {
		mixerWrite(f, a, (uint16_t) v);
	} else {
		displayWrite(f, a >> 8 & 1, a, v);
	}
}

static uint32_t padRead(struct Fx* f, uint32_t a) {
	struct FxPad* const p = &f->s.pad[a >> 7 & 1];
	if (a & 0x40) {
		p->done = false; // a game's handler reads nothing else
		return a & 2 ? p->data >> 16 : p->data;
	}
	uint32_t const v = (uint32_t) (p->control & 6) | p->busy | p->done << 3;
	p->done = false;
	return v;
}

static void padWrite(struct Fx* f, uint32_t a, uint32_t v) {
	struct FxPad* const p = &f->s.pad[a >> 7 & 1];
	if (a & 0x40) {
		p->data = a & 2 ? (p->data & 0xFFFF) | v << 16 : v;
		return;
	}
	p->control = v & 7;
	if (v & 1 && !p->busy) {
		p->busy = true;
		p->at = f->s.cpu.clock + PAD_TIME;
	}
}

static uint32_t timerCount(const struct FxState* s) {
	return s->timerAt == FX_NEVER ? s->timerPeriod : (uint32_t) (s->timerAt - s->cpu.clock) / TIMER_STEP;
}

static void timerWrite(struct FxState* s, uint32_t a, uint32_t v) {
	if ((a & 0xC0) == 0x80) {
		s->timerPeriod = (uint16_t) v;
	} else if (!(a & 0xC0)) {
		bool const was = s->timerControl & 2, on = v & 2;
		s->timerControl = v & 7;
		s->timerIrq &= v >> 2 & 1;
		if (on != was) {
			s->timerAt = on ? s->cpu.clock + (s->timerPeriod ? s->timerPeriod : 0x10000) * TIMER_STEP : FX_NEVER;
		}
	}
}

// Programs wait by reading a port over and over. While nothing is due and nothing was touched, the machine is
// as the last access left it, and these reads leave it so: they need only the value.
static inline bool settled(const struct Fx* f) {
	return !f->stale && f->s.cpu.clock < f->limit && f->s.cpu.clock < f->driveAt && f->s.cpu.clock < f->cd.s.partAt;
}

// Whether reading it changes nothing: King's status, its register 5's low half, the mixer's place, and a pad's
// status with no transfer just done
static inline bool onlyTells(const struct FxState* s, uint32_t a, bool wide) {
	switch (a >> 8) {
	case 0: return !(a & 0x40) && !s->pad[a >> 7 & 1].done;
	case 3: return !(a & 4);
	case 6: return a & 4 ? s->kingSelect == FX_KING_BUS && !(a & 2) && !wide : !(s->kingEvents & FX_KING_RASTER);
	default: return false;
	}
}

static uint32_t portReadNow(struct Fx* f, uint32_t a, bool wide) {
	struct FxState* const s = &f->s;
	f->loop.looks = true;
	f->loop.changed |= driveOnly(f);
	if (settled(f)) {
		bool const tells = onlyTells(s, a, wide);
		if (a >> 8 == 6 && (tells || (a & 4 && s->kingSelect == FX_KING_DATA))) {
			f->loop.changed |= !tells;
			return fxKingRead(f, a & 7, wide);
		}
		if (a >> 8 == 6 && (a & 6) == 6 && !wide && s->kingSelect == FX_KING_BUS && !s->copying && !s->sending) {
			// The bus, which may take its byte: only when the drive's next one comes depends on it
			f->loop.changed = true;
			uint32_t const v = fxKingRead(f, a & 7, false);
			setLimit(f);
			return v;
		}
		if (tells && !(a >> 8)) {
			return padRead(f, a);
		}
		if (tells && !wide) {
			f->loop.changed = true; // the raster's place moves by itself
			return mixerRead(f, a) & 0xFFFF;
		}
	}
	f->loop.changed = true;
	catchUp(f);
	f->stale = !onlyTells(s, a, wide);
	uint32_t v = 0;
	switch (a >> 8) {
	case 0x0: v = padRead(f, a); v = wide && a & 0x40 ? s->pad[a >> 7 & 1].data : v; break;
	case 0x3:
	case 0x4:
	case 0x5:
		// These have 16 bits, so a word is two accesses
		v = chipRead(f, a);
		v |= wide ? chipRead(f, a | 2) << 16 : 0;
		break;
	case 0x6: v = fxKingRead(f, a & 7, wide); break;
	// Which register each display has selected, for an interrupt's handler to put back (a game's, disassembled)
	case 0xC: v = a == 0xC80 ? s->backupOpen : a & 0x80 ? 0 : s->vdc[a >> 6 & 1].select; break;
	case 0xE:
		switch (a & 0xC0) {
		case 0: v = waiting(s); break;
		case 0x40: v = s->mask; break;
		default: v = s->priority[a >> 6 & 1]; break;
		}
		break;
	case 0xF:
		v = (a & 0xC0) == 0xC0 ? timerCount(s) : (a & 0xC0) == 0x80 ? s->timerPeriod : (uint32_t) (s->timerControl & 3) | s->timerIrq << 2;
		break;
	default: unknown(f, a, 0, false); break;
	}
	updateIrq(f);
	setLimit(f);
	return v;
}

static void portWriteNow(struct Fx* f, uint32_t a, uint32_t v, bool wide) {
	struct FxState* const s = &f->s;
	// King's memory, and which of its registers is selected: nothing that's due depends on them
	if (a >> 8 == 6 && (!(a & 4) || s->kingSelect == FX_KING_DATA) && settled(f)) {
		f->loop.changed |= a & 4 || (!(a & 2) && (v & 0x7F) != s->kingSelect); // waiting programs select the same again
		fxKingWrite(f, a & 7, v, wide);
		return;
	}
	catchUp(f);
	f->stale = f->loop.changed = true;
	switch (a >> 8) {
	case 0x0:
		padWrite(f, a, wide ? v & 0xFFFF : v);
		if (wide && a & 0x40) {
			padWrite(f, a | 2, v >> 16);
		}
		break;
	case 0x1:
		fxSoundWrite(f, a & 0xFF, (uint8_t) v);
		break;
	case 0x2:
		// Its other registers aren't understood: programs set them once, to the same values
		if (!(a & 0xFC)) {
			f->videoScroll = wide ? v : a & 2 ? (f->videoScroll & 0xFFFF) | v << 16 : (f->videoScroll & 0xFFFF0000) | v;
		} else {
			unknown(f, a, v, true);
		}
		break;
	case 0x3:
	case 0x4:
	case 0x5:
		chipWrite(f, a, v & 0xFFFF);
		if (wide) {
			chipWrite(f, a | 2, v >> 16);
		}
		break;
	case 0x6: fxKingWrite(f, a & 7, v, wide); break;
	case 0xC: s->backupOpen = a == 0xC80 ? v & 3 : s->backupOpen; break;
	case 0xE:
		if ((a & 0xC0) == 0x40) {
			s->mask = v & 0x7F;
		} else if (a & 0x80) {
			// (Only with every interrupt masked. The BIOS's Photo CD player masks them to set each one, and once they're on
			// writes others' that would send its vertical blank to a handler which does nothing)
			if ((s->mask & 0x7F) == 0x7F) {
				s->priority[a >> 6 & 1] = (uint16_t) v;
			}
		}
		break;
	case 0xF: timerWrite(s, a, v); break;
	default: unknown(f, a, v, true); break;
	}
	updateIrq(f);
	setLimit(f);
}

static uint32_t portRead(struct Fx* f, uint32_t a, bool wide) {
	if (!otherSpeed(f)) {
		return portReadNow(f, a, wide);
	}
	toConsole(f);
	uint32_t const v = portReadNow(f, a, wide);
	toOwn(f);
	return v;
}

static void portWrite(struct Fx* f, uint32_t a, uint32_t v, bool wide) {
	if (!otherSpeed(f)) {
		portWriteNow(f, a, v, wide);
		return;
	}
	toConsole(f);
	portWriteNow(f, a, v, wide);
	toOwn(f);
}

// --- Memory ---

// What isn't RAM or the BIOS. size is 1, 2 or 4.
static uint32_t slowRead(struct Fx* f, uint32_t a, unsigned size) {
	struct FxState* const s = &f->s;
	if (a >> 28 == 8) {
		return portRead(f, a & 0xFFFFFF, size == 4);
	}
	if (a >> 29 == 5) { // the chips' data ports, all through
		return portRead(f, (3 + (a >> 26 & 3)) << 8 | 4 | (a & 3), size == 4);
	}
	if (a >> 27 == 0x1C) {
		return a & 1 ? 0 : s->saves[a >> 1 & (FX_BACKUP - 1)];
	}
	if (a >> 25 == 0x74) {
		return a & 1 ? 0 : s->saves[FX_BACKUP + (a >> 1 & (FX_CARD - 1))];
	}
	if (a >> 25 == 0x75) {
		return 0xFF; // the cartridge's battery: bit 0 is 0 when it's low
	}
	unknown(f, a, 0, false);
	return 0;
}

static void slowWrite(struct Fx* f, uint32_t a, uint32_t v, unsigned size) {
	struct FxState* const s = &f->s;
	if (a >> 28 == 8) {
		portWrite(f, a & 0xFFFFFF, v, size == 4);
	} else if (a >> 29 == 5) {
		portWrite(f, (3 + (a >> 26 & 3)) << 8 | 4 | (a & 3), v, size == 4);
	} else if (a >> 27 == 0x1C) {
		if (!(a & 1) && s->backupOpen & 1) {
			s->saves[a >> 1 & (FX_BACKUP - 1)] = (uint8_t) v;
		}
	} else if (a >> 25 == 0x74) {
		if (!(a & 1) && s->backupOpen & 2) {
			s->saves[FX_BACKUP + (a >> 1 & (FX_CARD - 1))] = (uint8_t) v;
		}
	} else {
		unknown(f, a, v, true);
	}
}

// The recompiler, of a store over what may be program
static inline void told(struct Fx* f, uint32_t a, unsigned size) {
#if FX_JIT
	if (f->jit && jitMap(f)[a >> V810JIT_PAGE]) {
		jitWritten(f, a, size);
	}
#else
	(void) f, (void) a, (void) size;
#endif
}

bool fxPoke(struct Fx* f, uint32_t address, uint8_t value) {
	if (address >= sizeof f->s.ram) {
		return false;
	}
	if (f->s.ram[address] != value) {
		f->s.ram[address] = value;
		told(f, address, 1);
	}
	return true;
}

#define ACCESS(bits, type) \
	static inline uint32_t ld##bits(struct Fx* f, uint32_t a) { \
		type v; \
		if (__builtin_expect(a < FX_RAM, 1)) { \
			memcpy(&v, f->s.ram + a, sizeof v); \
			return v; \
		} \
		if (a >= 0xFFF00000) { \
			memcpy(&v, f->bios + (a & (FX_BIOS - 1)), sizeof v); \
			return v; \
		} \
		return (type) slowRead(f, a, sizeof v); \
	} \
	static inline void st##bits(struct Fx* f, uint32_t a, uint32_t value) { \
		type const v = (type) value; \
		f->loop.changed = true; \
		if (__builtin_expect(a < FX_RAM, 1)) { \
			memcpy(f->s.ram + a, &v, sizeof v); \
			told(f, a, sizeof v); \
		} else { \
			slowWrite(f, a, v, sizeof v); \
		} \
	}
ACCESS(8, uint8_t)
ACCESS(16, uint16_t)
ACCESS(32, uint32_t)

#define V810_TOLD(m, code, at) ((m)->fault ? (m)->fault(m, code, at) : (void) 0)
#define V810_NAME(x) fxCpu##x
#define V810_BUS struct Fx
#define V810_FETCH(m, c, a) ld16(m, a)
#define V810_LD8(m, c, a) ld8(m, a)
#define V810_LD16(m, c, a) ld16(m, a)
#define V810_LD32(m, c, a) ld32(m, a)
#define V810_ST8(m, c, a, v) st8(m, a, v)
#define V810_ST16(m, c, a, v) st16(m, a, v)
#define V810_ST32(m, c, a, v) st32(m, a, v)
#define V810_IN8(m, c, a) (portRead(m, a, false) & 0xFF)
#define V810_IN16(m, c, a) (portRead(m, a, false) & 0xFFFF)
#define V810_IN32(m, c, a) portRead(m, a, true)
#define V810_OUT8(m, c, a, v) portWrite(m, a, (v) & 0xFF, false)
#define V810_OUT16(m, c, a, v) portWrite(m, a, (v) & 0xFFFF, false)
#define V810_OUT32(m, c, a, v) portWrite(m, a, v, true)
#define V810_MISS(m, c, a) FX_MISS
#define V810_AGAIN(m, c, from) again(m, c, from)

// Most of a frame can go by in a loop that waits for an interrupt or the drive. When one comes back to its branch
// with every register as before and nothing written, it will until something is due, so the clock can go on by whole
// rounds to just before that. The first such round may have filled the instruction cache; the second takes the time
// that all the others do.
static inline void again(struct Fx* f, struct V810* c, uint32_t from) {
	struct FxLoop* const l = &f->loop;
	if (l->changed || l->at != from) {
		l->changed = l->looks = false;
		l->at = from;
		l->times = 0;
		l->limit = INT32_MIN; // the registers aren't kept until it comes back
		return;
	}
	if (l->limit == f->limit && l->psw == c->psw && l->loaded == c->loaded && l->stored == c->stored && !memcmp(l->r, c->r, sizeof l->r)) {
		if (++l->times >= 2) {
			int32_t const round = c->clock - l->clock, part = otherSpeed(f) ? ownClock(f, f->cd.s.partAt) : f->cd.s.partAt;
			int32_t const drive = otherSpeed(f) ? ownClock(f, f->driveAt) : f->driveAt, most = f->limit < part ? f->limit : part;
			int32_t const due = l->looks && drive < most ? drive : most;
			if (round > 0 && due - c->clock > round) { // (nor is a trap in it, or it had gone off)
				c->clock += (due - c->clock - 1) / round * round;
			}
			l->times = 2;
		}
		l->clock = c->clock;
		return;
	}
	l->times = 0;
	l->limit = f->limit;
	l->psw = c->psw;
	l->loaded = c->loaded;
	l->stored = c->stored;
	l->clock = c->clock;
	memcpy(l->r, c->r, sizeof l->r);
}

#include "v810.inc"

// --- For compiled code ---

#if FX_JIT
uint32_t fxJitLoad(struct Fx* f, unsigned kind, uint32_t a) {
	switch (kind) {
	case V810JIT_S8: return (uint32_t) (int32_t) (int8_t) ld8(f, a);
	case V810JIT_S16: return (uint32_t) (int32_t) (int16_t) ld16(f, a & ~1u);
	case V810JIT_32: return ld32(f, a & ~3u);
	case V810JIT_IN8: return portRead(f, a, false) & 0xFF;
	case V810JIT_IN16: return portRead(f, a & ~1u, false) & 0xFFFF;
	default: return portRead(f, a & ~3u, true);
	}
}

void fxJitStore(struct Fx* f, unsigned kind, uint32_t a, uint32_t v) {
	switch (kind) {
	case V810JIT_8: st8(f, a, v); break;
	case V810JIT_16: st16(f, a & ~1u, v); break;
	case V810JIT_32: st32(f, a & ~3u, v); break;
	case V810JIT_IN8: portWrite(f, a, v & 0xFF, false); break;
	case V810JIT_IN16: portWrite(f, a & ~1u, v & 0xFFFF, false); break;
	default: portWrite(f, a & ~3u, v, true); break;
	}
}

void fxJitStep(struct Fx* f) {
	fxCpuStep(f, &f->s.cpu);
}

void fxJitAgain(struct Fx* f, uint32_t from) {
	again(f, &f->s.cpu, from);
}

bool fxJitWanted(const struct Fx* f) {
	return fxCpuWanted(&f->s.cpu);
}
#endif

// --- Time ---

static void startLine(struct Fx* f) {
	struct FxState* const s = &f->s;
	uint8_t const dot = s->mixer[0] & 8 ? 3 : 4;
	for (unsigned n = 0; n < 2; n++) {
		vdcLine(&s->vdc[n], s->lineAt, dot, s->line == 0); // the raster is counted from the vertical sync
	}
	fxKingLine(f, s->line);
}

static void happen(struct FxState* s, int32_t now) {
	vdcRun(&s->vdc[0], now);
	vdcRun(&s->vdc[1], now);
	if (s->timerAt <= now) {
		int32_t const round = (s->timerPeriod ? s->timerPeriod : 0x10000) * TIMER_STEP;
		s->timerAt += ((now - s->timerAt) / round + 1) * round;
		s->timerIrq |= s->timerControl & 1;
	}
}

// What the transfer gives: the kind of controller in the top four bits
static uint32_t portData(struct Fx* f, unsigned n) {
	if (f->port[n] == FX_NOTHING) {
		return 0;
	}
	if (f->port[n] == FX_PAD) {
		return 0xF0000000 | (f->buttons[n] & 0xFFFF);
	}
	int* const by[2] = { &f->motionY[n], &f->motionX[n] };
	uint32_t v = 0xD0000000 | (f->buttons[n] & 0x30000);
	for (unsigned i = 0; i < 2; i++) {
		int const step = *by[i] < -127 ? -127 : *by[i] > 127 ? 127 : *by[i];
		*by[i] -= step;
		v |= (uint32_t) (step & 0xFF) << 8 * i;
	}
	return v;
}

static void lineTo(struct Fx* f, int32_t now) {
	struct FxState* const s = &f->s;
	while (now - s->lineAt >= FX_LINE) {
		happen(s, s->lineAt + FX_LINE);
		if (s->copying) {
			fxKingRun(f, s->lineAt + FX_LINE - 1); // what the line may show
		}
		if (s->line >= TOP && s->line < TOP + FX_HEIGHT && !f->unseen) {
			fxDrawLine(f, s->line - TOP);
		}
		s->lineAt += FX_LINE;
		s->line++;
		if (s->line >= (s->longFrame ? 263 : 262)) {
			s->line = 0;
			s->longFrame = !(s->mixer[0] & 3);
			s->frameDone = true;
		}
		startLine(f);
	}
	happen(s, now);
	fxKingRun(f, now);
	for (unsigned n = 0; n < 2; n++) {
		struct FxPad* const p = &s->pad[n];
		if (p->busy && p->at <= now) {
			p->busy = false;
			p->done = true;
			if (p->control & 4) {
				p->data = portData(f, n);
			}
		}
	}
}

void fxRunFrame(struct Fx* f) {
	struct FxState* const s = &f->s;
	s->frameDone = false;
	s->vdc[0].everySprite = s->vdc[1].everySprite = f->everySprite;
	f->stale = f->loop.changed = true; // the clock started again, and a disc may have been changed
	updateIrq(f);
	setLimit(f);
	if (otherSpeed(f)) {
		f->speed.own = f->speed.was = 0;
		toOwn(f);
	}
	while (!s->frameDone) {
		while (s->cpu.clock < f->limit) {
#if FX_JIT
			if (f->jit) {
				if (jitRun(f)) {
					continue;
				}
				uint32_t const from = s->cpu.pc;
				fxCpuStep(f, &s->cpu);
				jitStepped(f, from);
			} else
#endif
			fxCpuStep(f, &s->cpu);
			if (s->cpu.halted && !fxCpuWanted(&s->cpu) && s->cpu.clock < f->limit) { // nothing until something is due
				s->cpu.clock = f->limit;
			}
		}
		if (otherSpeed(f)) {
			toConsole(f);
		}
		if (!driveOnly(f)) {
			catchUp(f);
		}
		if (otherSpeed(f) && !s->frameDone) {
			toOwn(f);
		}
	}
	fxVideoWhole(f);
	f->height = FX_HEIGHT;
	// The clock starts again from 0 where the frame ended
	int32_t const end = s->lineAt;
	fxSoundEnd(f, end);
	s->cpu.clock -= end;
	s->timerAt -= s->timerAt == FX_NEVER ? 0 : end;
	vdcRebase(&s->vdc[0], end);
	vdcRebase(&s->vdc[1], end);
	s->pad[0].at = s->pad[0].busy ? s->pad[0].at - end : 0;
	s->pad[1].at = s->pad[1].busy ? s->pad[1].at - end : 0;
	s->lineAt = 0;
	struct CdState* const d = &f->cd.s;
	int32_t* const times[] = { &d->requestAt, &d->stepAt, &d->motorAt, &d->headAt, &d->partAt };
	for (unsigned n = 0; n < sizeof times / sizeof *times; n++) {
		*times[n] -= *times[n] == CD_NEVER ? 0 : end;
	}
}

void fxReset(struct Fx* f) {
	struct FxState* const s = &f->s;
	fxCpuReset(&s->cpu);
	vdcReset(&s->vdc[0]);
	vdcReset(&s->vdc[1]);
	s->mask = 0x7F;
	s->priority[0] = 7 | 6 << 3 | 5 << 6 | 4 << 9;
	s->priority[1] = 3 | 2 << 3 | 1 << 6;
	s->timerControl = 0;
	s->timerIrq = false;
	s->timerAt = FX_NEVER;
	s->backupOpen = 0;
	memset(s->pad, 0, sizeof s->pad);
	memset(s->mixer, 0, sizeof s->mixer);
	memset(s->king, 0, sizeof s->king);
	s->kingEvents = 0;
	s->copying = s->half = s->sending = s->sendFull = false;
	memset(s->voice, 0, sizeof s->voice);
	s->voiceEvents = 0;
	fxSoundReset(f);
	rainbowPowerOn(&f->rainbow);
	f->videoLeft = f->videoShown = 0;
	f->videoReady[0] = f->videoReady[1] = false;
	f->videoScroll = 0;
	fxDriveReset(f);
}

void fxInsert(struct Fx* f, const struct PceDisc* disc) {
	f->cd.disc = disc ? *disc : (struct PceDisc) { .image = NULL };
	f->cd.noDisc = !disc;
	f->cd.rawAt = -1;
	fxDriveReset(f);
}

// A save memory as the BIOS formats it: FAT12 with sectors of 128 bytes, one to a cluster. A new console's isn't,
// and games either refuse to go on or can't save until its owner has done that in the BIOS's menu.
static void format(uint8_t* memory, uint32_t size, const char* name, unsigned names, unsigned fat) {
	unsigned const sectors = size / 128;
	uint8_t const head[] = {
		0x24, 0x8A, 0xDF, 0, 0, 0, 0, 0, 0, 0, 0, // what it's known by, and its name
		128, 0, 1, 1, 0, 1, (uint8_t) names, (uint8_t) (names >> 8), // a sector's bytes, a cluster's sectors, those before the FAT, FATs, names
		(uint8_t) sectors, (uint8_t) (sectors >> 8), 0xF9, (uint8_t) fat, 0, // sectors, the kind of medium, the FAT's sectors
		1, 0, 1, 0, // sectors a track, heads
	};
	memset(memory, 0, size);
	memcpy(memory, head, sizeof head);
	memcpy(memory + 3, name, 8);
	// The FAT's first two entries
	memory[128] = 0xF9;
	memory[129] = memory[130] = 0xFF;
}

bool fxLoad(struct Fx* f, const uint8_t* bios, size_t size) {
	if (size != FX_BIOS) {
		return false;
	}
	memset(f, 0, sizeof *f);
	memcpy(f->bios, bios, size);
	f->cd.noDisc = f->cd.standard = true;
	f->cd.musicVolume = f->cd.voiceVolume = 100;
	f->cd.rawAt = -1;
	vdcPowerOn(&f->s.vdc[0]);
	vdcPowerOn(&f->s.vdc[1]);
	format(f->s.saves, FX_BACKUP, "PCFXSram", 64, 3);
	format(f->s.saves + FX_BACKUP, FX_CARD, "PCFXCard", 252, 12);
	fxReset(f);
	for (unsigned n = 0; n < 512; n++) {
		fxColour(f, n);
	}
	startLine(f);
	return true;
}
