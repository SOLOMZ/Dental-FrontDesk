# How FrontDesk fits together

For whoever changes the program. Which file to open for which change stands in [`AGENTS.md`](../AGENTS.md); this page
says why the pieces are where they are.

## In one picture

```
  fd_tui  the screen          fd_chat  the agent in a terminal        fd_server  visits for other programs
     |                           |                                       |
     |      src/client/fd_agent.c   what the agent may do, and its loop  |
     |      src/client/fd_chat.c    patients and visits, read and done   |
     +---------------+-----------+---------------------------------------+
                     |
            src/core/fd_domain.c    the rules: booking, states, approvals, the morning list
                     |
            src/storage/sqlite_store.c   the records, the audit log, copies, sign-ins
                     |
            src/storage/fd_vault.c       encryption
                     |
                frontdesk.db

  programs started beside it, each with pipes to its owner, each ending with it:
  fd_voice (speech)   fd_host (models for others)   llama-server (the model)   curl (the internet)   dentasm (X-ray)
```

Everything is C11 with SQLite, compiled into one library (`build/libfrontdesk.a`) that all programs share. There is no
server to install and no framework.

## The layers

| folder | knows about | must not |
|---|---|---|
| `include/` | the types and functions that files share; the first comment of a header says what its file is for | |
| `src/core/` | the rules of a front desk, Arabic, texts | write SQL, draw, connect |
| `src/storage/` | SQLite, encryption, copies, sign-ins | decide what a clinic may do |
| `src/client/` | the agent, models, internet, documents, X-rays | draw |
| `src/tui/` | the screen and the keys | change a record except through the functions below |
| `src/net/` | the two programs that listen: `fd_server`, `fd_host` | |
| `src/app/` | `fd_seed`, the made-up clinic | touch a real one |

**One way to change a record.** A form on the screen, the agent and `fd_chat --ops` all write the same line of JSON,
`{"op":"add_task","title":"..."}`, and give it to the same functions (`fd_desk_act`, `fd_chat_apply`). So a form cannot do
what the agent may not, and a rule stands in one place.

## Files in `parts/`

Four things are too long for one file: the screen, the agent, the reader of documents and the store. Each has a file that
includes its parts one after the other:

```c
#include "parts/state.c"      /* Everything the screens share */
#include "parts/terminal.c"   /* The terminal */
```

It is still one compilation. Everything in a part is `static`, and a part can use what stands in the parts before it,
not after it. No header repeats what a part declares, the compiler sees all of it at once, and a name that nobody uses
is an error.

## A key, from the finger to the screen

1. A thread of its own waits for the keyboard and wakes the loop (`parts/terminal.c`). On its own because some Windows
   consoles do not wake `poll`.
2. `live()` in `fd_tui.c` takes the bytes; `tui_key_byte()` in `parts/keys.c` makes keys of them, and Arabic letters into
   the keys they are on.
3. An open window gets the key first (form, menu, list, lock screen), else `view_key()`: first what counts on
   this tab, then what counts everywhere.
4. Something has changed: `paint()` draws **the whole screen** into cells in memory. Nobody keeps track of what to redraw.
5. `renderer_flush()` compares the cells with the last frame and writes only those that differ, in one `write`.

This takes 33 millionths of a second in the middle ([performance.md](performance.md)). Nothing is allocated on the way.

## A change, from the form to the disk

```
form -> form_json() -> fd_desk_act() -> fd_txn_begin -> rule -> SQL with the version that was read
                                                     -> fd_txn_end: the audit entry and the change, or neither
```

- **Transactions** start with `BEGIN IMMEDIATE`: two desks that want the same chair stand in line, and the second one
  is told that it is taken.
- **`row_version`**: whoever saves names the version they had read. If it is another by now, the answer is
  `FD_ERR_STALE_VERSION` and the screen says "changed elsewhere, look again".
- **The audit log** only grows. Each entry holds the SHA-256 of the one before, so one that is changed or missing
  shows (`A`, "Check that the audit log is intact"). There is no key in it: it shows a mistake or a clumsy hand, but
  whoever can write to the opened file could compute the whole chain anew. It holds numbers of patients, no names: it can never be cleaned.
- **Stock** is moved by triggers in the database, so no way of completing a visit can forget it.

## Reading

The screen keeps the visits of the day, the patients and the alerts in fixed arrays (`TuiData`) and reads them again
only when the file has changed, here or in another program, or when the minute has. Long lists (`L`) are one `SELECT`
each, in `LISTS` in `parts/tables.c`.

## The agent

`fd_agent.h` begins with the loop in eight lines. The agent never talks to a model itself: whoever drives it (`parts/chat.c`,
`fd_chat_app.c`, a test) carries a request there and the answer back. That is why the tests can put a
hostile model in its place.

1. `fd_agent_user()` takes what the person wrote; `fd_agent_request()` makes the request.
2. `fd_agent_feed()` reads the answer. Questions (`query`) run at once, on a connection that cannot write.
3. Changes (`act`) are first tried in a transaction that is rolled back. What would happen is put on the screen, and only
   a person's `Y` runs **exactly that**, once.
4. A backup (`backup`) needs the clinic's password in place of the `Y`: `fd_agent_pass()`. Until that was right,
   `fd_agent_confirm()` takes a yes for a no, whoever calls it.
5. A small model gets one more look: `op_doubt()` compares names, dates and amounts with what the person wrote.

A service on the internet has an agent of its own kind with two operations, look up names and visit times and change the
appointment book (`few_op`), and may ask for a backup. It is not told of anything else, and it could not call it. More: [llm-chat.md](llm-chat.md).

## Threads and programs

| runs beside the screen | how it hands over |
|---|---|
| keyboard thread | bytes through a pipe |
| the agent's request (`chat_thread_fn`), up to 4 helpers | a finished answer, taken by `tui_poll_chat` |
| starting and watching the model (`fd_llm.c`) | its state, under a lock |
| second copy, packed copy, sending a message | an atomic state: 0 idle, 1 running, 2 done |
| `fd_voice`, `dentasm`, `curl`, `fd_host`, `llama-server` | lines through pipes |

Only the main thread touches the screen and the database connection. A thread that needs the database opens its own,
read only (`fd_store_reader`). Programs that we start hold one end of a pipe: when the owner ends, however it ends,
the pipe closes and they stop.

## The database

One SQLite file in WAL mode. The tables are in `src/storage/sqlite_store.c`, each column with its limits, and
listed in [reference.md](reference.md#the-database). New columns are steps in `MIGRATE`: step *n* runs once and takes
`user_version` from *n* to *n + 1*. An old step is never changed, because databases out there have run it. A database from
a newer program is refused rather than guessed at.

Money is in whole cents, times in UTC seconds, dates without a time are text like `2026-12-31`.

## Decisions worth knowing

- **Several programs may open the file at once**; SQLite puts their writes in line. It must be on a disk of this computer,
  never on a network share: locks do not work there.
- **No library but SQLite.** Connections go through the system's `curl`, which gets security updates without us. Mbed TLS is
  in `fd_host` only, because that one has to listen.
- **Windows runs on the MSYS2 runtime** so that there is one source for three systems. Functions of Windows are looked up
  when needed (`fd_win`), which keeps their libraries out of a normal start.
- **Fixed arrays with limits** instead of growing ones wherever a clinic has a natural size: nothing to free, nothing to run
  out of, and a bad file cannot make the program grow.
- **What was left out on purpose** stands in the code after the word `ponytail:`, with the limit and what to do when it is
  reached (`grep -rn ponytail: src`).
