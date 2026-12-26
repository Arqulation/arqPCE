/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "jit.h"

#if FX_JIT

// The RAM is at 0, and the BIOS in the last megabyte. Nothing between has programs.
static inline const uint8_t* fxSource(const struct Fx* f, uint32_t a) {
	return a < FX_RAM ? f->s.ram + a : a >= 0xFFF00000 ? f->bios + (a & (FX_BIOS - 1)) : NULL;
}

static inline uint32_t fxSpace(uint32_t a) {
	return a < FX_RAM ? FX_RAM - a : a >= 0xFFF00000 ? 0u - a : 0;
}

#define V810JIT_NAME(x) jit##x
#define V810JIT_BUS struct Fx
#define V810JIT_ENV "ARQPCE_JIT"
#define V810JIT_CPU(f) (&(f)->s.cpu)
#define V810JIT_SLOT(f) ((f)->jit)
#define V810JIT_LIMIT(f) ((f)->limit)
#define V810JIT_RAM(f) ((f)->s.ram)
#define V810JIT_RAM_AT 0
#define V810JIT_RAM_SIZE FX_RAM
#define V810JIT_SOURCE(f, a) fxSource(f, a)
#define V810JIT_SPACE(f, a) fxSpace(a)
#define V810JIT_PC_OF(k) (((k) & 0x0FF00000) == 0x0FF00000 ? (k) | 0xF0000000 : (k) & 0x0FFFFFFF) // (the RAM is two megabytes)
#define V810JIT_MISS(f, a) FX_MISS
#define V810JIT_LOAD(f, kind, a) fxJitLoad(f, kind, a)
#define V810JIT_STORE(f, kind, a, v) fxJitStore(f, kind, a, v)
#define V810JIT_STEP(f) fxJitStep(f)
#define V810JIT_WANTED(f) fxJitWanted(f)
#define V810JIT_AGAIN(f, from) fxJitAgain(f, from)
#define V810JIT_WROTE(f, w) ((f)->loop.changed |= (w))
#include "v810jit.inc"

#endif
