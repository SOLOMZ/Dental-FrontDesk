# Performance: 0.1 ms input→frame latency, minimal footprint

**Claim under test:** a front-desk TUI can respond to a keypress in ≤ 0.1 ms
(100 µs) with a minimal memory footprint — i.e., it is *possible*, not a
fantasy. **Verdict: proven**, measured with the real code path
(`make bench`), not a mock. The newest numbers come first.

## Short words, and looking up first (1 January 2027)

Qwen3.5 2B on the processor, thinking on, requests in plain words and in the short words of the trade; each job is checked in the
database afterwards. Two at a time, before and after:

| 20 requests each | right before | right now | seconds a job | tokens written a job |
|---|---|---|---|---|
| short words, used while writing this | 11 | 20 | 8.0 → 5.3 | 492 → 323 |
| short words, kept back and run once | 9 | 20 | 9.9 → 5.8 | 652 → 350 |
| plain words, 60 jobs | 59 of 60 | 60 of 60 | 5.1 → 5.0 | 352 → 292 |
| plain words, three more sets | 57 of 60 | 60 of 60 | 6.2 → 5.4 | 367 → 326 |

One job more or less in a set is chance. What still goes wrong at times: asked for a referral that the patient has already, the model
says so and adds none.

### Finding a patient (1 January 2027)

15,974 made-up patients, 200,000 visits, 300,000 entries of accounts; the best of five:

| | before | now |
|---|---|---|
| all about one patient | 97 ms | 5 ms |
| the visits of a day | 47 ms | below 0.1 ms |
| the patient whom a request names | - | 12 ms |
| a name with a slip in it | nobody | 4 ms |

The first through indexes on the patient's number (made at the next start; the version of the database stays, older programs
can still open it), the second through the index on the time that was there and not used.

A search by meaning, EmbeddingGemma 300M (Q8), against the program's own, 300 requests among 2,000 patients:

| | first hit right | a request | memory | file | start |
|---|---|---|---|---|---|
| names as they are, or turned round | 200 and 200 of 200 | 16–32 ms and 3 ms | | | |
| names with one slip | 99 and 100 of 100 | 16 ms and 0.5 ms | | | |
| in all | | | 607 MB and 0 | 334 MB and 0 | 6 s and 0 |

The first number is EmbeddingGemma's. So it was not built in.

## A quarter less time, less memory (31 December 2026)

The same functions, before and after the source was tidied up. Windows, the old and the new program in turn, `--bench 8000`:

| nav input→frame, English | before | now |
|---|---|---|
| average | 45.4 µs | 33.3–33.8 µs |
| p50 | 45.0 µs | 32.9 µs |
| p99 | 53–71 µs | 39–41 µs |

| most memory at once, KB (in RAM / committed) | before | now |
|---|---|---|
| `fd_tui`, one frame | 12,308 / 10,052 | 10,480 / 8,480 |
| `fd_tui --bench` | 12,068 / 10,172 | 10,196 / 8,604 |
| `fd_chat` | 8,912 / 7,316 | 7,144 / 6,724 |
| `fd_host` | 8,352 / 6,100 | 7,236 / 5,852 |
| `fd_voice` | 8,328 / 5,996 | 7,200 / 5,756 |

- A cell of the screen takes 12 bytes instead of 16, and what goes to the terminal passes through one buffer of 64 KB instead of
  one that could hold the largest frame.
- Windows' own libraries (sound, pictures, dialogs) are loaded when something needs them, not at the start.

**The source**: 34,796 lines became 34,020, only 2 % less; two days earlier it had already lost 12 %, and what is left does something. The
gain is in finding things: the longest file has 1,319 lines instead of 8,065, the longest function 192 instead of about 400.

**Proof that nothing else changed**: 98,704 frames of 16 recorded sessions, drawn by both programs, came out the same to the last
sign, and so did the texts of `fd_chat` and 565,658 findings of made-up X-ray results. Built and run on Windows only.

## Numbers of 25 December 2026

