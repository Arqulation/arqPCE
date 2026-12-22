/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "cd/cd.h"
#include "disc.h"

// Arqulators' disc images, as the CD-ROM² unit takes them

static void imageRead(void* image, int32_t lba, uint8_t* raw) {
	discReadRaw(image, lba, raw);
}

static inline struct PceDisc imageDisc(struct Disc* image) {
	struct PceDisc d = { .image = image, .read = imageRead };
	struct Toc toc;
	discToc(image, &toc);
	d.first = toc.first_track;
	d.last = toc.last_track;
	for (unsigned i = d.first; i <= d.last && i < 100; i++) {
		d.tracks[i].lba = (int32_t) toc.tracks[i].lba;
		d.tracks[i].control = toc.tracks[i].control;
	}
	d.end = (int32_t) toc.tracks[100].lba;
	return d;
}
