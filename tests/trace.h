/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

#include "pce.h"

#include <stdio.h>

// frames is how many there will be
void traceFrame(unsigned n, unsigned frames);
// The drive got a command
void traceCommand(void);
// What the System Card said when it was asked for its extra memory: 0 there, 1 not, -1 never asked
int traceRefused(void);
void traceWrite(const struct Pce* p, FILE* f);
