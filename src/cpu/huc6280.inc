/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6280, one bus cycle at a time. Included by each machine after it defines:
//   HUC6280_NAME(x)         a prefix for the functions made here (e.g. pceCpu##x)
//   HUC6280_BUS             the type passed through to the bus (the machine)
//   HUC6280_RD(m, c, b, a)  a read at a (13 bits) in the 8 KiB bank b (8 bits), giving the byte: the chip's
//                           21-bit address is b << 13 | a
//   HUC6280_WR(m, c, b, a, v)  a write there
// and, when it wants them:
//   HUC6280_ST(m, c, n, v)  ST0, ST1 or ST2 writing v (else a write to $0000, $0002 or $0003 in bank $FF)
//   HUC6280_IN(m, c)        the input port ($1000; else FF)
//   HUC6280_OUT(m, c, b, v) the output port written, which held b
//   HUC6280_LOOP(m, c)      a branch or a jump was taken back to c->pc, where an idle loop may be skipped
//   HUC6280_FAST(m)         ticks a cycle at high speed (else 3)
//   HUC6280_TICKS(m, c, n)  the ticks n cycles take (else n * c->cycle), for a cycle of no whole number of them
//   HUC6280_PSG(m, c, r, v) the sound generator's register r written
//
// and, to run faster at the cost of when things happen within an instruction:
//   HUC6280_WHOLE           an instruction's cycles are all counted as it starts, not one by one
//
// c->clock already counts the cycle an access is in when the bus is called. A bus that holds the chip
// (the HuC6270's extra cycle and its waits) adds ticks to c->clock itself.
//
// It gets HUC6280_NAME(Step), which runs one instruction or takes one interrupt (the machine runs none past
// c->timerAt without calling HUC6280_NAME(Timer) first); Reset; Line, to pull or
// let go an interrupt line; HardwareRead and HardwareWrite, which the bus calls for physical addresses
// 1FE800 to 1FF7FF, the registers on the chip; Rebase; and Loaded, for after a save state is put back.
//
// Written from Hudson's HuC6280 hardware and software manuals. The order of the cycles within an
// instruction follows logic analyser captures of the chip where there is one, and the pattern they show
// for the rest. What the manuals leave out (the I/O buffer, TAM and TMA with several registers picked,
// undefined opcodes, block transfers reading the chip's own registers) follows Charles MacDonald's tests
// on a console. docs/OPEN.md lists what is still unsure.

#include <string.h>

#ifndef HUC6280_IN
#define HUC6280_IN(m, c) 0xFF
#endif
#ifndef HUC6280_OUT
#define HUC6280_OUT(m, c, b, v) ((void) 0)
#endif
#ifndef HUC6280_LOOP
#define HUC6280_LOOP(m, c) ((void) 0)
#endif
#ifndef HUC6280_FAST
#define HUC6280_FAST(m) 3
#endif
#ifndef HUC6280_TICKS
#define HUC6280_TICKS(m, c, n) ((n) * (c)->cycle)
#endif
#ifndef HUC6280_PSG
#define HUC6280_PSG(m, c, r, v) ((void) 0)
#endif

// Whether a block transfer stops before its next byte. HUC6280_KEEP(m, t) is then given what's left, and the machine
// has Transfer go on with it before the processor does anything else.
#ifndef HUC6280_STOP
#define HUC6280_STOP(m, c) false
#define HUC6280_KEEP(m, t) ((void) 0)
#endif

// The timer's prescaler: 1024 of the clock divided by three
#define HUC6280_TIMER_STEP (3 * 1024)
// Longer than any instruction: a block transfer of 64 KiB at low speed, each byte held up by the display.
// The timer may be that late, since what it does waits for the instruction to end.
#define HUC6280_LONGEST (65536 * 6 * 12 * 2)
// How long before it starts again its count has gone past 0: a guess
#define HUC6280_TIMER_WRAP 12

// CYCLE counts n cycles as they pass, and MORE the ones that not every run of an instruction takes
#ifdef HUC6280_WHOLE
#define CYCLE(n) ((void) 0)
#define MORE(n) (c->clock += HUC6280_TICKS(m, c, n))
#else
#define CYCLE(n) (c->clock += HUC6280_TICKS(m, c, n))
#define MORE(n) ((void) 0)
#endif

// One bus cycle each
static inline uint8_t HUC6280_NAME(Rd)(HUC6280_BUS* m, struct HuC6280* c, uint16_t a) {
	CYCLE(1);
	return HUC6280_RD(m, c, c->mpr[a >> 13], a & 0x1FFF);
}

static inline void HUC6280_NAME(Wr)(HUC6280_BUS* m, struct HuC6280* c, uint16_t a, uint8_t v) {
	CYCLE(1);
	HUC6280_WR(m, c, c->mpr[a >> 13], a & 0x1FFF, v);
}

#define RD(a) HUC6280_NAME(Rd)(m, c, (uint16_t) (a))
#define WR(a, v) HUC6280_NAME(Wr)(m, c, (uint16_t) (a), (uint8_t) (v))
#define IDLE(n) CYCLE(n)
#define ZERO(a) (0x2000 | (uint8_t) (a))
#define STACK (0x2100 | c->s)

#define SETNZ(v) (c->p = (c->p & ~(HUC6280_N | HUC6280_Z)) | ((v) & 0x80) | ((uint8_t) (v) ? 0 : HUC6280_Z))
#define SETC(cond) (c->p = (c->p & ~HUC6280_C) | ((cond) ? HUC6280_C : 0))
#define SETV(cond) (c->p = (c->p & ~HUC6280_V) | ((cond) ? HUC6280_V : 0))
#define PUSH(v) (WR(STACK, v), c->s--)
#define PULL() (c->s++, RD(STACK))

