/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Built with -DWHOLE it tests the variant that counts an instruction's cycles all at once, which can't be
// held to an order of cycles.
//
// ssttest <folder> [opcode]: the HuC6280 against SingleStepTests' huc6280 files (v1/00.json.bin and on),
// which hold random states for every opcode with the registers, memory and bus cycles Mesen gives for
// them. They compare emulators and aren't evidence of what the chip does: where a manual or a
// measurement says otherwise, the difference is one of those listed below, and is counted apart.

#include "cpu/huc6280.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CYCLES 520

struct Cycle {
	uint32_t address;
	uint8_t value;
	char kind; // r, w or - (nothing on the bus)
};

struct Bus {
	uint8_t ram[1 << 21];
	struct Cycle cycles[MAX_CYCLES];
	unsigned count;
	int32_t last;
};

static struct Bus bus;

static void idleTo(struct Bus* m, int32_t clock) {
	for (; m->last + 3 < clock; m->last += 3) {
		if (m->count < MAX_CYCLES) {
			m->cycles[m->count] = (struct Cycle) { 0, 0, '-' };
		}
		m->count++;
	}
}

static void note(struct Bus* m, int32_t clock, uint32_t a, uint8_t v, char kind) {
	idleTo(m, clock);
	if (m->count < MAX_CYCLES) {
		m->cycles[m->count] = (struct Cycle) { a, v, kind };
	}
	m->count++;
	m->last = clock;
}

static uint8_t busRead(struct Bus* m, struct HuC6280* c, uint32_t a) {
	note(m, c->clock, a, m->ram[a], 'r');
	return m->ram[a];
}

static void busWrite(struct Bus* m, struct HuC6280* c, uint32_t a, uint8_t v) {
	note(m, c->clock, a, v, 'w');
	m->ram[a] = v;
}

#ifdef WHOLE
#define HUC6280_WHOLE
#endif
#define HUC6280_NAME(x) test##x
#define HUC6280_BUS struct Bus
#define HUC6280_RD(m, c, b, a) busRead(m, c, (uint32_t) (b) << 13 | (a))
#define HUC6280_WR(m, c, b, a, v) busWrite(m, c, (uint32_t) (b) << 13 | (a), v)
#define HUC6280_ST(m, c, n, v) ((void) (m), (void) (n), (void) (v))
#include "cpu/huc6280.inc"

static uint32_t rd32(const uint8_t* p) {
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24;
}

struct State {
	uint8_t a, x, y, s, p, mpr[8];
	uint16_t pc;
	const uint8_t* ram;
	uint32_t count;
};

static const uint8_t* readState(const uint8_t* p, struct State* s) {
	const uint8_t* const end = p + rd32(p);
	p += 4;
	s->a = p[0], s->x = p[1], s->y = p[2], s->s = p[3], s->p = p[4];
	s->pc = (uint16_t) (p[5] | p[6] << 8);
	memcpy(s->mpr, p + 7, 8);
	s->count = rd32(p + 15);
	s->ram = p + 19;
	return end;
}