| nav input→frame, `make bench`                     | p50     | p99     | peak RSS |
|---------------------------------------------------|---------|---------|----------|
| Windows, MSYS2 gcc                                | 40 µs   | 49–61 µs | 9.2 MB  |
| Linux package (static, musl)                      | 32 µs   | 66 µs   | 5.1 MB   |
| Linux, native gcc and glibc                       | 26 µs   | 42 µs   | 5.7 MB   |

The screens show far more than in the first version, so a frame costs more; it stays
inside the 100 µs budget.

With Arabic (28 December 2026, Windows, two runs of each): English p50 58–59 µs, p99
75–91 µs; Arabic p50 77 µs, p99 97–99 µs, just inside the budget: every row is shaped and
turned. With other heavy work on the computer both go over it (123–144 µs).

Since 29 December 2026 characters of two columns are known to every frame. Before and after,
measured in turn, three runs each: English p50 58.7 and 60.5 µs, p99 70–84 and 75–96 µs; Arabic
p50 77.7 and 81.5 µs, p99 109–142 and 104–136 µs, so on that day over the budget with both.

### Faster frames, large clinics, smaller files (29 December 2026, evening)

Old and new version in turn on the same computer, three runs each, `--bench 20000`:

| nav input→frame | p50 before | p50 now | p99 before | p99 now  |
|-----------------|------------|---------|------------|----------|
| English         | 62 µs      | 43 µs   | 76–91 µs   | 54–68 µs |
| Arabic          | 84 µs      | 65 µs   | 104–111 µs | 80–93 µs |

- Most calls that draw text drew one sign of a frame: those skip shaping and ordering (`fd_cells`).
- A line that has not changed is compared in one go, and the two halves of the double buffer change
  places instead of being copied (`renderer_flush`).
- An Arabic message is only matched with the patterns that begin with the same letter (`fd_say`).

A made-up clinic with 30,000 patients and 300,000 visits:

| what                                           | before  | now     |
|------------------------------------------------|---------|---------|
| the visits of one day                          | 14.7 ms | 0.2 ms  |
| is this room and provider free?                | 25.5 ms | 0.03 ms |
| the morning's exceptions                       | 43 ms   | 12 ms   |
| a patient's insurance                          | 9 µs    | 4 µs    |

Both questions about time went through all the visits before that day, because a visit may have begun at any
time. An index on the length of visits now tells how long the longest one is, and so where to begin; the answer is
the same for a visit of any length. The three questions that are asked for each line of a list are compiled once.

| file                                  | before  | now     |
|---------------------------------------|---------|---------|
| `fd_unified.exe`                      | 170 MB  | 53 MB   |
| ... unpacked, on the clinic's disk    | 170 MB  | 147 MB  |
| `fd_tui.exe`                          | 10.0 MB | 2.2 MB  |
| `fd_chat.exe`, `fd_host.exe`, `fd_server.exe` | 26.6 MB | 5.4 MB |

The programs no longer carry what only a debugger needs (`make STRIP=` keeps it), and the single file is packed with
LZMS, which Windows can unpack by itself. A normal start still unpacks nothing. Of the 53 MB, 17 are
`dentlm_v1.dlm`: FrontDesk never uses it, only `dentasm.exe` started by hand does.

### At rest: small Linux boards (27 December 2026)

Linux package (static, musl), 120 x 40, nobody typing, 15 s.
"Before" is the version of 25 December.

| tab                              | processor time | wake-ups | sent to the terminal | memory (RSS) |
|----------------------------------|----------------|----------|----------------------|--------------|
| Board, before                    | 10 ms          | 59       | 556 bytes            | 4.3 MB       |
| Board                            | 0 ms           | 30       | 63 bytes             | 3.9 MB       |
| Companion, before (all the time) | 1130 ms        | 421      | 1.1 MB               | 5.6 MB       |
| Companion, a minute without keys | 50 ms          | 30       | 1 KB                 | 5.4 MB       |

(Processor time is counted in steps of 10 ms.) What does it:

- The lists are read from the database again only when it has changed, in this program or
  another one, or the minute has.
- The companion takes at most a tenth of the processor, however slow that is, and rests
  a minute after the last key.
- Speech to text is a program of its own (`fd_voice`, 55-110 KB): it starts with the first
  `Ctrl+R`, and three idle minutes later it ends and gives its memory back.

### Memory: the 2 GB limit