// --- On the chip: the timer, the interrupt controller and the ports ---

// Pulls an interrupt line (or lets it go) from the time at
static inline __attribute__((unused)) void HUC6280_NAME(Line)(struct HuC6280* c, unsigned line, bool active, int32_t at) {
	if (active) {
		if (c->off[line] != HUC6280_NEVER) {
			c->on[line] = at;
			c->off[line] = HUC6280_NEVER;
		}
		c->changed |= 1 << line;
	} else if (c->off[line] == HUC6280_NEVER) {
		c->off[line] = at;
	}
}

// The timer's count runs out: the request is raised and the count starts again
static __attribute__((noinline, unused)) void HUC6280_NAME(Timer)(struct HuC6280* c) {
	while (c->clock >= c->timerAt) {
		HUC6280_NAME(Line)(c, HUC6280_TIMER, true, c->timerAt);
		c->timerAt += (c->timerReload + 1) * HUC6280_TIMER_STEP;
	}
}

static inline uint8_t HUC6280_NAME(Count)(const struct HuC6280* c) {
	// Seven bits count down past 0 before the reload shows (docs/OPEN.md)
	if (c->timerOn && c->timerAt - c->clock <= HUC6280_TIMER_WRAP) {
		return 0x7F;
	}
	return c->timerOn ? (uint8_t) ((c->timerAt - c->clock - 1) / HUC6280_TIMER_STEP) & 0x7F : c->timerCount;
}

// Physical addresses 1FE800 to 1FF7FF
static __attribute__((unused)) uint8_t HUC6280_NAME(HardwareRead)(HUC6280_BUS* m, struct HuC6280* c, uint32_t a) {
	(void) m;
	if (c->clock >= c->timerAt) {
		HUC6280_NAME(Timer)(c);
	}
	switch (a >> 10 & 7) {
	case 3:
		c->ioBuffer = (c->ioBuffer & 0x80) | HUC6280_NAME(Count)(c);
		break;
	case 4:
		c->ioBuffer = HUC6280_IN(m, c);
		break;
	case 5:
		if ((a & 3) == 2) {
			c->ioBuffer = (c->ioBuffer & 0xF8) | c->disable;
		} else if ((a & 3) == 3) {
			uint8_t lines = 0;
			for (unsigned i = 0; i < HUC6280_LINES; i++) {
				lines |= (c->off[i] == HUC6280_NEVER && c->on[i] <= c->clock) << i;
			}
			c->ioBuffer = (c->ioBuffer & 0xF8) | lines;
		}
		break;
	default:
		break;
	}
	return c->ioBuffer;
}

static __attribute__((unused)) void HUC6280_NAME(HardwareWrite)(HUC6280_BUS* m, struct HuC6280* c, uint32_t a, uint8_t v) {
	(void) m;
	if (c->clock >= c->timerAt) {
		HUC6280_NAME(Timer)(c);
	}
	c->ioBuffer = v;
	switch (a >> 10 & 7) {
	case 2:
		HUC6280_PSG(m, c, a & 15, v);
		break;
	case 3:
		if (!(a & 1)) {
			c->timerReload = v & 0x7F;
		} else if ((v & 1) && !c->timerOn) {
			c->timerOn = true;
			c->timerAt = c->clock + (c->timerReload + 1) * HUC6280_TIMER_STEP;
		} else if (!(v & 1) && c->timerOn) {
			c->timerCount = HUC6280_NAME(Count)(c);
			c->timerOn = false;
			c->timerAt = HUC6280_NEVER;
		}
		break;
	case 4: {
		uint8_t const before = c->port;
		(void) before;
		c->port = v;
		HUC6280_OUT(m, c, before, v);
		break;
	}
	case 5:
		if ((a & 3) == 2) {
			c->disableBefore = c->disable;
			c->disable = v & 7;
			c->disableAt = c->clock;
			c->changed |= 7;
		} else if ((a & 3) == 3) {
			HUC6280_NAME(Line)(c, HUC6280_TIMER, false, c->clock);
		}
		break;
	default:
		break;
	}
}

// Every time put back by the same number of ticks
static __attribute__((unused)) void HUC6280_NAME(Rebase)(struct HuC6280* c, int32_t by) {
	c->clock -= by;
	c->disableAt = c->disableAt < INT32_MIN / 2 + by ? INT32_MIN / 2 : c->disableAt - by;
	if (c->timerAt != HUC6280_NEVER) {
		c->timerAt -= by;
	}
	for (unsigned i = 0; i < HUC6280_LINES; i++) {
		c->on[i] = c->on[i] < INT32_MIN / 2 + by ? INT32_MIN / 2 : c->on[i] - by;
		if (c->off[i] != HUC6280_NEVER) {
			c->off[i] = c->off[i] < INT32_MIN / 2 + by ? INT32_MIN / 2 : c->off[i] - by;
		}
	}
}

