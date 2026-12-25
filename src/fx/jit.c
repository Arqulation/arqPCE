/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "jit-internal.h"

#if FX_JIT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- Decoding ---

static const uint8_t* source(const struct Fx* f, uint32_t pc) {
	return pc < FX_RAM ? f->s.ram + pc : pc >= 0xFFF00000 ? f->bios + (pc & (FX_BIOS - 1)) : NULL;
}

static uint32_t half(const uint8_t* p) {
	return p[0] | (uint32_t) p[1] << 8;
}

static void decode(const struct Fx* f, uint32_t pc, struct Inst* in) {
	uint8_t const* const p = source(f, pc);
	uint32_t const op = half(p);
	unsigned const code = op >> 10;
	*in = (struct Inst) { .pc = pc, .r1 = op & 31, .r2 = op >> 5 & 31, .len = code < 0x28 ? 2 : 4, .cost = 1, .kind = K_END };
	uint32_t const small = (uint32_t) ((int32_t) (op << 27) >> 27);
	if (code < 0x28) {
		static const uint8_t kinds[0x20] = {
			K_MOV, K_ADD, K_SUB, K_CMP, K_SHL, K_SHR, K_JMP, K_SAR, K_MUL, K_STEP, K_MULU, K_STEP, K_OR, K_AND, K_XOR, K_NOT,
			K_MOVI, K_ADDI, K_SETF, K_CMPI, K_SHLI, K_SHRI, K_END, K_SARI, K_END, K_END, K_END, K_END, K_END, K_STEP, K_END, K_END,
		};
		in->kind = code < 0x20 ? kinds[code] : K_BCOND;
		in->imm = code >= 0x14 ? in->r1 : small;
		in->cost = in->kind == K_JMP ? 3 : in->kind == K_MUL || in->kind == K_MULU ? 13 : 1;
		if (in->kind == K_BCOND) {
			in->cond = op >> 9 & 15;
			in->imm = pc + (uint32_t) ((int32_t) (op << 23) >> 23 & ~1);
		} else if (in->kind == K_SETF) {
			in->cond = in->r1 & 15;
		}
		return;
	}
	uint32_t const low = half(p + 2);
	in->imm = (uint32_t) (int32_t) (int16_t) low;
	switch (code) {
	case 0x28: in->kind = K_MOVEA; break;
	case 0x29: in->kind = K_ADDI16; break;
	case 0x2A:
	case 0x2B:
		in->kind = code == 0x2A ? K_JR : K_JAL;
		in->imm = pc + ((uint32_t) ((int32_t) (op << 22) >> 6) | (low & 0xFFFE));
		in->cost = 3;
		break;
	case 0x2C: in->kind = K_ORI; in->imm = low; break;
	case 0x2D: in->kind = K_ANDI; in->imm = low; break;
	case 0x2E: in->kind = K_XORI; in->imm = low; break;
	case 0x2F: in->kind = K_MOVHI; in->imm = low << 16; break;
	case 0x30: in->kind = K_LOAD; in->access = ACC_S8; break;
	case 0x31: in->kind = K_LOAD; in->access = ACC_S16; break;
	case 0x33: in->kind = K_LOAD; in->access = ACC_32; break;
	case 0x34: in->kind = K_STORE; in->access = ACC_8; break;
	case 0x35: in->kind = K_STORE; in->access = ACC_16; break;
	case 0x37: in->kind = K_STORE; in->access = ACC_32; break;
	case 0x38: in->kind = K_LOAD; in->access = ACC_IN8; break;
	case 0x39: in->kind = K_LOAD; in->access = ACC_IN16; break;
	case 0x3B: in->kind = K_LOAD; in->access = ACC_IN32; break;
	case 0x3C: in->kind = K_STORE; in->access = ACC_IN8; break;
	case 0x3D: in->kind = K_STORE; in->access = ACC_IN16; break;
	case 0x3F: in->kind = K_STORE; in->access = ACC_IN32; break;
	case 0x3A:
	case 0x3E: in->kind = K_STEP; break; // CAXI, and floating point
	default: break;
	}
}