Peak of everything together, helper processes included, on Windows. "Huge clinic" is
30,000 patients, 300,000 visits, 200,000 ledger rows and 2,000 stock items (91 MB);
opening it takes 0.4 s, a backup of it 0.9 s.

| what                                                  | in RAM | committed |
|-------------------------------------------------------|--------|-----------|
| front desk, huge clinic, key presses                  | 10 MB  | 8 MB      |
| the same from `fd_unified.exe`                        | 16 MB  | 10 MB     |
| agent answering, huge clinic (without the model)      | 23 MB  | 23 MB     |
| LAN server, five clients                              | 13 MB  | 11 MB     |
| largest X-ray (5792 x 5792, 64 MB), CPU engine        | 105 MB | 155 MB    |
| largest X-ray, GPU engine                             | 166 MB | 404 MB    |

SQLite may use at most 256 MB, and larger pictures are refused (32 million pixels,
96 MB), so these are ceilings, not averages. A local language model needs its own
memory on top.

### Written to the disk (December 2026)

| what                                                   | before  | now     |
|--------------------------------------------------------|---------|---------|
| `fd_unified.exe`, each start: read                     | 324 MB  | 0.1 MB  |
| ... memory it needs for that                           | 168 MB  | 7 MB    |
| 20 short questions to the agent: written               | 1.15 MB | 0.93 MB |
| 40 questions with longer answers in one talk: written  | 5.5 MB  | 2.9 MB  |

- The single file unpacks only what is missing or changed (`unpacked.txt` in the folder says for
  which version the files were checked); a damaged or deleted one is put back.
- After an answer only what is new in the conversation is written, not all of it again; settings
  that did not change are not written; what belongs together goes into one transaction.
- Recordings for speech to text go to the memory disk on Linux; on Windows they are marked as
  temporary, so that the system need not write them out.
- The list of models is made without reading the head of each model file again.
- The daily backup stays a full copy, 14 of them: that is the clinic's data.

### The agent's model on this computer (29 December 2026)

The requests
of a desk session with 12 steps (patients of the day, a booking, reminder texts, stock) were
recorded and sent again with the old and the new settings, at temperature 0.

| Qwen3.5 9B, partly on the graphics card                | before | now    |
|--------------------------------------------------------|--------|--------|
| program started -> first word of the first answer      | 13.0 s | 7.8 s  |
| ... of that, reading its instructions (2,813 tokens)   | 5.3 s  | 0.2 s  |
| the same without a graphics card                       | 44.8 s | 0.2 s  |
| next question in a conversation -> first word          | 2.5 s  | 1.1 s  |
| the first 8 steps of the session, all in all           | 86.5 s | 72.1 s |
| a step that repeats much of what was there             | 9.6/s  | 23 to 30/s |
| writing a list again with one price changed            | 9.6/s  | 36/s   |
| a step with nothing to repeat                          | 10.0/s | 9.2 to 10.5/s |