// After a save state is put back into c: what a crafted state could leave wrong is put right, and a state
// the chip saved stays as it was
static __attribute__((cold, unused)) void HUC6280_NAME(Loaded)(struct HuC6280* c) {
	bool* const flags[] = { &c->nmi, &c->timerOn };
	for (unsigned n = 0; n < sizeof(flags) / sizeof(flags[0]); n++) {
		unsigned char b;
		memcpy(&b, flags[n], 1);
		*flags[n] = b != 0;
	}
	// (a machine whose fast cycle is another says so again itself)
	c->cycle = c->cycle >= 1 && c->cycle < 12 ? 3 : 12;
	c->timerReload &= 0x7F;
	c->timerCount &= 0x7F;
	c->disable &= 7;
	c->disableBefore &= 7;
	if (!c->timerOn) {
		c->timerAt = HUC6280_NEVER;
	} else if (c->timerAt < c->clock - HUC6280_LONGEST || c->timerAt > c->clock + 128 * HUC6280_TIMER_STEP) {
		c->timerAt = c->clock + (c->timerReload + 1) * HUC6280_TIMER_STEP;
	}
	c->changed |= 7;
}

// The reset line: what the manual lists. A, X, Y, S and the other mapping registers keep what they had.
static __attribute__((unused)) void HUC6280_NAME(Reset)(HUC6280_BUS* m, struct HuC6280* c) {
	c->cycle = 12;
	c->mpr[7] = 0;
	c->p = (c->p & ~(HUC6280_D | HUC6280_T)) | HUC6280_I | HUC6280_B;
	c->masked = HUC6280_I;
	c->nmi = false;
	c->disable = c->disableBefore = 0;
	c->timerOn = false;
	c->timerAt = HUC6280_NEVER;
	c->port = 0xFF;
	HUC6280_NAME(Line)(c, HUC6280_TIMER, false, c->clock);
	c->pc = RD(0xFFFE);
	c->pc |= RD(0xFFFF) << 8;
}

// --- Instructions ---

static __attribute__((noinline)) void HUC6280_NAME(Interrupt)(HUC6280_BUS* m, struct HuC6280* c, uint16_t vector) {
	MORE(8);
	RD(c->pc);
	RD(c->pc);
	PUSH(c->pc >> 8);
	PUSH(c->pc);
	PUSH(c->p & ~HUC6280_B);
	c->p = (c->p & ~(HUC6280_D | HUC6280_T)) | HUC6280_I;
	uint16_t const lo = RD(vector);
	c->pc = lo | RD(vector + 1) << 8;
	IDLE(1);
}

// The lines are sampled in an instruction's last cycle. True if one of them (or NMI) was taken.
static __attribute__((noinline)) bool HUC6280_NAME(Sample)(HUC6280_BUS* m, struct HuC6280* c) {
	if (c->nmi) {
		c->nmi = false;
		HUC6280_NAME(Interrupt)(m, c, 0xFFFC);
		return true;
	}
	int32_t const t = c->clock - c->cycle;
	uint8_t const disable = c->disableAt > t ? c->disableBefore : c->disable;
	unsigned active = 0, changed = 0;
	bool settled = true;
	for (unsigned i = 0; i < HUC6280_LINES; i++) {
		active |= (c->on[i] <= t && t < c->off[i]) << i;
		changed |= (c->off[i] == HUC6280_NEVER) << i;
		settled &= c->off[i] == HUC6280_NEVER ? c->on[i] <= t : c->off[i] <= t;
	}
	active &= ~disable;
	if (c->disableAt <= t) {
		// A program may leave a line active for good that it has disabled
		c->changed = settled && !active ? 0 : changed;
	}
	if (!active || c->masked) {
		return false;
	}
	HUC6280_NAME(Interrupt)(m, c, active & 4 ? 0xFFFA : active & 2 ? 0xFFF8 : 0xFFF6);
	c->masked = HUC6280_I;
	return true;
}

static inline uint8_t HUC6280_NAME(Adc)(HUC6280_BUS* m, struct HuC6280* c, uint8_t a, uint8_t v, bool memory) {
	unsigned const carry = c->p & HUC6280_C;
	if (!(c->p & HUC6280_D)) {
		unsigned const sum = a + v + carry;
		SETV(~(a ^ v) & (a ^ sum) & 0x80);
		SETC(sum > 0xFF);
		SETNZ(sum);
		return (uint8_t) sum;
	}
	// Decimal: a cycle more, V as it was
	unsigned lo = (a & 15) + (v & 15) + carry;
	unsigned hi = (a >> 4) + (v >> 4);
	if (lo > 9) {
		lo += 6;
		hi++;
	}
	if (hi > 9) {
		hi += 6;
	}
	SETC(hi > 15);
	MORE(1);
	uint8_t const sum = (uint8_t) (hi << 4 | (lo & 15));
	if (memory) {
		IDLE(1);
	} else {
		RD(c->pc);
	}
	SETNZ(sum);
	return sum;
}

static inline void HUC6280_NAME(Sbc)(HUC6280_BUS* m, struct HuC6280* c, uint8_t v, bool t) {
	unsigned const borrow = !(c->p & HUC6280_C);
	unsigned const diff = c->a - v - borrow;
	uint8_t const a = c->a;
	SETC(diff < 0x100);
	if (!(c->p & HUC6280_D)) {
		SETV((a ^ v) & (a ^ diff) & 0x80);
		c->a = (uint8_t) diff;
		SETNZ(c->a);
		return;
	}
	int const lo = (a & 15) - (v & 15) - (int) borrow;
	int result = (int) (diff & 0xFF);
	if (diff > 0xFF) {
		result -= 0x60;
	}
	if (lo < 0) {
		result -= 6;
	}
	MORE(1);
	if (t) {
		IDLE(1);
	} else {
		RD(c->pc);
	}
	c->a = (uint8_t) result;
	SETNZ(c->a);
}

static inline void HUC6280_NAME(Cmp)(struct HuC6280* c, uint8_t r, uint8_t v) {
	SETC(r >= v);
	SETNZ((uint8_t) (r - v));
}

