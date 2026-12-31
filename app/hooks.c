/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What arqPCE adds to the shared app (app-hooks.h has what each hook is for).

#include "app-hooks.h"
#include "rc_consoles.h"
#include "rc_hash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// libretro.c's: whether a disc is loaded
bool arqPceDisc(void);
bool arqPceFx(void); // and whether it's a PC-FX's
const char* arqPceImage(void); // the disc's image, in its archive if it's in one
uint8_t* arqPceCard(const char* path, size_t* size); // a card's file, unpacked if it's in an archive

// A card read for its achievements' hash as the core reads it: from an archive, the card in it, not the archive.
struct Card {
	uint8_t* data;
	size_t size, at;
};

static void* cardOpen(const char* path) {
	struct Card* const c = calloc(1, sizeof *c);
	if (c && !(c->data = arqPceCard(path, &c->size))) {
		free(c);
		return NULL;
	}
	return c;
}

static void cardSeek(void* file, int64_t offset, int origin) {
	struct Card* const c = file;
	int64_t const at = offset + (origin == SEEK_CUR ? (int64_t) c->at : origin == SEEK_END ? (int64_t) c->size : 0);
	c->at = at < 0 ? 0 : (uint64_t) at > c->size ? c->size : (size_t) at;
}

static int64_t cardTell(void* file) {
	return (int64_t) ((struct Card*) file)->at;
}

static size_t cardRead(void* file, void* buffer, size_t bytes) {
	struct Card* const c = file;
	size_t const n = bytes < c->size - c->at ? bytes : c->size - c->at;
	memcpy(buffer, c->data + c->at, n);
	c->at += n;
	return n;
}

static void cardClose(void* file) {
	free(((struct Card*) file)->data);
	free(file);
}

static struct rc_hash_filereader cardReader = { cardOpen, cardSeek, cardTell, cardRead, cardClose };

// A disc read for its hash from the image the core has open, so that an archive isn't unpacked a second time.
static void* discOpenTrack(const char* path, uint32_t track) {
	(void) path;
	return appDiscReader.open_track(arqPceImage(), track);
}

static struct rc_hash_cdreader discReader = { .open_track = discOpenTrack };

static uint32_t cheevosConsole(const uint8_t* data, size_t size) {
	(void) data;
	(void) size;
	rc_hash_init_custom_filereader(arqPceDisc() ? NULL : &cardReader);
	discReader.read_sector = appDiscReader.read_sector;
	discReader.close_track = appDiscReader.close_track;
	discReader.first_track_sector = appDiscReader.first_track_sector;
	return arqPceFx() ? RC_CONSOLE_PCFX : arqPceDisc() ? RC_CONSOLE_PC_ENGINE_CD : RC_CONSOLE_PC_ENGINE;
}

const struct AppHooks appHooks = {
	.cheevosConsole = cheevosConsole,
	.cheevosCdreader = &discReader,
};
