/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "pcfx.h"

#include "fx/jit.h"

#include <stdlib.h>
#include <string.h>

static struct Fx* fx;

bool pcfxIs(const struct PceDisc* disc) {
	uint8_t raw[2352 + 96];
	for (int i = disc->first; i <= disc->last && i < 100; i++) {
		// Its BIOS looks for this at the start of a track of data, not always the first
		if (disc->tracks[i].control & 4 && disc->tracks[i].lba < disc->end) {
			disc->read(disc->image, disc->tracks[i].lba, raw);
			if (!memcmp(raw + 16, "PC-FX:Hu_CD-ROM", 15)) {
				return true;
			}
		}
	}
	return false;
}

bool pcfxLoad(const uint8_t* bios, size_t size, const struct PceDisc* disc) {
	pcfxUnload();
	fx = calloc(1, sizeof *fx);
	if (!fx || !fxLoad(fx, bios, size)) {
		pcfxUnload();
		return false;
	}
	fxInsert(fx, disc);
	jitInit(fx);
	return true;
}

void pcfxUnload(void) {
	if (fx) {
		jitFree(fx);
	}
	free(fx);
	fx = NULL;
}

struct Cd* pcfxDrive(void) {
	return fx ? &fx->cd : NULL;
}

void pcfxReset(void) {
	fxReset(fx);
}

void pcfxPort(unsigned port, enum PcfxPort kind, uint32_t buttons, int x, int y) {
	fx->port[port] = kind == PCFX_PAD ? FX_PAD : kind == PCFX_MOUSE ? FX_MOUSE : FX_NOTHING;
	fx->buttons[port] = buttons;
	fx->motionX[port] = x;
	fx->motionY[port] = y;
}

void pcfxSpeed(unsigned times, unsigned over) {
	fxSetSpeed(fx, times, over);
}

void pcfxEverySprite(bool on) {
	fx->everySprite = on;
}

bool pcfxPoke(uint32_t address, uint8_t value) {
	return fxPoke(fx, address, value);
}

void pcfxRun(struct PcfxFrame* frame, bool unseen) {
	fx->unseen = unseen;
	fxRunFrame(fx);
	*frame = (struct PcfxFrame) { fx->picture, fx->width, fx->height, FX_WIDTH, fx->sound, fx->soundFrames };
}

size_t pcfxStateSize(void) {
	return fxStateSize();
}

void pcfxSave(uint8_t* data) {
	fxSave(fx, data);
}

bool pcfxLoadState(const uint8_t* data, size_t size) {
	return fxLoadState(fx, data, size);
}

uint8_t* pcfxRam(size_t* size) {
	*size = sizeof fx->s.ram;
	return fx->s.ram;
}

uint8_t* pcfxSaves(size_t* internal, size_t* all) {
	*internal = FX_BACKUP;
	*all = sizeof fx->s.saves;
	return fx->s.saves;
}