uint32_t jitKey(const struct Fx* f, uint32_t pc, bool loaded, unsigned stored) {
	unsigned const off = f->s.cpu.chcw & 2 ? 0 : VARIANT_UNCACHED;
	uint8_t const* const p = loaded || stored ? source(f, pc) : NULL;
	if (!p) {
		return keyOf(pc, off);
	}
	unsigned const code = p[1] >> 2;
	bool const load = code == 0x30 || code == 0x31 || code == 0x33;
	bool const store = code == 0x34 || code == 0x35 || code == 0x37 || code == 0x3C || code == 0x3D || code == 0x3F;
	return keyOf(pc, off | (load && loaded ? 1 : store && stored ? stored + 1 : 0));
}

// --- Blocks ---

static struct Block** hashOf(struct Jit* j, uint32_t pc) {
	return &j->hash[(pc >> 1 ^ pc >> 13) & 0xFFF];
}

struct Link* jitNewLink(struct Jit* j, struct Block* from, uint32_t target, uint32_t* number) {
	uint32_t n = j->linkSpare;
	if (n) {
		j->linkSpare = (uint32_t) (uintptr_t) j->links[n - 1];
	} else if (j->linkCount == j->linkCap) {
		uint32_t const cap = j->linkCap ? j->linkCap * 2 : 4096;
		struct Link** const more = realloc(j->links, cap * sizeof *more);
		if (!more) {
			return NULL;
		}
		j->links = more;
		j->linkCap = cap;
	}
	struct Link* const l = &from->out[from->outs++];
	n = n ? n : ++j->linkCount;
	*l = (struct Link) { .target = target, .from = from, .number = n };
	j->links[n - 1] = l;
	*number = n;
	return l;
}

// A block's links' numbers are for others again: until then each spare one's place has the next's number
static void spareLinks(struct Jit* j, struct Block* b) {
	while (b->outs) {
		uint32_t const n = b->out[--b->outs].number;
		j->links[n - 1] = (struct Link*) (uintptr_t) j->linkSpare;
		j->linkSpare = n;
	}
}

static void freeBlock(struct Block* b) {
	free(b->out);
	free(b->bytes);
	free(b);
}

static void setLookup(struct Jit* j, uint32_t pc, void* code) {
	struct Lookup* const l = &j->lookup[lookupAt(pc)];
	if (code) {
		l->pc = pc;
		l->code = code;
	} else if (l->pc == pc) {
		l->pc = 1; // no address
		l->code = NULL;
	}
}

static void markPages(struct Jit* j, const struct Block* b) {
	for (uint32_t a = b->pc >> JIT_PAGE; a <= (b->end - 1) >> JIT_PAGE; a++) {
		j->map[a] = 1;
	}
}

static bool addPages(struct Jit* j, struct Block* b) {
	if (b->pc >= FX_RAM) {
		return true;
	}
	for (uint32_t p = b->pc >> 10; p <= (b->end - 1) >> 10; p++) {
		struct PageNode* const n = malloc(sizeof *n);
		if (!n) {
			return false;
		}
		*n = (struct PageNode) { b, j->pages[p] };
		j->pages[p] = n;
	}
	markPages(j, b);
	return true;
}

static void removeBlock(struct Jit* j, struct Block* b) {
	if (!b->valid) {
		return;
	}
	b->valid = false;
	j->live[b->stretch] -= b->size;
	j->kills++;
	if (!b->careful) {
		setLookup(j, b->key, NULL);
	}
	for (struct Link* l = b->incoming; l; l = l->next) {
		l->to = NULL;
		backendLink(l->site, l->stub);
	}
	b->incoming = NULL;
	for (unsigned n = 0; n < b->outs; n++) {
		struct Link* const l = &b->out[n];
		if (l->to) {
			struct Link** at = &l->to->incoming;
			while (*at && *at != l) {
				at = &(*at)->next;
			}
			if (*at) {
				*at = l->next;
			}
			l->to = NULL;
			backendLink(l->site, l->stub);
		}
	}
	if (b->pc < FX_RAM && !b->careful) {
		for (uint32_t p = b->pc >> 10; p <= (b->end - 1) >> 10; p++) {
			for (struct PageNode** at = &j->pages[p]; *at; at = &(*at)->next) {
				if ((*at)->block == b) {
					struct PageNode* const gone = *at;
					*at = gone->next;
					free(gone);
					break;
				}
			}
		}
		for (uint32_t a = b->pc >> JIT_PAGE; a <= (b->end - 1) >> JIT_PAGE; a++) {
			j->map[a] = 0;
		}
		for (uint32_t p = b->pc >> 10; p <= (b->end - 1) >> 10; p++) {
			for (const struct PageNode* n = j->pages[p]; n; n = n->next) {
				markPages(j, n->block);
			}
		}
	}
	if (b->twin) {
		removeBlock(j, b->twin);
	}
}

