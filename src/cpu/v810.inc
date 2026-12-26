/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V810, to be included by the machine it's in, which defines first:
//
//   V810_NAME(x)            x with the machine's prefix
//   V810_BUS                the machine's type, handed to these as m
//   V810_FETCH(m, c, a)     the halfword of program at a
//   V810_LD8/16/32(m, c, a), V810_ST8/16/32(m, c, a, v)      memory, unsigned; a is aligned
//   V810_IN8/16/32(m, c, a), V810_OUT8/16/32(m, c, a, v)     ports
//   V810_MISS(m, c, a)      the clocks that fetching the word at a takes when the cache hasn't it
//
// A bus that makes the processor wait adds to c->clock itself. It gets V810_NAME(Step), which runs one
// instruction or takes an interrupt, Reset and Loaded.
//
// Written from NEC's V810 Family User's Manual, Architecture. The clocks are its table 5-11; those of the
// floating-point instructions are given there as ranges, of which the middle is taken, and the bit
// strings' follow tables 5-12 and 5-13 as a start and so much a word. docs/OPEN.md lists what isn't sure.

//
// It may also define V810_AGAIN(m, c, from), told of each branch taken backwards, from the address of the branch.

#include <stddef.h>
#include <string.h>

#ifndef V810_AGAIN
#define V810_AGAIN(m, c, from) ((void) 0)
#endif

#define V810_FLAGS(mask, v) (c->psw = (c->psw & ~(uint32_t) (mask)) | (v))
#define V810_SZ(v) ((uint32_t) ((v) == 0) | ((uint32_t) (v) >> 31) << 1)

static __attribute__((unused)) void V810_NAME(Reset)(struct V810* c) {
	int32_t const clock = c->clock;
	memset(c, 0, sizeof *c);
	c->clock = clock;
	c->pc = 0xFFFFFFF0;
	c->psw = V810_NP;
	c->ecr = 0xFFF0;
	c->level = -1;
}

// An exception: resume is where to go back to
static __attribute__((noinline)) void V810_NAME(Except)(V810_BUS* m, struct V810* c, uint32_t code, uint32_t handler, uint32_t resume) {
	(void) m;
#ifdef V810_TOLD
	V810_TOLD(m, code, resume);
#endif
	if (c->psw & V810_NP) {
		// The chip writes what happened to addresses 0, 4 and 8 and stops
		V810_ST32(m, c, 0, 0xFFFF0000 | code);
		V810_ST32(m, c, 4, c->psw);
		V810_ST32(m, c, 8, c->pc);
		c->halted = c->dead = true;
		return;
	}
	if (c->psw & V810_EP) {
		c->fepc = resume;
		c->fepsw = c->psw;
		c->ecr = (c->ecr & 0xFFFF) | code << 16;
		c->psw = (c->psw | V810_NP | V810_ID) & ~(uint32_t) V810_AE;
		c->pc = 0xFFFFFFD0;
		return;
	}
	c->eipc = resume;
	c->eipsw = c->psw;
	c->ecr = (c->ecr & 0xFFFF0000) | code;
	c->psw = (c->psw | V810_EP | V810_ID) & ~(uint32_t) V810_AE;
	c->pc = handler;
}

static inline bool V810_NAME(Wanted)(const struct V810* c) {
	return (c->nmi && !(c->psw & V810_NP)) ||
		(c->level >= 0 && !(c->psw & (V810_NP | V810_EP | V810_ID)) && (uint32_t) c->level >= c->psw >> 16);
}

static __attribute__((noinline)) void V810_NAME(Interrupt)(struct V810* c) {
	c->halted = false;
	c->clock += 15; // no figure in the manual: a TRAP's
	if (c->nmi && !(c->psw & V810_NP)) {
		c->nmi = false;
		c->fepc = c->pc;
		c->fepsw = c->psw;
		c->ecr = (c->ecr & 0xFFFF) | 0xFFD0u << 16;
		c->psw = (c->psw | V810_NP | V810_ID) & ~(uint32_t) V810_AE;
		c->pc = 0xFFFFFFD0;
		return;
	}
	uint32_t const n = (uint32_t) c->level;
	c->eipc = c->pc;
	c->eipsw = c->psw;
	c->ecr = (c->ecr & 0xFFFF0000) | 0xFE00 | n << 4;
	c->psw = (c->psw & ~(uint32_t) (V810_LEVEL | V810_AE)) | V810_EP | V810_ID | (n < 15 ? n + 1 : 15) << 16;
	c->pc = 0xFFFFFE00 | n << 4;
}

