/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "snd/msm5205.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The CD-ROM² unit: the disc drive, a SCSI device the program talks to a byte at a time; the interface
// unit's registers at $1800, with 64 KiB of memory, 64 KiB more for voice samples and the chip that plays
// them, and the 2 KiB for saves; and the memory cards add.
//
// Times count the machine's clock (the 21.48 MHz crystal's ticks), as the processor's do.

struct Pce;

// The disc in the drive. The caller reads it from its image; Arqulators' disc.h fits.
struct PceDisc {
	void* image;
	// 2352 bytes of sector lba, then 96 of its subchannels, one bit of each a byte (P in bit 7)
	void (*read)(void* image, int32_t lba, uint8_t* raw);
	uint8_t first, last;
	struct PceTrack {
		int32_t lba;
		uint8_t control; // subchannel Q's control bits: 4 for data
	} tracks[100];       // by number
	int32_t end;         // where the lead-out starts
};

// Memory beside the CD-ROM² unit's own
enum PceCdMemory {
	PCE_CD_PLAIN,  // none
	PCE_CD_SUPER,  // the Super System Card's 192 KiB
	PCE_CD_ARCADE, // and the Arcade Card's 2 MiB
};

enum CdPhase { CD_FREE, CD_COMMAND, CD_BUSY, CD_DATA_OUT, CD_DATA_IN, CD_STATUS, CD_MESSAGE, CD_MESSAGE_OUT };
enum CdMotor { CD_STOPPED, CD_STARTING, CD_READY };
enum CdAudio { CD_SILENT, CD_PAUSED, CD_PLAYING, CD_SEEKING };

#define CD_SECTOR 2048
#define CD_AHEAD 8 // sectors the drive reads ahead of what is asked for
#define CD_ADPCM 0x10000
#define CD_RAM 0x10000
#define CD_SUPER_RAM 0x30000
#define ARCADE_RAM 0x200000

struct CdState {
	int32_t now; // everything here has run up to then

	// The SCSI bus, as the drive drives it
	uint8_t phase;
	bool request, acknowledge;
	bool taken;         // the byte asked for has been acknowledged
	uint8_t bus;        // what the drive puts there
	uint8_t out;        // and the program
	bool held;          // it's ready to ask, but the last byte's ACK is still there
	int32_t requestAt;  // when the request next rises or falls
	int32_t stepAt;     // when the drive goes on by itself, and with what
	uint8_t step;

	// The command being taken, and what it came to
	uint8_t command[12];
	uint8_t length;
	uint8_t reply[12];
	uint8_t replyLength;
	uint16_t at;        // the byte of the command, the reply or the sector that's next
	uint16_t expected;  // bytes the program still has to send
	uint8_t status, sense;

	// The motor and the head
	uint8_t motor;
	int32_t motorAt;    // when the disc is up to speed
	int32_t head;       // the sector it's at
	int32_t headAt;     // when it has read that one, while it reads data
	uint8_t headRest;

	// Reading data. The drive reads on past what it was asked for until its buffer is full.
	bool reading;       // for a command
	int32_t start;      // where the head last landed
	int32_t wanted;     // the sector the program gets next
	int32_t left;       // how many it still gets
	int32_t ahead;      // the first sector not read yet
	uint8_t sector[CD_SECTOR];

	// Playing music
	uint8_t audio, playMode;
	bool playAfter;     // what a search does once it's there
	int32_t playFrom, playTo;
	bool audioWait;     // the command ends when the music does
	uint8_t part;       // which quarter of the sector plays next, and when
	int32_t partAt;
	uint8_t partRest;
	uint8_t q[12];      // subchannel Q of the sector it last played or searched for

	// The interface unit
	uint8_t mask;       // $1802
	uint8_t resetPort;
	bool subcode;       // a byte of subchannels is there to be read
	bool end, half;     // the voice sample is over, or has less than 32 KiB to go
	uint8_t sampleLow, sampleHigh;
	int32_t subcodeAt;
	uint8_t subcodeIndex; // of the 98 a sector has

	// ADPCM
	uint8_t latchLow, latchHigh;
	uint16_t readAt, writeAt;
	uint32_t remaining; // the length counter, 17 bits
	uint8_t control, rate, dma;
	int32_t dmaAt;      // when the next byte is copied
	uint8_t readBuffer, writeBuffer;
	int32_t readDone, writeDone; // when the memory has done the last access
	bool readCounts, writeCounts; // which the length counter hasn't seen yet
	bool playing;       // since the last sample
	bool second;        // the byte's second nibble comes next
	uint8_t playByte;
	struct Msm5205 voice;
	int32_t voiceAt;    // when the next nibble is
	uint16_t voiceRest;
	int32_t voiceLevel; // what it gives the mixer now

