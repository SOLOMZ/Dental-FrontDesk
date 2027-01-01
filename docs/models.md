# Models: for the agent, for speech, and for other computers

FrontDesk runs the models itself, on this computer; nothing else has to be installed. Only the model files (`.gguf`) come
separately. A service elsewhere, or [another computer of the clinic](#one-good-computer-for-all-fd_host), can do
the same work. Which model is good at what, measured: [llm-chat.md](llm-chat.md#recipes-which-model-for-what). What a
service gets to see: [security.md](security.md#claude-or-another-service-elsewhere).

| memory of the computer | for the agent | for speech |
|---|---|---|
| 2 GB | a service, or another computer | a small streaming model such as [Moonshine Streaming Tiny](https://huggingface.co/handy-computer/moonshine-streaming-tiny-gguf) (50 MB, English), on the processor alone |
| 8 GB | a 2B model (Qwen3.5 2B) | the same, or a service |
| 16 GB, or a graphics card with 4 GB | up to 9B, partly on the card | any; the two take turns in memory |

FrontDesk itself takes about 10 MB (4 MB on Linux).

## The agent's model on this computer

Nothing else has to be installed or started: `F7`, then `O`, provider "built-in" (the
default for a new clinic). It runs any language model in a `.gguf` file.

| setting | |
|---|---|
| Model file | `←` `→` go through the models found in `models` in your user folder, LM Studio's folder, `D:/MODELS` and `models/` beside the programs (on Windows that is `%LOCALAPPDATA%\fd-unified\models`, not the folder of `fd_unified.exe`); or type a path. Left alone, it takes the largest one of at most two fifths of the computer's memory |
| Context | how much of a conversation it can hold: 16384 tokens as a rule |
| Runs on | the graphics card as far as it fits and the processor for the rest, or the processor only |

It loads when you open the agent, and has read its instructions before you finish typing.
**Speech and the agent take turns in memory.** `Ctrl+R` listens at once, while the agent's
model makes room; as soon as your words are in the agent's line, speech ends and the
agent's model loads again. When both fit side by side, both stay. After words for a form or
a search speech stays, because the next field may be spoken too. Without a question for half
an hour the model leaves the memory by itself, and it ends with FrontDesk, even after a crash.
Only FrontDesk can talk to it: it listens on this computer alone, with a new key every time.

It reads its instructions only once: `model-cache` beside the database keeps them for the next start
(up to 300 MB, no patient in it, may be deleted). [What makes it fast](performance.md).

"Model options" has the rest: temperature, top-p, top-k, min-p, repeat, frequency and
presence penalty, seed, longest answer, layers on the graphics card, threads. Each line says
what it does and what is usual; a line without a number is not sent at all. Models we have
tried come with [their own recipe](llm-chat.md#recipes-which-model-for-what). Those a
provider does not know are greyed out.

### Why llama.cpp and not vLLM

Looked at on 1 January 2027, from their documentation and published measurements. vLLM itself was not run.

| | llama.cpp (built-in) | vLLM |
|---|---|---|
| one question at a time, as at a front desk | as fast: [the same on three cards](https://computingforgeeks.com/ollama-vs-vllm-vs-llama-cpp/), ["comparable"](https://developers.redhat.com/articles/2025/09/30/vllm-or-llamacpp-choosing-right-llm-inference-engine-your-use-case) | as fast |
| many questions at the same moment | grows little | many times faster |
| runs on | Windows, Linux, macOS, with or without a graphics card | [Linux; not on Windows itself](https://docs.vllm.ai/en/stable/getting_started/installation/gpu/), and it needs Python |
| models in one `.gguf` file | its own format | ["highly experimental and under-optimized"](https://docs.vllm.ai/en/stable/features/quantization/gguf/) |

So the built-in one stays. vLLM pays on a Linux computer with a large card (the 9B as published takes about 18 GB) where many ask at
once. FrontDesk on that computer can use it, provider `vllm`:

```
vllm serve Qwen/Qwen3.5-9B --served-model-name local --host 127.0.0.1 --port 8000 --max-model-len 16384 \
  --reasoning-parser qwen3 --enable-auto-tool-choice --tool-call-parser qwen3_coder --language-model-only
```

`local` is the name FrontDesk asks for, or type the model's own in the settings. Without `--host` the whole network can reach it. Keep
port 8000: by it FrontDesk knows that the limit for thinking has another name there. Not tried against a running vLLM yet.

## Speech to text

`Ctrl+R` begins, `Ctrl+R` or `Enter` ends, `Esc` drops it. The words go into the line
that has the focus, or to the agent; nothing is sent or saved before you press
`Enter`. Settings (`F7`, then `O`), "Voice":

| Voice | what happens |
|---|---|
| automatic (default) | this computer when it has a dedicated graphics card and a speech model, else the service |
| on this computer | [transcribe.cpp](https://github.com/handy-computer/transcribe.cpp), on the graphics card or the processor |
| by a service | OpenAI, Mistral, or any address that takes OpenAI's transcription requests |

It listens for the language of the screen. For Arabic it prefers a model with "arabic" in
its name, which also serves for English where the graphics card has no room for a larger one
([measured](llm-chat.md#recipes-which-model-for-what)):
[cohere-transcribe-arabic-07-2026](https://huggingface.co/handy-computer/cohere-transcribe-arabic-07-2026-gguf),
the conversion of [Cohere's model](https://huggingface.co/CohereLabs/cohere-transcribe-arabic-07-2026)
that transcribe.cpp reads (`Q5_K_M`: 1.8 GB).

"Speech file" names a `.gguf` model; empty means the first one found in `models/` beside
the programs, `D:/MODELS`, or `models` in your user folder, which is the simplest place. A model that writes while you
speak (Voxtral Mini Realtime, Moonshine Streaming) shows its words at once; others, and
cards without enough free memory for that, write after you stop. The key for a service is
kept for the session only; `OPENAI_API_KEY`, `MISTRAL_API_KEY` or `FD_VOICE_KEY` keep it.
**A service receives the recording**: the warning about patient data in
[llm-chat.md](llm-chat.md) applies to speech too. `./fd_voice --check` says what
would be used and why. Linux records with `parec`, `arecord` or `ffmpeg`, macOS with `rec`
(sox) or `ffmpeg`, Windows by itself.

## One good computer for all: `fd_host`

A computer with a graphics card can lend its language and speech models to the others, on
the same network or over the internet. They need no models of their own.

1. **There**: `F7`, `O`, AI provider "built-in, and it serves the clinic's other computers",
   `Enter`. Or without a screen: `./fd_host` (Windows: `fd_unified.exe --host`). Both show a
   code such as `7KQ2M-0XJ4T-9WBNE-R3C8V-H5DYA`.
2. **On the others**: `F7`, `O`, AI provider "another computer of the clinic", type the code,
   `Enter`. They find that computer by themselves, also after its address has changed.

From **another network** type `CODE@ADDRESS`. With "Serves: this network, and the internet"
(`--internet`) the router is asked to open the port (UPnP) and the address to type is shown.
Where the router or the internet provider does not allow that, a VPN such as Tailscale or
WireGuard on both computers does it, or port 8788 (TCP) forwarded by hand.

- It listens on every network of the computer, port 8788 (TCP, and UDP to be found);
  `--port N` takes another. The first time, the firewall has to allow it: Windows asks;
  on Linux for example `sudo ufw allow 8788`.
- Everything is encrypted (TLS 1.3, quantum-safe between computers with this version of
  FrontDesk; an older `fd_host` is refused, update it first). The code is the proof on both sides: its first part is the
  fingerprint of that computer's key, so nobody can pose as it, and its last part is the
  password. Whoever has the code can use the models, not the clinic's data.
  `fd_host --new-code` shuts everybody out.
- Speech and the language model take turns in its memory as on a single computer: a
  dictation waits for answers being written, and the language model comes back before it is
  asked for. Questions of several computers are answered one after the other.
- Other programs can use it as an OpenAI-shaped server: `https://ADDRESS:8788/v1`, with the
  last ten letters of the code as the key, if they accept a certificate of our own.
- In a terminal: `fd_chat --model host:CODE` or `host:CODE@ADDRESS`.

To have it start with a Linux computer, save this as `~/.config/systemd/user/fd_host.service`
and run `systemctl --user enable --now fd_host && loginctl enable-linger`:

```ini
[Service]
ExecStart=%h/frontdesk-linux-x86_64/fd_host
Restart=on-failure
[Install]
WantedBy=default.target
```

`./fd_host --show-code` prints its code.
