/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What arqPCE adds to the shared app (app-hooks.h has what each hook is for).

#include "app-hooks.h"
#include "rc_consoles.h"

// libretro.c's: whether a disc is loaded
bool arqPceDisc(void);
bool arqPceFx(void); // and whether it's a PC-FX's

static uint32_t cheevosConsole(const uint8_t* data, size_t size) {
	(void) data;
	(void) size;
	return arqPceFx() ? RC_CONSOLE_PCFX : arqPceDisc() ? RC_CONSOLE_PC_ENGINE_CD : RC_CONSOLE_PC_ENGINE;
}

const struct AppHooks appHooks = {
	.cheevosConsole = cheevosConsole,
	.cheevosCdreader = &appDiscReader,
};
