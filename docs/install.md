# Installing FrontDesk

It needs a computer with 2 GB of memory, a terminal of 80 x 24 characters or more, and no other
program. A model for the agent or for speech needs memory of its own: [models.md](models.md).

## The packages

| package | runs on | start |
|---|---|---|
| `frontdesk-windows-x86_64.zip` | Windows 10, 11 | `fd_unified.exe` |
| `frontdesk-linux-x86_64.tar.xz`, `-arm64`, `-armv7` | any Linux, small boards too | `./frontdesk` |
| `frontdesk-macos-x86_64.tar.xz`, `-arm64` | macOS 11 or later | `./FrontDesk.command` |

Unpack it anywhere and start it. Nothing is installed, no administrator is needed.

- **Windows**: `fd_unified.exe` holds everything. The first start unpacks it to `%LOCALAPPDATA%\fd-unified`
  (147 MB); later starts only look whether something is missing or changed.
- **Linux**: the programs need no libraries and bring their own `curl`. The model on this computer needs glibc 2.34
  or later (Ubuntu 22.04, Debian 12) with `libgomp1` and `libssl3`, and `libvulkan1` for a graphics card.
- **macOS**: the programs are not notarized and have never run on a Mac. After a download, run
  `xattr -dr com.apple.quarantine .` in the unpacked folder once.

There is no `llama.cpp` for 32-bit ARM or for Macs with an Intel processor: there the agent needs a service or
[a model on another computer](models.md#one-good-computer-for-all-fd_host).

## The first start

It asks for four things, in this order:

1. **The language**, English or Arabic. `F12` changes it at any time.
2. **A sign-in**: your initials (2 to 4 letters) and a PIN of 4 characters or more. `Esc` skips it, and then nobody
   has to sign in. Make one: without it anybody at the screen can look, and can make the first one themselves.
3. **A password for the clinic**, 10 characters or more. It encrypts everything on the disk and cannot be skipped.
4. **The recovery code** is shown. Write it on paper: without password and code nobody can read the data again.

Then the program is empty: `N` adds a patient, `B` books a visit. To look around first, without touching the
clinic, use the made-up one (`make seed`, then `./fd_tui --db demo.db`).

**Next, before the first real patient:**

- `F11`, "Second copy": a folder on a USB disk or a network drive. Until then every copy lies on the same
  disk as the clinic, and the alerts (`F2`) say so.
- A second person with a sign-in, so that a forgotten PIN locks nobody out for good.
- `F11`, "Rooms": how many chairs there are, 1 to 8.
- `A`, "Provider: add or rename": the dentists and hygienists.
- [production-readiness.md](production-readiness.md): what only you can decide.

## Where the data is

| | folder |
|---|---|
| Windows | `%LOCALAPPDATA%\fd-unified` |
| Linux | `~/.local/share/frontdesk` |
| macOS | `~/Library/Application Support/FrontDesk` |

`--db FILE` uses another clinic. What each file there is for: [reference.md](reference.md#files).

## A new version

Close FrontDesk, make a copy (`A`, "Back up now"), unpack the new package over the old one, start it. The
database is brought up to date by itself. An older FrontDesk does not open it again after that.

## Another computer

**With everything, patients' files too**: close FrontDesk, copy the whole [data folder](#where-the-data-is) to the same place
on the other computer, and only then start it there. Password and sign-ins stay the same.

**The records only**: `A`, "Packed copy to take along" writes them into one small encrypted file; `A`, "Bring in a packed copy" on
the other computer opens it with its key. Sign-ins come from the copy, the password stays the one of that computer.
Files of patients cannot follow this way: they are encrypted with a key that each clinic makes for itself.

## Removing it

Delete the unpacked programs, and the data folder above if the records may go too (on Linux and macOS also
`~/.local/state/frontdesk`, the key of `fd_host`). Copies on a second disk stay.
