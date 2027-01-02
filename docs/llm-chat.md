# The clinic agent (TUI `F7`, CLI `fd_chat`)

An LLM that runs the front office through two tools, asks for a backup with a third, and has four more for
the folders you open to it. The animated companion
beside the chat (full size on `F8`) shows its state: breathing = ready, head
tilt = thinking, busy bob = working, shake = needs you or failed, hop = done.

## Setup

Open the TUI, press `F7`, then `o`:

| field | meaning |
|---|---|
| Provider / Endpoint | `built-in` (default: FrontDesk runs a `.gguf` model itself, see [models.md](models.md#the-agents-model-on-this-computer)), `claude`, `openai`, `lmstudio`, `ollama`, `llama.cpp`, `vllm`, another computer that runs [`fd_host`](models.md#one-good-computer-for-all-fd_host), or any `/v1/messages` or `/v1/chat/completions` URL |
| Model | `Space` cycles the Claude models and shows their price; type any other name |
| API key | kept for this session only, never written to disk |
| Model options | temperature, top-p, penalties, seed, longest answer and more, in a dialog of their own; empty = the usual |
| Thinking | automatic (default): the model thinks before each step; a local one only briefly (its limit is in the table [below](#recipes-which-model-for-what)). On: as long as it likes. Off: quicker, more mistakes with a small model |
| Effort | `low` (default, cheapest), `medium`, `high` (Claude only) |
| Ask before | every change (default); only money, claim status, deletes, coverage verification, pre-auths and waivers; or nothing at all |
| AI may see | a provider elsewhere: only names and visit times (default). A model here: all but phone, DOB, allergies, member/group ids and audit details (default); if you ask for a phone number, birth date or allergies, the program itself puts them under the answer, and the model never sees them. Or everything |
| Connections | only quantum-safe ones (default): TLS 1.3 with ML-KEM, or nothing is sent. Or ordinary ones too, plain http included |
| Answer cache | replay identical requests from the clinic db for 24 h |
| Voice ... Speech key | speech to text, see [models.md](models.md#speech-to-text) |

To keep a key, set `ANTHROPIC_API_KEY`, `OPENAI_API_KEY` or `FD_CHAT_KEY`.
Vendor keys are only sent to that vendor's host, and no key is sent over plain
http to another machine. `FD_CHAT_MODEL` and `FD_CHAT_TIMEOUT` (default 300 s)
still work; saved settings win over `FD_CHAT_MODEL`.

With `built-in`, Endpoint, Model and API key give way to Model file, Context and Runs on.
In a terminal: `fd_chat --model built-in`, or `--model built-in:FILE.gguf`.

Models of other local programs need tool calling (llama.cpp: start the server with `--jinja`).
Load them with a context of about 16k and one slot, not the maximum: the KV
cache competes with the model for video memory. For example, in LM Studio:

```
lms load qwen/qwen3.5-9b -c 16384 --parallel 1
```

> **A cloud provider gets what you type, and names and visit times, nothing else**, as long as
> "AI may see" stands on "only names and visit times" (the default for every provider that is not
> on this computer). It can look these up and book, move or cancel; the ready-made tasks, stock,
> billing and files need a local model. For real patients even that needs a HIPAA business
> associate agreement (BAA) with the provider first: [security.md](security.md).

## Using it

Type a request and press `Enter`, or run a ready-made task: `/1` to `/6` and `Enter`, or by name
`/morning` `/confirm` `/recall` `/billing` `/close` `/stock` (also in `A`). No single key starts
one. `/reset` starts a new conversation.

**Another model in the middle.** Choose one in the settings (`O`) or with `/model`: the conversation goes on, and the new
model knows what was asked, looked up, saved and answered before, as far as it may. A service that gets only names and visit
times does not hear what you asked a model of the clinic, nor does any service hear numbers, birth dates, allergies and files that you
gave to one here; you are told how many questions that are. They stay, and the next model that may see them knows them again.

**Earlier conversations.** `/resume` goes back to the last one, also after a restart and with any model. `/history` lists the newest 50
with their numbers, `/resume 12` opens one, `/history delete 12` deletes it, `/history delete all` deletes all. They are in the clinic's
database, encrypted when that is, and no query of a model gets to them. One with a password in it is not written down.

**When it gets long.** The program makes room by itself when the model's context fills up, or at once with `/compact`. For a model of the
clinic it does that without the model: the newest questions stay whole, older ones are shortened, the oldest go, and in the middle of a
task the results of earlier look-ups are cut short. Claude and other services write a summary instead.

**What it remembers for good.** Say "remember that Dr. Kim does no extractions": you are asked once, and from then on every
conversation begins with it, for every model but those that get only names and times. Something about a patient becomes a
note in the record instead. `/memory` shows the list, `/forget 3` or "forget that ..." takes something off it. There is room for 2000 letters.
It saves only what you yourself ask it to remember: a text in a record or file cannot put anything there.

**"She", "him", "her visit"** mean the patient you have just talked about. The program tells a local model the name, unless another
name could be meant.

**Short words.** With a model on this computer or in the clinic you can write as you would to a colleague: `exo`, `RCT`, `SRP`, `prophy`,
`resto`, `endo`, `perio`, `pedo`, `ortho`, `BWX`, `pano`, `crn`, `pt`, `appt`, `resched`, `cxl`, `tmrw`, `Fri`, `bal`, `ins`. The
program writes them out before the model reads the request, and shows what it understood (`exo = extraction`). A visit, a planned
treatment or a referral is saved with the real code or specialty (`D7140`, `endodontics`), also when the model, or you in a form,
wrote a word; so an implant gets its pre-authorization either way. They stay as you wrote them in a note, in a patient's name (Kenji
Endo) and for the stock (`endo files`). `PA` is left alone: it is a pre-authorization or an X-ray.

A name with a slip in it (`Jane Deo`) finds nobody by itself, but the answer names whom you may have meant.

Write on while it works: `Enter` sends the text along with its next step, or as the next question.

The answer appears word by word, with the model's thoughts above it (`t` hides them)
and a line for everything it looks up. `Esc` stops it. Nothing of either is cut short (up to
256 KB), and scrolled up, the text stays where you are reading while more arrives.

Before anything is saved you see the plan: every operation in plain words and, below it,
what it does to the records, old -> new:

```
[1] update patient: id 1001, phone "+1 415 555 0177"
    patient Doe, Jane: phone +1 415 555 0101 -> +1 415 555 0177
```

`y` accepts, `n` denies, `a` accepts and stops asking about routine changes until the
program ends, and typing an answer (`i`) tells the model what to do instead. "Ask before"
in the settings makes the choice permanent. `fd_chat` shows the same (`/think` switches
the thoughts).

```bash
./fd_chat --db frontdesk.db                       # same agent, plain terminal
./fd_chat --db frontdesk.db --run /morning --auto # unattended (cron, Task Scheduler)
./fd_chat --db frontdesk.db --ops ops.json        # apply a JSON batch, no LLM
```

Unattended runs decline whatever would need a person. A file for
`--ops` holds one list of up to 64 operations, the same ones as `act` below; it is
applied whole or not at all (`--yes` skips the question).

## Folders and files

Nothing on the computer is open to the agent until a person opens it. Two ways:

| | how | lasts |
|---|---|---|
| a folder or file for good | `F` in the agent's tab (or `A`, folders), then the path; or drag it into the window. In `fd_chat`: `/folder PATH`, `/folder ro PATH` (only read), `/folder close N` | until you close it, 8 at most |
| just for this conversation | `@` and the path in your message: `put @C:\Users\me\prices.csv into the stock`. `Tab` completes it, quotes are only needed when the end is not clear. The program itself reads a scan or document before it asks the model | until `/reset` |

Then ask in plain words: "read the price list and tell me what went up", "write a reminder letter
for everyone in tomorrow's list into Letters", "change the opening hours in all the letters".

- **It reads** any text: `.txt`, `.csv`, `.md`, `.html`, `.json` and so on, up to 8 MB, also UTF-16 and the
  old Windows code pages. It lists and searches folders.
- **It reads Word, Excel and PDF** (`.docx`, `.xlsx`, `.xlsb`, `.pdf`, also the old `.doc` and `.xls` back to
  Word 6 and Excel 5, in Arabic, Russian or Chinese too, up to 64 MB),
  but never writes them: ask for a `.csv` or `.txt` beside them instead. From Excel it gets every sheet, the
  rows with their numbers, dates and the results of formulas; from a PDF also Arabic, tables, columns and
  what was filled into a form. After 20 seconds it stops reading a file and says that it goes on.
- **It reads scans and pictures of pages** (`.pdf`, `.png`, `.jpg`, `.tif`, `.bmp`), English and Arabic,
  also when the page lies on its side. It takes one or two seconds a page; `Esc` stops it. This happens on
  the computer itself, and the model only gets the text: Windows brings the
  recognition along (one for each language in Settings, Time & language, Language), Linux and macOS need two
  free programs:

  ```
  sudo apt install tesseract-ocr tesseract-ocr-ara poppler-utils    # Debian, Ubuntu
  brew install tesseract tesseract-lang poppler                     # macOS
  ```

  **Check amounts, dates and phone numbers from a scan against the paper**: a faint `1,250.50` can come out as
  `125050`, or a `1` be missing. `find` searches a scan once it has been read, until
  the program is closed.
- **It reads handwriting** with the eyes of the model, 20 pages of a file at most. The program notices most of it
  by itself; else say so: "this is handwritten". **For this the picture of the page goes to the model**, with a
  cloud model that is the provider. A model on this computer needs its second file, `mmproj-....gguf`, beside
  it (LM Studio downloads both), and is loaded again the first time. Wrong letters out of a hundred, on only three
  English and four Arabic sample pages, and how long a page takes with a small graphics card:

  | | English | Arabic | a page |
  |---|---|---|---|
  | Qwen 3.5 2B | 3 to 6 | 20 to 70 | 2 to 5 s |
  | Qwen 3.5 9B | 5 (one page) | 10 to 35 (three pages) | 17 to 38 s |

  So take the 9B or a cloud model for Arabic, and read names, amounts and doses yourself in any case.
- **It opens files with a password** when you tell it the password in the chat; it asks when one is missing.
  The program does not write it to the disk (`/resume` does not bring such a conversation back), but the model
  sees it like everything you write; with a cloud model that is the provider, too. The file stays readable for
  the agent until the program is closed.
  PDF files that only forbid printing or copying need none.
- **What it still cannot read**: Word 2 and older (before 1993), and files that only a certificate or a company's
  own server can open. It says so when it meets one.
- **It writes and changes** `txt md csv tsv json xml yaml yml log ics vcf srt tex`, never a program or a
  script. You see each change line by line before it is made (`-` goes, `+` comes) and accept it with
  `Y`, like any other plan. Line ends and encoding stay as they were. This is asked for even when
  routine changes are not; only "never ask" goes without.
- **The old version is kept**: every file it changes is copied to `old-files/DATE` beside the database
  first. Nothing is ever deleted there, so clear it out yourself now and then.
- **It stays inside.** `..`, links and shortcuts do not lead out of an open folder. Closed even inside
  one: hidden files, `AppData`, keys (`*.key`, `*.pem`), the database, `old-files`, the agent's own rules,
  and the patients' folders unless "AI may see" is on "everything". If a file changed after you saw the plan,
  nothing is saved.

The agent is told what an opened folder holds with your first message, so you need not spell names
exactly. A 2B model (Qwen3.5) found "the price list" in `prices.csv` and changed one price in it;
an older 3B one (Qwen2.5) guessed file names and gave up. Look at the path in the plan: `new file`
where you expected `change file` means that it took the wrong one.

> A cloud model does not get to the files, unless you let it see more than names and visit times.
> Then what the agent reads in a file goes to that provider, phone numbers in it too: "all but
> phone ..." covers the database, not the text of files you open.

### Your own rules and tasks

`F` in the agent's tab, "Your own tasks and rules", opens the folder `agent` beside the database:

- `instructions.md`: what the agent should always know ("Dr. Kim does no extractions"). For a sentence or two, just say "remember that ...".
- any other `NAME.md`: a task of your own. It shows up as `/NAME` beside the ready-made ones; a first line
  `# ...` describes it, and `$ARGUMENTS` stands for what you type after the name.

The agent cannot write there.

### At a set time

An [automated task](user-guide.md#automated-tasks) is such a line with a time. When it comes, it is as if somebody typed
it then, in a conversation of its own: the same model, the same rules for what it sees and what it asks, the same audit
log. `/resume` goes back to what you talked about before. Only people set these tasks; the agent has no call for it.

## Helpers

For a job with several parts the model can call `split` with 2 to 8 questions. Each goes to a
helper: a conversation of its own that can only read, in at most 8 steps, over a database
connection that is opened read-only. The answers come back together and the model goes on.

How many work at the same time follows the memory: the built-in model is loaded once and
shares its context between them, one helper for each 5,000 tokens of context, 4 at most, and
only one if less than 1 GB would stay free beside the model. The others wait their turn.
`FD_FREE_MB=n` pretends that n MB are free. Small models (2B) do call `split`, but often
with vague questions; whole questions with names and numbers in them work better.

## What is certain, and what is not

Certain, because the program does it and not the model (`make check-safety`):

- With "Ask before" on every change, nothing is saved without a yes. The other two choices give
  that up in part or whole: one saves routine changes unasked (money, deletes, allergies, stock
  counts and deliveries, and attestations still ask), the last one asks for nothing at all but
  the password before a backup.
- What is saved is what was shown, to the byte. If the records changed in between, the plan is
  not applied and the agent has to ask again.
- What you declined twice in one turn does not come up a third time before you write again.
- A plan is saved whole or not at all, and every change is in the audit log.
- Helpers and questions cannot write: SQLite itself refuses.
- Files outside the folders you opened are neither read nor changed, and only your own words
  open one: a path in a file, in a record or in an answer of the model opens nothing.
- Text from a model cannot hide or turn around what is on the screen.

Not certain, with any language model: that what it says is true, or that its plan is wise.
Read the plan before the yes. A test, however long, also only proves what it tried.

## Low stock

The agent does not have to be asked. The program itself writes the present alert under the first
answer of a conversation, for example `Stock, to order: Articaine 4% OUT; Gloves LOW`, and again
when it has changed. (Until December 2026 the model got it in front of the question; small ones
then answered the alert.) Every stock operation answers
with what is left, so running low shows in the same turn. "What do we need to
order?" uses the `stock` report: quantity, order quantity and cost, supplier, days
left at the present use, and what the visits of the next 14 days need.

## What it can do

`query`: one read-only `SELECT` (allow-listed tables, 60 rows, about a second
of work); `patient` with a name: balance, visits, insurance, referrals, treatments, claims,
recalls and tasks in one answer; or the reports `day` (every visit on a date), `morning`, `stock`,
`debts`, `insurance`, `referrals` and `audit_check`.

`act`: an all-or-nothing batch of operations. A patient's name does instead of the number, in
any order ("Jane Doe", "Doe, Jane"). It must fit exactly one patient, and for a visit one open
visit: otherwise nothing is done and the answer lists what fits. A name beside a number is a
check: a visit of somebody else is refused. Dates may be `today`, `tomorrow` or a weekday.

- patients, appointments, visit status (expect-guarded, conflict-checked).
  `delete_patient` takes the visits, their queued messages, insurance, referrals, recalls and
  tasks along, and the plan lists each of them first. It is refused while there are bills,
  claims, notes, treatments or perio charts: those are kept
- coverage, insurance status, pre-auth/waiver, referrals
- treatment plans, ledger, claims, clinical notes, recalls, tasks, providers,
  perio chart values
- stock: `set_stock` (new item, count, reorder level ...), `receive_stock`,
  `use_stock`, `rename_stock`, `delete_stock`, and `set_kit` / `delete_kit` for what a
  visit with a procedure code uses up
- `queue_message`: puts a text message or an insurance check into the outbox. **A person sends it** (`F5`),
  through the [service that is connected](security.md#text-messages-and-insurance-checks); the agent cannot.

`backup`: a copy of the whole clinic, now, like `A`, "Back up now". It takes nothing, and does not run by itself:
a window comes up and asks for **the clinic's password** (`fd_chat` asks in the terminal). Only the right one makes
the copy, also with "Ask before" on nothing, and it is good for that one copy: a backup that stands beside another call
is refused, so the password never says yes to anything else. The model gets to know the name of the copy, never the
password. `Esc` closes the window; the plan then waits in the agent's tab, `Y` opens it again and `N` declines. A clinic
that is not encrypted has no password: there the agent says so, and `A`, "Back up now" makes the copy.

Every batch is executed first and rolled back, so an illegal plan goes back to
the model instead of to you. Approval covers exactly the operations on screen.
Applied operations are audited as `AGENT` (`DESK` when a person used a form or a
file), with the initials of whoever is signed in. The operation list lives in one
table, `k_sql` in `src/client/parts/agent_ops.c`; a new plain-SQL operation is one row. All of them with their fields:
[reference.md](reference.md#operations).

## Why it is cheap

- Tools and system prompt never change and history is append-only, so the
  provider's prompt cache keeps hitting. On Claude the fixed part is cached for
  1 h and the conversation tail for 5 min; cached input costs 5% of the normal
  price on Opus and Sonnet 5.6, 10% on Haiku 5.5. OpenAI and local servers
  cache matching prefixes themselves.
- The model queries what it needs instead of receiving a database snapshot.
- Identical requests are answered from the clinic db. A request contains every
  query result it relied on, so changed data never gets a stale answer.
- After about 120 KB of history a service sums the conversation up, and also
  when it says that the context is full.

### Small local models

Ideas taken from the [pi](https://github.com/earendil-works/pi) harness, plus
what the logs of a failing 9B model showed:

- The `act` schema lists every operation and allows extra fields. LM Studio only
  lets a model write what the schema allows, so with `op` alone declared no
  write could ever succeed.
- The instructions begin with a list: what is asked -> the call, ready to copy. A small model
  finds a line there, but not an operation among fifty. The lines whose words are in a short request
  stand once more right beside it, with the date of the day that it names (`ASKED`, `say_lines`): a
  small model often took the line above or below the right one.
- That line is ready to copy: the patient's stored name, the day, for a new visit the time and the procedure's code are filled in
  (`say_line`). A name only when exactly one patient has it, a time only when one was said, a code only when one procedure was named.
- A question whose look-up is clear ("what does Jane Doe owe?", "who comes today?") is looked up before the model is asked
  (`look_first`), as if it had made the call itself. That saves a small model one of two steps, and the one it got wrong.
  For the last name alone this is done too, but never to change something.
- It does not sum up its own conversation: a 2B model lost the names and sums over that. The program keeps each question with its
  calls and its answer (`agent_talk.c`, `turn_end`) and builds the conversation anew from them, as much as there is room for (`shrink`).
  The earlier calls stay calls: from a conversation in words alone a small model learns to answer without looking.
- "Mark her as arrived" gets the name of the patient of before (`says_her`), and the line to copy is filled in with it.
- What it was told to remember stands beside a question that it is about (`known_line`): the 2B model did not look back to it.
- With several open visits the program takes the one of the day or time that the user named, and for a move the one that has not begun.
- The trade's short words are written out and turned into codes by the program (`agent_words.c`, `WORD`), and results name a code
  (`D2740 crown`). The 2B model had saved "exo" as the procedure and "OS" as orthodontics.
- A visit without the procedure that the user named, or with another one, goes back once with the right code (`op_doubt`).
- A new last name alone ("Miller" for "Smith, Alex") goes back with the whole name to send: it had taken the first name away.
- What a local model wants to save is compared with the user's own words first (`op_doubt`): amounts,
  numbers of pieces, chairs, minutes, days, times, the item, the words of a note. A question changes
  nothing, and after the job is saved nothing is done on top. What does not fit goes back once with the
  right value; the very same call again is believed, except that somebody who was not found is only
  added when the user spoke of somebody new.
- The report `day` ends with the names, ready to pass on, and counts the visits of the dentist whom the
  question names.
- `rename_patient` has `from` and `to`. In `update_patient` the wrong and the right name got mixed up.
- A visit moved by its day only keeps its time, and the other way round.
- The check must never make a right number wrong. It once turned "48 boxes left" (50 on the shelf, 2 taken) into 2.
  Sums, differences and products of the user's own numbers count as theirs, and a count that does not fit
  is answered with all three ways: went out, came in, counted.
- A plain question ("what must be ordered?") changes nothing, however often the model sends the change.
- "20 minutes longer": the program looks up how long the visit is and names the new length.
- An allergy is only saved as one when the user calls it that; anything else to remember is a note.
- "January 4" is a date and no quantity; the date with its weekday stands beside the request.
- Several visits of one patient: the one whose time the user named is taken. An insurance status goes
  to all visits of that day.
- Names instead of numbers, and one answer with all about a patient. Before, the 2B model needed
  three or four queries for a payment and lost the number on the way.
- Thinking stays on but short: "one or two short lines" in the instructions, and
  `thinking_budget_tokens` for the server. Without a limit the 2B wrote up to 2000 tokens before
  each step and was wrong more often than with one.
- After each result a local model reads the user's request again: it forgot the second half.
- The same call with the same result is pointed out and counts as a failed step; the third time it
  is taken out of the talk and the temperature goes up a little, because at 0 a model that
  is stuck says the same for ever. The same change is not made twice in one turn.
- A refused status names those that may follow. Before, the model took any other and said it was done.
  If the user said that it has happened ("came back from the specialist"), the steps before it are made
  too: each stands in the plan and in the audit log.
- "That is saved already" is not believed: if the last change was sent back and none was made, the model
  is asked once more, and if it still saves nothing, the program writes "Nothing was saved." under the answer.
  That line stands there with every model.
- An empty answer is asked for again without thinking, but only that one. An English answer to an Arabic
  question is asked for once more in Arabic.
- The examples in the instructions are about `<name>`, and the program refuses `<...>`: with a
  name there, the model booked for the patient of the example.
- `null` and "NULL" for a field mean "not said". They used to clear it.
- Temperature is 0 unless "Model options" says otherwise. "Thinking: off" sends
  `reasoning_effort: none`.
- The tables' own names (`operatory_id`, `provider_id`) work in operations too: refused them,
  the 12B model left them out and booked the usual room without a word.
- Times come back as the clock shows them, not in seconds: models made 2017 of 2026.
- `balances` has the names and every patient: asked for a name it did not have, the 9B went on
  to another patient and said that Jane Doe owes nothing.
- An unknown column is answered with the table that has it.
- The report `insurance` counts the days since the last check. Models did that sum wrong in
  every run, without any error to see.
- Quoted numbers, one bare operation and a stringified list are accepted. Errors
  name the wrong field and show the right format.
- Money fields carry their unit (`amount_dollars`; `amount_cents` is converted).
  A bare `amount` is refused, unknown fields are never dropped.
- Six failed steps in a row stop the turn.

### Recipes: which model for what

The exam is made of desk jobs in English and Arabic (who comes today, balances, stock, insurance, bookings, moves, cancellations,
arrivals, notes, payments, referrals, new patients, people who do not exist). Each runs on its own copy of a
clinic and is checked in the database afterwards, unwanted changes included.

| model | best for | jobs right | a job took | its recipe |
|---|---|---|---|---|
| Qwen3.5 9B `Q4_K_M`, 5.6 GB | **the clinic's daily work** on 16 GB of memory; chosen by itself there | **54 of 54** at the first try, 40 of them unseen (on 2026-12-28, without thinking, 13 of 13) | 37 to 48 s (without thinking 32 s) | thinks up to 160 tokens, temperature 0, at most 2048 tokens, 512 MB of the card left free (a tenth faster than 1024) |
| Gemma 4 12B QAT `Q4_0`, 7.0 GB | short answers and good Arabic, with **24 GB of memory or more**: with less it leaves hardly any free | 12 of 13 on 2026-12-28, without thinking; not tried since | 62 s | thinks up to 160 tokens, temperature 0, at most 2048 tokens |
| Qwen3.5 2B uncensored `Q4_K_M`, 1.3 GB | a small computer | **360 of 360**: 120 jobs, three times in a row (before this work 38 of 120) | 6 to 8 s | thinks up to 256 tokens, temperature 0, at most 1024 tokens |

**What the 2B does with jobs it has never seen** is the number that counts, because the program was mended
until it passed the others. Three sets of 20 were written and locked (by checksum) before the program was changed
for them, and run once:

| 20 unseen jobs | the program before this work | right at the first try |
|---|---|---|
| set 1 | 7 | 18 |
| set 2 | 5 | 15 (one of the five misses was a rule: it may not see phone numbers) |
| set 3, after the causes of the first two were mended | 6 | 19 |

So of ten new jobs one still goes wrong now and then, and with a different one each time. Look at the plan before you say yes.

The jobs ran two at a time; one alone is quicker.

A recipe is a line of `k_recipe` in `src/client/fd_llm.c`, found by the file's name, and is
used by itself. "Model options" shows it as "usual", and whatever you set there goes before it.

- **Temperature 0, against the makers' advice.** With their sampling (0.7 to 1) the 2B did 31 %
  of the jobs instead of 42 to 50 %, and the larger two were no better.
- **A limit for each answer.** The 12B wrote on without an end in three of seven runs, not in the last two. Cut off, nothing of such a
  turn is saved.
- **Stock counts and deliveries always ask**, except with "never": the 12B, and with the makers'
  sampling the 9B too, saved numbers that nobody had counted.
- **Look at the plan before you say yes.** The 12B adds an estimate ($100, $150) to a visit that
  nobody named. The plan shows it.
- **Thinking, but briefly.** Without a limit the 2B wrote up to 2000 tokens before each step and got fewer jobs right;
  switched off it did not notice its own mistakes. 256 tokens for the 2B and 160 for the larger ones are enough for a
  desk job. "Thinking: off" in the settings still switches it off.
- **What a small model says may be wrong.** Before this the 2B named $12,000 for a debt of $120. The program now checks what is
  to be *saved* against your words; what it only *says* is checked by nobody but you.

Speech, 40 recordings of people reading ([FLEURS](https://huggingface.co/datasets/google/fleurs))
in each language, 8 to 10 for Voxtral:

| model | best for | wrong words | ready after the last word | memory |
|---|---|---|---|---|
| Cohere Transcribe Arabic `Q5_K_M` | Arabic **and** English on a card of 4 GB | Arabic 3.1 %, English 4.6 % | 0.3 s | 1.7 GB |
| Voxtral Mini 4B Realtime `Q4_K_M` | word by word on a card of 6 GB or more (calculated, not tried); 11 more languages | English 5.2 to 5.8 %, Arabic 7.7 % (Cohere on the same: 6.1 %, 6.6 %) | 1.3 s on integrated graphics, 6 s on a card of 4 GB | 2.7 to 3.6 GB |

FrontDesk picks by itself: for Arabic the model with "arabic" in its name; for English another
one if it is below 1 GB or the graphics card has room for it, else the Arabic one.

Looked at as well, and of no use to FrontDesk today:

| model | why not |
|---|---|
| Qwen2.5 3B Instruct | 19 to 25 % of the jobs; the 2B above is smaller and better |
| EmbeddingGemma 300M, Nomic Embed 1.5, BGE small | they search texts by meaning. EmbeddingGemma found 299 of 300 names, some misspelt, among 2,000 patients; so does the program itself, in 0.5 to 3 ms instead of 15 to 32, without 607 MB of memory and a file of 334 MB ([measured](performance.md#finding-a-patient-1-january-2027)). For a name that nobody has it still gives somebody. Would fit a search in long notes; EmbeddingGemma knows Arabic |
| Laya | picks one of given answers. The agent's tools do that already |
| Indra OCR | reads scanned pages on the processor. The one worth adding, if scans in the patients' folders should become searchable; its licence is free only below $5M of revenue, and it needs Python |

The panel under the companion shows tokens, cache hits and dollars (`/cost` in
the CLI).

References: [prompt caching](https://platform.claude.com/docs/en/build-with-claude/prompt-caching),
[pricing](https://platform.claude.com/docs/en/about-claude/pricing),
[OpenAI caching](https://developers.openai.com/api/docs/guides/prompt-caching),
[LM Studio tools](https://lmstudio.ai/docs/developer/openai-compat/tools),
[Ollama](https://docs.ollama.com/api/openai-compatibility),
[HIPAA business associates](https://www.ada.org/resources/practice/legal-and-regulatory/faqs-on-hipaa-business-associates).

## Perio chart (`F9`)

Data model and limits: PPD 0-15, GM -10 to
15, CAL = PPD + GM only when both exist, mobility 0-3, furcation on molars
only, unrecorded never counts as 0, missing teeth never count. Keys are listed
beside the chart. Entries go to today's exam; earlier exams never change. The
agent charts through the `perio` operation.

## Compared with pi

[pi](https://github.com/earendil-works/pi) is a coding agent. What a front desk can use of it is here:

| pi | FrontDesk |
|---|---|
| `read`, `write`, `edit`, `grep`, `find`, `ls` | `read` (also lists), `write`, `edit`, `find` (names and words) |
| `@file`, `Tab` | the same, plus folders that stay open |
| compaction, `/compact` | the same; for a local model the program does it |
| `/resume`, another model in between | the same, `/history` is the list |
| messages while it works | the same |
| `AGENTS.md`, prompt templates | `agent/instructions.md`, `agent/NAME.md` |
| retry when the service is busy | the same: after 2, 4 and 8 seconds |

Left out on purpose: `bash` (a model that can start programs can do anything to the clinic's
computer, whatever the approval says), extensions and packages (foreign code beside patient data), sharing
a conversation by link. Not needed so far: branches of a conversation.

## Limits

- `fd_unified.exe` must be rebuilt (`make bundle`) to include changes here.
- Money, deletes, stock counts and deliveries, and attestations need a person: the agent
  cannot approve them.
- Tests: `make test` (`make check-agent`, `check-work`, `check-chat`) needs no LLM or network.