static inline uint8_t HUC6280_NAME(Asl)(struct HuC6280* c, uint8_t v) {
	SETC(v & 0x80);
	v <<= 1;
	SETNZ(v);
	return v;
}

static inline uint8_t HUC6280_NAME(Lsr)(struct HuC6280* c, uint8_t v) {
	SETC(v & 1);
	v >>= 1;
	SETNZ(v);
	return v;
}

static inline uint8_t HUC6280_NAME(Rol)(struct HuC6280* c, uint8_t v) {
	uint8_t const in = c->p & HUC6280_C;
	SETC(v & 0x80);
	v = (uint8_t) (v << 1 | in);
	SETNZ(v);
	return v;
}

static inline uint8_t HUC6280_NAME(Ror)(struct HuC6280* c, uint8_t v) {
	uint8_t const in = (uint8_t) ((c->p & HUC6280_C) << 7);
	SETC(v & 1);
	v = v >> 1 | in;
	SETNZ(v);
	return v;
}

static inline uint8_t HUC6280_NAME(Inc)(struct HuC6280* c, uint8_t v) {
	v++;
	SETNZ(v);
	return v;
}

static inline uint8_t HUC6280_NAME(Dec)(struct HuC6280* c, uint8_t v) {
	v--;
	SETNZ(v);
	return v;
}

// TSB and TRB: Z from the result, N and V from the memory, as the manual has them
static inline uint8_t HUC6280_NAME(Tsb)(struct HuC6280* c, uint8_t v) {
	uint8_t const r = v | c->a;
	c->p = (c->p & ~(HUC6280_N | HUC6280_V | HUC6280_Z)) | (v & 0xC0) | (r ? 0 : HUC6280_Z);
	return r;
}

static inline uint8_t HUC6280_NAME(Trb)(struct HuC6280* c, uint8_t v) {
	uint8_t const r = v & ~c->a;
	c->p = (c->p & ~(HUC6280_N | HUC6280_V | HUC6280_Z)) | (v & 0xC0) | (r ? 0 : HUC6280_Z);
	return r;
}

static inline void HUC6280_NAME(Bit)(struct HuC6280* c, uint8_t mask, uint8_t v) {
	c->p = (c->p & ~(HUC6280_N | HUC6280_V | HUC6280_Z)) | (v & 0xC0) | (mask & v ? 0 : HUC6280_Z);
}

// A branch takes two cycles more when it's taken, whatever page it lands on
static inline void HUC6280_NAME(Branch)(HUC6280_BUS* m, struct HuC6280* c, bool taken) {
	int8_t const offset = (int8_t) RD(c->pc++);
	if (taken) {
		MORE(2);
		RD(c->pc);
		IDLE(1);
		c->pc = (uint16_t) (c->pc + offset);
		if (offset < 0) {
			HUC6280_LOOP(m, c);
		}
	}
}

// Block transfers. A, X and Y are saved on the stack while they count. How each address
// moves is one of huc6280.h's HUC6280_UP and on.

static __attribute__((noinline)) void HUC6280_NAME(Transfer)(HUC6280_BUS* m, struct HuC6280* c, struct HuC6280Transfer t) {
	unsigned const from = t.from, to = t.to;
	uint16_t source = t.source, dest = t.dest, length = t.length;
	unsigned turn = t.turn;
	do {
		MORE(6);
		IDLE(1);
		uint16_t const within = source & 0x1FFF;
		uint8_t v;
		if (c->mpr[source >> 13] == 0xFF && within >= 0x800 && within < 0x1800) {
			// The chip's own registers read as 0 here, and their buffer isn't changed
			IDLE(1);
			v = 0;
		} else {
			v = RD(source);
		}
		IDLE(1);
		WR(dest, v);
		IDLE(2);
		source = (uint16_t) (source + (from == HUC6280_UP ? 1 : from == HUC6280_DOWN ? -1 : from == HUC6280_FIXED ? 0 : turn ? -1 : 1));
		dest = (uint16_t) (dest + (to == HUC6280_UP ? 1 : to == HUC6280_DOWN ? -1 : to == HUC6280_FIXED ? 0 : turn ? -1 : 1));
		turn ^= 1;
		length--;
		if (length && HUC6280_STOP(m, c)) {
			HUC6280_KEEP(m, ((struct HuC6280Transfer) { source, dest, length, (uint8_t) from, (uint8_t) to, (uint8_t) turn, 0 }));
			return;
		}
	} while (length);
	IDLE(1);
	c->x = PULL();
	c->a = PULL();
	c->y = PULL();
}

static __attribute__((noinline)) void HUC6280_NAME(Block)(HUC6280_BUS* m, struct HuC6280* c, unsigned from, unsigned to) {
	RD(c->pc);
	IDLE(1);
	PUSH(c->y);
	PUSH(c->a);
	PUSH(c->x);
	uint16_t source = RD(c->pc++);
	source |= RD(c->pc++) << 8;
	uint16_t dest = RD(c->pc++);
	dest |= RD(c->pc++) << 8;
	uint16_t length = RD(c->pc++);
	length |= RD(c->pc++) << 8;
	IDLE(1);
	HUC6280_NAME(Transfer)(m, c, (struct HuC6280Transfer) { source, dest, length, (uint8_t) from, (uint8_t) to, 0, 0 });
}

