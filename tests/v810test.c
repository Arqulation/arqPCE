/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// v810test: the V810 against what NEC's manual says of each instruction, its bit strings against a plain
// version that goes a bit at a time, and its floating point against 128-bit numbers.

#include "cpu/v810.h"

#include <stdio.h>
#include <stdlib.h>

struct Machine {
	uint8_t memory[0x10000];
	uint32_t port, portAt;
	unsigned misses;
	unsigned words; // read
};

// The top of the address space is the end of the memory
static uint32_t ld8(struct Machine* m, uint32_t a) { return m->memory[a & 0xFFFF]; }
static uint32_t ld16(struct Machine* m, uint32_t a) { return ld8(m, a) | ld8(m, a + 1) << 8; }
static uint32_t ld32(struct Machine* m, uint32_t a) { return ld16(m, a) | ld16(m, a + 2) << 16; }
static void st8(struct Machine* m, uint32_t a, uint32_t v) { m->memory[a & 0xFFFF] = (uint8_t) v; }
static void st16(struct Machine* m, uint32_t a, uint32_t v) { st8(m, a, v); st8(m, a + 1, v >> 8); }
static void st32(struct Machine* m, uint32_t a, uint32_t v) { st16(m, a, v); st16(m, a + 2, v >> 16); }
static void out(struct Machine* m, uint32_t a, uint32_t v) { m->portAt = a; m->port = v; }

#define V810_NAME(x) test##x
#define V810_BUS struct Machine
#define V810_FETCH(m, c, a) ld16(m, a)
#define V810_LD8(m, c, a) ld8(m, a)
#define V810_LD16(m, c, a) ld16(m, a)
#define V810_LD32(m, c, a) ((m)->words++, ld32(m, a))
#define V810_ST8(m, c, a, v) st8(m, a, v)
#define V810_ST16(m, c, a, v) st16(m, a, v)
#define V810_ST32(m, c, a, v) st32(m, a, v)
#define V810_IN8(m, c, a) ((m)->port & 0xFF)
#define V810_IN16(m, c, a) ((m)->port & 0xFFFF)
#define V810_IN32(m, c, a) ((m)->port)
#define V810_OUT8(m, c, a, v) out(m, a, v)
#define V810_OUT16(m, c, a, v) out(m, a, v)
#define V810_OUT32(m, c, a, v) out(m, a, v)
#define V810_MISS(m, c, a) ((m)->misses++, 0)
#include "cpu/v810.inc"

static struct Machine machine;
static struct V810 cpu;
static unsigned bad, checks;

static void check(const char* what, uint32_t got, uint32_t wanted) {
	checks++;
	if (got != wanted) {
		printf("%-50s %08X, wanted %08X WRONG\n", what, got, wanted);
		bad++;
	}
}

static uint32_t seed = 1;

static uint32_t any(void) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

static void start(void) {
	testReset(&cpu);
	cpu.pc = 0x1000;
	cpu.psw = 0;
	cpu.clock = 0;
}

static void op1(unsigned op, unsigned r1, unsigned r2) { st16(&machine, cpu.pc, op << 10 | r2 << 5 | r1); }
static void op2(unsigned op, unsigned r1, unsigned r2, unsigned low) { op1(op, r1, r2); st16(&machine, cpu.pc + 2, low); }
static void step(void) { testStep(&machine, &cpu); }

// op r1, r2 with these in them: the result, and the flags with it
static void two(const char* what, unsigned op, uint32_t r2, uint32_t r1, uint32_t wanted, uint32_t flags) {
	start();
	cpu.psw = V810_CY; // what doesn't touch the carry leaves it
	cpu.r[1] = r1;
	cpu.r[2] = r2;
	op1(op, 1, 2);
	step();
	check(what, cpu.r[2], wanted);
	check(what, cpu.psw, flags);
	check(what, cpu.pc, 0x1002);
}

