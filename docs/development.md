# Building, testing, packing

What to know before changing something: [architecture.md](architecture.md) and the rules in [`AGENTS.md`](../AGENTS.md).

## Building

```bash
sudo apt install gcc make curl python3   # Debian, Ubuntu
make -j8                                 # all programs, into this folder
```

**Windows**: [MSYS2](https://www.msys2.org) with `pacman -S gcc make python`, and its **MSYS** shell, not UCRT64 or
MINGW64, and not Git Bash. From elsewhere: `C:\msys64\usr\bin\bash.exe -lc "cd /c/path/to/FrontDesk && make -j8"` with
`MSYSTEM=MSYS`.

Everything is compiled with `-std=c11 -Wall -Wextra -Werror -Wpedantic -Wconversion`: a warning is an error. When the output
is long, look for ` error: `, not for "error": the option `-Werror` is in every line.

| `make ...` | does |
|---|---|
| *(nothing)* | all programs |
| `test`, `check-PART` | all tests, or one part |
| `seed` | `demo.db`, a made-up clinic to look around in: `./fd_tui --db demo.db` |
| `run-tui` | the program on `frontdesk.db` in this folder |
| `bench` | measures from key to frame; fails when 99 of 100 are not below 0.1 ms |
| `diag-smoke` | an invented X-ray through the whole way |
| `voice`, `llm` | fetch `transcribe.cpp` and `llama.cpp`, checked by their sums, for speech and the model on this computer |
| `knowledge` | the index of the dental knowledge, `knowledge/knowledge.db` |
| `bundle` | `fd_unified.exe`, one file with everything (Windows) |
| `dist` | the packages for Windows, Linux and macOS, in `dist/` |
| `clean` | removes what was built, never a database |

## Testing

```bash
make -j8 -O test                          # all, about a minute and a half
make KEEP=1 fd_test                       # keeps the objects, for one change after the other
mkdir -p build/run && ./fd_test agent     # one part
```

All parts are one program, `fd_test`, made from the same sources once more with traps at the ends of arrays and at
overflows. `tests/guard.c` gives each block of memory a locked page at its end, locks freed ones and lists what was lost.

| part | tests |
|---|---|
| `domain` | booking, states, the audit log, the morning list, stock, sign-ins, migrations |
| `chat`, `agent`, `safety` | operations; the agent and its rules; a hostile model over HTTP that tries to change something without a yes |
| `work` | the agent's files; Word, Excel, PDF, damaged ones too |
| `vault` | encryption, cut off at each single write; copies, restoring, packed copies |
| `send`, `host`, `lan` | messages and insurers against a server of our own; `fd_host`; `fd_server` |
| `clinical` | X-ray engines and what comes back from them |
| `tui`, `ascii`, `frames` | screens, keys, forms, Arabic; the companion |
| `guard` | that the guard itself finds what it should |
| `lang` | every text has its Arabic; the tables in `AGENTS.md` and these pages are right |

What the tests write goes to `build/run` and is deleted afterwards. All of it together must stay below 10 MB, and the
run fails if not. (Objects left by `make KEEP=1` count too: `rm -rf build/test/src build/test/tests build/test/*.o`.)

**The guard does not see** a read just before a block, a value that was never set, or the inside of SQLite and Mbed TLS.
AddressSanitizer on Linux does; last run on 2026-12-29.

Without a keyboard: `./fd_tui --db demo.db --smoke` draws one frame to the output (`LINES` and `COLUMNS` set its size,
`--view N` the tab).

## Adding things

**A text on the screen**: write it as `T("...")` and add its line to `src/core/fd_lang_ar.h`. `make check-lang` names those
that are missing.

**A column**: one more step at the end of `MIGRATE` in `src/storage/sqlite_store.c`. Never change an old step. If the
agent may read it, it goes into `k_schema` (`parts/agent_prompt.c`), and if it is contact data, into `CONTACT`
(`parts/store_query.c`).

**An operation on a plain table**: one entry in `k_sql` (`parts/agent_ops.c`): name, fields (`?` = may be missing),
SQL, and whether it always asks. The agent has it from then on. For a person, one entry in `ACT`
(`src/tui/parts/actions.c`) makes a form of the same fields; a new field gets a line in `FIELD` (`parts/forms.c`).

**A list**: one entry in `LISTS` (`src/tui/parts/tables.c`). The first column is not shown: a letter for what the row
is, and its number.

**A setting**: `fd_setting_get` and `fd_setting_set` with a key; a line in `SET_ROW` (`src/tui/parts/settings.c`).

**An option or a variable**: into [reference.md](reference.md) as well, or `make check-lang` fails.

**A new C file**: into `Makefile`, and a row into the table of `AGENTS.md`. A part needs only the `#include`.

Each new branch, loop or parser gets a `CHECK(...)` in the part of its area. Do not weaken a test so that it passes.

## On GitHub

[`build.yml`](../.github/workflows/build.yml) compiles and tests every push and every pull request on a clean Linux and
a clean Windows machine of GitHub. On Windows it also fetches `voice/` and `llm/`, runs `make bundle`, starts the packed
program without MSYS2, and keeps the package, which is not signed, with the run: *Actions*, the run, *Artifacts*. These
machines have no graphics card: the X-ray engine for one is compiled there, but not run.

## Packing

`make dist` compiles the Linux and macOS programs here, with [zig](https://ziglang.org):
`pip install --target DIR ziglang`, then `ZIG=DIR/ziglang/zig make dist`. The macOS ones have never run on a Mac.

`make bundle` also needs the native compilers of MSYS2, for the launcher and the X-ray engine for graphics cards:
`pacman -S mingw-w64-ucrt-x86_64-{gcc,nasm,lld}`. It puts everything behind a small launcher (`tools/fd_launcher.c`) that unpacks to
`%LOCALAPPDATA%\fd-unified` what is missing or changed, and starts `fd_tui.exe` there with the arguments it got. It
never falls back to another folder: the records of patients must not end up in two places.

`SIGN` is the command that signs programs, for whoever has a code-signing certificate. It signs our own programs, packs them and
signs `fd_unified.exe`; what others made (`llm/`, `voice/`, `curl.exe`, `msys-2.0.dll`) stays as it came. With a certificate in
the Windows store, options with `-` because MSYS2 takes `/fd` for a path:

```bash
make bundle SIGN='"/c/Program Files (x86)/Windows Kits/10/bin/VERSION/x64/signtool.exe" sign -a -fd SHA256 -tr http://timestamp.digicert.com -td SHA256'
```

A signature goes behind the bundle, at the end of the file. The launcher therefore looks up in its own header where the signature
begins; launchers up to release 1.0.1 do not, and no longer start once they are signed.

Four things that were hard to find:

- The MSYS2 runtime takes the folder two above its DLL as the root. `msys-2.0.dll` therefore has to be in `usr\bin` of the
  unpacked folder, not beside the programs.
- When the working folder is that root, SQLite cannot open a relative path. The store makes every path a full one first.
- `SetDllDirectory` takes the working folder out of the search for DLLs, also for the programs that are started, but `""` is
  not passed on to them: it has to name a folder.
- Programs are started by a path with its drive (`c:/...`). A bare name would be looked for in `PATH`.

## Other things in this folder

| | |
|---|---|
| [`dentharness/`](../dentharness/) | the X-ray engine for graphics cards, with a build of its own; [why it is separate](unified-client.md#why-a-bridge-not-one-binary) |
| [`cloudflare/`](../cloudflare/README.md) | the encrypted mailbox and `tools/mail_sync.py`, which fetches from it |
| `knowledge/` | DentBank: 563 files, 138 ICD-10 codes. Shown beside a finding with a mark: `[SOURCED]`, `[UNVERIFIED]` or `[STUB]`. No clinician has signed any of it off |

### What became of the first plan

| planned | now |
|---|---|
| no double booking, version of each record, outbox, audit log with a hash chain | done: `fd_domain.c`, `src/storage/` |
| the morning list and what to do when something goes wrong | done: `F2`, [morning-exception-queue.md](morning-exception-queue.md), [escalation-matrix.md](escalation-matrix.md) |
| encryption by SQLCipher | SQLite3 Multiple Ciphers with AES-256-GCM-SIV, the key behind an Argon2id password |
| PIN with Argon2id, NFC badge | PBKDF2-SHA-256 with 100,000 rounds, and six digits from a phone |
| a separate process for messages and insurers | in the program, one at a time, and only when a person says so: `fd_send.c` |
| other desks over the network | `fd_server`, on this computer only; elsewhere it needs a TLS proxy in front |
| seccomp, mlock, TPM | not built in |