(x/s = tokens a second.) Nothing to install or to set, and no other model. Three ideas, two of them from
[Strata](https://github.com/Cantileverworks/strata), done with what llama.cpp brings along:

- **It guesses ahead from the text** (`--spec-type ngram-mod`). After 12 tokens as they stood there
  before, the next 12 to 32 are guessed and checked in one go. 11 of 12 answers were the same to the
  letter; the other one differs because the card rounds differently when it computes several at once.
- **What it has made of its instructions is kept**, `model-cache` beside the database: one file of up to
  300 MB, written once for each model and version of the instructions, only if reading took more than
  1.5 s and 2.5 GB of the disk are free. It holds the instructions, the tools and the clinic's own rules
  (`agent/instructions.md`), **no conversation and no patient**. Every load uses it: at the start, after a dictation
  for which the model had to leave the memory, and after half an hour of rest. It may be deleted at any time.
- **It reads ahead.** Some models show older turns to themselves in another form than the last one, so
  the last turn had to be read again when the next question came. That now happens right after the answer.
  A question that comes in the meantime waits for it instead of reading the same a second time beside it.

Tried and left out: shorter guesses (`ngram-map-k`, 6 tokens: up to 20 % slower where they are wrong);
the context in 8 bits (9 % faster with the 9B, 24 % slower with the Gemma 12B); an integrated
graphics chip (writes 15 % faster, reads four times slower); leaving only 256 MB of the card free (half as
fast, because the driver moves the rest to main memory).

### Speech and the agent's model take turns

Qwen3.5 as the built-in model and Voxtral Mini 4B Realtime for speech, with a small
graphics card:

| what                                                  | 2B, fits beside speech | 9B, does not |
|-------------------------------------------------------|--------|--------|
| the agent's tab opened -> model loaded                | 3-4 s  | 8-9 s  |
| `Ctrl+R` -> it listens                                | 20 ms  | 20 ms  |
| `Ctrl+R` -> the agent's model is out of memory        | 0.2 s  | 0.8 s  |
| the words are there -> speech is out of memory        | stays  | 0.3 s  |
| ... -> the agent's model is loaded again              | 3.4 s, then it stays | 9.5 s |

The very first start with a graphics card takes about half a minute longer: its driver
compiles the programs for the card, once.

## How it is measured

`fd_tui --bench [N]` (default N = 20000, also `make bench`) drives the
**actual production pipeline** — `tui_feed_bytes` (the same dispatcher the
live loop uses), `tui_layout_and_draw`, the cell-diff renderer, and
`renderer_flush` (full ANSI encode + one `write()` syscall) — over a
deterministic mix of 18 synthetic key events (arrows, SS3/CSI function keys,
visit-advance store transactions, search typing, dialogs),
against an in-memory SQLite store seeded with a realistic clinic day.
Frames sink to `/dev/null` so the encode+write path is timed without
terminal noise. Latency is sampled with `CLOCK_MONOTONIC` nanoseconds.

`FD_TUI_LATENCY=1 ./fd_tui --db frontdesk.db` instruments the **live** app:
every real input event is timed from byte-dispatch to flushed frame, and
percentiles + memory are printed to stderr at exit.

## First version (Windows / MSYS2 cygwin gcc -O2, 30x100 frame)

### Bench (app pipeline, frames to /dev/null) — `make bench`

| phase                | p50     | p95     | p99     | max     |
|----------------------|---------|---------|---------|---------|
| key feed (dispatch)  | 0.1 µs  | 4.7 µs  | 5.4 µs  | 206 µs* |
| layout+draw+flush    | 11.3 µs | 29.2 µs | 30.0 µs | 67 µs   |
| input→frame (all)    | 12.5 µs | 29.3 µs | 30.1 µs | 231 µs* |
| **nav-only (arrows/typing)** | **12.5 µs** | **12.8 µs** | **20.5 µs** | 61 µs |

\* maxima include the occasional OS scheduling preemption and store-
transaction events (Enter = WAL txn + audit append); percentiles are the
responsiveness metric.

(Measured before the December 2026 redesign; the current numbers follow.)

**0.1 ms interactive budget (nav p99): PASS — p99 = 20.5 µs, headroom 4.9x.**

### Live (real pty via `script`, 30 nav keystrokes)

```
[lat] live input->frame  n=31 min=10.3us avg=121.4us p50=125.6us p95=139.7us p99=140.8us max=152.5us
[mem] peak RSS=7.79 MB | renderer=304.7 KB | TuiData=176.1 KB | arena used=0.0 KB
```

Live end-to-end adds ~110 µs over the bench: that delta is the **cygwin
pty/console write path** (terminal side, outside the app's control — the app
hands the finished frame to the OS in ~12 µs p50). Even including it, the
worst live key→pixel event is 152 µs — still sub-millisecond — and pure
navigation on a real Linux tty or Windows Terminal avoids the cygwin console
emulation cost entirely.

## After the redesign (December 2026)

| measurement                          | Linux                       |
|--------------------------------------|-----------------------------|
| nav input→frame p99 (`make bench`)   | 26.9 µs (budget 100 µs)     |
| peak RSS, all nine views + resizes   | 6.7 MB                      |
| CPU radiograph run                   | 0.9 s, 25 MB                |
| companion full screen, 140x40        | 10 % of one core            |
| companion full screen, 200x60        | 17 % of one core            |

On Linux `make test` passed with the address space capped at 1.5 GB (compiler
included; measured before `tests/guard.c`), and the interface, with a CPU radiograph run, at 256 MB.

## The same with less code (29 December 2026)

31,864 lines of code became 28,007 (12 % less; 342,000 tokens became 321,000). Measured on
Windows, the program of before and of now in turn:

| measurement                                        | before       | after        |
|----------------------------------------------------|--------------|--------------|
| nav input→frame p50 / p99, English                 | 43.8 / 73 µs | 43.5 / 73 µs |
| the same in Arabic                                 | 43.7 / 72 µs | 43.5 / 72 µs |
| 60 new patients saved, with starting the program   | 42.1 ms      | 42.6 ms      |
| screens, all memory taken                          | 10.9 MB      | 10.8 MB      |
| the agent with a model on another computer, all its programs together | 20.7 MB | 17.2 MB |

Memory: run in a Windows job that allows 64 MB for all processes together. Behaviour: 657
screens with their databases and 3,676 lists of operations on records, right and wrong ones,
came out the same to the last sign (the companion's new look left out).

**Not measured on Linux:** this code was built and run on Windows only. What only Linux or macOS
compiles was left as it was.

The built-in model keeps earlier conversations in memory (`--cache-ram`): a sixteenth of the
computer's memory, at most 512 MB. With 2 GB that is 128 MB; before it was always 512.

## Memory footprint (minimal, by construction)

| component            | size                       |
|----------------------|----------------------------|
| renderer buffers     | 134 KB (30x100 x 12 B x2 + 64 KB ANSI out) |
| TuiData cache        | 660 KB (fixed arrays, no per-frame allocation) |
| **peak process RSS** | **10.5 MB** (includes cygwin runtime + SQLite page cache) |

The ANSI out buffer has a fixed size and is written out when it is full. The front buffer is only
committed after a frame is fully written, so a failed or partial write can
never desync the renderer's model of the screen from the terminal.

For scale: a typical Electron/WebView front-desk client is 150–500 MB RSS.
This UI holds its entire 30x100 double-buffered screen, the visits, patients,
alerts and referrals it shows in **~800 KB of structured state**.

## Why the architecture hits 0.1 ms

1. **Event-driven input, not tick-polled.** A dedicated reader thread blocks
   on stdin and forwards bytes to a self-pipe; the main `poll()` wakes the
   instant a key lands (µs), and any input that dirties the UI is rendered
   and flushed **in the same loop iteration** — never waiting for the 250 ms
   tick. (The thread also removes dependence on console `poll()` quirks, a
   known cause of "input dead after window refocus".)
2. **No heap on the input path.** Fixed-size arrays; the key dispatcher
   allocates nothing.
3. **O(dirty cells) diff renderer.** A nav keystroke repaints 1–3 cells, not
   3000; the frame is one synchronized-output `write()`.
4. **Small synchronous transactions.** Visit transitions are single-row WAL
   updates with optimistic locking — tens of µs, inside the measured path.
5. **No GC, no interpreter, no compositing.** C11, ~900 lines of render code,
   24-bit SGR straight to the terminal.

## Focus / refocus behavior (the "unresponsive after refocus" fix)

- **xterm focus reporting enabled** (`?1004h`): on focus-in (`ESC [ I`) the
  app resyncs data and forces a full repaint immediately — the refocused
  screen is never stale.
- **Stale-repaint safety net:** any key arriving after a >5 s idle gap forces
  `full_redraw`, covering terminals that don't emit focus events (conhost).
- **Mouse tracking removed:** the TUI has no mouse bindings; mouse-event
  bursts were pure input noise.
- **120 s idle auto-lock is intentional** (HIPAA): after refocus past 2 min
  you see the lock screen; initials and PIN resume (any key when no PIN is set).
  That is a feature, not a hang.
- Debug switches: `FD_TUI_DEBUG=1` (reader-thread trace), `FD_TUI_NO_THREAD=1`
  (force the tick-drain fallback path), `FD_TUI_LATENCY=1` (live stats).

## Reproduce

```sh
make bench                          # synthetic pipeline proof (exit 0 = PASS)
FD_TUI_LATENCY=1 ./fd_tui --db frontdesk.db   # live per-key stats at exit
```