static void integers(void) {
	enum { C = V810_CY, V = V810_OV, S = V810_S, Z = V810_Z };
	two("MOV", 0, 5, 7, 7, C);
	two("ADD", 1, 0xFFFFFFFF, 1, 0, C | Z);
	two("ADD past the largest", 1, 0x7FFFFFFF, 1, 0x80000000, V | S);
	two("SUB", 2, 3, 5, 0xFFFFFFFE, C | S);
	two("SUB past the smallest", 2, 0x80000000, 1, 0x7FFFFFFF, V);
	two("CMP", 3, 5, 5, 5, Z);
	two("SHL", 4, 0x80000001, 1, 2, C);
	two("SHL by 32 is by 0", 4, 0x80000001, 32, 0x80000001, S);
	two("SHR", 5, 0x80000001, 1, 0x40000000, C);
	two("SAR", 7, 0x80000002, 1, 0xC0000001, S);
	two("SAR by 31", 7, 0x80000000, 31, 0xFFFFFFFF, S);
	two("MUL", 8, 0xFFFFFFFE, 3, 0xFFFFFFFA, C | S);
	check("MUL's upper half", cpu.r[30], 0xFFFFFFFF);
	two("MUL too large", 8, 0x10000, 0x10000, 0, C | V | Z);
	check("MUL's upper half", cpu.r[30], 1);
	two("MULU", 10, 0xFFFFFFFE, 3, 0xFFFFFFFA, C | V | S);
	check("MULU's upper half", cpu.r[30], 2);
	two("DIV", 9, (uint32_t) -7, 2, (uint32_t) -3, C | S);
	check("DIV's remainder has the dividend's sign", cpu.r[30], (uint32_t) -1);
	two("DIV of the smallest by -1", 9, 0x80000000, 0xFFFFFFFF, 0x80000000, C | V | S);
	check("DIV's remainder", cpu.r[30], 0);
	two("DIVU", 11, 0xFFFFFFF9, 2, 0x7FFFFFFC, C);
	check("DIVU's remainder", cpu.r[30], 1);
	two("OR", 12, 0xF0, 0x0F, 0xFF, C);
	two("AND", 13, 0xF0, 0x0F, 0, C | Z);
	two("XOR", 14, 0xF0000000, 1, 0xF0000001, C | S);
	two("NOT", 15, 0, 0, 0xFFFFFFFF, C | S);

	// With r30 as reg2, the lower half and the quotient are what's left there
	start();
	cpu.r[1] = 3;
	cpu.r[30] = 0x80000000;
	op1(10, 1, 30);
	step();
	check("MULU into r30", cpu.r[30], 0x80000000);
	op1(11, 1, 30);
	step();
	check("DIVU into r30", cpu.r[30], 0x2AAAAAAA);

	start();
	op1(0x10, 0x1F, 3);
	step();
	check("MOV of a small number", cpu.r[3], 0xFFFFFFFF);
	op1(0x11, 1, 3);
	step();
	check("ADD of one", cpu.r[3], 0);
	check("and its flags", cpu.psw, C | Z);
	op1(0x13, 0x10, 3);
	step();
	check("CMP with -16", cpu.psw, C);
	op1(0x10, 5, 0);
	step();
	check("r0 stays 0", cpu.r[0], 0);

	start();
	cpu.r[1] = 0x12348000;
	op2(0x28, 1, 2, 0x8000);
	step();
	check("MOVEA", cpu.r[2], 0x12340000);
	op2(0x2F, 1, 2, 0x8000);
	step();
	check("MOVHI", cpu.r[2], 0x92348000);
	op2(0x29, 1, 2, 0x8000);
	step();
	check("ADDI", cpu.r[2], 0x12340000);
	check("ADDI's flags", cpu.psw, C);
	op2(0x2C, 1, 2, 0x8001);
	step();
	check("ORI", cpu.r[2], 0x12348001);
	op2(0x2D, 1, 2, 0x8001);
	step();
	check("ANDI", cpu.r[2], 0x8000);
	op2(0x2E, 1, 2, 0x8001);
	step();
	check("XORI", cpu.r[2], 0x12340001);
	check("an instruction of two halfwords", cpu.pc, 0x1018);
}