// Lays a stretch out from its start: nothing in it may be in use
static void fill(struct Jit* j, unsigned n) {
	uint8_t* const base = j->start + (size_t) n * j->stretchSize;
	j->stretch = n;
	j->hot = base;
	j->hotEnd = base + j->stretchSize / 8 * 3;
	j->cold = j->hotEnd;
	j->coldEnd = base + j->stretchSize;
}

static void takeOff(struct Block** list, const struct Block* b, bool hash) {
	while (*list && *list != b) {
		list = hash ? &(*list)->hashNext : &(*list)->stretchNext;
	}
	if (*list) {
		*list = hash ? b->hashNext : b->stretchNext;
	}
}

// All blocks with code in a stretch go, each with its careful copy or the block it's a copy of, so nothing leads there
static void evict(struct Jit* j, unsigned n) {
	while (j->in[n]) {
		struct Block* const b = j->in[n];
		struct Block* const pair[2] = { b, b->twin };
		removeBlock(j, b);
		for (unsigned i = 0; i < 2; i++) {
			struct Block* const gone = pair[i];
			if (gone) {
				takeOff(&j->in[gone->stretch], gone, false);
				if (!gone->careful) {
					takeOff(hashOf(j, gone->key), gone, true);
				}
				spareLinks(j, gone);
				freeBlock(gone);
			}
		}
	}
	j->reclaims++;
}

// Goes on in the next stretch, or, with all of them begun, in the one with the least code still in use. Not in the one
// just filled, nor where the block is that gets a careful copy.
static bool nextStretch(struct Jit* j) {
	if (j->used < j->stretches) {
		fill(j, j->used++);
		return true;
	}
	int least = -1;
	for (unsigned n = 0; n < j->stretches; n++) {
		if (n != j->stretch && !(j->pinned && n == j->pinned->stretch) && (least < 0 || j->live[n] < j->live[least])) {
			least = (int) n;
		}
	}
	if (least < 0) {
		return false;
	}
	evict(j, (unsigned) least);
	fill(j, (unsigned) least);
	return true;
}

static void flush(struct Jit* j) {
	for (unsigned n = 0; n < STRETCHES; n++) {
		for (struct Block* b = j->in[n], *next; b; b = next) {
			next = b->stretchNext;
			freeBlock(b);
		}
		j->in[n] = NULL;
		j->live[n] = 0;
	}
	memset(j->hash, 0, sizeof j->hash);
	for (unsigned p = 0; p < sizeof j->pages / sizeof *j->pages; p++) {
		for (struct PageNode* n = j->pages[p], *next; n; n = next) {
			next = n->next;
			free(n);
		}
		j->pages[p] = NULL;
	}
	memset(j->map, 0, sizeof j->map);
	for (unsigned n = 0; n < 1u << LOOKUP_BITS; n++) {
		j->lookup[n] = (struct Lookup) { .pc = 1 };
	}
	j->linkCount = j->linkSpare = 0;
	j->used = 1;
	fill(j, 0);
	j->flushes++;
}

static bool among(const uint32_t* list, uint32_t pc) {
	return list[pc >> 1 & 63] == pc;
}

