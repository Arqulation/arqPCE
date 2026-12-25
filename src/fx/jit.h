/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "fx.h"

// The V810's recompiler, laid out as arqGBA's is: blocks that count their own clocks, a careful copy of a block that
// checks for what's due before each instruction, links between blocks, a map of the memory that code was compiled from,
// removed blocks that come back with their code, and loops that only wait passed over. What isn't compiled, and the
// stretch up to an event until a block has earned its careful copy, runs on the exact processor (cpu/v810.inc). A
// machine ends up the same with it or without.
//
// ARQPCE_JIT=0 turns it off; ARQPCE_JITSTATS=1 tells what it did; ARQPCE_JITDUMP=folder writes each block's code there.

#if (defined(__aarch64__) || defined(__x86_64__) || (defined(__ARMEL__) && defined(__linux__) && __ARM_ARCH >= 7)) && \
	!defined(_WIN32) && !defined(__APPLE__)
#define FX_JIT 1
#else
#define FX_JIT 0
#endif

enum { JIT_PAGE = 5 }; // a byte of the map stands for this many bits of address

// The kinds of access, as compiled code asks for them
enum { ACC_8, ACC_16, ACC_32, ACC_S8, ACC_S16, ACC_IN8, ACC_IN16, ACC_IN32, ACC_KINDS };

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