static void memory(void) {
	start();
	cpu.r[1] = 0x2002;
	st32(&machine, 0x2000, 0x89ABCDEF);
	op2(0x30, 1, 2, 0xFFFE);
	step();
	check("LD.B", cpu.r[2], 0xFFFFFFEF);
	op2(0x31, 1, 2, 1);
	step();
	check("LD.H, its address made even", cpu.r[2], 0xFFFF89AB);
	op2(0x33, 1, 2, 1);
	step();
	check("LD.W, its address made a word's", cpu.r[2], 0x89ABCDEF);
	op2(0x34, 1, 2, 0);
	step();
	check("ST.B", ld32(&machine, 0x2000), 0x89EFCDEF);
	op2(0x35, 1, 2, 0);
	step();
	check("ST.H", ld32(&machine, 0x2000), 0xCDEFCDEF);
	op2(0x37, 1, 2, 4);
	step();
	check("ST.W", ld32(&machine, 0x2004), 0x89ABCDEF);
	machine.port = 0xFFFFFFFF;
	op2(0x38, 1, 2, 0);
	step();
	check("IN.B has no sign", cpu.r[2], 0xFF);
	op2(0x39, 1, 2, 0);
	step();
	check("IN.H has no sign", cpu.r[2], 0xFFFF);
	op2(0x3D, 1, 2, 0x101);
	step();
	check("OUT.H's address", machine.portAt, 0x2102);

	start();
	cpu.r[1] = 0x2000;
	cpu.r[2] = 5;
	cpu.r[30] = 9;
	st32(&machine, 0x2000, 5);
	op2(0x3A, 1, 2, 0);
	step();
	check("CAXI when it's the same", ld32(&machine, 0x2000), 9);
	check("CAXI's flags", cpu.psw, V810_Z);
	op2(0x3A, 1, 2, 0);
	step();
	check("CAXI when it isn't", ld32(&machine, 0x2000), 9);
	check("CAXI gives what was there", cpu.r[2], 9);
}

static void branches(void) {
	// Every condition, over every combination of the flags
	for (unsigned f = 0; f < 16; f++) {
		bool const z = f & 1, s = f & 2, v = f & 4, y = f & 8;
		bool const want[8] = { v, y, z, y || z, s, true, s != v, (s != v) || z };
		for (unsigned n = 0; n < 16; n++) {
			bool const t = want[n & 7] != (n >= 8);
			start();
			cpu.psw = f;
			st16(&machine, 0x1000, 0x8000 | n << 9 | 0x1FC);
			step();
			check("Bcond", cpu.pc, t ? 0xFFC : 0x1002);
			check("Bcond's clocks", (uint32_t) cpu.clock, t ? 3 : 1);
			start();
			cpu.psw = f;
			op1(0x12, n | 16, 4);
			step();
			check("SETF", cpu.r[4], t);
		}
	}
	start();
	op2(0x2A, 0x1F, 0x1F, 0xFFFE);
	step();
	check("JR back by two", cpu.pc, 0xFFE);
	start();
	op2(0x2B, 1, 0, 0x0004);
	step();
	check("JAL", cpu.pc, 0x11004);
	check("JAL's link", cpu.r[31], 0x1004);
	start();
	cpu.r[1] = 0x3001;
	op1(6, 1, 0);
	step();
	check("JMP", cpu.pc, 0x3000);
}

