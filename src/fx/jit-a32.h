/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

// What the backend (jit-a64.c) asks of an AArch64 emitter, made of 32-bit ARM instructions (ARMv7-A) as Arqulators'
// x64a64.h makes it of x86-64's. Registers are the host's own numbers here. r12 is lost to constants that don't
// encode and to addresses in the recompiler's head, and lr has the program's tag between calls.

#include "../../arqulators/emit/a32/emit.h"

#include <sys/mman.h>

typedef uint32_t a64ins;

struct A64 {
	a64ins* p;
	a64ins* end;
	bool full;
	uintptr_t map; // the head's fields and the map are reached by their addresses
};

enum { WZR = 31 };
enum { A64_EQ, A64_NE, A64_HS, A64_LO, A64_MI, A64_PL, A64_VS, A64_VC, A64_HI, A64_LS, A64_GE, A64_LT, A64_GT, A64_LE };

#define A32(...) do { \
	struct Emitter a_ = { (uint8_t*) e->p, (uint8_t*) e->p, (uint8_t*) e->end }; \
	__VA_ARGS__; \
	e->full |= a_.p > a_.end; \
	e->p = e->full ? e->p : (a64ins*) (void*) a_.p; \
} while (0)

static inline void a32Dp(struct A64* e, int op, bool s, int rd, int rn, int rm) {
	A32(aDpR(&a_, C_AL, op, s, rd, rn, rm, S_LSL, 0));
}

// With any constant; other does the same with its negative or inverse, or is -1
static inline void a32DpI(struct A64* e, int op, int other, bool inverse, bool s, int rd, int rn, uint32_t v) {
	uint32_t const w = inverse ? ~v : 0u - v;
	if (immEncode(v) >= 0) {
		A32(aDpI(&a_, C_AL, op, s, rd, rn, v));
	} else if (other >= 0 && !s && immEncode(w) >= 0) {
		A32(aDpI(&a_, C_AL, other, s, rd, rn, w));
	} else {
		A32(aMovI(&a_, R12, v); aDpR(&a_, C_AL, op, s, rd, rn, R12, S_LSL, 0));
	}
}

static inline void a64_mov_w_imm(struct A64* e, int rd, uint32_t v) { A32(aMovI(&a_, rd, v)); }
static inline void a64_mov_w(struct A64* e, int rd, int rm) { A32(aMov(&a_, rd, rm)); }
static inline void a64_mvn_w(struct A64* e, int rd, int rm) { a32Dp(e, D_MVN, false, rd, 0, rm); }
static inline void a64_neg_w(struct A64* e, int rd, int rm) { A32(aDpI(&a_, C_AL, D_RSB, false, rd, rm, 0)); }
static inline void a64_add_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_ADD, false, rd, rn, rm); }
static inline void a64_adds_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_ADD, true, rd, rn, rm); }
static inline void a64_sub_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_SUB, false, rd, rn, rm); }
static inline void a64_subs_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_SUB, true, rd, rn, rm); }
static inline void a64_cmp_w(struct A64* e, int rn, int rm) { a32Dp(e, D_CMP, true, 0, rn, rm); }
// A register with itself: TST would leave carry and overflow as they were, where AArch64's clears them. So overflow is
// clear and carry set, which takeLogic knows.
static inline void a64_tst_w(struct A64* e, int rn, int rm) { (void) rm; A32(aDpI(&a_, C_AL, D_CMP, true, 0, rn, 0)); }
static inline void a64_and_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_AND, false, rd, rn, rm); }
static inline void a64_orr_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_ORR, false, rd, rn, rm); }
static inline void a64_eor_w(struct A64* e, int rd, int rn, int rm) { a32Dp(e, D_EOR, false, rd, rn, rm); }
static inline void a64_add_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_ADD, D_SUB, false, false, rd, rn, v); }
static inline void a64_sub_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_SUB, D_ADD, false, false, rd, rn, v); }
static inline void a64_adds_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_ADD, -1, false, true, rd, rn, v); }
static inline void a64_subs_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_SUB, -1, false, true, rd, rn, v); }
static inline void a64_cmp_w_imm(struct A64* e, int rn, uint32_t v) { a32DpI(e, D_CMP, -1, false, true, 0, rn, v); }
static inline void a64_and_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_AND, D_BIC, true, false, rd, rn, v); }
static inline void a64_orr_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_ORR, -1, false, false, rd, rn, v); }
static inline void a64_eor_w_imm(struct A64* e, int rd, int rn, uint32_t v) { a32DpI(e, D_EOR, -1, false, false, rd, rn, v); }

static inline void a32Shift(struct A64* e, int type, int rd, int rn, int by) {
	A32(aDpR(&a_, C_AL, D_MOV, false, rd, 0, rn, by ? type : S_LSL, by)); // (by 0, LSR and ASR would be by 32)
}