static inline uint32_t V810_NAME(Fetch)(V810_BUS* m, struct V810* c, uint32_t a) {
	if (c->chcw & 2) {
		uint32_t* const tag = &c->tag[a >> 3 & 127];
		uint32_t const word = 1u << (a >> 2 & 1);
		if (__builtin_expect((*tag & (~UINT32_C(1023) | word)) != ((a & ~UINT32_C(1023)) | word), 0)) {
			*tag = ((*tag ^ a) & ~UINT32_C(1023) ? 0 : *tag & 3) | word | (a & ~UINT32_C(1023));
			c->clock += V810_MISS(m, c, a);
		}
	} else {
		c->clock += V810_MISS(m, c, a) / 2;
	}
	return V810_FETCH(m, c, a);
}

static inline bool V810_NAME(Condition)(const struct V810* c, unsigned n) {
	uint32_t const p = c->psw;
	bool const less = (p >> 1 ^ p >> 2) & 1;
	bool t;
	switch (n & 7) {
	case 0: t = p & V810_OV; break;
	case 1: t = p & V810_CY; break;
	case 2: t = p & V810_Z; break;
	case 3: t = p & (V810_CY | V810_Z); break;
	case 4: t = p & V810_S; break;
	case 5: t = true; break;
	case 6: t = less; break;
	default: t = less || (p & V810_Z); break;
	}
	return t != (n >> 3 & 1);
}

static inline uint32_t V810_NAME(Add)(struct V810* c, uint32_t a, uint32_t b) {
	uint32_t const v = a + b;
	V810_FLAGS(15, V810_SZ(v) | ((~(a ^ b) & (a ^ v)) >> 31) << 2 | (uint32_t) (v < a) << 3);
	return v;
}

static inline uint32_t V810_NAME(Sub)(struct V810* c, uint32_t a, uint32_t b) {
	uint32_t const v = a - b;
	V810_FLAGS(15, V810_SZ(v) | (((a ^ b) & (a ^ v)) >> 31) << 2 | (uint32_t) (a < b) << 3);
	return v;
}

static inline uint32_t V810_NAME(Logic)(struct V810* c, uint32_t v) {
	V810_FLAGS(7, V810_SZ(v));
	return v;
}

// 0 left, 1 right, 3 right with the sign
static inline uint32_t V810_NAME(Shift)(struct V810* c, unsigned kind, uint32_t v, unsigned by) {
	uint32_t carry = 0;
	if (by) {
		carry = kind ? v >> (by - 1) & 1 : v >> (32 - by) & 1;
		v = kind == 0 ? v << by : kind == 1 ? v >> by : (uint32_t) ((int32_t) v >> by);
	}
	V810_FLAGS(15, V810_SZ(v) | carry << 3);
	return v;
}

// --- Floating point ---

