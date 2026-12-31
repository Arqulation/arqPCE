/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "discs.h"

#include "archive.h"
#include "image.h"
#include "options.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static retro_environment_t environ_cb;
static struct Cd* drive;      // what they go in
static struct Disc* disc;
static struct Archive* archive;
static char imagePath[4096];  // what discOpenIndex opens
static int listed;            // discs that one names
static char added[16][4096];  // and those the frontend adds
static int discs, discIndex;
static bool trayOpen;

static void say(const char* text) {
	struct retro_message message = { text, 480 };
	environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

// --- Swapping them ---

static bool setEject(bool eject) {
	trayOpen = eject;
	if (!drive) {
		return true;
	}
	if (eject) {
		cdChangeDisc(drive, NULL);
		return true;
	}
	if (disc) {
		discClose(disc);
	}
	disc = discIndex < listed ? discOpenIndex(imagePath, discIndex)
		: discIndex < discs && added[discIndex - listed][0] ? discOpen(added[discIndex - listed]) : NULL;
	if (disc) {
		struct PceDisc const d = imageDisc(disc);
		cdChangeDisc(drive, &d);
	} else {
		cdChangeDisc(drive, NULL);
	}
	return true;
}

static bool getEject(void) {
	return trayOpen;
}

static unsigned getImageIndex(void) {
	return (unsigned) discIndex;
}

static bool setImageIndex(unsigned index) {
	// One past the last is none
	if (!trayOpen || index > (unsigned) discs) {
		return false;
	}
	discIndex = (int) index;
	return true;
}

static unsigned getNumImages(void) {
	return (unsigned) discs;
}

static bool replaceImage(unsigned index, const struct retro_game_info* info) {
	if (index < (unsigned) listed || index >= (unsigned) discs) {
		return false;
	}
	snprintf(added[index - (unsigned) listed], sizeof *added, "%s", info && info->path ? info->path : "");
	return true;
}

static bool addImage(void) {
	if (discs - listed >= (int) (sizeof added / sizeof *added)) {
		return false;
	}
	added[discs++ - listed][0] = 0;
	return true;
}

void discsEnvironment(retro_environment_t cb) {
	environ_cb = cb;
	static struct retro_disk_control_callback control = {
		setEject, getEject, getImageIndex, setImageIndex, getNumImages, replaceImage, addImage,
	};
	cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &control);
}

// --- Opening one ---

static bool among(const char* path, const char* extensions) {
	const char* const dot = path ? strrchr(path, '.') : NULL;
	size_t const n = dot ? strlen(dot + 1) : 0;
	for (const char* e = extensions; n && *e; e += strcspn(e, "|"), e += *e == '|') {
		if (strcspn(e, "|") == n && !strncasecmp(e, dot + 1, n)) {
			return true;
		}
	}
	return false;
}

bool discsIs(const char* path) {
	if (!path || !archiveIs(path)) {
		return among(path, DISC_EXTENSIONS);
	}
	struct string_list* const files = file_archive_get_file_list(path, DISC_EXTENSIONS);
	bool const any = files && files->size;
	string_list_free(files);
	return any;
}

bool discsOpen(const char* path) {
	discsClose();
	snprintf(imagePath, sizeof imagePath, "%s", path);
	if (archiveIs(path)) {
		static const struct OptionChoice modes[] = {
			{ "in_place", ARCHIVE_IN_PLACE }, { "ram", ARCHIVE_RAM }, { "ram_compressed", ARCHIVE_RAM_COMPRESSED },
			{ "storage", ARCHIVE_STORAGE },
		};
		enum ArchiveMode const mode = (enum ArchiveMode) optionChoice(environ_cb, "arq_pce_archives", modes, 4, ARCHIVE_IN_PLACE);
		const char* folder = NULL;
		if (mode == ARCHIVE_STORAGE && !environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder)) {
			folder = NULL;
		}
		char text[512];
		archive = archiveOpen(path, mode, folder, text, sizeof text);
		if (!archive) {
			say(text);
			return false;
		}
		if (mode != ARCHIVE_IN_PLACE || archiveMode(archive) != mode) {
			archiveDescribe(archive, text, sizeof text);
			say(text);
		}
		snprintf(imagePath, sizeof imagePath, "%s", archiveImage(archive));
	}
	discs = listed = among(imagePath, "m3u") ? discCount(imagePath) : 1;
	discIndex = 0;
	trayOpen = false;
	disc = discOpenIndex(imagePath, 0);
	if (!disc) {
		say("arqPCE: this disc couldn't be read");
		discsClose();
		return false;
	}
	return true;
}

// For the app, which hashes the disc for its achievements: the image loaded, in the archive as it's open here
const char* arqPceImage(void);
const char* arqPceImage(void) {
	return imagePath;
}

void discsClose(void) {
	drive = NULL;
	if (disc) {
		discClose(disc);
		disc = NULL;
	}
	if (archive) {
		archiveClose(archive);
		archive = NULL;
	}
	discs = listed = discIndex = 0;
}

