/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What pcetrace adds to pcerun: --trace FILE says what a disc's program did last, for one that stops. It lists
// the last calls to the System Card with what they were given and gave back, the way the program went since
// the drive's last command, and the loop it's in. Nothing of the card's own program is shown.

#include "trace.h"

#include <stdlib.h>
#include <string.h>

// The System Card's services by number, as Hudson's manual names them
static const char* const names[] = {
	"CD_BOOT", "CD_RESET", "CD_BASE", "CD_READ", "CD_SEEK", "CD_EXEC", "CD_PLAY", "CD_SEARCH", "CD_PAUSE", "CD_STAT", "CD_SUBQ",
	"CD_DINFO", "CD_CONTNTS", "CD_SUBRD", "CD_PCMRD", "CD_FADE", "AD_RESET", "AD_TRANS", "AD_READ", "AD_WRITE", "AD_PLAY",
	"AD_CPLAY", "AD_STOP", "AD_STAT", "BM_FORMAT", "BM_FREE", "BM_READ", "BM_WRITE", "BM_DELETE", "BM_FILES", "EX_GETVER",
	"EX_SETVEC", "EX_GETFNT", "EX_JOYSNS", "EX_JOYREP", "EX_SCRSIZ", "EX_DOTMOD", "EX_SCRMOD", "EX_IMODE", "EX_VMODE",
	"EX_HMODE", "EX_VSYNC", "EX_RCRON", "EX_RCROFF", "EX_IRQON", "EX_IRQOFF", "EX_BGON", "EX_BGOFF", "EX_SPRON", "EX_SPROFF",
	"EX_DSPON", "EX_DSPOFF", "EX_DMAMOD", "EX_SPRDMA", "EX_SATCLR", "EX_SPRPUT", "EX_SETRCR", "EX_SETRED", "EX_SETWRT",
	"EX_SETDMA", "EX_BINBCD", "EX_BCDBIN", "EX_RND", "MA_MUL8U", "MA_MUL8S", "MA_MUL16U", "MA_DIV16S", "MA_DIV16U",
	"MA_SQRT", "MA_SIN", "MA_COS", "MA_ATNI", "PSG_BIOS", "GRP_BIOS", "EX_MEMOPEN", "PSG_DRIVE", "EX_COLORCMD",
};
enum { SERVICES = sizeof names / sizeof *names, MEMOPEN = 74 };

struct Regs {
	uint8_t a, x, y, p;
};

static struct Call {
	unsigned frame, times;
	uint16_t from;
	uint8_t what, bank, sp;
	bool back;
	struct Regs in, out;
	uint8_t given[8]; // _AX, _BX, _CX and _DX, at $20F8
} calls[128];
static unsigned callCount;
static struct Call* open;

static struct Jump {
	unsigned frame;
	uint16_t from, to;
	uint8_t bankFrom, bankTo;
	uint8_t bytes[12];
	unsigned times;
} way[600];
static unsigned wayCount, wayLost;

static struct Turn {
	uint16_t from, to;
	uint8_t bankFrom, bankTo;
} turns[64], odd[64];
static unsigned turnCount, oddCount;
static char oddWhat[96];

static struct Io {
	uint16_t at, pc;
	uint8_t value;
	bool write;
	unsigned times;
} ios[64];
static unsigned ioCount;
static unsigned* hits;
static unsigned frame, commandFrame;
static bool last;       // the last frames, whose loop is wanted
static int refused = -1; // what the card said of its memory: 0 it's there, 1 it isn't
static struct Regs opened;
static uint16_t before;
static uint8_t beforeBank;
static unsigned beforeLength = 1;

static const uint8_t lengths[256] = {
	1, 2, 1, 2, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 3, //
	3, 2, 1, 2, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 1, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 3, //
	1, 2, 1, 2, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 2, 1, 2, 2, 2, 1, 3, 1, 1, 1, 3, 3, 3, //
	1, 2, 1, 1, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 7, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 3, //
	2, 2, 1, 3, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 4, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 3, //
	2, 2, 2, 3, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 4, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 3, //
	2, 2, 1, 7, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 7, 1, 2, 2, 2, 1, 3, 1, 1, 1, 3, 3, 3, //
	2, 2, 1, 7, 2, 2, 2, 2, 1, 2, 1, 1, 3, 3, 3, 3, 2, 2, 2, 7, 1, 2, 2, 2, 1, 3, 1, 1, 1, 3, 3, 3, //
};

static uint8_t bankAt(const struct Pce* p, uint16_t a) {
	return p->s.cpu.mpr[a >> 13];
}

static int byteAt(const struct Pce* p, uint16_t a) {
	const uint8_t* const page = p->read[bankAt(p, a)];
	return page ? page[a & 0x1FFF] : -1;
}

