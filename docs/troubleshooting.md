# When something does not work

## Starting and signing in

| what you see | why, and what to do |
|---|---|
| "That does not open it" at the start | The clinic's password, not your PIN. If it is lost, type the recovery code instead. Without both nobody can open it, neither can we. |
| It waits after a wrong PIN | From the third wrong try on each one waits longer, up to five minutes. Starting the program again does not shorten it. |
| The six digits are refused | The clock of this computer or of the phone is wrong by more than half a minute; or these digits were used already: wait for the next ones. |
| The phone is lost | `A`, "Sign-in: a second step with your phone" with the key you wrote down, or a colleague gives you a new PIN, which takes the phone off. |
| Nobody can sign in | Nobody is let in, on purpose. Have two people with a sign-in. |
| The database "is from a newer FrontDesk" | Another computer or package has already updated it. Install the same version here. |
| The database is damaged | [Get back the last copy](backup.md#getting-a-copy-back). The damaged file is kept. |
| Windows: "protected your PC" | The program is not signed. "More info", "Run anyway", if you trust where you got it. |
| macOS refuses to open it | `xattr -dr com.apple.quarantine .` in the unpacked folder. |

## On the screen

| what you see | why, and what to do |
|---|---|
| Boxes or question marks | The font has no such letters. Arabic: DejaVu Sans Mono or Cascadia Mono in the terminal's settings. |
| Arabic letters stand apart or backwards | The terminal turns the line as well, or does not. `F11`, "Language", choose Arabic again and answer whether the sentence stands the right way. |
| "Please make this window larger" | It needs 80 x 24; side panels come from 100 columns on. |
| Wrong or missing colours | `FD_COLORS=256` before starting, for terminals without 24-bit colour. |
| Too little contrast, or an odd theme | `F11`, "Colours": `←` `→` go through the themes. |
| DISCONNECTED at the top | Somebody pressed `Ctrl+X`. The same key connects again; on the lock screen sign in first. |
| NO BACKUP TODAY | The folder `backups` cannot be written, or the disk is full. |
| NO SECOND COPY | The other disk is not plugged in, or its folder is gone: `F11`, "Second copy". |
| "This visit was just changed elsewhere" | Another desk was faster. The screen shows the new state: look, and do it again if it is still right. |
| DATABASE ERROR | The file could not be read just now. If it stays, close the program and look at the disk. |

## The agent and speech

| what you see | why, and what to do |
|---|---|
| No model | Put a `.gguf` file into a folder `models` in your user folder (LM Studio's folder is found too), or name it in `F7`, `Esc`, `O`. |
| The model does not start | Not enough memory, most often. The message names the amount: take a smaller model or context, or [another computer](models.md#one-good-computer-for-all-fd_host). |
| It is slow | `O` shows how much is on the graphics card. A smaller model that fits completely is faster than a large one that does not. |
| A service refuses the connection | Its server cannot do quantum-safe connections ([which can](security.md#on-the-way)), or the key is wrong: the message says which. |
| It says that it may not know something | A service elsewhere gets only names and visit times. Use a model on this computer for such questions. |
| It does not save anything | It waits for your `Y`. Or it says why the change is refused. |
| No sound is recorded | Windows: Settings, Privacy, Microphone. Linux: `parec` or `arecord` has to be there. `./fd_voice --check` tells what it finds. |

## The other computer is not found

`fd_host` and the other computers have to be in the same network, and the firewall has to let port 8788 through: Windows asks
at the first start, choose private networks. Then the code: `fd_host --show-code`. Without the search, type the address in
front of the code: [models.md](models.md#one-good-computer-for-all-fd_host).

## X-rays

It reads whole-jaw films only, as grayscale DICOM that is not compressed (`gdcmconv --raw` unpacks others), up to 32
million pixels and 96 MB, or as a square picture of raw 16-bit values. PNG and JPEG are not read: export the film from
the X-ray program as DICOM. `FD_ENGINE=cpu` keeps it off the graphics card when a driver makes trouble.

## For a report

What you did and what the screen said. **Never send a database, a copy or a screen with real patients.** Try whether it
happens in the made-up clinic too: `fd_seed`, then `fd_tui --db demo.db`.