// The differences docs/OPEN.md explains. Gives what may differ: 1 the state, 2 the order of the cycles.
static unsigned known(unsigned op, const struct State* before, const struct State* after, uint8_t p, uint8_t a, uint32_t cycles) {
	// BBR and BBS: captures of the chip read the zero page first, and the files read the offset first
	if ((op & 15) == 15) {
		return 2;
	}
	// TSB and TRB: Z is the result's in the manual, and A & memory's in the files
	if ((op == 0x04 || op == 0x0C || op == 0x14 || op == 0x1C) && (p ^ after->p) == HUC6280_Z) {
		return 1;
	}
	// TMA with no register picked: it reads what the mapping bus last held, which the files don't say
	if (op == 0x43 && a == 0) {
		return 1;
	}
	// Decimal SBC of digits above 9: nothing documents it
	if ((op & 0xE3) == 0xE1 || op == 0xF2) {
		return before->p & HUC6280_D ? 4 : 0;
	}
	// Block transfers over 500 cycles: the files stop recording memory there
	if ((op == 0x73 || op == 0xC3 || op == 0xD3 || op == 0xE3 || op == 0xF3) && cycles > 500) {
		return 1;
	}
	return 0;
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "ssttest <folder> [opcode]\n");
		return 2;
	}
	unsigned const only = argc > 2 ? (unsigned) strtoul(argv[2], NULL, 16) : 256;
	unsigned long total = 0, stateBad = 0, lengthBad = 0, cycleBad = 0, kn = 0;
	for (unsigned op = 0; op < 256; op++) {
		if (only < 256 && op != only) {
			continue;
		}
		char path[4096];
		snprintf(path, sizeof path, "%s/%02x.json.bin", argv[1], op);
		FILE* const f = fopen(path, "rb");
		if (!f) {
			fprintf(stderr, "%s: can't be read\n", path);
			return 2;
		}
		fseek(f, 0, SEEK_END);
		size_t const size = (size_t) ftell(f);
		rewind(f);
		uint8_t* const data = malloc(size);
		if (fread(data, 1, size, f) != size) {
			return 2;
		}
		fclose(f);
		uint32_t const count = rd32(data);
		const uint8_t* p = data + 4;
		unsigned sb = 0, lb = 0, cb = 0;
		for (uint32_t n = 0; n < count; n++) {
			const uint8_t* const next = p + rd32(p);
			struct State before, after;
			const uint8_t* q = readState(p + 4 + 50 + 4, &before);
			q = readState(q, &after);
			uint32_t const cycles = rd32(q), recorded = rd32(q + 4);
			q += 8;
			struct HuC6280 c = { .pc = before.pc, .a = before.a, .x = before.x, .y = before.y, .s = before.s, .p = before.p,
				.cycle = 3, .masked = 4, .timerAt = HUC6280_NEVER };
			memcpy(c.mpr, before.mpr, 8);
			for (uint32_t i = 0; i < before.count; i++) {
				bus.ram[rd32(before.ram + 5 * i) & 0x1FFFFF] = before.ram[5 * i + 4];
			}
			bus.count = 0;
			bus.last = 0;
			testStep(&bus, &c);
			// CSL's last cycle is a slow one, which is one cycle too
#ifndef WHOLE
			c.clock -= op == 0x54 ? 9 : 0;
#endif
			idleTo(&bus, c.clock + 3);
			char why[256] = "";
			// ST0 to ST2 and the speed instructions change what the harness can't see
			bool bad = c.a != after.a || c.x != after.x || c.y != after.y || c.s != after.s || c.pc != after.pc ||
				((c.p ^ after.p) & ~HUC6280_B) || memcmp(c.mpr, after.mpr, 8);
			if (bad) {
				snprintf(why, sizeof why, "A %02x/%02x X %02x/%02x Y %02x/%02x S %02x/%02x P %02x/%02x PC %04x/%04x from A %02x P %02x", c.a, after.a,
					c.x, after.x, c.y, after.y, c.s, after.s, c.p, after.p, c.pc, after.pc, before.a, before.p);
			}
			for (uint32_t i = 0; i < after.count; i++) {
				uint32_t const a = rd32(after.ram + 5 * i) & 0x1FFFFF;
				if (bus.ram[a] != after.ram[5 * i + 4]) {
					if (!bad) {
						snprintf(why, sizeof why, "[%06x] %02x/%02x from P %02x", a, bus.ram[a], after.ram[5 * i + 4], before.p);
					}
					bad = true;
				}
			}
#ifdef WHOLE
			bool const length = (uint32_t) c.clock != 3 * cycles;
#else
			bool const length = bus.count != cycles;
#endif
			bool order = false;
			for (uint32_t i = 0; i < recorded && i < bus.count && i < 500 && !length; i++) {
				uint32_t const e = rd32(q + 4 * i);
				char const kind = e & 1 ? 'r' : e & 2 ? 'w' : '-';
				uint32_t const a = e >> 3 & 0x1FFFFF;
#ifdef WHOLE
				break;
#endif
				if (kind != bus.cycles[i].kind || (kind != '-' && a != bus.cycles[i].address)) {
					order = true;
				}
			}
			// Block transfers from the chip's own registers: nothing is read, and the files' emulator reads
			if (order && bus.count > 14 && bus.cycles[14].kind == '-' && cycles > 14 && (rd32(q + 4 * 14) & 1) &&
				(rd32(q + 4 * 14) >> 3 & 0x1FFFFF) - 0x1FE7FF < 0x1002 && (op & 0x0F) == 3) {
				order = bad = false;
				kn++;
			}
			unsigned const may = known(op, &before, &after, c.p, c.a, cycles);
			if (may == 4 && bad) {
				uint8_t operand = 0;
				for (unsigned i = 0; i + 1 < bus.count && i < MAX_CYCLES; i++) {
					if (bus.cycles[i].kind == 'r') {
						operand = bus.cycles[i].value;
					}
				}
				bad = (operand & 15) < 10 && operand < 0xA0 && (before.a & 15) < 10 && before.a < 0xA0;
				kn += !bad;
			}
			if ((may & 1) && bad) {
				bad = false;
				kn++;
			}
			if ((may & 2) && order) {
				order = false;
				kn++;
			}
			if ((bad || length || order) && sb + lb + cb < (only < 256 ? 12 : 1)) {
				printf("  %02x %.20s: %s%s%s\n", op, (const char*) p + 4, why, length ? " length" : "", order ? " order" : "");
				if (only < 256 && (length || order)) {
					printf("   ours %u:", bus.count);
					for (unsigned i = 0; i < bus.count && i < 24; i++) {
						printf(" %c%06x", bus.cycles[i].kind, bus.cycles[i].address);
					}
					printf("\n   its %u:", cycles);
					for (unsigned i = 0; i < recorded && i < 24; i++) {
						uint32_t const e = rd32(q + 4 * i);
						printf(" %c%06x", e & 1 ? 'r' : e & 2 ? 'w' : '-', e >> 3 & 0x1FFFFF);
					}
					printf("\n");
				}
			}
			sb += bad;
			lb += length;
			cb += order;
			p = next;
		}
		free(data);
		if (sb || lb || cb) {
			printf("%02x: of %u, %u end in another state, %u in another number of cycles, %u with another order of cycles\n", op, count,
				sb, lb, cb);
		}
		total += count;
		stateBad += sb;
		lengthBad += lb;
		cycleBad += cb;
	}
	printf("%lu tests: %lu other states, %lu other lengths, %lu other orders; %lu known differences\n", total, stateBad, lengthBad, cycleBad, kn);
	return stateBad || lengthBad || cycleBad ? 1 : 0;
}