static struct Regs regs(const struct Pce* p) {
	return (struct Regs) { p->s.cpu.a, p->s.cpu.x, p->s.cpu.y, p->s.cpu.p };
}

static void strange(const char* what) {
	if (!oddCount) {
		snprintf(oddWhat, sizeof oddWhat, "frame %u: %s", frame, what);
		memcpy(odd, turns, sizeof odd);
		oddCount = turnCount;
	}
}

static void called(const struct Pce* p, uint16_t pc) {
	const struct HuC6280* const c = &p->s.cpu;
	struct Call n = { .frame = frame, .times = 1, .from = before, .bank = beforeBank, .what = (uint8_t) ((pc - 0xE000) / 3),
		.sp = c->s, .in = regs(p) };
	memcpy(n.given, p->s.ram + 0xF8, sizeof n.given);
	struct Call* const l = callCount ? &calls[(callCount - 1) % 128] : NULL;
	if (l && l->what == n.what && l->from == n.from && !memcmp(l->given, n.given, sizeof n.given)) {
		l->times++;
		l->sp = n.sp;
		open = l;
	} else {
		open = &calls[callCount++ % 128];
		*open = n;
	}
}

static void went(const struct Pce* p, uint16_t to, uint8_t bank) {
	turns[turnCount++ % 64] = (struct Turn) { before, to, beforeBank, bank };
	if (bank < 0x68) {
		return; // the card's own way isn't listed
	}
	for (unsigned i = wayCount; i-- > 0;) {
		if (way[i].to == to && way[i].bankTo == bank) {
			way[i].times++;
			return;
		}
	}
	if (wayCount == sizeof way / sizeof *way) {
		wayLost++;
		return;
	}
	struct Jump* const j = &way[wayCount++];
	*j = (struct Jump) { .frame = frame, .from = before, .to = to, .bankFrom = beforeBank, .bankTo = bank, .times = 1 };
	for (unsigned i = 0; i < sizeof j->bytes; i++) {
		int const b = byteAt(p, (uint16_t) (to + i));
		j->bytes[i] = b < 0 ? 0xFF : (uint8_t) b;
	}
}

// Called by the core before each instruction
void pceTrace(struct Pce* p) {
	const struct HuC6280* const c = &p->s.cpu;
	uint16_t const pc = c->pc;
	uint8_t const bank = bankAt(p, pc);
	bool const turned = pc != (uint16_t) (before + beforeLength) || bank != beforeBank;
	if (turned) {
		went(p, pc, bank);
		if (!bank && pc >= 0xE000 && pc < 0xE000 + 3 * SERVICES && (pc - 0xE000) % 3 == 0 && beforeBank) {
			called(p, pc);
		} else if (open && bank && c->s == (uint8_t) (open->sp + 2)) {
			open->out = regs(p);
			open->back = true;
			if (open->what == MEMOPEN) {
				refused = c->p & 1;
				opened = open->out;
			}
			open = NULL;
		}
	}
	int const op = byteAt(p, pc);
	if (op < 0) {
		strange("the processor runs where there's no memory");
	} else if (op == 0 && bank) {
		strange("BRK");
	}
	if (last && hits) {
		hits[(size_t) bank << 13 | (pc & 0x1FFF)]++;
	}
	before = pc;
	beforeBank = bank;
	beforeLength = op < 0 ? 1 : lengths[op];
}

void traceIo(const struct Pce* p, uint32_t address, uint8_t value, bool write) {
	if (!last || address < 0x1FE000) {
		return;
	}
	uint16_t const at = address & 0x1FFF;
	for (unsigned i = 0; i < ioCount; i++) {
		if (ios[i].at == at && ios[i].write == write && ios[i].value == value && ios[i].pc == before) {
			ios[i].times++;
			return;
		}
	}
	if (ioCount < sizeof ios / sizeof *ios) {
		ios[ioCount++] = (struct Io) { at, before, value, write, 1 };
	}
}

void traceCommand(void) {
	wayCount = wayLost = 0;
	commandFrame = frame;
}

void traceFrame(unsigned n, unsigned frames) {
	frame = n;
	if (!last && n + 4 >= frames) {
		last = true;
		hits = calloc(0x200000, sizeof *hits);
	}
}

int traceRefused(void) {
	return refused;
}

static void writeTurns(FILE* f, const struct Turn* t, unsigned count) {
	unsigned const n = count < 64 ? count : 64;
	for (unsigned i = 0; i < n; i++) {
		const struct Turn* const e = &t[(count - n + i) % 64];
		fprintf(f, "%s%02X:%04X>%02X:%04X", i % 6 ? "  " : i ? "\n  " : "  ", e->bankFrom, e->from, e->bankTo, e->to);
	}
	fputc('\n', f);
}

