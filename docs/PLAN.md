# Plan

arqPCE is for NEC's PC Engine family: the PC Engine and TurboGrafx-16, the SuperGrafx, then the CD-ROM²
and, last, the PC-FX. This file says what it's written from, in what order, and how each step is checked.

## What it's written from

It is our own code, written from Hudson's manuals and from measurements of the console. No emulator's
code is ported. Other emulators are run beside it to find differences; they aren't evidence of how the
hardware behaves, and neither are FPGA cores, whose code isn't read.

| Source | Used for | Terms |
| --- | --- | --- |
| Hudson's manuals: HuC6280 hardware and software, HuC6280 PSG, HuC6270, HuC6260 | Everything they cover | The makers' documents, read for facts; not redistributed. |
| Logic analyser captures of a console at 42.95 MHz (srg320, March 2020), kept with the MiSTer core's documents | Bus cycles of the CPU, the VDC's memory slots, sprite DMA, dot and line lengths | Measurements, read for facts. Only the repository's `docs` folder was opened. |
| Charles MacDonald's TurboGrafx-16 and SuperGrafx hardware notes (2001-2004) | The gaps in the manuals; the HuC6202 | Asks for credit (given in the README) and not to be redistributed. |
| dshadoff's oscilloscope and test ROM readings on a Duo (MiSTer issues 204 and 248) | Where the VDC latches its scroll and control registers; the visible part of a line | Public posts, read for facts. |
| Paul Clifford's PSG notes, David Michel's and others' notes in HuC's `doc/pce` | Cross-checks | Freely given documents. |

Tests, run from outside this repository and never committed to it:

| Test | License | What it is |
| --- | --- | --- |
| SingleStepTests' huc6280 | MIT | Random states for every opcode, made with Mesen: a comparison, not evidence |
| John Brandwood's `rom-bare-*test` programs, in pce-devel/huc | Boost 1.0 | Hardware timing tests: scroll latches, DMA, VRAM access, block transfers |
| regis galland's PCEngine_TestRoms | None stated | Scroll latches, map sizes, sprites |
| Peter Lemon's PCE programs | None stated | A first picture, a first sample |
| HuC's and HuCC's example programs, and small tests by other authors | Theirs; none is kept here | Homebrew that uses most of the machine |
| Beetle PCE and Beetle SuperGrafx (Mednafen, GPL-2.0) | GPL-2.0 | Run beside arqPCE to compare pictures |

## Milestones

1 to 6 are done, as far as the README's Status table says they are checked. 7 comes next.

1. **Skeleton**: this plan, CMake, the core's files laid out like the other arq emulators', a headless
   runner. Test: it builds.
2. **The HuC6280**: instructions, mapping, speeds, block transfers, timer, interrupt registers. Written as
   one include file with its bus as macros (`src/cpu`), so that it can move to Arqulators when a second
   emulator needs it (arqCADE will). Test: SingleStepTests for registers, memory and cycles; the captures
   for the order of the bus cycles.
3. **HuCard programs**: the HuC6270, HuC6260, PSG, pads, HuCard loading. Test: the timing programs against
   the readings from a console where there are any, and against Mednafen where there aren't; the homebrew
   above starts, with picture and sound.
4. **SuperGrafx**: the second VDC, the HuC6202, 32 KiB of RAM. Test: HuC's SuperGrafx examples.
5. **States and modes**: save states, run-ahead; Exact, Balanced and Fast as Arqulators' STRUCTURE.md
   describes them. Test: a state replays the same picture and sound; the modes in lockstep.
6. **Frontend**: the options in Arqulators' order, controllers (2 and 6 buttons, multitap, mouse), the app.
7. **CD-ROM²** (later): the drive, ADPCM, backup RAM, the System Cards' RAM, the Arcade Card, on
   Arqulators' disc reader. It needs a System Card dump from its owner. Hudson's CD manuals are to hand.
8. **PC-FX** (later): the V810, the HuC6261, HuC6271, HuC6272 and HuC6273, beside two of this HuC6270. The
   V810 would go in Arqulators, whether or not the Virtual Boy ends up here.

## What's shared

From Arqulators: the libretro pieces (options, archives, link script), the app, and later the disc reader.
Its 65C02 (`cpu/m6502`) isn't used: the HuC6280 takes its cycles in another order (a zero page read is four
cycles, not three) and has 23 instructions of its own, so one file for both would be mostly switches.
The HuC6280 and its PSG are written to move there.

## Rule for sources

Code from another source is adapted, never copied as it is, and GPL code may be used.
Facts that have to be exact (opcodes, timings, chip tables) stay exact. So far nothing here is adapted from
other code: it's all written from the documents above. If that changes, the source, its licence and its
author go here and in the README.

## Design

- A clock of 21.477 MHz counts everything; a line is 1365 of them, a frame 262 or 263 lines.
- The CPU runs an instruction at a time, a bus cycle at a time. The VDC is brought up to the CPU's clock
  only when the CPU touches it, or when it has an interrupt or a line to do, so an untouched line is
  drawn in one go and still comes out the same as one drawn dot by dot.
- Room for what comes later: bus pages for the CD's RAM and registers, a second VDC as another copy of
  the same struct, sound sources mixed at one place.
- All state is in one flat struct.

## Still to decide

None of these blocks the work.

- The name arqPCE is marked as to confirm in the roadmap.
- The Virtual Boy: here, with the PC-FX's V810, or on its own.
- Whether the HuC6280 moves to Arqulators now or when arqCADE needs it.
