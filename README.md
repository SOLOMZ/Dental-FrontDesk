![App Dashboard Screenshot](images/logo.jpeg)

# Dental FrontDesk

The front desk of a dental clinic, in a terminal: visits, patients, insurance, referrals, money, stock, periodontal charts,
hints on X-rays, and an agent that does the work when you tell it what you want. English and Arabic.

- **Small.** About 10 MB of memory; it runs on a computer with 2 GB. Windows, Linux and macOS.
- **Yours.** Everything is in one encrypted file on your computer. The agent's model runs there too, and nothing leaves the
  building unless you choose a service. `Ctrl+X` disconnects everything at once.
- **Careful.** No room is booked twice. Every change is in an audit log that shows if somebody has altered it. The agent changes
  nothing without your yes.

> Still work in progress, experimental software.
> [What is still open](docs/production-readiness.md).

## Start

Download the package for your system from this project's releases, unpack it and start `fd_unified.exe`, `./frontdesk` or `./FrontDesk.command`. It asks for the
language, a sign-in and a password; then `A` lists everything you can do and `?` shows the keys.
[Installing, and the first start](docs/install.md).

To look around in a made-up clinic, from the source ([what it needs](docs/development.md#building)):

```bash
make -j8
make seed
./fd_tui --db demo.db
```

## Models to download

Visits, patients and everything else work without a model. Only the agent and dictation need one, and they do not come with
the program. Download the `.gguf` file, put it into a folder named `models` in your user folder, and FrontDesk finds it.

| for | your computer | file |
|---|---|---|
| the agent (`F7`) | 8 GB of memory | [Qwen3.5 2B](https://huggingface.co/lmstudio-community/Qwen3.5-2B-GGUF), `Q4_K_M`, 1.3 GB |
| | 16 GB, or a graphics card with 4 GB | [Qwen3.5 9B](https://huggingface.co/lmstudio-community/Qwen3.5-9B-GGUF), `Q4_K_M`, 5.6 GB |
| dictation (`Ctrl+R`), Arabic and English | a graphics card with 4 GB | [Cohere Transcribe Arabic](https://huggingface.co/handy-computer/cohere-transcribe-arabic-07-2026-gguf), `Q5_K_M`, 1.8 GB |
| dictation, English only | 2 GB of memory | [Moonshine Streaming Tiny](https://huggingface.co/handy-computer/moonshine-streaming-tiny-gguf), 50 MB |

Without a graphics card, dictation also needs "Voice" set to "this computer" (`F7`, then `O`). Instead of a model you can
use a service with your own key, but it then receives what you say or write. [More about models](docs/models.md).

## Documentation

| | |
|---|---|
| Using it | [guide](docs/user-guide.md) · [the agent](docs/llm-chat.md) · [models](docs/models.md) · [X-rays](docs/unified-client.md) · [copies](docs/backup.md) · [when something does not work](docs/troubleshooting.md) |
| Safety | [what is protected, and what is not](docs/security.md) · [before real patients](docs/production-readiness.md) · [reviews so far](docs/security-audit-2026-12.md) |
| Looking up | [options, variables, files, tables, operations](docs/reference.md) |
| Changing it | [how it fits together](docs/architecture.md) · [building, testing, packing](docs/development.md) · [which file for which change](AGENTS.md) · [measurements](docs/performance.md) |

Everything: [docs/README.md](docs/README.md).

## What is in this folder

| | |
|---|---|
| `src/`, `include/`, `tests/` | the program and its tests: about 35,000 lines of C11, and 9,000 of tests |
| `docs/` | the documentation |
| `tools/` | packing, checks, the mailbox's local side |
| `third_party/` | SQLite, Mbed TLS, curl, as they came |
| `knowledge/`, `dentharness/` | the dental knowledge, and the X-ray engine for graphics cards |
| `cloudflare/` | an encrypted mailbox for the clinic, optional |

## Licence

[MIT](LICENSE), with these exceptions:

- **The X-ray model**, `dentharness/dentnet_v1.dnet`, was trained on [DENTEX](https://zenodo.org/records/7812323), whose films carry
  two licences that contradict each other (CC BY 4.0, and CC BY-NC-SA 4.0, which forbids commercial use). Use it for research and
  teaching only, and ask the authors of DENTEX before any commercial use.
- **What others made**, in `third_party/` and `fonts/`, keeps the licence that lies beside it.
