# Copies of the clinic, and getting one back

| copy | made | kept | holds |
|---|---|---|---|
| **daily**, `backups/` beside the clinic | at the first start of a day, and at midnight | the newest 14 | the database and its key file |
| **"Back up now"** (`A`), same folder | when you ask, or [the agent](llm-chat.md#what-it-can-do) does and you type the clinic's password | for ever | the same |
| **second backup**, on another disk | after each of the above, and at every start | 14, files of patients for ever | the database, its key file, the patients' files |
| **packed copy**, `frontdesk-DATE.fdz` | when you ask (`A`) | where you put it | the database, one small file with a key of its own |

A copy of an encrypted clinic is encrypted too. `NO BACKUP TODAY` on the screen means that the daily one failed;
`NO SECOND COPY` that the other disk is missing. The alerts (`F2`, "Backup") tell when there is no second copy at all,
when it is on the same disk as the clinic, or older than three days.

## The second backup

**The daily copies are on the clinic's own disk: when it dies, they go with it.** `A`, "Rooms, lock, second backup,
phone for all" (or `F11`, "Second copy"), and the path of a folder on a USB disk or a network drive. From then on
`frontdesk-copy-encrypted` there gets the 14 copies and the patients' files.

- Only what is new or changed is copied, beside your work.
- Files of patients that you delete here stay there. Remove what you must no longer keep yourself.
- The copy of a clinic that is not encrypted goes to `frontdesk-copy`, and whoever finds that disk can read it.

## A packed copy to take along

`A`, "Packed copy to take along": one file with the whole clinic, about a quarter smaller than `xz -9` makes it.

1. The program makes a key, six groups of letters (or type your own, 10 characters or more). Write it down: it is shown once.
2. It asks for the key again, from your paper. Nothing is written before that is right.
3. It packs (about 2 seconds for each megabyte), opens the result once to see that it can be read, and says where it is.

`A`, "Bring in a packed copy" opens one with its key, on any computer, and shows how many patients and visits it holds.
Only then does it take the clinic's place; the present file is kept beside it as `frontdesk.db.before-restore-DATE`. The
program ends after that: start it again. The password stays the one of this computer; who may sign in comes from the copy.

**The patients' files are not in it**, and those of another computer cannot be opened with it: they are encrypted with a key that
each clinic makes for itself. To move with them, [copy the whole folder](install.md#another-computer).

## Getting a copy back

Close FrontDesk everywhere, then in a terminal:

```
fd_tui --db frontdesk.db --restore backups/frontdesk-2026-12-30.db
```

It checks the copy first, makes a new file of its records beside the clinic, and only then lets that take the clinic's
place; the present file is kept. Only records come along: the addresses and keys of the AI, of text messages and insurers and
the folder of the second copy stay as this computer has them, so on a new one **enter them again**. If the copy has another
password than this computer, the copy's counts from then on; the key file from before is kept beside it. On a new
computer it asks for the password when the `.key` file lies beside the copy, and otherwise for the recovery code.
A packed copy goes the same way, with its key in `FD_PACK_KEY`.

**Try it once before you need it**, into another file: `--db try.db --restore COPY`.

## Without a screen

```
fd_tui --db frontdesk.db --backup COPY.db      # also while the program is in use
FD_PACK_KEY=... fd_tui --db frontdesk.db --backup COPY.fdz
```

Without `FD_PACK_KEY` a key is made and printed. An encrypted clinic wants its password in `FD_DB_PASSWORD`. Exit code 0
means that the copy is there and could be read.

## Starting anew

Everything deleted, but sign-ins, settings and the audit log kept: the last line of `F11`, with
[what guards it](security.md#deleting-everything). Or close the program and move `frontdesk.db` away, with its `-wal`,
`-shm` and `.key`.