static struct Block* compile(struct Jit* j, uint32_t key, bool careful) {
	struct Fx* const f = j->f;
	uint32_t const pc = pcOf(key);
	unsigned const variant = (key ^ pc) >> 28 & 7;
	bool const uncached = (key ^ pc) >> 28 & VARIANT_UNCACHED;
	// The same code as before, come back
	for (struct Block* b = *hashOf(j, key); b && !careful; b = b->hashNext) {
		if (b->key == key && !b->valid && !b->careful && !memcmp(b->bytes, source(f, pc), b->end - pc) && b->idle == among(j->idle, b->backAt) &&
			(j->trap < b->pc || j->trap >= b->end)) {
			b->valid = true;
			j->live[b->stretch] += b->size;
			if (b->twin) {
				b->twin->valid = true;
				j->live[b->twin->stretch] += b->twin->size;
			}
			b->fires = 0;
			if (!addPages(j, b)) {
				return NULL;
			}
			setLookup(j, key, b->entry);
			j->revived++;
			return b;
		}
	}
	struct Inst in[MAX_INSTS];
	unsigned count = 0, worst = 0, stored = variant > 1 ? variant - 1 : 0, links = 0;
	uint32_t at = pc, words = ~0u;
	bool loaded = variant == 1, ended = false;
	uint16_t before[MAX_INSTS]; // the most clocks before each
	while (count < MAX_INSTS) {
		uint32_t const space = at < FX_RAM ? FX_RAM - at : at >= 0xFFF00000 ? 0u - at : 0;
		if (space < 4 || at == j->trap) {
			break;
		}
		struct Inst* const i = &in[count];
		decode(f, at, i);
		if (i->kind == K_END || worst > MAX_WORST) {
			break;
		}
		if (i->kind == K_LOAD) {
			i->cost = i->access >= ACC_IN8 ? 3 : loaded ? 2 : 3;
		} else if (i->kind == K_STORE) {
			i->cost = stored >= 2 ? 2 : 1;
		}
		loaded = i->kind == K_LOAD && i->access < ACC_IN8;
		stored = i->kind == K_STORE ? stored < 2 ? stored + 1 : 2 : 0;
		i->loaded = loaded;
		i->stored = (uint8_t) stored;
		before[count++] = (uint16_t) worst;
		for (uint32_t w = at >> 2; w <= (at + i->len - 1) >> 2; w++) {
			worst += w != words && !uncached ? 3 : 0;
			words = w;
		}
		worst += i->cost + (uncached ? i->len / 2 : 0);
		at += i->len;
		links += i->kind == K_BCOND;
		if (i->kind == K_JR || i->kind == K_JAL || i->kind == K_JMP || (i->kind == K_BCOND && (i->imm <= i->pc || i->cond == 5))) {
			ended = true;
			break;
		}
	}
	if (!count) {
		return NULL;
	}
	for (unsigned n = 0; n < count; n++) {
		in[n].rest = n + 1 < count ? (uint16_t) (before[count - 1] - before[n + 1]) : 0;
	}
	struct Block* const b = calloc(1, sizeof *b);
	if (!b) {
		return NULL;
	}
	b->key = key;
	b->pc = pc;
	b->before = (variant == 1) | (variant > 1 ? variant - 1 : 0) << 8;
	b->end = at;
	b->careful = careful;
	b->uncached = uncached;
	b->backTo = 1;
	const struct Inst* const last = &in[count - 1];
	if (ended && last->kind == K_BCOND && last->imm <= last->pc) {
		b->backTo = last->imm;
		b->backAt = last->pc;
		b->idle = among(j->idle, last->pc);
	}
	b->bytes = malloc(at - pc);
	b->out = calloc(links + 2, sizeof *b->out);
	if (!b->bytes || !b->out) {
		free(b->bytes);
		free(b->out);
		free(b);
		return NULL;
	}
	memcpy(b->bytes, source(f, pc), at - pc);
	for (unsigned tries = 0; ; tries++) {
		const uint8_t* const hot = j->hot;
		const uint8_t* const cold = j->cold;
		if (j->hotEnd - hot >= HOT_ROOM && j->coldEnd - cold >= COLD_ROOM && backendCompile(j, b, in, count, before[count - 1])) {
			b->size = (uint32_t) ((j->hot - hot) + (j->cold - cold));
			break;
		}
		spareLinks(j, b);
		unsigned const reclaims = (unsigned) j->reclaims;
		bool const more = !tries && nextStretch(j);
		j->killed |= reclaims != (unsigned) j->reclaims; // a link the caller has may be gone
		if (!more) {
			freeBlock(b);
			return NULL;
		}
	}
	b->valid = true;
	b->stretch = (uint8_t) j->stretch;
	j->live[b->stretch] += b->size;
	b->stretchNext = j->in[b->stretch];
	j->in[b->stretch] = b;
	j->compiled++;
	j->ends[ended ? last->kind : K_END]++;
	if (careful) {
		j->carefuls++;
		return b;
	}
	b->hashNext = *hashOf(j, key);
	*hashOf(j, key) = b;
	if (!addPages(j, b)) {
		b->valid = false;
		return NULL;
	}
	setLookup(j, key, b->entry);
	return b;
}