bool discsInsert(struct Pce* p, bool american, bool express) {
	static const struct OptionChoice cards[] = { { "plain", PCE_CD_PLAIN }, { "super", PCE_CD_SUPER }, { "arcade", PCE_CD_ARCADE } };
	struct PceDisc const d = imageDisc(disc);
	enum PceCdMemory memory = (enum PceCdMemory) optionChoice(environ_cb, "arq_pce_cd_memory", cards, 3, PCE_CD_ARCADE);
	// The Games Express card fills the slot where the others bring their memory, so what's left is a Duo's own
	memory = express && memory == PCE_CD_ARCADE ? PCE_CD_SUPER : memory;
	if (!pceAddCd(p, &d, memory)) {
		return false;
	}
	p->cd->duo = express;
	p->cd->american = american;
	drive = p->cd;
	return true;
}

struct PceDisc discsFirst(void) {
	return imageDisc(disc);
}

void discsDrive(struct Cd* c) {
	drive = c;
}

// --- The System Card ---

static const struct Card {
	const char* choice;
	bool american;
	const char* names[3];
} cards[] = {
	{ "3", false, { "syscard3.pce" } },
	{ "3u", true, { "syscard3u.pce" } },
	{ "2", false, { "syscard2.pce" } },
	{ "2u", true, { "syscard2u.pce" } },
	{ "1", false, { "syscard1.pce" } },
	{ "gexpress", false, { "gexpress.pce", "gecard.pce" } },
};
#define CARDS (sizeof cards / sizeof *cards)

// The Games Express discs say so in the first sector of their directory
static bool isExpress(void) {
	uint8_t raw[2352 + 96];
	struct PceDisc const d = imageDisc(disc);
	if (!(d.tracks[d.first].control & 4) || d.tracks[d.first].lba + 16 >= d.end) {
		return false;
	}
	d.read(d.image, d.tracks[d.first].lba + 16, raw);
	const uint8_t* const sector = raw + 16;
	return !memcmp(sector + 1, "CD001", 5) && !memcmp(sector + 40, "GAMES_EXPRESS", 13);
}

uint8_t* discsBios(size_t* size) {
	static const char* const names[] = { "pcfx.rom", "pcfxbios.bin", "pcfxv101.bin" };
	const char* dir = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) || !dir) {
		dir = ".";
	}
	for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
		char path[4096];
		snprintf(path, sizeof path, "%s/%s", dir, names[i]);
		FILE* const f = fopen(path, "rb");
		uint8_t* const data = f ? malloc(0x100001) : NULL;
		*size = data ? fread(data, 1, 0x100001, f) : 0;
		if (f) {
			fclose(f);
		}
		if (*size == 0x100000) {
			return data;
		}
		free(data);
	}
	say("arqPCE: PC-FX discs need the console's BIOS, pcfx.rom, in the system folder");
	return NULL;
}

// Whether a System Card is an American one, whatever its file is called. A 3.0 says so by which of its memory's two marks
// it looks for at $18C5: LDA $18C5, CMP #$55 or #$AA. The older ones go by the name.
static bool isAmerican(const uint8_t* card, size_t size, bool named) {
	for (size_t i = 0; i + 5 <= size; i++) {
		if (!memcmp(card + i, "\xAD\xC5\x18\xC9", 4) && (card[i + 4] == 0x55 || card[i + 4] == 0xAA)) {
			return card[i + 4] == 0x55;
		}
	}
	return named;
}

uint8_t* discsCard(size_t* size, bool* american, bool* express) {
	const char* dir = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) || !dir) {
		dir = ".";
	}
	const char* const wanted = optionValue(environ_cb, "arq_pce_system_card");
	bool const any = !wanted || !strcmp(wanted, "auto");
	bool const own = any && isExpress();
	for (unsigned k = 0; k < CARDS; k++) {
		// The last is the Games Express card: first for its own discs
		unsigned const i = own ? (k + CARDS - 1) % CARDS : k;
		if (!any && strcmp(wanted, cards[i].choice)) {
			continue;
		}
		for (unsigned n = 0; n < 3 && cards[i].names[n]; n++) {
			char path[4096];
			snprintf(path, sizeof path, "%s/%s", dir, cards[i].names[n]);
			FILE* const f = fopen(path, "rb");
			if (!f) {
				continue;
			}
			uint8_t* const data = malloc(0x100001);
			*size = data ? fread(data, 1, 0x100001, f) : 0;
			fclose(f);
			if (*size >= 0x2000 && *size <= 0x100000) {
				*american = isAmerican(data, *size, cards[i].american);
				*express = i == CARDS - 1;
				if (own && !*express) {
					say("arqPCE: this disc needs the Games Express card, gexpress.pce, in the system folder");
				}
				return data;
			}
			free(data);
		}
	}
	say(any ? "arqPCE: discs need a System Card in the system folder: syscard3.pce"
		: "arqPCE: the System Card picked in the options isn't in the system folder");
	return NULL;
}