void traceWrite(const struct Pce* p, FILE* f) {
	const struct HuC6280* const c = &p->s.cpu;
	fprintf(f, "card's memory check: %s", refused < 0 ? "never asked for\n" : refused ? "REFUSED" : "there");
	if (refused >= 0) {
		fprintf(f, ", A=%02X X=%02X\n", opened.a, opened.x);
	}
	fprintf(f, "at the end: pc %02X:%04X A=%02X X=%02X Y=%02X P=%02X S=%02X mpr", bankAt(p, c->pc), c->pc, c->a, c->x, c->y, c->p, c->s);
	for (unsigned i = 0; i < 8; i++) {
		fprintf(f, " %02X", c->mpr[i]);
	}
	fprintf(f, "\nstack");
	for (unsigned i = c->s + 1; i < 256 && i < c->s + 25u; i++) {
		fprintf(f, " %02X", p->s.ram[0x100 + i]);
	}
	fprintf(f, "\ninterrupts: hooks $2200");
	for (unsigned i = 0; i < 12; i++) {
		fprintf(f, " %02X", p->s.ram[0x200 + i]);
	}
	fprintf(f, ", which $%02X, masks $%02X\n", p->s.ram[0xF5], c->disable);
	const struct Vdc* const v = &p->s.vdc[0];
	fprintf(f, "display:");
	for (unsigned i = 0; i < 20; i++) {
		fprintf(f, " %04X", v->reg[i]);
	}
	if (p->cd) {
		const struct CdState* const s = &p->cd->s;
		fprintf(f, "\ndrive: phase %u, request %d, reading %d, left %d, music %u; mask %02X; voice: control %02X, left %u, end %d, half %d, playing %d, dma %u\n",
			s->phase, s->request, s->reading, s->left, s->audio, s->mask, s->control, s->remaining, s->end, s->half, s->playing, s->dma);
	}
	fprintf(f, "\ncalls to the card, the last %u of %u\n", callCount < 128 ? callCount : 128, callCount);
	for (unsigned i = callCount > 128 ? callCount - 128 : 0; i < callCount; i++) {
		const struct Call* const k = &calls[i % 128];
		fprintf(f, "%6u %02X:%04X %-11s A=%02X X=%02X Y=%02X AX=%02X%02X BX=%02X%02X CX=%02X%02X DX=%02X%02X", k->frame, k->bank, k->from,
			names[k->what], k->in.a, k->in.x, k->in.y, k->given[1], k->given[0], k->given[3], k->given[2], k->given[5], k->given[4],
			k->given[7], k->given[6]);
		if (k->back) {
			fprintf(f, " -> A=%02X X=%02X Y=%02X C=%d", k->out.a, k->out.x, k->out.y, k->out.p & 1);
		} else {
			fprintf(f, " -> not back");
		}
		fprintf(f, k->times > 1 ? " (%u times)\n" : "\n", k->times);
	}
	if (oddCount) {
		fprintf(f, "\nfirst odd thing: %s, after\n", oddWhat);
		writeTurns(f, odd, oddCount);
	}
	fprintf(f, "\nthe way since the drive's last command (frame %u): where each new stretch starts, and its first bytes\n", commandFrame);
	for (unsigned i = 0; i < wayCount; i++) {
		const struct Jump* const j = &way[i];
		fprintf(f, "%6u %02X:%04X>%02X:%04X ", j->frame, j->bankFrom, j->from, j->bankTo, j->to);
		for (unsigned b = 0; b < sizeof j->bytes; b++) {
			fprintf(f, " %02X", j->bytes[b]);
		}
		fprintf(f, "  x%u\n", j->times);
	}
	if (wayLost) {
		fprintf(f, "       and %u more\n", wayLost);
	}
	fprintf(f, "\nthe last turns\n");
	writeTurns(f, turns, turnCount);
	fprintf(f, "\nwhere the last frames went\n");
	for (unsigned n = 0; n < 24 && hits; n++) {
		size_t top = 0;
		for (size_t i = 1; i < 0x200000; i++) {
			top = hits[i] > hits[top] ? i : top;
		}
		if (!hits[top]) {
			break;
		}
		fprintf(f, "%s%02X:%04X x%u", n % 6 ? "  " : n ? "\n  " : "  ", (unsigned) (top >> 13), (unsigned) (top & 0x1FFF), hits[top]);
		hits[top] = 0;
	}
	fprintf(f, "\n\nwhat they read (r) and wrote (w) of the chips\n");
	for (unsigned i = 0; i < ioCount; i++) {
		fprintf(f, "%s%c %04X=%02X at %04X x%u", i % 5 ? "  " : i ? "\n  " : "  ", ios[i].write ? 'w' : 'r', ios[i].at, ios[i].value, ios[i].pc,
			ios[i].times);
	}
	fputc('\n', f);
	free(hits);
	hits = NULL;
}