static struct Block* find(struct Jit* j, uint32_t key) {
	for (struct Block* b = *hashOf(j, key); b; b = b->hashNext) {
		if (b->key == key && b->valid) {
			return b;
		}
	}
	return NULL;
}

// --- Changes to the program ---

void jitWritten(struct Fx* f, uint32_t address, unsigned size) {
	struct Jit* const j = f->jit;
	for (struct PageNode* n = j->pages[address >> 10], *next; n; n = next) {
		next = n->next;
		struct Block* const b = n->block;
		if (address < b->end && address + size > b->pc && memcmp(b->bytes, f->s.ram + b->pc, b->end - b->pc)) {
			removeBlock(j, b);
			j->killed = true;
		}
	}
}

void jitStateLoaded(struct Fx* f) {
	struct Jit* const j = f->jit;
	if (!j) {
		return;
	}
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			if (b->valid && !b->careful && b->pc < FX_RAM && memcmp(b->bytes, f->s.ram + b->pc, b->end - b->pc)) {
				removeBlock(j, b);
			}
		}
	}
	j->next = 1;
}

const uint8_t* jitMap(const struct Fx* f) {
	return f->jit ? f->jit->map : NULL;
}

// --- From compiled code ---

// After a helper: whether compiled code has to leave, and the room it goes on with
static uint64_t settle(struct Jit* j) {
	struct Fx* const f = j->f;
	int32_t const pending = j->h.info & 0xFFFF, need = (int32_t) (j->h.info >> 16);
	bool const leave = j->killed || f->limit <= f->s.cpu.clock + need || fxJitWanted(f);
	j->h.limit = f->limit;
	j->h.room = (int32_t) ((uint32_t) f->limit - (uint32_t) f->s.cpu.clock + (leave ? 0 : (uint32_t) pending));
	return (uint64_t) leave << 32;
}

uint64_t jitHelpLoad(struct Fx* f, uint32_t a, uint32_t kind) {
	struct Jit* const j = f->jit;
	j->helped[kind]++;
	f->s.cpu.clock += j->h.info & 0xFFFF;
	uint32_t const v = fxJitLoad(f, kind, a);
	return v | settle(j);
}

uint64_t jitHelpStore(struct Fx* f, uint32_t a, uint64_t kindAndValue) {
	struct Jit* const j = f->jit;
	unsigned const kind = (unsigned) (kindAndValue >> 32);
	j->helped[ACC_KINDS + kind]++;
	f->s.cpu.clock += j->h.info & 0xFFFF;
	fxJitStore(f, kind, a, (uint32_t) kindAndValue);
	return settle(j);
}

uint64_t jitHelpWritten(struct Fx* f, uint32_t a, uint32_t size) {
	struct Jit* const j = f->jit;
	f->s.cpu.clock += j->h.info & 0xFFFF;
	jitWritten(f, a, size);
	return settle(j);
}

// One instruction that isn't compiled
uint64_t jitHelpStep(struct Fx* f, uint32_t pc, uint32_t next) {
	struct Jit* const j = f->jit;
	struct V810* const c = &f->s.cpu;
	c->clock += j->h.info & 0xFFFF;
	c->pc = pc;
	c->psw = (c->psw & ~15u) | backendPsw(j->h.flags);
	c->loaded = false;
	c->stored = 0;
	fxJitStep(f);
	j->h.flags = backendFlags(c->psw);
	uint64_t const leave = settle(j);
	if (leave) {
		return leave;
	}
	return c->pc != next ? j->h.room -= j->h.info & 0xFFFF, UINT64_C(1) << 32 : 0;
}

uint64_t jitHelpAgain(struct Fx* f, uint32_t from) {
	struct Jit* const j = f->jit;
	struct V810* const c = &f->s.cpu;
	c->psw = (c->psw & ~15u) | backendPsw(j->h.flags);
	c->loaded = false;
	c->stored = 0;
	f->loop.changed |= j->h.wrote;
	j->h.wrote = 0;
	int32_t const before = c->clock;
	fxJitAgain(f, from);
	unsigned const n = from >> 1 & 63;
	if (c->clock != before) {
		j->idleRounds[n] = 0;
		j->skips++;
	} else if (j->idle[n] == from && ++j->idleRounds[n] > IDLE_GIVE_UP) {
		// It does something: compiled again, as other loops are
		j->idle[n] = 1;
		j->notIdle[n] = from;
	}
	settle(j);
	return 0;
}

// --- Running ---

