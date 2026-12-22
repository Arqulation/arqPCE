# Open questions

What the sources disagree on or don't say, what arqPCE does meanwhile, and what would settle it. The order
of trust is the maker's manual, then a measurement on a console. What another emulator does isn't evidence.

## The processor (HuC6280)

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **TSB and TRB, N and V.** The hardware and software manuals take them from the memory before the change. Charles MacDonald's notes take them from the result. | The manuals'. | A test on a console |
| **TSB and TRB, Z.** The manuals and MacDonald set it from the result. The 65C02 and SingleStepTests' files set it from A and memory together. | The manuals'. | A test on a console |
| **BBR and BBS, the order of their reads.** A logic analyser capture reads the zero page, then the offset. SingleStepTests' files have the offset first. | The capture's. It shows only if either is a chip's register. | More captures |
| **TMA with several registers picked.** Nothing documents it. | All of them read together (OR). | A test on a console |
| **Decimal SBC of digits above 9.** Nothing documents it. | The 6502 family's arithmetic. 782 of SingleStepTests' 640,000 tests end otherwise. | A test on a console |

## The display (HuC6270 and HuC6260)

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **A memory copy still running as the display starts.** The manual cancels it. MacDonald thinks it pauses. | Cancels it. | A test on a console |
| **How long copies take.** The captures give four dots a word for the sprite table. Nothing gives a figure for a memory copy. | Four dots for both. | John Brandwood's `dmatest`, on a console. Here it shows 1000, 2366, 1684, 2366, 3732 and 2366. |
| **What a block transfer to the display costs.** | The captures' free slots while the background is fetched, none while sprites are, any other time in the blank. | `tiatest` and `mwrtest`, on a console |
| **Reads past the display's 64 KiB.** MacDonald: they give the lower half, sometimes spoilt. | The lower half. Beetle PCE gives 0, the one lasting difference found in the programs compared. | A test on a console |
| **262 or 263 lines.** MacDonald says always 263. A bit of the HuC6260's control register (2) is said elsewhere to choose. | The bit chooses. | A timing on a console |
| **The bits' own colours.** The HuC6260 makes its colours as brightness and two colour signals, each in steps, so what a television showed isn't quite an even red, green and blue. | Even steps. | The manual's table, as a palette option |
| **Which sprites a narrow display drops.** MacDonald saw it drop the last two for every step below 32 characters. | The table is read four dots an entry until the display ends. | A test on a console |

## The sound

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **How far the pitch bend shifts.** The manual: 0, 2 and 4 bits. Paul Clifford's notes: 0, 4 and 8. | The manual's. | A recording |
| **The noise's shift register.** Not documented. | 18 bits with taps at 0 and 11, this emulator's own. | A recording of a long run of it |
| **The HuC6280 against the HuC6280A.** The first is said to click as a level changes and the second not to. | The clicks are kept, and an option picks the A. | Recordings of both |

## Not done

- The CD-ROM² and its cards, and the PC-FX: later stages (docs/PLAN.md).
- A HuCard with memory of its own beside the program (one game's), and cards with other mappings.
- The blur the HuC6260 can add between lines, and the dot it repeats when its table is touched.