static inline float V810_NAME(Float)(uint32_t v) {
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static inline uint32_t V810_NAME(Bits)(float f) {
	uint32_t v;
	memcpy(&v, &f, 4);
	return v;
}

// Denormal numbers, infinities and NaNs aren't taken
static inline bool V810_NAME(Reserved)(uint32_t v) {
	uint32_t const exponent = v >> 23 & 255;
	return exponent == 255 || (exponent == 0 && (v & 0x7FFFFF));
}

static void V810_NAME(FloatTrap)(V810_BUS* m, struct V810* c, uint32_t flag, uint32_t code) {
	c->psw |= flag;
	V810_NAME(Except)(m, c, code, 0xFFFFFF60, c->pc);
}

// wide is the result, to more digits than a float's or exact; rest is what even it leaves out. Returns false
// if it trapped.
static bool V810_NAME(FloatResult)(V810_BUS* m, struct V810* c, uint32_t* to, double wide, double rest, bool divided) {
	float const f = (float) wide;
	uint32_t v = V810_NAME(Bits)(f);
	uint32_t flags = (double) f != wide || rest != 0 ? V810_FPR : 0;
	double const size = wide < 0 ? -wide : wide;
	if ((v >> 23 & 255) == 255) {
		// Too large: what's kept has its exponent brought back by 192, as IEEE 754 has it
		*to = V810_NAME(Bits)((float) (wide * 0x1p-192));
		c->psw |= flags;
		V810_FLAGS(15, *to >> 31 ? V810_S | V810_CY : 0);
		V810_NAME(FloatTrap)(m, c, V810_FOV, 0xFF64);
		return false;
	}
	if (size != 0 && size < 0x1p-126) {
		flags |= V810_FUD;
		if (!divided) {
			v &= 0x80000000;
			flags |= V810_FPR;
		}
	}
	bool const zero = !(v << 1);
	bool const minus = v >> 31 && !zero;
	c->psw |= flags;
	V810_FLAGS(15, (zero ? V810_Z : 0) | (minus ? V810_S | V810_CY : 0));
	*to = v;
	return true;
}

static __attribute__((noinline)) void V810_NAME(FloatOp)(V810_BUS* m, struct V810* c, unsigned op, unsigned r1, unsigned r2) {
	uint32_t const a = c->r[r2], b = c->r[r1];
	uint32_t* const to = &c->r[r2];
	if (op == 2) {
		// CVT.WS
		int32_t const v = (int32_t) b;
		V810_NAME(FloatResult)(m, c, to, v, 0, false);
		c->clock += 10;
		c->pc += 4;
		return;
	}
	if (op > 7 && op != 11) {
		V810_NAME(Except)(m, c, 0xFF90, 0xFFFFFF90, c->pc);
		return;
	}
	if (op == 1) {
		V810_NAME(Except)(m, c, 0xFF90, 0xFFFFFF90, c->pc);
		return;
	}
	bool const two = op != 3 && op != 11;
	if (V810_NAME(Reserved)(b) || (two && V810_NAME(Reserved)(a))) {
		c->clock += 8;
		V810_NAME(FloatTrap)(m, c, V810_FRO, 0xFF60);
		return;
	}
	double const x = V810_NAME(Float)(a), y = V810_NAME(Float)(b);
	switch (op) {
	case 0: {
		// CMPF.S
		V810_FLAGS(15, x == y ? V810_Z : x < y ? V810_S | V810_CY : 0);
		c->clock += 8;
		break;
	}
	case 3:
	case 11: {
		// CVT.SW rounds to the nearest, an even one if two are; TRNC.SW toward 0
		c->clock += 11;
		if (!(y >= -2147483648.5 && y < 2147483648.0)) {
			V810_NAME(FloatTrap)(m, c, V810_FIV, 0xFF70);
			return;
		}
		int64_t v = (int64_t) y;
		double const left = y - (double) v;
		if (op == 3 && (left > 0.5 || (left == 0.5 && (v & 1)))) {
			v++;
		} else if (op == 3 && (left < -0.5 || (left == -0.5 && (v & 1)))) {
			v--;
		}
		*to = (uint32_t) v;
		c->psw |= left != 0 ? V810_FPR : 0;
		V810_FLAGS(7, V810_SZ(*to));
		break;
	}
	case 4:
	case 5: {
		double const z = op == 4 ? y : -y;
		// The sum, and exactly what a double can't hold of it
		double const sum = x + z, part = sum - x;
		double const rest = (x - (sum - part)) + (z - part);
		c->clock += 18;
		if (!V810_NAME(FloatResult)(m, c, to, sum, rest, false)) {
			return;
		}
		break;
	}
	case 6:
		c->clock += 19;
		if (!V810_NAME(FloatResult)(m, c, to, x * y, 0, false)) {
			return;
		}
		break;
	default: {
		c->clock += 44;
		if (y == 0) {
			V810_NAME(FloatTrap)(m, c, x == 0 ? V810_FIV : V810_FZD, x == 0 ? 0xFF70 : 0xFF68);
			return;
		}
		double const q = x / y;
		// A float's quotient that a float holds times the divisor is exact in a double
		double const rest = (double) (float) q == q ? (float) q * y - x : 1;
		if (!V810_NAME(FloatResult)(m, c, to, q, rest, true)) {
			return;
		}
		break;
	}
	}
	c->pc += 4;
}

// --- Bit strings ---

// They work a word at a time, and leave in the registers where they are, so an interrupt can come between
// words and the instruction starts again from there.
static __attribute__((noinline)) void V810_NAME(BitString)(V810_BUS* m, struct V810* c, unsigned op) {
	uint32_t* const r = c->r;
	if (op < 4) {
		bool const down = op & 1;
		uint32_t const flip = op & 2 ? 0 : 0xFFFFFFFF;
		r[30] &= ~3u;
		r[27] &= 31;
		if (!r[28]) {
			c->psw |= V810_Z;
			c->clock += 13;
			c->pc += 2;
			return;
		}
		uint32_t const word = V810_LD32(m, c, r[30]) ^ flip;
		unsigned const at = r[27];
		unsigned const room = down ? at + 1 : 32 - at;
		unsigned const count = r[28] < room ? r[28] : room;
		uint32_t const left = down ? word << (31 - at) : word >> at;
		unsigned const skip = !left ? 32 : down ? (unsigned) __builtin_clz(left) : (unsigned) __builtin_ctz(left);
		bool const found = skip < count;
		unsigned const passed = found ? skip : count, by = found ? skip + 1 : count;
		r[29] += passed;
		r[28] -= by;
		int32_t const next = down ? (int32_t) at - (int32_t) by : (int32_t) (at + by);
		r[30] += next < 0 ? 0xFFFFFFFC : next > 31 ? 4 : 0;
		r[27] = (uint32_t) next & 31;
		c->clock += 3;
		if (found || !r[28]) {
			V810_FLAGS(V810_Z, found ? 0 : V810_Z);
			c->clock += 26;
			c->pc += 2;
		}
		return;
	}
	if (op < 8 || op > 15) {
		V810_NAME(Except)(m, c, 0xFF90, 0xFFFFFF90, c->pc);
		return;
	}
	r[30] &= ~3u;
	r[29] &= ~3u;
	r[27] &= 31;
	r[26] &= 31;
	if (r[28]) {
		// As much as fits in what's left of the destination's word
		unsigned const room = 32 - r[26];
		unsigned const count = r[28] < room ? r[28] : room;
		uint32_t s = V810_LD32(m, c, r[30]) >> r[27];
		if (r[27] && r[27] + count > 32) {
			s |= V810_LD32(m, c, r[30] + 4) << (32 - r[27]);
		}
		uint32_t const mask = (count == 32 ? 0xFFFFFFFF : (1u << count) - 1) << r[26];
		// A whole word that's only moved doesn't need what was there: a game moves its colours to the mixer's port, whose
		// address goes on with each read too
		uint32_t const d = (op & 3) == 3 && count == 32 ? 0 : V810_LD32(m, c, r[29]);
		s <<= r[26];
		s ^= op & 4 ? 0xFFFFFFFF : 0;
		uint32_t v;
		switch (op & 3) {
		case 0: v = d | s; break;
		case 1: v = d & s; break;
		case 2: v = d ^ s; break;
		default: v = s; break;
		}
		V810_ST32(m, c, r[29], (d & ~mask) | (v & mask));
		r[28] -= count;
		r[30] += r[27] + count > 31 ? 4 : 0;
		r[27] = (r[27] + count) & 31;
		r[29] += r[26] + count > 31 ? 4 : 0;
		r[26] = (r[26] + count) & 31;
		c->clock += 6;
	}
	if (!r[28]) {
		c->clock += 26;
		c->pc += 2;
	}
}

// --- System registers ---

static void V810_NAME(CacheControl)(V810_BUS* m, struct V810* c, uint32_t v) {
	(void) m;
	if (v & 1) {
		uint32_t const from = v >> 20, count = v >> 8 & 0xFFF;
		for (uint32_t i = from; i < 128 && i - from < count; i++) {
			c->tag[i] = 0;
		}
	}
	// (Its dump and restore are for testing chips, and nothing here has the cache's contents)
	c->chcw = v & 2;
}

static __attribute__((noinline)) void V810_NAME(LoadSystem)(V810_BUS* m, struct V810* c, unsigned n, uint32_t v) {
	switch (n) {
	case 0: c->eipc = v & ~1u; break;
	case 1: c->eipsw = v & V810_PSW; break;
	case 2: c->fepc = v & ~1u; break;
	case 3: c->fepsw = v & V810_PSW; break;
	case 5: c->psw = v & V810_PSW; break;
	case 24: V810_NAME(CacheControl)(m, c, v); break;
	case 25: c->adtre = v & ~1u; break;
	default: break;
	}
}

static uint32_t V810_NAME(StoreSystem)(const struct V810* c, unsigned n) {
	switch (n) {
	case 0: return c->eipc;
	case 1: return c->eipsw;
	case 2: return c->fepc;
	case 3: return c->fepsw;
	case 4: return c->ecr;
	case 5: return c->psw;
	case 6: return 0x8100;
	case 7: return 0xE0;
	case 24: return c->chcw;
	case 25: return c->adtre;
	default: return 0;
	}
}

// --- Instructions ---

static __attribute__((noinline)) void V810_NAME(Divide)(V810_BUS* m, struct V810* c, bool isSigned, uint32_t by, unsigned r2) {
	uint32_t const a = c->r[r2];
	if (!by) {
		V810_NAME(Except)(m, c, 0xFF80, 0xFFFFFF80, c->pc);
		return;
	}
	uint32_t q, rest, over = 0;
	if (!isSigned) {
		q = a / by;
		rest = a % by;
		c->clock += 36;
	} else if (a == 0x80000000 && by == 0xFFFFFFFF) {
		q = a;
		rest = 0;
		over = V810_OV;
		c->clock += 38;
	} else {
		q = (uint32_t) ((int32_t) a / (int32_t) by);
		rest = (uint32_t) ((int32_t) a % (int32_t) by);
		c->clock += 38;
	}
	c->r[30] = rest;
	c->r[r2] = q;
	V810_FLAGS(7, V810_SZ(q) | over);
	c->pc += 2;
}

static inline void V810_NAME(Step)(V810_BUS* m, struct V810* c) {
	// Four bytes in one look: no interrupt asked for (-1), and none of the next three
	uint32_t odd;
	_Static_assert(offsetof(struct V810, dead) == offsetof(struct V810, level) + 3, "they're side by side");
	memcpy(&odd, &c->level, sizeof odd);
	if (__builtin_expect(odd != UINT32_C(0xFF), 0)) {
		if (!c->dead && V810_NAME(Wanted)(c)) {
			V810_NAME(Interrupt)(c);
			return;
		}
		if (c->halted) {
			c->clock++;
			return;
		}
	}
	if (__builtin_expect(c->psw & V810_AE, 0) && c->pc == c->adtre) {
		V810_NAME(Except)(m, c, 0xFFC0, 0xFFFFFFC0, c->pc);
		return;
	}
	uint32_t* const r = c->r;
	uint32_t const pc = c->pc;
	uint32_t const op = V810_NAME(Fetch)(m, c, pc);
	unsigned const r1 = op & 31, r2 = op >> 5 & 31;
	uint32_t const small = (uint32_t) ((int32_t) (op << 27) >> 27);
	bool const loaded = c->loaded;
	uint8_t const stored = c->stored;
	c->loaded = false;
	c->stored = 0;
#define V810_LOAD_CLOCKS (loaded ? 2 : 3)
#define V810_STORE_CLOCKS (stored >= 2 ? 2 : 1)
#define V810_STORED (c->stored = stored < 2 ? stored + 1 : 2)
	switch (op >> 10) {
	case 0x00: r[r2] = r[r1]; goto one;
	case 0x01: r[r2] = V810_NAME(Add)(c, r[r2], r[r1]); goto one;
	case 0x02: r[r2] = V810_NAME(Sub)(c, r[r2], r[r1]); goto one;
	case 0x03: V810_NAME(Sub)(c, r[r2], r[r1]); goto one;
	case 0x04: r[r2] = V810_NAME(Shift)(c, 0, r[r2], r[r1] & 31); goto one;
	case 0x05: r[r2] = V810_NAME(Shift)(c, 1, r[r2], r[r1] & 31); goto one;
	case 0x07: r[r2] = V810_NAME(Shift)(c, 3, r[r2], r[r1] & 31); goto one;
	case 0x06: // JMP
		c->clock += 3;
		c->pc = r[r1] & ~1u;
		break;
	case 0x08: { // MUL
		int64_t const v = (int64_t) (int32_t) r[r2] * (int32_t) r[r1];
		r[30] = (uint32_t) ((uint64_t) v >> 32);
		r[r2] = (uint32_t) v;
		V810_FLAGS(7, V810_SZ((uint32_t) v) | (v != (int32_t) v ? V810_OV : 0));
		c->clock += 13;
		c->pc = pc + 2;
		break;
	}
	case 0x0A: { // MULU
		uint64_t const v = (uint64_t) r[r2] * r[r1];
		r[30] = (uint32_t) (v >> 32);
		r[r2] = (uint32_t) v;
		V810_FLAGS(7, V810_SZ((uint32_t) v) | (v >> 32 ? V810_OV : 0));
		c->clock += 13;
		c->pc = pc + 2;
		break;
	}
	case 0x09: V810_NAME(Divide)(m, c, true, r[r1], r2); break;
	case 0x0B: V810_NAME(Divide)(m, c, false, r[r1], r2); break;
	case 0x0C: r[r2] = V810_NAME(Logic)(c, r[r2] | r[r1]); goto one;
	case 0x0D: r[r2] = V810_NAME(Logic)(c, r[r2] & r[r1]); goto one;
	case 0x0E: r[r2] = V810_NAME(Logic)(c, r[r2] ^ r[r1]); goto one;
	case 0x0F: r[r2] = V810_NAME(Logic)(c, ~r[r1]); goto one;
	case 0x10: r[r2] = small; goto one;
	case 0x11: r[r2] = V810_NAME(Add)(c, r[r2], small); goto one;
	case 0x12: r[r2] = V810_NAME(Condition)(c, r1); goto one;
	case 0x13: V810_NAME(Sub)(c, r[r2], small); goto one;
	case 0x14: r[r2] = V810_NAME(Shift)(c, 0, r[r2], r1); goto one;
	case 0x15: r[r2] = V810_NAME(Shift)(c, 1, r[r2], r1); goto one;
	case 0x17: r[r2] = V810_NAME(Shift)(c, 3, r[r2], r1); goto one;
	case 0x18: // TRAP
		c->clock += 15;
		V810_NAME(Except)(m, c, 0xFFA0 | r1, 0xFFFFFFA0 | (r1 & 16), pc + 2);
		break;
	case 0x19: // RETI
		c->clock += 10;
		if (c->psw & V810_NP) {
			c->pc = c->fepc;
			c->psw = c->fepsw;
		} else {
			c->pc = c->eipc;
			c->psw = c->eipsw;
		}
		break;
	case 0x1A: // HALT
		c->halted = true;
		goto one;
	case 0x1C: V810_NAME(LoadSystem)(m, c, r1, r[r2]); goto one;
	case 0x1D: r[r2] = V810_NAME(StoreSystem)(c, r1); goto one;
	case 0x1F: V810_NAME(BitString)(m, c, r1); break;
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: // Bcond
		if (V810_NAME(Condition)(c, op >> 9 & 15)) {
			c->pc = pc + (uint32_t) ((int32_t) (op << 23) >> 23 & ~1);
			c->clock += 3;
			if (op & 0x100) {
				V810_AGAIN(m, c, pc);
			}
			break;
		}
		goto one;
	default: {
		uint32_t const low = V810_NAME(Fetch)(m, c, pc + 2);
		uint32_t const wide = (uint32_t) (int32_t) (int16_t) low;
		uint32_t const a = r[r1] + wide;
		c->pc = pc + 4;
		switch (op >> 10) {
		case 0x28: r[r2] = a; c->clock++; break; // MOVEA
		case 0x29: r[r2] = V810_NAME(Add)(c, r[r1], wide); c->clock++; break;
		case 0x2B: // JAL
			r[31] = pc + 4;
			// fall through
		case 0x2A: // JR
			c->pc = pc + ((uint32_t) ((int32_t) (op << 22) >> 6) | (low & 0xFFFE));
			c->clock += 3;
			break;
		case 0x2C: r[r2] = V810_NAME(Logic)(c, r[r1] | low); c->clock++; break;
		case 0x2D: r[r2] = V810_NAME(Logic)(c, r[r1] & low); c->clock++; break;
		case 0x2E: r[r2] = V810_NAME(Logic)(c, r[r1] ^ low); c->clock++; break;
		case 0x2F: r[r2] = r[r1] + (low << 16); c->clock++; break; // MOVHI
		case 0x30: c->clock += V810_LOAD_CLOCKS; r[r2] = (uint32_t) (int32_t) (int8_t) V810_LD8(m, c, a); c->loaded = true; break;
		case 0x31: c->clock += V810_LOAD_CLOCKS; r[r2] = (uint32_t) (int32_t) (int16_t) V810_LD16(m, c, a & ~1u); c->loaded = true; break;
		case 0x33: c->clock += V810_LOAD_CLOCKS; r[r2] = V810_LD32(m, c, a & ~3u); c->loaded = true; break;
		case 0x34: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_ST8(m, c, a, (uint8_t) r[r2]); break;
		case 0x35: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_ST16(m, c, a & ~1u, (uint16_t) r[r2]); break;
		case 0x37: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_ST32(m, c, a & ~3u, r[r2]); break;
		case 0x38: c->clock += 3; r[r2] = V810_IN8(m, c, a); break;
		case 0x39: c->clock += 3; r[r2] = V810_IN16(m, c, a & ~1u); break;
		case 0x3B: c->clock += 3; r[r2] = V810_IN32(m, c, a & ~3u); break;
		case 0x3A: { // CAXI
			uint32_t const v = V810_LD32(m, c, a & ~3u);
			c->clock += 22;
			V810_NAME(Sub)(c, r[r2], v);
			V810_ST32(m, c, a & ~3u, r[r2] == v ? r[30] : v);
			r[r2] = v;
			break;
		}
		case 0x3C: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_OUT8(m, c, a, (uint8_t) r[r2]); break;
		case 0x3D: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_OUT16(m, c, a & ~1u, (uint16_t) r[r2]); break;
		case 0x3F: c->clock += V810_STORE_CLOCKS; V810_STORED; V810_OUT32(m, c, a & ~3u, r[r2]); break;
		case 0x3E:
			c->pc = pc;
			V810_NAME(FloatOp)(m, c, low >> 10, r1, r2);
			break;
		default:
			c->pc = pc;
			V810_NAME(Except)(m, c, 0xFF90, 0xFFFFFF90, pc);
			break;
		}
		break;
	}
	case 0x16:
	case 0x1B:
	case 0x1E:
		V810_NAME(Except)(m, c, 0xFF90, 0xFFFFFF90, pc);
		break;
	}
	r[0] = 0;
	return;
one:
	c->clock++;
	c->pc = pc + 2;
	r[0] = 0;
}

// After a state is put back: a crafted one's values brought into range
static __attribute__((unused)) void V810_NAME(Loaded)(struct V810* c) {
	c->r[0] = 0;
	c->pc &= ~1u;
	c->psw &= V810_PSW;
	c->eipsw &= V810_PSW;
	c->fepsw &= V810_PSW;
	c->eipc &= ~1u;
	c->fepc &= ~1u;
	c->level = c->level < -1 || c->level > 15 ? -1 : c->level;
	c->stored = c->stored > 2 ? 2 : c->stored;
}