// An event came while the program was at pc: if that's in a loop time after time, it may only be waiting
static void nominate(struct Jit* j, uint32_t pc) {
	for (struct PageNode* n = pc < FX_RAM ? j->pages[pc >> 10] : NULL; n; n = n->next) {
		struct Block* const b = n->block;
		if (b->backTo & 1 || pc < b->backTo || pc > b->backAt || b->backAt - b->backTo > 1024 || b->idle || among(j->notIdle, b->backAt)) {
			continue;
		}
		if (b->hitFrame != j->frame) {
			b->hitFrame = j->frame;
			b->hits = 0;
		}
		if (++b->hits >= IDLE_NOMINATE) {
			j->idle[b->backAt >> 1 & 63] = b->backAt;
			j->idleRounds[b->backAt >> 1 & 63] = 0;
			removeBlock(j, b);
			return;
		}
	}
}

void jitStepped(struct Fx* f, uint32_t from) {
	struct Jit* const j = f->jit;
	uint32_t const pc = f->s.cpu.pc;
	// Where a branch or an interrupt goes, a block may start
	j->next = pc == from + 2 || pc == from + 4 ? pc : 1;
	j->stepped++;
}

static bool over(const struct Block* b, uint32_t a) {
	return a >= b->pc && a < b->end;
}

// Compiled code doesn't look for the trap, whether it's on or not, so that address is the exact processor's
static void moveTrap(struct Jit* j, uint32_t a) {
	j->trap = a;
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			if (b->valid && !b->careful && over(b, a)) {
				removeBlock(j, b);
			}
		}
	}
}

bool jitRun(struct Fx* f) {
	struct Jit* const j = f->jit;
	struct V810* const c = &f->s.cpu;
	uint32_t const pc = c->pc;
	if (c->adtre != j->trap) {
		moveTrap(j, c->adtre);
	}
	if (c->halted || c->dead || (c->psw & V810_AE && pc == c->adtre) || (pc >= FX_RAM && pc < 0xFFF00000) || fxJitWanted(f)) {
		j->refused[c->halted ? 0 : c->psw & V810_AE ? 6 : pc >= FX_RAM && pc < 0xFFF00000 ? 7 : 2]++;
		return false;
	}
	uint32_t const key = jitKey(f, pc, c->loaded, c->stored);
	struct Lookup const* const l = &j->lookup[lookupAt(key)];
	void* code = l->pc == key ? l->code : NULL;
	if (!code) {
		struct Block* b = find(j, key);
		if (!b) {
			uint8_t* const seen = &j->seen[lookupAt(key)];
			if (j->next == pc || ++*seen < COMPILE_AFTER) {
				j->refused[j->next == pc ? 3 : 4]++;
				return false;
			}
			*seen = COMPILE_AFTER;
			b = compile(j, key, false);
			if (!b) {
				j->next = pc; // for the exact processor
				j->refused[5]++;
				return false;
			}
		}
		setLookup(j, key, b->entry);
		code = b->entry;
	}
	int32_t const clock = c->clock;
	for (;;) {
		j->killed = false;
		j->h.limit = f->limit;
		j->h.room = f->limit - c->clock;
		j->h.flags = backendFlags(c->psw);
		j->h.link = j->h.raw = 0;
		j->entries++;
		j->enter(j->map, code);
		c->clock = (int32_t) ((uint32_t) j->h.limit - (uint32_t) j->h.room);
		if (!j->h.raw) {
			c->pc = j->h.pc;
			c->psw = (c->psw & ~15u) | backendPsw(j->h.flags);
			c->loaded = j->h.after & 1;
			c->stored = (uint8_t) (j->h.after >> 8);
		}
		f->loop.changed |= j->h.wrote;
		j->h.wrote = 0;
		if (!j->h.link) {
			break;
		}
		// A way on that isn't linked yet
		struct Link* const way = j->links[j->h.link - 1];
		struct Block* to = find(j, way->target);
		j->exits[0]++;
		if (!to) {
			uint8_t* const seen = &j->seen[lookupAt(way->target)];
			if (++*seen < COMPILE_AFTER) {
				break;
			}
			*seen = COMPILE_AFTER;
			uint32_t const there = pcOf(way->target);
			to = there < FX_RAM || there >= 0xFFF00000 ? compile(j, way->target, false) : NULL;
			if (!to || j->killed) {
				break; // (and if all the code was thrown away, the link was too)
			}
		}
		if (!way->to) {
			way->to = to;
			way->next = to->incoming;
			to->incoming = way;
			backendLink(way->site, to->entry);
		}
		code = to->entry;
		if (c->clock >= f->limit) {
			break;
		}
	}
	// (From inside a block, the exact processor goes on until a branch)
	uint32_t const now = c->pc;
	j->next = now;
	if (++j->exits[1] % IDLE_SAMPLE == 0) {
		nominate(j, now);
	}
	if (j->h.raw || c->clock >= f->limit) {
		return c->clock != clock || now != pc;
	}
	// Something is due inside the block here, which has no careful copy yet
	struct Block* const b = find(j, jitKey(f, now, c->loaded, c->stored));
	if (b && !b->twin && f->limit - c->clock <= MAX_WORST * 2 && !fxJitWanted(f) && ++b->fires >= CAREFUL_AFTER) {
		j->exits[2]++;
		j->pinned = b;
		struct Block* const twin = compile(j, b->key, true);
		j->pinned = NULL;
		if (twin) {
			b->twin = twin;
			twin->twin = b;
			backendLink(b->late, twin->entry);
			return true; // to go into it
		}
	}
	j->exits[3]++;
	return c->clock != clock || now != pc;
}

