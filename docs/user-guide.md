# Working with FrontDesk

Everything is done with the keyboard. **Two keys are enough to begin: `A` lists everything you can do, `?` shows the
keys.** The bottom line always names the ones that matter where you are.

- [Finding your way](#finding-your-way) · [All keys](#all-keys) · [Forms, menus and lists](#forms-menus-and-lists)
- [A visit from booking to checkout](#a-visit-from-booking-to-checkout) · [Patients](#patients) · [Insurance and
  pre-authorization](#insurance-and-pre-authorization) · [Referrals](#referrals) · [Money](#money)
- [The tabs](#the-tabs) · [Settings](#settings-f11) · [English and Arabic](#english-and-arabic) · [Signing in and
  locking](#signing-in-and-locking)

## Finding your way

The top line shows the clinic's day, who is signed in and how long until the screen locks. Below it are the eleven
tabs, below those the tab that is open, with a panel on the side from 100 columns on. The agent comes first at the start.

## All keys

| where | keys |
|---|---|
| tabs | `Tab` and `Shift+Tab`, digits `1`-`9` and `0`, or `F1` Board · `F2` Alerts · `F3` Calendar · `F4` Referrals · `F5` Outbox · `F6` X-ray · `F7` Agent · `F8` Companion · `F9` Perio · `F10` Stock · `F11` or `O` Settings. The agent comes first at the start |
| anywhere | `F12` English or Arabic · `A` all actions · `Ctrl+R` speak instead of typing · `W` calendar · `B` book · `N` new patient · `F` or `Ctrl+K` find a patient · `I` patient page · `L` lists (tasks, recalls, missed visits, patients not seen for 6 months, claims, balances by age ...) · `Ctrl+L` lock · `?` keys · `Q` quit |
| board | `↑↓` visit · `←→` day · `Home` today · `/` search · `Enter` next step · `X` status · `R` move · `E` change · `T` procedure · `V` insurance · `M` text message |
| calendar | arrows day · `PgUp` `PgDn` month · `Home` today · `Enter` that day room by room · `Esc` back · `B` book on that day |
| outbox | `Enter` send it, or tick off what you have done yourself |
| patient page | `F` files: X-rays, images, documents · `E` edit · `B` book · `P` perio chart · `A` all actions |
| agent | just write, then `Enter` · `/1` to `/6` and `Enter`: a ready-made task · `Y` accept, `N` deny a change · `T` thoughts on or off · `F` folders and files it may use · `@` and a path in your text: that file · `Esc` stop · `O` settings |
| stock | `+` delivery · `-` used · `Enter` change · `N` new · `K` used per visit · `R` rename · `X` delete |
| companion | `E` her name, clothes and colours · arrows turn · `Z` `X` zoom · `I` talk |
| settings | `↑↓` choose · `←→` change a colour or a theme · `Enter` open |
| forms | `Enter` next, or save on the last line · `↑↓` or `Tab` move · `←→` change a choice · `Ctrl+S` save · `Ctrl+U` clear · `Esc` cancel |

Single letters also work on an Arabic keyboard: the key counts, not the letter. There is no mouse.

## Forms, menus and lists

- **Forms** open with what is known already filled in. Dates take `2026-12-31`, times `14:30`, amounts `1250.50`; `←` `→`
  step through them. A patient is found by a part of the name or by `#number`. What is missing or wrong is said in
  the form, and nothing is saved before all of it is right.
- **Menus and lists** can be searched: just type. `Enter` opens or chooses, `Esc` goes back.
- `L` has sixteen lists: patients, all visits, open tasks, recalls to call, missed or canceled and not booked again,
  not seen for 6 months, treatment plans, claims not paid, balances, balances by age (30, 60, 90 days), charges and payments,
  money by day, providers, what a visit uses up, stock movements, and the audit log.
- `Ctrl+R` speaks into any text line instead of typing: [models.md](models.md#speech-to-text).

If two computers or programs change the same record at once, the second is told so and sees the new state first. Nothing
is overwritten unseen.

## A visit from booking to checkout

1. **`B` books.** Patient, date, time, length, room, provider, procedure (a CDT code such as `D2740`, or the word: `crown`, `exo`). A room or a
   provider that is taken at that time is refused, whoever tries it.
2. **`Enter` takes the visit one step on**: Booked → Arrived → Ready → In room → Checkout → Completed.
   `X` has the exceptions: no-show, canceled, and one step back.
3. **`R` moves it**, `E` changes it, `T` only the procedure.
4. On completion, what the procedure uses up comes off the shelf by itself ([stock](#f10-stock)).

**What the program refuses**, because it costs the clinic money: a major procedure (surgery, implants, bridges,
orthodontics) does not go into the room without the insurer's approval or a signed waiver, and from 48 hours before the
visit the alerts say `48H-STOP`. `A`, "Pre-authorization of the visit" records approval or waiver.

## Patients

`N` adds one, `F` or `Ctrl+K` finds one, `I` opens the page of the one chosen: next visits, balance, insurance, referrals,
treatments, recalls, notes. `A` from there changes details, adds notes, charges, recalls and tasks.

**Deleting** (`A`, or ask the agent) also deletes the visits, insurance, referrals, recalls and tasks. It is refused while
there are bills, claims, notes, treatments or charts: those are kept.

### A folder for each patient

Beside the database, made by itself for everybody:

```
patients/
└── 1001 Doe, Jane/
    ├── summary.txt     who it is, visits, treatments, bills, notes
    ├── xrays/          every X-ray read under this patient is copied here
    ├── images/
    └── documents/
```

`F` on the patient's page lists the files, opens one with the computer's own viewer, or adds
one (drag it into the window to get its path). Other programs may put files there too. `.dcm`
and 16-bit `.raw` X-rays are turned into a picture (`.bmp` beside them) for looking at;
anything that is neither a picture nor a document is never started, its folder opens instead.
The folder follows a new name. In an [encrypted clinic](security.md) it is only the number,
without `summary.txt`, and the files in it are encrypted.

The program never deletes a file, not when a patient is deleted either, and that patient's number is not given
out again. The agent cannot see the files, unless you allow it contact info and open the folder to it. The daily
copy holds the database only; the [second backup](backup.md#the-second-backup) takes these files along.

## Insurance and pre-authorization

- `A`, "Insurance policy of a patient": insurer, member number, what is left of the yearly maximum and the deductible.
- `V` on a visit says how the check stands: not checked, card or details missing, verified, inactive or used up. With
  [a service](#text-messages-and-insurance-checks) the program asks the insurer; else you check by phone and record it here.
- A visit in five days or less that is not verified, and a check older than 30 days, come up in the alerts.
- Claims: `A`, "Insurance claim"; how one stands is changed in the list "Claims, not paid".

## Referrals

`A`, "Referral" writes one as a draft. On its tab (`F4`) `Enter` records what happened next: sent, patient contacted,
visit at the specialist booked, report came back, at risk. When nobody reacts the alerts remind you: on day 5 a text,
on day 7 a call, on day 14 (urgent: day 7) it is at risk and the referring dentist has to know.

## Money

`A`, "Charge, payment or adjustment". Charges raise what a patient owes, payments and insurance lower it. Nothing is
ever changed or deleted there: a mistake is put right with an adjustment. `L` shows balances, how old they are and the
money of each day.

## The tabs

### F1 Board

Today's visits, with room, status and insurance. `←` `→` go to other days, `/` filters.

### F2 Alerts

What needs somebody before it becomes a problem, the most urgent first; `Enter` opens what the line is about.
[How the list is made, and the 40 minutes it takes in the morning](morning-exception-queue.md).

### F3 Calendar

The month; `Enter` shows a day room by room, `Esc` goes back.

### F4 Referrals, F5 Outbox

Above, and below under [text messages](#text-messages-and-insurance-checks).

### F6 X-ray

`I`, then the path of a whole-jaw film as DICOM (or drag it into the window), then `Enter`. It gives **hints, no
diagnosis**, on the graphics card or the processor. `S` turns an impacted tooth into a draft of a visit; about
everything else the model is wrong too often for that. [What it can and cannot see](unified-client.md).

### F7 Agent, F8 Companion

Write what you want done: [llm-chat.md](llm-chat.md). The companion shows what the agent is doing: breathing = ready,
head tilt = thinking, busy = working, shake = it needs you or has failed, hop = done. `E` on `F8` chooses her name,
clothes and colours, whether she stands beside the agent, and whether she moves.

### Automated tasks

The agent does something at a time that you set: `A`, *Automated tasks* (or `F11`, *The agent*). Write what you want done
in your own words, or a ready-made task like `/morning`, then the day, the time, how many minutes it may take, and
whether it is for once, every day or every week.

- FrontDesk has to be open at that time. The screen may be locked; what was done is shown only after somebody signs in.
- The model of the agent's settings does it. If that one does not answer, the one used most on the clinic's own
  computers is asked instead, never a service elsewhere.
- It begins when the agent has nothing else to do, and not while you are writing to it. Once its minutes are over it is
  stopped, and what could not begin by then does not begin any more.
- Changes wait for your `Y`, as long as it takes, unless you have switched on autopilot. `F2` says what waits for you
  and what did not work out. *What came of it* in the list shows the last answer.

### F9 Perio

The periodontal chart. `/` picks the patient; the digits enter pocket depths and go on to the next site by themselves, `+`
for 10 mm and more, `[` `]` the gingival margin, `B` bleeding, `S` pus, `M` mobility, `F` furcation, `X` what the
tooth is (missing, implant ...), `Backspace` clears. Entries go into today's exam; earlier ones never change.
`PgUp` `PgDn` go through the patients.

### F10 Stock

Every supply has a quantity, a reorder level, a level to fill up to, and
optionally an expiry date, supplier and unit cost. "What a visit uses up" ties
items to a procedure code: completing such a visit takes them off the shelf, and
the visits booked for the next 14 days count as needed. One rule in the database
(the view `stock_status`) decides for the Stock tab, the alerts and the agent:

| state | meaning |
|---|---|
| OUT | nothing left |
| EXPIRED | the expiry date has passed |
| SHORT | less than the booked visits need |
| LOW | at or under the reorder level |
| expires ... | within 30 days |

The agent is told about these with your first message and whenever they change,
answers "what do we need to order?" with quantities, suppliers and cost, and
`/stock` works through the list. Load a first stock list from a file with
`./fd_chat --db FILE --ops stock.json`:

```json
[{"op":"set_stock","item":"Gloves nitrile M","qty":12,"unit":"box","reorder_at":10,"target":40},
 {"op":"set_kit","code":"D1110","item":"Gloves nitrile M","qty":1}]
```

One expiry date is kept per item, not per delivery.

## Text messages and insurance checks

`M` and `V` on the board, or the agent, put them on the list in the Outbox (`F5`). With an account at a service
(`A`, "Text messages": Twilio; `A`, "Insurance checks": Stedi in the USA, FHIR R4 elsewhere) `Enter` there shows what
would leave and sends it; without one it stays a list to tick off. Nothing goes out by itself, and nobody
gets a text who has not agreed. What they get and which agreement you need:
[security.md](security.md#text-messages-and-insurance-checks).

In the Outbox (`F5`) `Enter` on a line sends it, or ticks it off when you have called yourself, or takes it off the list.

## Settings (`F11`)

`↑` `↓` choose a line, `Enter` opens it, `←` `→` change a colour or a theme at once.

| part | what is there |
|---|---|
| The clinic | rooms (1 to 8), minutes until the screen locks (1 to 60), the folder of the second copy, whether everybody needs the phone to sign in |
| Who may sign in | add a person or give a new PIN, remove one, a second step with the phone |
| Colours and language | five themes (dark, light, high contrast, warm, forest), each of ten colours as `RRGGBB`. A colour in which text could not be read any more is refused. Language, and the companion's looks |
| The agent | model, approval, thinking ([llm-chat.md](llm-chat.md#setup)); the folders and files it may use; [automated tasks](#automated-tasks) |
| Services outside | text messages, insurance checks, and the switch that disconnects everything (`Ctrl+X`) |
| Safety and copies | encryption and recovery code, "Back up now", packed copies ([backup.md](backup.md)), checking the audit log |
| Danger | deletes all records, with [what guards that](security.md#deleting-everything) |

The clinic's own settings and everything about sign-ins ask for your PIN once more, so that nobody does it at a
screen that you left open.

## Signing in and locking

Initials and PIN, and six digits from the phone for those who have that set up. After three wrong PINs each further
try has to wait, longer each time, up to five minutes; restarting the program does not shorten it. The screen locks
after 2 minutes without a key (`F11` changes that) or with `Ctrl+L`, and hides everything. A form that was open is
still there afterwards, unless there was a PIN, a password or a key in it. [How it works, and lost
phones](security.md#signing-in).

## English and Arabic

The first start asks for the language; `F12` switches at any time, also in the middle of a
form or an answer (`A`, "Language" does too). In Arabic the
whole screen runs from the right: tables, forms, calendar, companion's panel; pictures and
the tooth chart stay as they are. Single-letter keys also work on an Arabic keyboard
(the key counts, not the letter), and the agent answers in Arabic. What is stored stays
the same in both languages, so two desks can use different ones.

Terminal fonts often have no joined Arabic letters and show boxes. In the classic Windows
console FrontDesk therefore switches the window to the font it brings along (DejaVu Sans
Mono, `fonts/`) as soon as there is Arabic to show, and back at the end; elsewhere choose
that font in the terminal's settings.

Most terminals show Arabic letter by letter from the left, and FrontDesk joins and orders
the letters for them. A few order the line themselves (Konsole, macOS Terminal): the
question "Does this read well?" when Arabic is chosen settles that (`A`, "Language" asks
again; the classic Windows console needs no question). In kitty, set
`force_ltr yes`. `FD_LANG=ar` or `en` is for one start only.
`fd_chat`, `fd_host` and the audit log are in English.