#define A_IMM (ea = c->pc++)
#define A_ZP (ea = ZERO(RD(c->pc++)), IDLE(1))
#define A_ZPX (ea = ZERO(RD(c->pc++) + c->x), IDLE(1))
#define A_ZPY (ea = ZERO(RD(c->pc++) + c->y), IDLE(1))
#define A_ABS (ea = RD(c->pc++), ea |= RD(c->pc++) << 8, IDLE(1))
#define A_ABX (ea = RD(c->pc++), ea |= RD(c->pc++) << 8, ea += c->x, IDLE(1))
#define A_ABY (ea = RD(c->pc++), ea |= RD(c->pc++) << 8, ea += c->y, IDLE(1))
#define POINTER(z) (tmp = (z), IDLE(1), ea = RD(ZERO(tmp)), ea |= RD(ZERO(tmp + 1)) << 8, IDLE(1))
#define A_IZP POINTER(RD(c->pc++))
#define A_IZX POINTER((uint8_t) (RD(c->pc++) + c->x))
#define A_IZY (POINTER(RD(c->pc++)), ea += c->y)

// ORA, AND, EOR and ADC: with T set by the instruction before, the zero page byte at X stands in for A,
// for three cycles more
#define LOGIC(op) do { \
	uint8_t const v = RD(ea); \
	if (t) { \
		MORE(3); \
		uint16_t const at = ZERO(c->x); \
		uint8_t const r = RD(at) op v; \
		IDLE(1); \
		SETNZ(r); \
		WR(at, r); \
	} else { \
		c->a = c->a op v; \
		SETNZ(c->a); \
	} } while (0)
#define OP_ORA LOGIC(|)
#define OP_AND LOGIC(&)
#define OP_EOR LOGIC(^)
#define OP_ADC do { \
	uint8_t const v = RD(ea); \
	if (t) { \
		MORE(3); \
		uint16_t const at = ZERO(c->x); \
		uint8_t const a = RD(at); \
		IDLE(1); \
		uint8_t const r = HUC6280_NAME(Adc)(m, c, a, v, true); \
		WR(at, r); \
	} else { \
		c->a = HUC6280_NAME(Adc)(m, c, c->a, v, false); \
	} } while (0)
#define OP_SBC HUC6280_NAME(Sbc)(m, c, RD(ea), t)
#define OP_CMP HUC6280_NAME(Cmp)(c, c->a, RD(ea))
#define OP_LDA (c->a = RD(ea), SETNZ(c->a))
#define OP_STA WR(ea, c->a)

#define ALU(base, op) \
	case base + 0x01: A_IZX; op; break; \
	case base + 0x05: A_ZP; op; break; \
	case base + 0x09: A_IMM; op; break; \
	case base + 0x0D: A_ABS; op; break; \
	case base + 0x11: A_IZY; op; break; \
	case base + 0x12: A_IZP; op; break; \
	case base + 0x15: A_ZPX; op; break; \
	case base + 0x19: A_ABY; op; break; \
	case base + 0x1D: A_ABX; op; break;

// Read, a cycle to work, write
#define RMW(op) do { uint8_t v = RD(ea); IDLE(1); v = HUC6280_NAME(op)(c, v); WR(ea, v); } while (0)
#define SHIFT(base, op) \
	case base + 0x06: A_ZP; RMW(op); break; \
	case base + 0x0E: A_ABS; RMW(op); break; \
	case base + 0x16: A_ZPX; RMW(op); break; \
	case base + 0x1E: A_ABX; RMW(op); break;

// The second cycle of a one byte instruction reads the next byte and drops it
#define NEXT() RD(c->pc)

// Rockwell's bit instructions. BBR and BBS read the zero page before their offset.
#define BITS(n) \
	case 0x07 + 0x10 * n: { A_ZP; uint8_t const v = RD(ea); IDLE(2); WR(ea, v & ~(1 << n)); break; } \
	case 0x87 + 0x10 * n: { A_ZP; uint8_t const v = RD(ea); IDLE(2); WR(ea, v | 1 << n); break; } \
	case 0x0F + 0x10 * n: tmp = !(HUC6280_NAME(BranchBit)(m, c) & 1 << n); HUC6280_NAME(Far)(m, c, tmp); break; \
	case 0x8F + 0x10 * n: tmp = !!(HUC6280_NAME(BranchBit)(m, c) & 1 << n); HUC6280_NAME(Far)(m, c, tmp); break;

static inline uint8_t HUC6280_NAME(BranchBit)(HUC6280_BUS* m, struct HuC6280* c) {
	uint16_t const ea = ZERO(RD(c->pc++));
	IDLE(1);
	uint8_t const v = RD(ea);
	IDLE(1);
	return v;
}

static inline void HUC6280_NAME(Far)(HUC6280_BUS* m, struct HuC6280* c, bool taken) {
	int8_t const offset = (int8_t) RD(c->pc++);
	if (taken) {
		MORE(2);
		IDLE(2);
		c->pc = (uint16_t) (c->pc + offset);
		if (offset < 0) {
			HUC6280_LOOP(m, c);
		}
	}
}

// ST0, ST1 and ST2 go straight to the HuC6270, whatever is mapped
static inline void HUC6280_NAME(Store)(HUC6280_BUS* m, struct HuC6280* c, unsigned n) {
	uint8_t const v = RD(c->pc++);
	IDLE(2);
#ifdef HUC6280_ST
	HUC6280_ST(m, c, n, v);
#else
	HUC6280_WR(m, c, 0xFF, n ? n + 1 : 0, v);
#endif
}

