/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "fx.h"

// The V810's recompiler, Arqulators' (cpu/v810/v810jit.inc), as the PC-FX has it. A machine ends up the same with it or
// without.
//
// ARQPCE_JIT=0 turns it off, 2 has blocks of operations (v810ops.inc) instead of code; ARQPCE_JITSTATS=1 tells what it
// did; ARQPCE_JITDUMP=folder writes each block's code there.

#include "v810jit.h"

#define FX_JIT V810JIT_HERE

#if FX_JIT
bool jitInit(struct Fx* f);
void jitFree(struct Fx* f);
// Runs compiled code from where the processor is; false if the exact one has to go on instead, for an instruction at least
bool jitRun(struct Fx* f);
void jitStepped(struct Fx* f, uint32_t from); // the exact processor did one, from there
void jitWritten(struct Fx* f, uint32_t address, unsigned size); // the map had something there
void jitStateLoaded(struct Fx* f);
const uint8_t* jitMap(const struct Fx* f);

// The machine's, for compiled code (fx.c)
uint32_t fxJitLoad(struct Fx* f, unsigned kind, uint32_t a);
void fxJitStore(struct Fx* f, unsigned kind, uint32_t a, uint32_t v);
void fxJitStep(struct Fx* f);
void fxJitAgain(struct Fx* f, uint32_t from);
bool fxJitWanted(const struct Fx* f);
#else
static inline bool jitInit(struct Fx* f) { (void) f; return false; }
static inline void jitFree(struct Fx* f) { (void) f; }
static inline void jitStateLoaded(struct Fx* f) { (void) f; }
#endif
