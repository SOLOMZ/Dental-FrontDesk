# Security: encryption, the AI and the switch

What protects the patients' data, how to use a service such as Claude safely, and what
none of this protects from. State: 2026-12-31.

## In short

| | What to do | What you get |
|---|---|---|
| **Encrypt the data** | nothing gets past it: the first start asks for a password of 10 characters or more. Write the recovery code down on paper | The database, its log, every copy and the patients' files are unreadable without the password |
| **Sign in with PIN and phone** | `A`, "Sign-in: a second step with your phone"; for everybody: `A`, "Rooms, lock, second backup, phone for all" | A PIN that somebody saw is not enough |
| **AI on this computer** | nothing, it is the default ("built-in") | Nothing leaves the building |
| **AI elsewhere (Claude ...)** | `F7`, `O`, choose it. "AI may see" stands on "only names and visit times" | The service can look up names and visit times and book, move or cancel. Nothing else is there for it to ask for |
| **Disconnect** | `Ctrl+X`, anywhere, any time | Transfers under way are cut and nothing goes out until `Ctrl+X` again, also after a restart |

## How it fits together

```
 patients/1001/*.fdx     frontdesk.db (+ -wal)     backups/*.db
          \                    |                    /
           one random key, 256 bits, AES-256-GCM-SIV per page     <- src/storage/fd_vault.c
                               |
        frontdesk.db.key: that key, opened by the password (Argon2id)
                               |
                           FrontDesk
        ______________________/ \_______________________
       |                                                |
  AI on this computer                         "only names and visit times"
  sees all but contact info                   fd_agent_outside(), few_op()
  (loopback only)                                       |
                                             Ctrl+X  -> fd_net.c: is it connected?
                                                        |
                                             TLS 1.3 with X25519MLKEM768, or nothing
                                                        |
                                             Claude, another service, fd_host
```

## On the disk

- **SQLite3 Multiple Ciphers** (vendored in `third_party/sqlite`) encrypts and authenticates every page. The same key
  serves for the files of the patients: each becomes a small encrypted database of its own, `left.dcm.fdx`.
- **Quantum computers**: they weaken a symmetric key by half its length at most. 256 bits leave 128, which is why NIST
  keeps AES-256 as it is. The password is the weaker part, so each guess costs 64 MB of memory and about a tenth of a
  second.
- **The password** opens `frontdesk.db.key`, which holds the key. Changing it does not write the clinic anew, and the
  copies in `backups` have the key file with them.
- **The recovery code** is the key itself, with check letters. It opens the clinic when the password or the key file
  is lost. Without both nobody can read the data again.
- **Turning it on** makes a copy first and then encrypts in place. When, then or while turning it off, the computer is
  switched off in the middle, the next start finds the clinic either as it was or encrypted: `tests/test_vault.c` cuts
  it off at chosen writes to see that, and did so once at all 376.
- **It is required**: a clinic in a file that is not encrypted gets the form for the password at each start, and only
  `Ctrl+C` leads out of it. "No longer encrypted" is there for moving away; the next start asks again. The made-up
  clinic of `fd_seed` is left alone. `fd_chat` and `fd_server` do not ask by themselves.
- **`model-cache`**, where the model on this computer keeps its instructions, is not encrypted. There is no
  conversation and no patient in it, only our instructions and what you wrote into `agent/instructions.md`, which lies
  readable beside it. What the agent was told to remember is not in it either.
- **Conversations with the agent** (the newest 50, for `/history`) and what it was told to remember are in the database, so
  encrypted with it, and in its copies. One with a password in it is not kept. Deleting a patient leaves the name in a conversation about
  them: `/history delete 12` or `/history delete all` removes it.
- **Folders** are named by number alone, and `summary.txt` is no longer written. What somebody drops into a folder is
  encrypted when that patient's page opens, or at the next start.
- **The second backup** of an encrypted clinic is encrypted in the same way and has the key file with it. It goes to
  `frontdesk-copy-encrypted`; a `frontdesk-copy` from before the encryption can still be read, and FrontDesk says so:
  delete it. Files of patients that you delete here stay there.
- **A packed copy** (`.fdz`) does not need the clinic's password: it has a key of its own, 120 random bits in six
  groups of letters unless you choose one, and opens with that alone, through the same Argon2id and AES-256-GCM-SIV.
  Nothing is packed before the key has been typed back from paper, the copy is read back before the program says that
  it is there, and neither packing nor opening puts anything readable on the disk.
- **Somebody has seen the password**: a new one does not help against a person who also has an older `frontdesk.db.key`,
  from a stick for example: that file still opens with the old one, and the key in it is the same. **A new key**: turn the
  encryption off (`A`, "Encryption") and close FrontDesk; copy `frontdesk.db.key` to `backups/old.key` and rename it to
  `frontdesk.db.old.key`; start again and choose another password. There is a new recovery code then. The copies from
  before open with the old password, for you and for them.