#ifdef HUC6280_WHOLE
// Each instruction's cycles, with a branch not taken and a block transfer of nothing
static const uint8_t HUC6280_NAME(Lengths)[256] = {
	8, 7, 3, 4, 6, 4, 6, 7, 3, 2, 2, 2, 7, 5, 7, 6,
	2, 7, 7, 4, 6, 4, 6, 7, 2, 5, 2, 2, 7, 5, 7, 6,
	7, 7, 3, 4, 4, 4, 6, 7, 4, 2, 2, 2, 5, 5, 7, 6,
	2, 7, 7, 2, 4, 4, 6, 7, 2, 5, 2, 2, 5, 5, 7, 6,
	7, 7, 3, 4, 8, 4, 6, 7, 3, 2, 2, 2, 4, 5, 7, 6,
	2, 7, 7, 5, 3, 4, 6, 7, 2, 5, 3, 2, 2, 5, 7, 6,
	7, 7, 2, 2, 4, 4, 6, 7, 4, 2, 2, 2, 7, 5, 7, 6,
	2, 7, 7, 17, 4, 4, 6, 7, 2, 5, 4, 2, 7, 5, 7, 6,
	4, 7, 2, 7, 4, 4, 4, 7, 2, 2, 2, 2, 5, 5, 5, 6,
	2, 7, 7, 8, 4, 4, 4, 7, 2, 5, 2, 2, 5, 5, 5, 6,
	2, 7, 2, 7, 4, 4, 4, 7, 2, 2, 2, 2, 5, 5, 5, 6,
	2, 7, 7, 8, 4, 4, 4, 7, 2, 5, 2, 2, 5, 5, 5, 6,
	2, 7, 2, 17, 4, 4, 6, 7, 2, 2, 2, 2, 5, 5, 7, 6,
	2, 7, 7, 17, 3, 4, 6, 7, 2, 5, 3, 2, 2, 5, 7, 6,
	2, 7, 2, 17, 4, 4, 6, 7, 2, 2, 2, 2, 5, 5, 7, 6,
	2, 7, 7, 17, 2, 4, 6, 7, 2, 5, 4, 2, 2, 5, 7, 6,
};
#endif