	// The fader
	uint8_t fade;       // $180F
	int32_t faded;      // how far, 0 to 65536
	int32_t fadeAt;

	uint8_t adpcm[CD_ADPCM];
	uint8_t ram[CD_RAM];
	uint8_t superRam[CD_SUPER_RAM];
};

struct ArcadeState {
	struct ArcadePort {
		uint32_t base;
		uint16_t offset, step;
		uint8_t control;
	} port[4];
	uint32_t shift;
	uint8_t shiftBy, rotateBy;
	uint32_t top; // nothing has been written from here up
};

struct Cd {
	struct CdState s;
	struct ArcadeState arcade;
	uint8_t* arcadeRam; // NULL without an Arcade Card
	enum PceCdMemory memory;
	struct PceDisc disc;
	bool noDisc;        // the tray is open
	bool duo;           // the 192 KiB are a Duo's own, not on a card
	bool american;      // the card is made for a TurboGrafx-16, whose slot has the data lines in the opposite order
	bool standard;      // the PC-FX's drive, which takes the commands of the SCSI-2 standard
	bool attention;     // the program holds the bus's ATN, which only the PC-FX's has
	bool quick;         // a drive that finds and reads data four times as fast
	int32_t cycle;      // ticks the processor's fast cycle takes, if it's a faster one than the console's (or 0)
	int musicVolume, voiceVolume; // percent
	// Told each command as the drive starts it, and again when it fails; NULL for nobody
	void (*log)(const struct CdState* s, bool failed);

	// Made from the state
	int32_t next;       // when something the program could notice happens
	int32_t rawAt;      // the sector in raw (-1 for none)
	uint8_t raw[2352 + 96];
};

void cdPowerOn(struct Pce* p);
void cdReset(struct Pce* p);
void cdRun(struct Pce* p, int32_t now);
uint8_t cdRead(struct Pce* p, int32_t now, unsigned address);
void cdWrite(struct Pce* p, int32_t now, unsigned address, uint8_t value);
// Whether its interrupt line is pulled
bool cdIrq(const struct Pce* p);
void cdRebase(struct Pce* p, int32_t by);
void cdLoaded(struct Cd* c); // (both consoles')
void cdChangeDisc(struct Cd* c, const struct PceDisc* disc); // NULL for an open tray

uint8_t arcadeData(struct Cd* c, unsigned port, bool write, uint8_t value);
uint8_t arcadeRead(struct Cd* c, unsigned address);
void arcadeWrite(struct Cd* c, unsigned address, uint8_t value);
void arcadeLoaded(struct Cd* c);

// --- Inside ---

#define CD_NEVER INT32_MAX
#define CD_US(n) ((int32_t) ((n) * 21.47727))
#define CD_MS(n) CD_US((n) * 1000)

// The next quarter of a sector of music, into the mixer: how loud, of 32768. Both consoles' come here (cd.c).
#define CD_MUSIC_LEVEL 24000
struct Mixer;
void cdPlayPart(struct Cd* c, struct Mixer* m, int32_t soundOffset, int32_t loudLeft, int32_t loudRight);

// The drive (drive.c)
void driveReset(struct Cd* c);
int32_t driveNext(const struct CdState* s);     // when its next event is
int32_t driveBurst(const struct Cd* c, uint32_t bytes); // the same where each byte is taken at once, up to that many: the last's
void driveEvent(struct Cd* c, int32_t now);     // and that event
void driveSelect(struct Cd* c, int32_t now);    // a write to $1800
void driveAcknowledge(struct Cd* c, int32_t now, bool ack);
void driveAttention(struct Cd* c, int32_t now, bool on); // the program has something to tell it
void driveTake(struct Cd* c, int32_t now);      // a whole handshake at once, as $1808 and the DMA do
void driveEject(struct Cd* c, int32_t now);
void driveLoaded(struct Cd* c);
void driveMusicEnd(struct Cd* c, int32_t now);  // the music is where it should stop
const uint8_t* driveRaw(struct Cd* c, int32_t lba);

// The subchannel Q of a sector is where the drive now is
void cdTakeQ(struct CdState* s, const uint8_t* raw);
// Music starts at sector lba
void cdPlay(struct CdState* s, int32_t now, int32_t lba);