static void exceptions(void) {
	start();
	cpu.psw = V810_CY | V810_AE;
	cpu.adtre = 0;
	op1(0x18, 0x13, 0);
	step();
	check("TRAP goes to", cpu.pc, 0xFFFFFFB0);
	check("TRAP's code", cpu.ecr, 0xFFF0 - 0xFFF0 + 0xFFB3);
	check("TRAP comes back to", cpu.eipc, 0x1002);
	check("TRAP keeps the PSW", cpu.eipsw, V810_CY | V810_AE);
	check("TRAP's PSW", cpu.psw, V810_CY | V810_EP | V810_ID);
	// A second one inside it
	op1(9, 0, 2);
	step();
	check("a second exception goes to", cpu.pc, 0xFFFFFFD0);
	check("its code", cpu.ecr, 0xFF80FFB3);
	check("and comes back to", cpu.fepc, 0xFFFFFFB0);
	check("its PSW", cpu.psw, V810_CY | V810_EP | V810_ID | V810_NP);
	op1(0x19, 0, 0);
	step();
	check("RETI from it", cpu.pc, 0xFFFFFFB0);
	op1(0x19, 0, 0);
	step();
	check("RETI", cpu.pc, 0x1002);
	check("RETI's PSW", cpu.psw, V810_CY | V810_AE);
	// And a third
	start();
	cpu.psw = V810_NP;
	op1(0x16, 0, 0);
	step();
	check("a third stops the chip", cpu.dead, true);
	check("and says why at 0", ld32(&machine, 0), 0xFFFFFF90);
	check("and where at 8", ld32(&machine, 8), 0x1000);
	cpu.level = 15;
	cpu.nmi = true;
	step();
	check("for good", cpu.pc, 0x1000);

	start();
	cpu.psw = 9u << 16;
	cpu.level = 8;
	op1(0, 0, 0);
	step();
	check("an interrupt below the level waits", cpu.pc, 0x1002);
	cpu.level = 9;
	step();
	check("one at it goes to", cpu.pc, 0xFFFFFE90);
	check("its code", cpu.ecr & 0xFFFF, 0xFE90);
	check("the level goes up", cpu.psw, 10u << 16 | V810_EP | V810_ID);
	check("it comes back to", cpu.eipc, 0x1002);
	start();
	op1(0x1A, 0, 0);
	step();
	step();
	step();
	check("HALT waits", cpu.pc, 0x1002);
	cpu.level = 15;
	step();
	check("until an interrupt", cpu.pc, 0xFFFFFEF0);
	check("whose level is the highest there is", cpu.psw >> 16, 15);
	check("and comes back after it", cpu.eipc, 0x1002);

	start();
	cpu.r[1] = 0xFFFFFFFF;
	op1(0x1C, 5, 1);
	step();
	check("LDSR to the PSW", cpu.psw, V810_PSW);
	op1(0x1D, 6, 2);
	cpu.psw = 0;
	step();
	check("STSR of the chip's number", cpu.r[2] >> 4, 0x810);

	// The cache: each word is fetched once
	start();
	cpu.chcw = 2;
	machine.misses = 0;
	for (unsigned turn = 0; turn < 3; turn++) {
		cpu.pc = 0x1000;
		for (unsigned i = 0; i < 8; i++) {
			op1(0, 0, 0);
			step();
		}
	}
	check("fetches with the cache on", machine.misses, 4);
	testCacheControl(&machine, &cpu, 128 << 8 | 3);
	cpu.pc = 0x1000;
	step();
	check("and after it's cleared", machine.misses, 5);
}

static bool bit(uint32_t at, unsigned n) { return ld32(&machine, at + (n >> 5) * 4) >> (n & 31) & 1; }