static inline void a64_lsl_w_imm(struct A64* e, int rd, int rn, int by) { a32Shift(e, S_LSL, rd, rn, by); }
static inline void a64_lsr_w_imm(struct A64* e, int rd, int rn, int by) { a32Shift(e, S_LSR, rd, rn, by); }
static inline void a64_asr_w_imm(struct A64* e, int rd, int rn, int by) { a32Shift(e, S_ASR, rd, rn, by); }

// By a register's low five bits, where ARM takes eight
static inline void a32ShiftBy(struct A64* e, int type, int rd, int rn, int rm) {
	A32(aDpI(&a_, C_AL, D_AND, false, R12, rm, 31); aDpRR(&a_, C_AL, D_MOV, false, rd, 0, rn, type, R12));
}

static inline void a64_lslv_w(struct A64* e, int rd, int rn, int rm) { a32ShiftBy(e, S_LSL, rd, rn, rm); }
static inline void a64_lsrv_w(struct A64* e, int rd, int rn, int rm) { a32ShiftBy(e, S_LSR, rd, rn, rm); }
static inline void a64_asrv_w(struct A64* e, int rd, int rn, int rm) { a32ShiftBy(e, S_ASR, rd, rn, rm); }
static inline void a64_ubfm_w(struct A64* e, int rd, int rn, int low, int high) { A32(aUbfx(&a_, rd, rn, low, high - low + 1)); }

// rd = c ? rn : rm, where rn may not be WZR and rm may
static inline void a64_csel_w(struct A64* e, int rd, int rn, int rm, int c) {
	if (rd != rn) {
		A32(aDpR(&a_, c, D_MOV, false, rd, 0, rn, S_LSL, 0));
	}
	if (rm == WZR) {
		A32(aDpI(&a_, c ^ 1, D_MOV, false, rd, 0, 0));
	} else if (rd != rm) {
		A32(aDpR(&a_, c ^ 1, D_MOV, false, rd, 0, rm, S_LSL, 0));
	}
}

static inline void a64_cset_w(struct A64* e, int rd, int c) {
	A32(aDpI(&a_, c, D_MOV, false, rd, 0, 1); aDpI(&a_, c ^ 1, D_MOV, false, rd, 0, 0));
}

static inline void a64_ldr_w(struct A64* e, int rt, int rn, uint32_t off) { A32(aLdr(&a_, rt, rn, (int32_t) off)); }
static inline void a64_str_w(struct A64* e, int rt, int rn, uint32_t off) { A32(aStr(&a_, rt, rn, (int32_t) off)); }
static inline void a64_ldr_x(struct A64* e, int rt, int rn, uint32_t off) { a64_ldr_w(e, rt, rn, off); }
static inline void a64_ldr_w_reg(struct A64* e, int rt, int rn, int rm) { A32(aMemR(&a_, true, false, rt, rn, rm, 0)); }
static inline void a64_str_w_reg(struct A64* e, int rt, int rn, int rm) { A32(aMemR(&a_, false, false, rt, rn, rm, 0)); }
static inline void a64_strb_w_reg(struct A64* e, int rt, int rn, int rm) { A32(aMemR(&a_, false, true, rt, rn, rm, 0)); }
static inline void a64_strh_w_reg(struct A64* e, int rt, int rn, int rm) { A32(aMemHR(&a_, false, H_HALF, rt, rn, rm)); }
static inline void a64_add_x_lsl(struct A64* e, int rd, int rn, int rm, int by) { A32(aDpR(&a_, C_AL, D_ADD, false, rd, rn, rm, S_LSL, by)); }

static inline a64ins* a64_bcond(struct A64* e, int c) { a64ins* const at = e->p; A32(aB(&a_, c, NULL)); return at; }
static inline a64ins* a64_b(struct A64* e) { return a64_bcond(e, C_AL); }
static inline a64ins* a64_bl(struct A64* e) { a64ins* const at = e->p; A32(aBl(&a_, NULL)); return at; }

// (These two change the flags, which AArch64's don't: nothing here has them across one)
static inline a64ins* a64_cbz_w(struct A64* e, int rn) { a64_cmp_w_imm(e, rn, 0); return a64_bcond(e, C_EQ); }
static inline a64ins* a64_cbnz_w(struct A64* e, int rn) { a64_cmp_w_imm(e, rn, 0); return a64_bcond(e, C_NE); }

static inline void a64_br(struct A64* e, int rn) { A32(aBx(&a_, rn)); }
static inline void a64_ret(struct A64* e) { A32(aBx(&a_, LR)); }

static inline void a64_patch(a64ins* site, const a64ins* to) {
	patchBranch((uint8_t*) site, to);
}

// A place for a branch to be written into later (a64_link): until then it does nothing
static inline a64ins* a64_link_site(struct A64* e) { a64ins* const at = e->p; A32(emit32(&a_, 0xE1A00000)); return at; }

static inline void a64_link(a64ins* site, const void* to) {
	uint32_t const go = cond(C_AL) | 0x0A000000 | branchField((const uint8_t*) site, to);
	memcpy(site, &go, 4);
	__builtin___clear_cache((char*) site, (char*) (site + 1));
}

static inline a64ins* a64_code_alloc(size_t size) {
	void* const p = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? NULL : p;
}