bool jitInit(struct Fx* f) {
	const char* const set = getenv("ARQPCE_JIT");
	if (f->jit || (set && *set == '0')) {
		return f->jit;
	}
	struct Jit* j = NULL;
	if (posix_memalign((void**) &j, 64, sizeof *j)) {
		return false;
	}
	memset(j, 0, sizeof *j);
	j->f = f;
	j->lookup = malloc(sizeof(struct Lookup) << LOOKUP_BITS);
	j->h.f = f;
	j->h.cpu = &f->s.cpu;
	j->h.ram = f->s.ram;
	j->h.lookup = j->lookup;
	for (unsigned n = 0; n < 64; n++) {
		j->idle[n] = j->notIdle[n] = 1;
	}
	if (!j->lookup || !backendInit(j)) {
		free(j->lookup);
		free(j);
		return false;
	}
	j->stats = getenv("ARQPCE_JITSTATS") != NULL;
	f->jit = j;
	const char* const small = getenv("ARQPCE_JITSMALL"); // to see code memory run out soon
	j->stretchSize = small && *small == '1' ? SMALL_STRETCH : STRETCH;
	j->stretches = small && *small == '1' ? SMALL_STRETCHES : STRETCHES;
	flush(j);
	j->flushes = 0;
	return true;
}

void jitFree(struct Fx* f) {
	struct Jit* const j = f->jit;
	if (!j) {
		return;
	}
	if (j->stats) {
		fprintf(stderr, "jit: compiled %llu careful %llu back %llu gone %llu stretches emptied %llu; entered %llu, exact %llu, left unlinked %llu, for good %llu, for a careful copy %llu, inside %llu; rounds passed over %llu\n",
			(unsigned long long) j->compiled, (unsigned long long) j->carefuls, (unsigned long long) j->revived, (unsigned long long) j->kills,
			(unsigned long long) j->reclaims, (unsigned long long) j->entries, (unsigned long long) j->stepped, (unsigned long long) j->exits[0],
			(unsigned long long) j->exits[1], (unsigned long long) j->exits[2], (unsigned long long) j->exits[3], (unsigned long long) j->skips);
		fprintf(stderr, "jit: exact halted %llu, cache off %llu, a trap set %llu (at %X), no memory %llu, else %llu, inside a block %llu, new %llu, not compiled %llu\n",
			(unsigned long long) j->refused[0], (unsigned long long) j->refused[1], (unsigned long long) j->refused[6], j->trap,
			(unsigned long long) j->refused[7], (unsigned long long) j->refused[2], (unsigned long long) j->refused[3],
			(unsigned long long) j->refused[4], (unsigned long long) j->refused[5]);
		fprintf(stderr, "jit: helped");
		for (unsigned n = 0; n < ACC_KINDS * 2; n++) {
			fprintf(stderr, " %llu", (unsigned long long) j->helped[n]);
		}
		fprintf(stderr, "\n");
	}
	flush(j);
	backendFree(j);
	free(j->links);
	free(j->lookup);
	free(j);
	f->jit = NULL;
}

#endif