static void bitStrings(void) {
	static uint8_t before[256];
	for (unsigned t = 0; t < 40000; t++) {
		unsigned const op = t % 12 < 4 ? t % 12 : t % 12 + 4;
		uint32_t const mask = any() & 3;
		for (unsigned i = 0; i < 64; i++) {
			// (Long runs of the same, for the searches)
			uint32_t const v = mask == 0 ? 0 : mask == 1 ? 0xFFFFFFFF : any();
			st32(&machine, 0x2000 + 4 * i, any() % 8 ? v : any());
		}
		start();
		unsigned const length = any() % 5 ? any() % 300 : any() % 3;
		unsigned const from = any() & 31, to = any() & 31;
		cpu.psw = any() & 15;
		uint32_t const psw = cpu.psw;
		cpu.r[30] = 0x2030 | (any() & 3);
		cpu.r[29] = op < 4 ? 1000 : 0x2080 | (any() & 3);
		cpu.r[28] = length;
		cpu.r[27] = from | (any() & ~31u);
		cpu.r[26] = to | (any() & ~31u);
		memcpy(before, machine.memory + 0x2000, 256);
		op1(0x1F, op, 0);
		unsigned steps = 0;
		uint32_t const base = 0x2000;
		if (op < 4) {
			unsigned const start = 0x30 * 8 + from;
			unsigned passed = 0;
			bool found = false;
			while (passed < length && !found) {
				found = bit(base, op & 1 ? start - passed : start + passed) == (op >> 1);
				passed += !found;
			}
			unsigned const taken = passed + found;
			unsigned const end = op & 1 ? start - taken : start + taken;
			while (cpu.pc == 0x1000 && steps++ < 100) {
				step();
			}
			check("a search's flag", cpu.psw, (psw & ~1u) | !found);
			check("a search's count", cpu.r[29], 1000 + passed);
			check("a search's length left", cpu.r[28], length - taken);
			check("a search's place", (cpu.r[30] - base) * 8 + cpu.r[27], end);
		} else {
			static uint8_t after[256];
			memcpy(after, before, 256);
			for (unsigned i = 0; i < length; i++) {
				unsigned const a = 0x30 * 8 + from + i, b = 0x80 * 8 + to + i;
				bool s = before[a >> 3] >> (a & 7) & 1;
				bool const d = before[b >> 3] >> (b & 7) & 1;
				s ^= op >> 2 & 1;
				bool const v = (op & 3) == 0 ? d | s : (op & 3) == 1 ? d & s : (op & 3) == 2 ? d ^ s : s;
				after[b >> 3] = (uint8_t) ((after[b >> 3] & ~(1 << (b & 7))) | v << (b & 7));
			}
			// (The strings don't overlap here: 300 bits from 0x30 end before 0x80)
			while (cpu.pc == 0x1000 && steps++ < 100) {
				step();
			}
			check("a bit string's result", (uint32_t) memcmp(after, machine.memory + 0x2000, 256), 0);
			check("a bit string leaves the flags", cpu.psw, psw);
			check("a bit string's length left", cpu.r[28], 0);
			check("a bit string's source", (cpu.r[30] - base) * 8 + cpu.r[27], 0x30 * 8 + from + length);
			check("a bit string's destination", (cpu.r[29] - base) * 8 + cpu.r[26], 0x80 * 8 + to + length);
		}
		check("it ends", cpu.pc, 0x1002);
	}
	// A move of whole words only reads where it's from: what it's to may be a port that a read changes
	start();
	cpu.r[30] = 0x2000;
	cpu.r[29] = 0x2080;
	cpu.r[28] = 8 * 32;
	cpu.r[27] = cpu.r[26] = 0;
	op1(0x1F, 11, 0);
	machine.words = 0;
	while (cpu.pc == 0x1000 && machine.words < 100) {
		step();
	}
	check("the words a move of eight reads", machine.words, 8);
}

static uint32_t bits(float f) {
	uint32_t v;
	memcpy(&v, &f, 4);
	return v;
}

static float number(uint32_t v) {
	float f;
	memcpy(&f, &v, 4);
	return f;
}

static bool reserved(uint32_t v) { return (v >> 23 & 255) == 255 || (!(v >> 23 & 255) && (v & 0x7FFFFF)); }