// Runs one instruction, or takes the interrupt that the last one's last cycle saw
static inline __attribute__((always_inline)) void HUC6280_NAME(Step)(HUC6280_BUS* m, struct HuC6280* c) {
	if (__builtin_expect(c->changed | c->nmi, 0) && HUC6280_NAME(Sample)(m, c)) {
		return;
	}
	c->masked = c->p & HUC6280_I;
	bool const t = c->p & HUC6280_T;
	c->p &= ~HUC6280_T;
	uint16_t ea;
	uint8_t tmp;
	uint8_t const opcode = RD(c->pc++);
	MORE(HUC6280_NAME(Lengths)[opcode]);
	switch (opcode) {
	ALU(0x00, OP_ORA)
	ALU(0x20, OP_AND)
	ALU(0x40, OP_EOR)
	ALU(0x60, OP_ADC)
	ALU(0xA0, OP_LDA)
	ALU(0xC0, OP_CMP)
	ALU(0xE0, OP_SBC)
	SHIFT(0x00, Asl)
	SHIFT(0x20, Rol)
	SHIFT(0x40, Lsr)
	SHIFT(0x60, Ror)
	SHIFT(0xC0, Dec)
	SHIFT(0xE0, Inc)

	case 0x81: A_IZX; OP_STA; break;
	case 0x85: A_ZP; OP_STA; break;
	case 0x8D: A_ABS; OP_STA; break;
	case 0x91: A_IZY; OP_STA; break;
	case 0x92: A_IZP; OP_STA; break;
	case 0x95: A_ZPX; OP_STA; break;
	case 0x99: A_ABY; OP_STA; break;
	case 0x9D: A_ABX; OP_STA; break;
	case 0x86: A_ZP; WR(ea, c->x); break;
	case 0x96: A_ZPY; WR(ea, c->x); break;
	case 0x8E: A_ABS; WR(ea, c->x); break;
	case 0x84: A_ZP; WR(ea, c->y); break;
	case 0x94: A_ZPX; WR(ea, c->y); break;
	case 0x8C: A_ABS; WR(ea, c->y); break;
	case 0x64: A_ZP; WR(ea, 0); break;
	case 0x74: A_ZPX; WR(ea, 0); break;
	case 0x9C: A_ABS; WR(ea, 0); break;
	case 0x9E: A_ABX; WR(ea, 0); break;

	case 0xA2: c->x = RD(c->pc++); SETNZ(c->x); break;
	case 0xA6: A_ZP; c->x = RD(ea); SETNZ(c->x); break;
	case 0xB6: A_ZPY; c->x = RD(ea); SETNZ(c->x); break;
	case 0xAE: A_ABS; c->x = RD(ea); SETNZ(c->x); break;
	case 0xBE: A_ABY; c->x = RD(ea); SETNZ(c->x); break;
	case 0xA0: c->y = RD(c->pc++); SETNZ(c->y); break;
	case 0xA4: A_ZP; c->y = RD(ea); SETNZ(c->y); break;
	case 0xB4: A_ZPX; c->y = RD(ea); SETNZ(c->y); break;
	case 0xAC: A_ABS; c->y = RD(ea); SETNZ(c->y); break;
	case 0xBC: A_ABX; c->y = RD(ea); SETNZ(c->y); break;

	case 0xE0: HUC6280_NAME(Cmp)(c, c->x, RD(c->pc++)); break;
	case 0xE4: A_ZP; HUC6280_NAME(Cmp)(c, c->x, RD(ea)); break;
	case 0xEC: A_ABS; HUC6280_NAME(Cmp)(c, c->x, RD(ea)); break;
	case 0xC0: HUC6280_NAME(Cmp)(c, c->y, RD(c->pc++)); break;
	case 0xC4: A_ZP; HUC6280_NAME(Cmp)(c, c->y, RD(ea)); break;
	case 0xCC: A_ABS; HUC6280_NAME(Cmp)(c, c->y, RD(ea)); break;

	case 0x89: HUC6280_NAME(Bit)(c, c->a, RD(c->pc++)); break;
	case 0x24: A_ZP; HUC6280_NAME(Bit)(c, c->a, RD(ea)); break;
	case 0x34: A_ZPX; HUC6280_NAME(Bit)(c, c->a, RD(ea)); break;
	case 0x2C: A_ABS; HUC6280_NAME(Bit)(c, c->a, RD(ea)); break;
	case 0x3C: A_ABX; HUC6280_NAME(Bit)(c, c->a, RD(ea)); break;
	case 0x04: A_ZP; RMW(Tsb); break;
	case 0x0C: A_ABS; RMW(Tsb); break;
	case 0x14: A_ZP; RMW(Trb); break;
	case 0x1C: A_ABS; RMW(Trb); break;
	// TST: the mask, then the address; the memory is read in the last cycle but one
	case 0x83: tmp = RD(c->pc++); A_ZP; IDLE(1); HUC6280_NAME(Bit)(c, tmp, RD(ea)); IDLE(1); break;
	case 0xA3: tmp = RD(c->pc++); A_ZPX; IDLE(1); HUC6280_NAME(Bit)(c, tmp, RD(ea)); IDLE(1); break;
	case 0x93: tmp = RD(c->pc++); A_ABS; IDLE(1); HUC6280_NAME(Bit)(c, tmp, RD(ea)); IDLE(1); break;
	case 0xB3: tmp = RD(c->pc++); A_ABX; IDLE(1); HUC6280_NAME(Bit)(c, tmp, RD(ea)); IDLE(1); break;

	BITS(0)
	BITS(1)
	BITS(2)
	BITS(3)
	BITS(4)
	BITS(5)
	BITS(6)
	BITS(7)

	case 0x0A: NEXT(); c->a = HUC6280_NAME(Asl)(c, c->a); break;
	case 0x2A: NEXT(); c->a = HUC6280_NAME(Rol)(c, c->a); break;
	case 0x4A: NEXT(); c->a = HUC6280_NAME(Lsr)(c, c->a); break;
	case 0x6A: NEXT(); c->a = HUC6280_NAME(Ror)(c, c->a); break;
	case 0x1A: NEXT(); c->a = HUC6280_NAME(Inc)(c, c->a); break;
	case 0x3A: NEXT(); c->a = HUC6280_NAME(Dec)(c, c->a); break;
	case 0xE8: NEXT(); c->x = HUC6280_NAME(Inc)(c, c->x); break;
	case 0xCA: NEXT(); c->x = HUC6280_NAME(Dec)(c, c->x); break;
	case 0xC8: NEXT(); c->y = HUC6280_NAME(Inc)(c, c->y); break;
	case 0x88: NEXT(); c->y = HUC6280_NAME(Dec)(c, c->y); break;

	case 0x10: HUC6280_NAME(Branch)(m, c, !(c->p & HUC6280_N)); break;
	case 0x30: HUC6280_NAME(Branch)(m, c, c->p & HUC6280_N); break;
	case 0x50: HUC6280_NAME(Branch)(m, c, !(c->p & HUC6280_V)); break;
	case 0x70: HUC6280_NAME(Branch)(m, c, c->p & HUC6280_V); break;
	case 0x90: HUC6280_NAME(Branch)(m, c, !(c->p & HUC6280_C)); break;
	case 0xB0: HUC6280_NAME(Branch)(m, c, c->p & HUC6280_C); break;
	case 0xD0: HUC6280_NAME(Branch)(m, c, !(c->p & HUC6280_Z)); break;
	case 0xF0: HUC6280_NAME(Branch)(m, c, c->p & HUC6280_Z); break;
	case 0x80: {
		int8_t const offset = (int8_t) RD(c->pc++);
		IDLE(2);
		c->pc = (uint16_t) (c->pc + offset);
		if (offset < 0) {
			HUC6280_LOOP(m, c);
		}
		break;
	}

	case 0x18: NEXT(); c->p &= ~HUC6280_C; break;
	case 0x38: NEXT(); c->p |= HUC6280_C; break;
	case 0x58: NEXT(); c->p &= ~HUC6280_I; break;
	case 0x78: NEXT(); c->p |= HUC6280_I; break;
	case 0xB8: NEXT(); c->p &= ~HUC6280_V; break;
	case 0xD8: NEXT(); c->p &= ~HUC6280_D; break;
	case 0xF8: NEXT(); c->p |= HUC6280_D; break;
	case 0xF4: NEXT(); c->p |= HUC6280_T; break;

	case 0xAA: NEXT(); c->x = c->a; SETNZ(c->x); break;
	case 0xA8: NEXT(); c->y = c->a; SETNZ(c->y); break;
	case 0x8A: NEXT(); c->a = c->x; SETNZ(c->a); break;
	case 0x98: NEXT(); c->a = c->y; SETNZ(c->a); break;
	case 0xBA: NEXT(); c->x = c->s; SETNZ(c->x); break;
	case 0x9A: NEXT(); c->s = c->x; break;
	case 0x62: NEXT(); c->a = 0; break;
	case 0x82: NEXT(); c->x = 0; break;
	case 0xC2: NEXT(); c->y = 0; break;
	case 0x02: NEXT(); IDLE(1); tmp = c->x; c->x = c->y; c->y = tmp; break;
	case 0x22: NEXT(); IDLE(1); tmp = c->a; c->a = c->x; c->x = tmp; break;
	case 0x42: NEXT(); IDLE(1); tmp = c->a; c->a = c->y; c->y = tmp; break;

	case 0x48: NEXT(); PUSH(c->a); break;
	case 0xDA: NEXT(); PUSH(c->x); break;
	case 0x5A: NEXT(); PUSH(c->y); break;
	case 0x08: NEXT(); PUSH(c->p | HUC6280_B); break;
	case 0x68: NEXT(); IDLE(1); c->a = PULL(); SETNZ(c->a); break;
	case 0xFA: NEXT(); IDLE(1); c->x = PULL(); SETNZ(c->x); break;
	case 0x7A: NEXT(); IDLE(1); c->y = PULL(); SETNZ(c->y); break;
	case 0x28: NEXT(); IDLE(1); c->p = PULL() | HUC6280_B; break;

	case 0x00:
		RD(c->pc++);
		PUSH(c->pc >> 8);
		PUSH(c->pc);
		PUSH(c->p | HUC6280_B);
		c->p = (c->p & ~HUC6280_D) | HUC6280_I;
		ea = RD(0xFFF6);
		c->pc = ea | RD(0xFFF7) << 8;
		IDLE(1);
		c->masked = HUC6280_I;
		break;
	case 0x40:
		NEXT();
		IDLE(1);
		c->p = PULL() | HUC6280_B;
		ea = PULL();
		c->pc = ea | PULL() << 8;
		IDLE(1);
		// One instruction runs before the next interrupt, as after CLI (docs/OPEN.md)
		c->masked = HUC6280_I;
		break;
	case 0x60:
		NEXT();
		IDLE(1);
		ea = PULL();
		c->pc = (ea | PULL() << 8) + 1;
		IDLE(2);
		break;
	case 0x20:
		ea = RD(c->pc++);
		IDLE(1);
		PUSH(c->pc >> 8);
		PUSH(c->pc);
		c->pc = ea | RD(c->pc) << 8;
		IDLE(1);
		break;
	case 0x44: {
		int8_t const offset = (int8_t) RD(c->pc);
		IDLE(1);
		PUSH(c->pc >> 8);
		PUSH(c->pc);
		IDLE(3);
		c->pc = (uint16_t) (c->pc + 1 + offset);
		break;
	}
	case 0x4C:
		A_ABS;
		if (ea < c->pc) {
			c->pc = ea;
			HUC6280_LOOP(m, c);
		}
		c->pc = ea;
		break;
	case 0x6C: A_ABS; c->pc = RD(ea); c->pc |= RD(ea + 1) << 8; IDLE(1); break;
	case 0x7C: A_ABX; c->pc = RD(ea); c->pc |= RD(ea + 1) << 8; IDLE(1); break;

	case 0x03: HUC6280_NAME(Store)(m, c, 0); break;
	case 0x13: HUC6280_NAME(Store)(m, c, 1); break;
	case 0x23: HUC6280_NAME(Store)(m, c, 2); break;

	// TMA: several registers picked are read together; none reads what their bus last held
	case 0x43: {
		uint8_t const pick = RD(c->pc++);
		if (pick) {
			c->mprBus = 0;
			for (unsigned i = 0; i < 8; i++) {
				c->mprBus |= pick >> i & 1 ? c->mpr[i] : 0;
			}
		}
		c->a = c->mprBus;
		IDLE(2);
		break;
	}
	case 0x53: {
		uint8_t const pick = RD(c->pc++);
		IDLE(3);
		for (unsigned i = 0; i < 8; i++) {
			if (pick >> i & 1) {
				c->mpr[i] = c->mprBus = c->a;
			}
		}
		break;
	}
	// The speed changes before the third cycle
	case 0x54: NEXT(); c->cycle = 12; IDLE(1); break;
	case 0xD4: NEXT(); c->cycle = HUC6280_FAST(m); IDLE(1); break;

	case 0x73: HUC6280_NAME(Block)(m, c, HUC6280_UP, HUC6280_UP); break;
	case 0xC3: HUC6280_NAME(Block)(m, c, HUC6280_DOWN, HUC6280_DOWN); break;
	case 0xD3: HUC6280_NAME(Block)(m, c, HUC6280_UP, HUC6280_FIXED); break;
	case 0xE3: HUC6280_NAME(Block)(m, c, HUC6280_UP, HUC6280_TURNS); break;
	case 0xF3: HUC6280_NAME(Block)(m, c, HUC6280_TURNS, HUC6280_UP); break;

	// NOP, and every opcode that isn't one: two cycles that change nothing
	default: NEXT(); break;
	}
}

#undef CYCLE
#undef MORE
#undef RD
#undef WR
#undef IDLE
#undef ZERO
#undef STACK
#undef SETNZ
#undef SETC
#undef SETV
#undef PUSH
#undef PULL
#undef A_IMM
#undef A_ZP
#undef A_ZPX
#undef A_ZPY
#undef A_ABS
#undef A_ABX
#undef A_ABY
#undef POINTER
#undef A_IZP
#undef A_IZX
#undef A_IZY
#undef LOGIC
#undef OP_ORA
#undef OP_AND
#undef OP_EOR
#undef OP_ADC
#undef OP_SBC
#undef OP_CMP
#undef OP_LDA
#undef OP_STA
#undef ALU
#undef RMW
#undef SHIFT
#undef NEXT
#undef BITS