- **`old-files/`**, what the agent keeps of a file before it changes one, is not encrypted.
- **Without a screen** (`fd_server`, `--backup`): the password comes from `FD_DB_PASSWORD`.
- **Restoring on a new computer**: `fd_tui --restore COPY` asks for the password when the `.key` file lies beside the
  copy, and otherwise for the recovery code.
- **A copy brings records along and nothing else**: tables, triggers and views are the program's own, and where the AI,
  the text messages, the insurers and the second copy are stays as this computer has it. If the copy has another key
  than this clinic, that key counts from then on: whoever gave it to you could read the clinic, if they got hold of its
  file. After a copy that is not your own make a new key, as above.

## On the way

- Every connection to the internet uses TLS 1.3 with **X25519MLKEM768**: X25519 as always, and
  ML-KEM-768 (FIPS 203) with it. Both would have to be broken, so what is recorded today stays
  closed to later quantum computers. A service that cannot do it gets nothing, unless
  "Connections" in the settings says otherwise.
- `fd_host`, which lends models to the clinic's other computers, takes the quantum-safe way with
  everybody who offers it, and FrontDesk always does. A program that asks for ordinary TLS 1.3 is
  served too: who sends the data decides. The ML-KEM is
  [mlkem-native](https://github.com/pq-code-package/mlkem-native). **An `fd_host` from before
  cannot do it and is refused: update that computer first.**
- The [email inbox](../cloudflare/README.md) encrypts with both as well.
- Tried on 2026-12-29 and quantum-safe: Anthropic, OpenAI, Google, Groq, OpenRouter, DeepSeek,
  xAI, Mistral, Together, Cohere. Not yet: NVIDIA's service.

## Claude, or another service elsewhere

"AI may see: only names and visit times" is the default for every service that is not on this
computer, Ollama's cloud models included. It is not a request to the model but the
only thing the program offers it:

- It has three tools: look up *patient number, name, visit number, start, end*; add, rename or
  delete patients and book, move, set the status of or delete visits; and ask for a backup, which stays
  on this computer and which only the clinic's password starts. It gets to know the name of the copy.
- A refusal does not say why when the reason is something it may not know ("the user sees the
  reason").
- Numbers with many digits, birth dates and email addresses that you type are taken out before
  sending. **An illness that you write about is not**: write "move Doe to Friday", not why.
- Files, X-rays and dictation stay here. Tasks that need more say so and ask for a local model.
- When you change to it in the middle of a conversation it is not told what you asked a model that may see more.
  Nor does a service that may see all but contact data hear the questions in which you gave a local model a number, a
  birth date, an allergy or a file.
- Every change still waits for your yes, as with any model.

**Names and visit times at a dentist are health data too**, in law. Before using real ones:

1. Use an API key of an organization, not a Free, Pro or Max plan and not a chat window.
2. Sign the business associate agreement (HIPAA) or data processing agreement (GDPR) with the
   service. With Anthropic it belongs to an organization that is enabled for HIPAA:
   [API and data retention](https://platform.claude.com/docs/en/manage-claude/api-and-data-retention).
   Ask the service how long your model's requests are kept. For Claude Opus 5.6 and Fable 5.2
   that is 30 days.
3. If you want more than names and times to go there, "AI may see" has two more steps. They ask
   for the same agreement, and a change of the service sets it back.

Without such an agreement, use the model on this computer.

## Signing in

Initials and a PIN of 4 characters or more, kept as a salted PBKDF2 hash. From the third wrong try on everybody has to
wait before the next one: 5 seconds, then twice as long each time, up to 320. The count is in the clinic's file and is
written **before** the PIN is looked at, so neither ending the program nor pulling the plug gives a free try.
`fd_server` counts on its own: a program that guesses there does not lock the desk out.

**The first sign-in** of an encrypted clinic asks for the clinic's password. Without that anybody at the screen could
make themselves the only person who may sign in.

The **second step** is six digits from any authenticator app (RFC 6238). Setting it up shows a QR code for the phone
and the same key in letters. **Write the letters down on paper**: with them a new phone is set up. Each code counts
once, and the clock of the computer has to be right to half a minute. Who has lost phone and paper gets a new PIN from
a colleague (`A`, "Sign-in: add a person or reset a PIN"), which takes the phone off; the audit log notes it. If
nobody can sign in any more, nobody is let in: have two people with a sign-in.

**Your own PIN is asked for once more** where somebody at a screen that you left open could do lasting harm: adding or
removing a sign-in, setting up a phone or taking it off (that wants its digits too), the clinic's settings (the second
copy could go to a stick), the accounts for text messages and insurers, the first encryption, a packed copy, bringing one in, deleting everything. A wrong one
locks the screen and is in the audit log. When the screen locks, a form with a PIN, a password or a key in it is
closed and not kept for whoever signs in next.

The keys of the phones lie in the clinic's file, so they are as safe as its password. They do not protect that file: the
encryption does.

## Deleting everything

`F11`, last line: "NUKE DATABASE". All records go, in the file itself too: it is written anew without them. Sign-ins,
settings, the audit log, the copies and the patients' folders stay, and numbers of patients go on where they were, so
that nobody gets a folder of somebody else.

It takes all of these, checked in `fd_nuke()` in `src/storage/parts/store_people.c` and not only on the screen:

- a person who is signed in, with a PIN that is **at least a day old**. Else whoever finds a clinic without PINs open
  makes one and goes on;
- six digits that the program makes up when the window opens. They count once, for two minutes, so nothing recorded,
  pasted or dictated can hold them;
- that person's PIN, the password of an encrypted clinic, and the digits of the phone where there is a second step;
- a second `Enter` under the number of patients and visits, not sooner than 0.8 seconds after it;
- a copy, `backups/...before-nuke-DATE.db`, that was read back and compared, and nothing saved by anybody since. It
  never expires.

A mistake in any of them ends the attempt, a wrong PIN or password locks the screen, and all is noted. The AI has no
such operation, neither do `fd_server` nor `fd_chat`, and there is no option of the command line for it. To have it
all back: `fd_tui --restore` with that copy. **It is therefore no way to destroy data for good**: for that, delete the
folder `backups`, the second copy and the patients' folders as well.

## Text messages and insurance checks

Nothing is connected until somebody enters an account (`A`, "Text messages" and "Insurance checks"). After that:

- **A person sends each one**: `F5`, `Enter`, "Look at it and send it". The form shows all that leaves and to whom.
  The AI can put a message on the list, it cannot send.
- **Never twice by itself.** The mark that it was tried is on the disk before it is sent. When the answer does not
  come, the Outbox says "may have been sent", and the decision is yours.
- **Text messages** go through [Twilio](https://www.twilio.com/docs/messaging/api/message-resource) or a service that
  speaks its language, only to patients whose "Patient agreed" stands on yes. When a patient has answered STOP, it
  goes back to no.
- **Insurance, USA**: the X12 270/271 question about dental cover, through
  [Stedi](https://www.stedi.com/docs/api-reference/healthcare/post-healthcare-eligibility). It gets name, birth date,
  member number and the clinic's NPI. **Elsewhere**: `CoverageEligibilityRequest` of HL7 FHIR R4 at the address that
  the insurer or the country's gateway gives you. Many countries have a profile and a registration of their own on top
  (NPHIES in Saudi Arabia, for one): that one is not built in. Where there is no such service the desk goes on
  checking by phone or portal.
- **What the insurer says is shown first** and saved when you confirm it.
- The keys of the accounts lie in the clinic's file. The AI cannot read them, and they never stand in a command line.
- Before the first real patient, sign the agreement of the service: in the USA the BAA. At Twilio that takes their
  [Security or Enterprise Edition](https://www.twilio.com/en-us/hipaa). A text message itself is not encrypted on its
  way to the phone: a time and a place, never a diagnosis.

`Ctrl+X` and the quantum-safe connection hold here too.

## The switch

`Ctrl+X` cuts what is being sent and leaves a mark, `frontdesk.db.offline`, that all programs of
FrontDesk look for before each connection: the agent, dictation, `fd_host` started from here,
`fd_chat`, `mail_sync.py`. It works on the lock screen too, where only somebody who signs in can
connect again. Models on this computer go on working. The audit log notes both.

It is no firewall. Other programs on the computer are not affected, and neither is an `fd_host`
that somebody started by hand for another clinic file or on another computer.

## What this does not protect from

- **Somebody at the open program, or a virus on this computer.** While FrontDesk runs, the key is in its memory,
  behind the lock screen too. A file that you look at lies readable in `patients/.open` until the program ends.
- **What was once written readable.** A disk can keep pieces of deleted files, SSDs above all. Turn on the computer's
  disk encryption as well (BitLocker, LUKS, FileVault). It also covers sleep mode, swap and the original files from
  the X-ray device.
- **Somebody who can use this computer's account.** They can delete or copy the files without FrontDesk: encrypted
  ones stay closed to them, but only a copy on another disk brings back what was deleted. No program can prevent that.
  FrontDesk reminds: the alerts (`F2`, "Backup") stay until there is a [second copy](backup.md#the-second-backup) on
  another disk, not older than three days. A disk that is plugged in for the copy only is out of their reach as well.
- **A clock that somebody sets forward** shortens the wait after a wrong PIN. Setting it takes an administrator on
  Windows, Linux and macOS.
- **Older data put in place of the file.** A page that was made up is noticed. A complete older file is not, and neither are
  single pages out of one: a sign-in that was removed can come back that way. A patient's encrypted file does not open in
  another patient's folder, unless it was encrypted before 2026-12-31.
- **A forged server with a quantum computer.** Certificates are still signed the classical way everywhere on the
  internet. That matters only once such a computer exists: a signature cannot be broken afterwards.
- **`fd_server` on a network.** Whoever connects signs in like at the screen, before anything else is read, and it
  does not start while nobody has a sign-in. But it listens on this computer only, and the PIN is not encrypted on its
  way: from another computer only through a TLS proxy.
- The agent cannot read the encrypted files of patients, a model on this computer neither.
- macOS: its own curl may not be able to do quantum-safe connections. The program then sends nothing and says so;
  `README.txt` in the package has the way round.
- **Nobody outside has reviewed this.** Before real patients, have it done: [for the reviewer](#for-the-reviewer).

- **Windows: a DLL in the programs' own folder.** One that lies beside `fd_unified.exe` among the downloads, or in the folder
  that FrontDesk is started from, is not loaded. In `%LOCALAPPDATA%\fd-unified`, or beside `fd_chat.exe` and `fd_server.exe`,
  it is, but whoever can write there can swap the programs as well. So keep those two in the folder that they came in.

## For the reviewer

What would hurt a clinic most, and where it would have to be stopped. Each line is a claim to break.

| claim | stands in | its test |
|---|---|---|
| Without password or code nothing of the clinic can be read: file, `-wal`, copies, patients' files | `src/storage/fd_vault.c` | `test_vault.c` |
| Encryption cut off at any single write loses nothing | `fd_vault.c`, `settled` and what calls it | `test_vault.c`, at each write |
| A copy from a stranger cannot bring code along, nor harm the clinic when it is damaged | `parts/store_copies.c`, `fd_vault_unpack` | `test_vault.c`, `test_domain.c` |
| A PIN cannot be guessed, by restarts or through `fd_server` either | `parts/store_people.c`, `fd_staff_sign` | `test_domain.c`, `test_lan.c` |
| Nothing but a signed-in person with all five proofs deletes everything | `parts/store_people.c`, `fd_nuke` | `test_vault.c`, `test_tui.c` |
| A model, however hostile, changes nothing without a yes, and with a yes only what was shown | `parts/agent_loop.c`, `plan_calls`, `call_change` | `test_safety.c` |
| It makes no backup without the clinic's password, which it never sees and which says yes to nothing else | `parts/agent_loop.c`, `run_backup`, `alone`; `fd_agent_pass` | `test_vault.c`, `agent_asks`; `test_tui.c`, `test_sealed` |
| Its SQL cannot read sign-ins, keys or contact data, and cannot write | `parts/store_query.c` | `test_agent.c`, `test_safety.c` |
| A service elsewhere can only get names and visit times | `parts/agent_ops.c`, `few_op`, `few_result` | `test_agent.c`, `test_outside` |
| Nothing goes out while disconnected, nothing without ML-KEM | `src/client/fd_net.c` | `test_tui.c`, `test_net`; `tools/check_pqc.sh` |
| A stranger on the network gets nothing out of `fd_host` or `fd_server`, and cannot stop them | `src/net/` | `test_host.c`, `test_lan.c` |
| Windows: a DLL planted beside `fd_unified.exe`, or where a program is started, is not loaded | `tools/fd_launcher.c`, `fd_net.c`, `dll_no_cwd` | `test_tui.c`, `test_net`; `tools/make_bundle.py`, `load_flags` |
| A damaged document, X-ray or answer cannot write past the end of memory | `src/client/fd_doc.c`, `fd_dentcpu.c`, `fd_json.c` | `test_work.c`, `test_clinical.c`, `test_chat.c` |

Build and run the tests: [development.md](development.md). A clinic to attack: `make seed`. What was found so far and
by whom: [security-audit-2026-12.md](security-audit-2026-12.md); all of it by the same hand that wrote the program.
Not looked at with AddressSanitizer since 2026-12-29. Third-party code: `third_party/` (SQLite3 Multiple Ciphers, Mbed
TLS, mlkem-native), `curl`, `llama.cpp`, `transcribe.cpp`.

## Where to look

`include/fd_vault.h`, `src/storage/fd_vault.c` (disk) - `src/client/fd_net.c` (connections, switch) -
`fd_agent_outside()` in `src/client/fd_agent.c`, `few_op` in `parts/agent_ops.c` (what a service gets) -
`src/client/fd_send.c` (text messages, insurers) - `third_party/mbedtls/library/fd_mlkem.c` (ML-KEM in `fd_host`) -
`tests/test_vault.c`, `test_outside()` in `tests/test_agent.c`, `tests/test_host.c`, `test_net()`, `test_sealed()` and
`test_safe()` in `tests/test_tui.c`.