static void floats(void) {
	static const uint32_t special[] = { 0, 0x80000000, 0x3F800000, 0xBF800000, 0x00800000, 0x7F7FFFFF, 0xFF7FFFFF, 0x7F800000,
		0x7FC00000, 1, 0x4F000000, 0xCF000000, 0x3F000000, 0x40200000, 0x40600000, 0x34000000 };
	static const uint8_t ops[] = { 0, 2, 3, 4, 5, 6, 7, 11 };
	for (unsigned t = 0; t < 400000; t++) {
		unsigned const op = ops[any() % 8];
		uint32_t a = any() % 6 ? any() : special[any() % 16], b = any() % 6 ? any() : special[any() % 16];
		if (any() & 1) {
			// Near each other, or near where the results are too small or large
			a = (a & 0x807FFFFF) | (100 + any() % 60) << 23;
			b = (b & 0x807FFFFF) | (100 + any() % 60) << 23;
		}
		start();
		cpu.psw = V810_CY;
		cpu.r[2] = a;
		cpu.r[1] = b;
		op2(0x3E, 1, 2, op << 10 | (any() & 1023));
		step();
		uint32_t wanted = a, flags = 0, code = 0;
		__float128 const x = number(a), y = number(b);
		if (op == 2) {
			float const f = (float) (int32_t) b;
			wanted = bits(f);
			flags = (__float128) f != (__float128) (int32_t) b ? V810_FPR : 0;
			flags |= f == 0 ? V810_Z : f < 0 ? V810_S | V810_CY : 0;
		} else if (reserved(b) || (op != 3 && op != 11 && reserved(a))) {
			flags = V810_FRO | V810_CY;
			code = 0xFF60;
		} else if (op == 0) {
			flags = x == y ? V810_Z : x < y ? V810_S | V810_CY : 0;
		} else if (op == 3 || op == 11) {
			if (y >= 2147483648.0Q || y < -2147483648.0Q) {
				flags = V810_FIV | V810_CY;
				code = 0xFF70;
			} else {
				int64_t v = (int64_t) y;
				__float128 rest = y - v;
				rest = rest < 0 ? -rest : rest;
				if (op == 3 && (rest > 0.5Q || (rest == 0.5Q && (v & 1)))) {
					v += y < 0 ? -1 : 1;
				}
				wanted = (uint32_t) v;
				flags = V810_CY | (rest != 0 ? V810_FPR : 0) | (v == 0 ? V810_Z : v < 0 ? V810_S : 0);
			}
		} else if (op == 7 && y == 0) {
			flags = V810_CY | (x == 0 ? V810_FIV : V810_FZD);
			code = x == 0 ? 0xFF70 : 0xFF68;
		} else {
			__float128 const r = op == 4 ? x + y : op == 5 ? x - y : op == 6 ? x * y : x / y;
			__float128 const size = r < 0 ? -r : r;
			float const f = (float) r;
			wanted = bits(f);
			// A sum of numbers too far apart for even 128 bits isn't exact either
			bool const lost = (op == 4 && (r - x != y || r - y != x)) || (op == 5 && (x - r != y || r + y != x));
			flags = (__float128) f != r || lost ? V810_FPR : 0;
			if ((wanted >> 23 & 255) == 255) {
				wanted = bits((float) (r * 0x1p-192Q));
				flags |= V810_FOV;
				code = 0xFF64;
			} else if (r != 0 && size < 0x1p-126Q) {
				flags |= V810_FUD;
				if (op != 7) {
					wanted &= 0x80000000;
					flags |= V810_FPR;
				}
			}
			flags |= !(wanted << 1) ? V810_Z : wanted >> 31 ? V810_S | V810_CY : 0;
		}
		char what[40];
		snprintf(what, sizeof what, "float %u of %08X, %08X", op, a, b);
		check(what, cpu.r[2], wanted);
		check(what, code ? cpu.eipsw : cpu.psw, flags);
		check(what, cpu.pc, code ? 0xFFFFFF60 : 0x1004);
		if (code) {
			check(what, cpu.ecr & 0xFFFF, code);
			check(what, cpu.eipc, 0x1000);
		}
		if (bad > 20) {
			return;
		}
	}
}

int main(void) {
	integers();
	memory();
	branches();
	exceptions();
	bitStrings();
	floats();
	printf("%u of %u wrong\n", bad, checks);
	return bad != 0;
}
