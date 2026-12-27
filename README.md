# Supertitle

Real-time captions for whatever your computer is playing (videos, calls, streams), **fully offline**,
for GNOME on Wayland, in the spirit of Windows 11 Live Captions.

*Supertitles* are the captions projected above the stage at the opera: Supertitle keeps live
captions above everything on your desktop, fullscreen videos and games included.

> Versione italiana: [README.it.md](README.it.md)

![The caption box with three lines of English captions under a scene of the short film Tears of Steel, next to the Supertitle preferences window](docs/screenshot.png)

<sub>Video: *Tears of Steel* (CC BY 3.0) Blender Foundation, [mango.blender.org](https://mango.blender.org).
Background: GNOME wallpaper "balls" (CC BY-SA 3.0).</sub>

- **Immediate text** about 0.4 s after the words are spoken, **corrected text** within about 2 s.
- **Offline and private:** audio never leaves the computer; the service runs without network access.
- **Languages:** Italian, English and the other European languages supported by both models, or
  *Automatic*, which follows language changes (for example an English video after an Italian one).
- **System audio, microphone or both:** captions for what the computer plays, for the default input
  (a person speaking in the room, your own voice), or for both together. With *System and
  microphone*, what the speakers play is removed from the microphone (echo cancellation), so it is
  not captioned twice.
- **Transcripts (optional):** each session saved as an `.srt` file with times and a plain `.txt`
  file, in `~/Documents/Supertitle/` (your documents folder).
- **GNOME integration:** a *Captions* toggle in Quick Settings and a caption box that stays above all
  windows, fullscreen ones included. Drag it to move it; drag its bottom right corner to resize it.
- **GPU or CPU:** works on Vulkan (tested on an AMD Radeon RX 480 with Mesa RADV) or on the CPU alone.

Status: personal project, developed and tested on Fedora 45 / GNOME 51. Feedback welcome.

> **CPU load.** Speech recognition runs continuously while captions are on. With the default
> settings it takes about **2 cores** of a Ryzen 7 5800X (8 cores, 2020) plus 20% of a mid-range
> GPU; without a GPU, about 3.5 cores. On older or low-power computers (laptops, 4-core CPUs)
> this can be too much: see [Hardware requirements](#hardware-requirements) for lighter settings.

## How it works

```
 system audio ──► PipeWire monitor ──► pw-record ──► supertitled ──► D-Bus ──► GNOME Shell extension
 (default output)                                    │                           (toggle + caption box)
                                                     ├─ Nemotron 3.5 ASR Streaming 0.6B  → immediate text
                                                     └─ Parakeet TDT 0.6B v3 (sliding window) → correction
```

- **Capture:** the monitor of the default audio output, through `pw-record` (PipeWire). It follows
  output changes (speakers, Bluetooth headphones, HDMI…) and does not alter playback or volume.
  With *Audio Source: Microphone* it captures the default input instead (and follows its changes);
  GNOME then shows its microphone-in-use indicator. With *System and microphone* it captures both
  and adds them up; first, PipeWire's echo canceller (`libpipewire-module-echo-cancel`, WebRTC)
  removes from the microphone what the default output plays. The service runs it in a process of its
  own while captions are on, without changing your PipeWire configuration; meanwhile an extra input,
  *Supertitle echo-cancelled microphone*, appears in the sound settings. With headphones there is no
  echo and the canceller costs almost nothing. When someone in the room and someone in the audio speak
  at the same time, words can be lost. Pauses are detected from exact digital silence for system
  audio and from the signal level (relative to the estimated background noise) when the microphone
  is used; during pauses the engine stops working, which saves CPU.
- **Engine:** [NeMo-Speech.cpp](https://github.com/NVIDIA/NeMo-Speech.cpp) (ggml), built from source.
- **Immediate text:** NVIDIA Nemotron 3.5 ASR Streaming 0.6B, a true streaming model (160 ms steps).
- **Correction:** NVIDIA Parakeet TDT 0.6B v3 re-transcribes a sliding window (up to 15 s, every
  second) and confirms words two consecutive passes agree on (local agreement).
- **Service:** `supertitled`, a systemd user service started on demand over D-Bus; it exits when
  captions are turned off, freeing RAM and VRAM.

## Compared with other Linux projects

Two other open-source projects bring live captions to Linux. Both are good at what they aim for;
this one aims at a specific gap: captions that work properly **on GNOME under Wayland**, in
languages other than English, with streaming speech recognition. Compiled in December 2026 from
the projects' own pages:

| | **this project** | [LiveCaptions](https://github.com/abb128/LiveCaptions) (abb128) | [Live Translation](https://github.com/fmadore/Live-translation) (F. Madore) |
|---|---|---|---|
| Speech recognition | streaming Nemotron 3.5 + Parakeet correction | April ASR (LSTM transducer) | Whisper or Cohere Transcribe (local), or cloud services |
| Languages | Italian, English, 25 European languages, automatic | English only | Whisper: 99 languages |
| Offline | always; the service has no network access | always | local models or cloud (own API key) |
| Published accuracy / latency | WER 2.6% (Italian), text in 0.4 s, corrected in 1.8 s | not published | not published |
| GPU | Vulkan (optional) | not used | Vulkan helper (optional) |
| GNOME on Wayland | GNOME Shell extension: box drawn by the shell, above fullscreen windows; Quick Settings toggle | window kept on top through a separate GNOME/KDE extension | "X11 first", Wayland not yet tested; GNOME ignores always-on-top on Wayland |
| Other desktops and systems | GNOME only | Linux desktops, macOS build | Windows, macOS, Linux (beta) |
| Distribution | rpm (Copr), source | Flatpak (Flathub) | deb, rpm, AppImage; Windows and macOS stores |
| Translation, transcript export | no translation; transcripts as SRT and TXT (opt-in) | history export | translation, export (TXT, SRT, WebVTT) |
| Microphone | yes (system audio, microphone, or both with echo cancellation) | yes | yes |
| License | GPL-3.0-or-later | GPL-3.0 | MIT |

The trade-off: higher accuracy and true streaming cost more CPU than LiveCaptions (see
[Hardware requirements](#hardware-requirements)), and only GNOME is supported.

## Compared with Windows 11 Live Captions

Windows 11 has built-in captions, which also work offline: according to
[Microsoft](https://support.microsoft.com/en-us/accessibility/windows/use-live-captions-to-better-understand-audio),
they use compact on-device versions of its Azure AI Speech models. We compared the two on the same
computer, with Windows 11 26H2 (build 26300.10253), playing the same audio files to both and
capturing the captions live (December 2026), in Italian and in American English.

### In Italian

Three samples of Italian speech from FLEURS:

- **new sentences**: 150 sentences never used while developing Supertitle, chosen by a rule written
  before looking at them (the first 150 new ones in the order of the archive), 37 minutes;
- **dialogue with noise**: 40 other new sentences from different speakers, one after the other, over
  a babble of 8 voices 10 dB quieter, 10 minutes;
- **development sentences**: the 40 sentences used while developing Supertitle, 10 minutes.

| Word error rate, lower is better | Windows | Supertitle 0.4.1 | Windows, with punctuation and capitalization | Supertitle, with punctuation and capitalization | sentences without errors, Windows / Supertitle |
|---|---|---|---|---|---|
| new sentences | 5.8% | **3.7%** | 14.9% | **10.2%** | 72 / **84** of 150 |
| dialogue with noise | 6.1% | **3.6%** | 16.1% | **9.1%** | 14 / **24** of 40 |
| development sentences | 4.9% | **2.1%** | 15.1% | **8.4%** | 21 / **30** of 40 |

Supertitle with its default settings; sentences without errors counted with numbers written the
same way.

The advantage comes from the Parakeet correction: the immediate text alone makes more errors than
Windows (10.9% on the new sentences). The other side of the coin: Live Captions is built into Windows
(it only downloads the language files when first turned on), while Supertitle needs about 2 CPU
cores and 1.4 GB of models.

Please read these numbers with care:

- the samples are still small: with numbers written the same way, the difference is 1.7 points on
  the new sentences (95% confidence interval from 0.9 to 2.6) and 2.8 points on the dialogue (1.4 to
  4.4);
- it is read speech in one language; the dialogue is assembled from separate recordings and the
  noise is artificial babble: real conversations, music and overlapping voices were not tested;
- the development sentences may favour Supertitle slightly; the other two samples do not;
- Supertitle 0.4.1 includes two fixes found with this comparison (a word confirmed twice, full
  stops in the middle of a sentence);
- latency was not compared.

A first test on the development sentences only, with build 26300.9711 and Supertitle 0.4.0
transcribing the file directly, gave the same picture (4.8% against 2.6%).

### In English

The same test in American English (Live Captions set to English (United States), profanity filter
off; Supertitle 0.4.2 with `language=en-US`), on two samples from the English part of FLEURS chosen
by a rule written before downloading them:

- **sentences**: the first 150 sentences in the order of the archive, 26 minutes;
- **dialogue with noise**: the next 40, one after the other, over a babble of 8 voices 10 dB quieter,
  7 minutes.

| Word error rate, lower is better | Windows | Supertitle 0.4.2 | Windows, numbers written the same way | Supertitle, numbers written the same way | Windows, with punctuation and capitalization | Supertitle, with punctuation and capitalization | sentences without errors, Windows / Supertitle |
|---|---|---|---|---|---|---|---|
| sentences | **7.0%** | 7.1% | 6.3% | **5.2%** | **12.6%** | 12.7% | 62 / **64** of 150 |
| dialogue with noise | **11.5%** | 13.7% | **9.7%** | 9.9% | **18.8%** | 20.3% | 11 / **12** of 40 |

Supertitle with its default settings; sentences without errors counted with numbers written the
same way.

In English the two are level. FLEURS writes numbers in digits, as Windows does, while Supertitle
often writes them in words ("one hundred and twenty"), which the plain rate counts as errors. With
numbers written the same way, Windows minus Supertitle is +1.1 points on the sentences (95%
confidence interval from −0.7 to +3.0) and −0.2 points on the dialogue (−2.8 to +2.2): neither
difference is significant. In the dialogue Supertitle picks up more words from the babble (22
inserted against 11).

- The English FLEURS recordings are much quieter than the Italian ones (median sentence level
  −60 dBFS against −27). At their original level Live Captions missed about two thirds of the words
  (69% word error rate, the same in two runs) while Supertitle stayed at 7.1%. So every sentence was
  brought to the level of the dialogue (−23 dBFS), a change written down before the new test; the
  table uses that version.
- Supertitle 0.4.2 includes a fix found while preparing this comparison: on some audio windows
  Parakeet skips whole sentences (a known issue of the model), and 0.4.1 lost them (20.6% on the
  dialogue, live). The fix was developed on these files too, and checked on 100 other English
  FLEURS sentences, transcribing the files directly (24.2% → 13.9% with babble, 8.1% → 8.0%
  without).
- Latency was not compared.

To repeat the test: `scripts/capture-livecaptions.ps1` (on Windows), then
`scripts/merge-livecaptions.py` and `scripts/compare-captions.py` (`--lang en` for English).

## Accuracy and resources

Measured on a Ryzen 7 5800X + Radeon RX 480 8 GB, Italian speech.

| | Word error rate (FLEURS it, 40 sentences) |
|---|---|
| immediate text only (Nemotron, 160 ms) | 8.4% |
| correction with Nemotron at 1.12 s | 6.2% |
| **correction with Parakeet (default)** | **2.6%** |

| Latency, measured end to end (played → captured → on screen) | median | 95th percentile |
|---|---|---|
| immediate text | 0.43 s | 0.76 s |
| corrected text | 1.80 s | 2.72 s |

| Configuration (real-time) | CPU | RAM | GPU busy | VRAM |
|---|---|---|---|---|
| **immediate on Vulkan + correction on CPU (default)** | ~2 cores | 0.9 GB | ~20% | 0.95 GiB |
| immediate on Vulkan + correction on Vulkan | ~0.5 core | 0.2 GB | ~45% | 1.6 GiB |
| everything on CPU | ~3.5 cores | 1.6 GB | — | — |

The first start on Vulkan takes a few seconds longer (shader compilation, cached afterwards).

## Hardware requirements

- **x86-64 CPU with AVX2** (x86-64-v3: Intel since Haswell, 2013; AMD since Excavator, 2015,
  and all Ryzen). A GPU with a Vulkan driver is optional but takes most of the load.
- **RAM:** about 1 GB with the default settings (0.2 GB if everything runs on the GPU).
- **GPU memory:** about 1 GB (1.6 GB if the correction also runs on the GPU).
- **Disk:** about 1.4 GB for the models.

Recognition must keep up with real time, all the time. Measured on a Ryzen 7 5800X (8 cores,
16 threads) and a Radeon RX 480:

| Settings (preferences) | CPU | GPU |
|---|---|---|
| immediate text on GPU, Parakeet correction on CPU (**default**, best accuracy) | ~2 cores | ~20% |
| immediate text on GPU, Parakeet correction on GPU | ~0.5 core | ~45% |
| everything on CPU, Parakeet correction | ~3.5 cores | — |
| everything on CPU, no correction | ~1.7 cores | — |

On a slower CPU, first move the correction to the GPU (*Correction Device*). Without a GPU, try
*Correction: Nemotron 1.12 s* (much lighter than Parakeet, less accurate) or no correction at
all; a higher *Immediate Text Latency* also costs less. If captions fall behind more and more,
the computer is too slow for the chosen settings.

## Software requirements

- GNOME Shell 51 on Wayland, PipeWire, systemd (user session).
- Developed on Fedora 45; other distributions should work with the equivalent packages.

Build dependencies on Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build git glslc spirv-headers-devel vulkan-headers \
    vulkan-loader-devel sentencepiece-devel glib2-devel gettext pipewire-utils
```

## Install from Copr (Fedora 45)

```bash
sudo dnf copr enable artu72/supertitle
sudo dnf install supertitle
supertitle-download-models      # once per user: the speech models, about 1.4 GB, SHA-256 verified
```

Then log out and back in (GNOME Shell only sees a newly installed extension after a new login) and
enable the extension in the Extensions app, or with
`gnome-extensions enable supertitle@artu72.github.io`. The package is built on Copr from the tagged
sources of this repository, without network access.

## Build and install

To build it yourself instead: everything installs into `~/.local`; no root access is needed after
the dependencies.

```bash
git clone https://github.com/artu72/supertitle.git && cd supertitle

# 1. the engine (only the llama.cpp submodule is needed; no git-lfs)
git submodule update --init third_party/NeMo-Speech.cpp
git -C third_party/NeMo-Speech.cpp submodule update --init llama.cpp
(cd third_party/NeMo-Speech.cpp && scripts/configure.sh vulkan-asr -B ../../build-vulkan)
cmake --build build-vulkan -j"$(nproc)"

# 2. supertitled, the extension and lc-stream
cmake -S . -B build-lc-vulkan -G Ninja -DNEMO_BUILD_DIR=build-vulkan -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build-lc-vulkan
cmake --install build-lc-vulkan
systemctl --user daemon-reload

# 3. the models (about 1.4 GB, pinned revisions, SHA-256 verified) into ~/.local/share/supertitle/models
~/.local/bin/supertitle-download-models
```

Built this way, the engine is optimized for your own CPU (`-march=native`). For a build that runs
on any AVX2 CPU (as the rpm package), add `-DGGML_NATIVE=OFF` to the `configure.sh` line: on the
Ryzen 7 5800X it is about 2% slower and gives the same text.

The Vulkan build can also run on the CPU (choose *CPU* in the preferences). Without a Vulkan
driver or GPU, build the engine with the `cpu-asr` preset into `build-cpu`, pass
`-DNEMO_BUILD_DIR=build-cpu`, and set the devices to *CPU* in the preferences (or `device=cpu` in
`engine.conf`, see below): the default for immediate text is `vulkan:0`.

On Wayland, GNOME Shell only sees a newly installed extension **after logging out and back in**.
Then:

```bash
gnome-extensions enable supertitle@artu72.github.io
```

### What gets installed

| Path | Content |
|---|---|
| `~/.local/bin/supertitled` | the service |
| `~/.local/bin/supertitle-download-models` | downloads the models |
| `~/.local/lib64/supertitle/` | engine libraries (found through RUNPATH) |
| `~/.local/share/systemd/user/supertitle.service` | systemd user unit (`PrivateNetwork=yes`) |
| `~/.local/share/dbus-1/services/io.github.artu72.Supertitle.service` | D-Bus activation |
| `~/.local/share/gnome-shell/extensions/supertitle@artu72.github.io/` | GNOME Shell extension |
| `~/.local/share/supertitle/models/` | the models |

## Usage

- **Turn captions on and off** with the *Captions* toggle in Quick Settings (top right). An icon
  appears in the top bar while captions are on. The choice is remembered: captions come back after
  unlocking the screen or logging in again.
- **Caption box:** final lines in white, the line being recognized in light gray. Drag the box to
  move it; drag its bottom right corner to resize it (the height snaps to whole lines). Position and
  size are remembered.
- **Keyboard:** <kbd>Super</kbd>+<kbd>Ctrl</kbd>+<kbd>L</kbd> turns captions on and off (as
  <kbd>Win</kbd>+<kbd>Ctrl</kbd>+<kbd>L</kbd> on Windows); <kbd>Super</kbd>+<kbd>Ctrl</kbd>+<kbd>M</kbd>
  enters keyboard mode for the box: arrow keys move it (with <kbd>Ctrl</kbd> in small steps),
  <kbd>Shift</kbd>+arrow keys resize it, <kbd>Enter</kbd> confirms, <kbd>Esc</kbd> cancels. Both
  shortcuts can be changed or disabled in the preferences.
- **Preferences** (`gnome-extensions prefs supertitle@artu72.github.io`, or the Extensions app): text size,
  background opacity, moving the box back to the bottom center; audio source; language; device and latency of
  the immediate text; type and device of the correction. If captions are on, engine changes restart
  them right away.

### Accessibility

- Everything works from the keyboard: the toggle in Quick Settings (<kbd>Super</kbd>+<kbd>S</kbd>),
  the shortcuts above, the preferences.
- Screen readers (checked with Orca 51): turning captions on or off with the shortcut is announced;
  in keyboard mode the box is read as "Captions" followed by the key help; every row of the
  preferences has a name (and the number fields their value and range). The captions themselves
  are not read aloud, so that they do not talk over the audio they transcribe.
- The caption text follows the *Large Text* setting of GNOME (the box keeps its number of lines);
  white text on a dark background, with text size and background opacity in the preferences.

### Transcripts

With *Save Transcripts* on (off by default), every captions session is saved in your documents
folder, subfolder `Supertitle` (for example `~/Documents/Supertitle/`), as two files named after
the start time, such as `Supertitle 2026-12-23 12-08-33.srt` and `.txt`:

- the `.srt` file has the final lines with times counted from the start of the session; each line
  runs from when its text first appears to when it becomes final;
- the `.txt` file has only the text, one line per caption line.

Files are created at the first line (a session without speech leaves nothing) and written after
every line. Changing an engine setting while captions are on starts a new session, so a new pair of
files. Transcripts stay on your computer like everything else. *Open the Transcripts Folder* in the
preferences opens the folder.

### Languages

The *Language* setting accepts *Automatic* or a fixed language among the 25 European languages
that both models support. Tested so far: Italian, English and *Automatic* (on Italian speech,
*Automatic* is as accurate as a fixed Italian setting). After a language change, the immediate text
needs a few seconds to adapt; the correction catches up.

The interface follows the GNOME language (English and Italian are available); service logs are
always in English.

### Configuration file

The preferences write the engine settings to `~/.config/supertitle/engine.conf`, which can also
be edited by hand (a commented example is installed in `~/.local/share/supertitle/`):

```ini
[engine]
# it-IT, en-US, en-GB, fr-FR, de-DE, es-ES, … or auto
language=it-IT
# cpu | vulkan | vulkan:N
device=vulkan:0
# 80 | 160 | 320 | 560 | 1120 (ms)
latency=160

[refine]
# parakeet | 1120 (second Nemotron stream) | none
mode=parakeet
device=cpu

[capture]
# system (what the computer plays) | microphone (default input) | both (system audio and
# microphone, with echo cancellation)
source=system

[transcript]
# true | false: save each session as .srt and .txt
save=false
# folder (default: documents folder/Supertitle)
#dir=/home/USER/Documents/Supertitle
```

Comments go on their own lines (`#` at the start of the line).

### Without the extension

`supertitled` exposes a small D-Bus API on the session bus (name `io.github.artu72.Supertitle`, object
`/io/github/artu72/Supertitle`, interface `io.github.artu72.Supertitle1`): methods `Start()` and `Stop()`, property `Running`, signals
`Partial(s)` (the whole provisional line), `Line(s)` (a final line) and `Error(s)`.

```bash
gdbus call --session -d io.github.artu72.Supertitle -o /io/github/artu72/Supertitle -m io.github.artu72.Supertitle1.Start
busctl --user monitor io.github.artu72.Supertitle
gdbus call --session -d io.github.artu72.Supertitle -o /io/github/artu72/Supertitle -m io.github.artu72.Supertitle1.Stop
```

`lc-stream` (in the build directory) captions a WAV file or raw audio from stdin in the terminal;
`scripts/live.sh` pipes the system audio into it. See `lc-stream --help`.

## Troubleshooting

- **"Captions stopped" notification:** the reason is in the service log,
  `journalctl --user -u supertitle`. The extension retries up to three times a minute.
- **Nothing happens when turning captions on:** check that the models are in
  `~/.local/share/supertitle/models` (`supertitle-download-models`) and look at the log above.
  The service also looks in `/usr/share/supertitle/models`.
- **Extension messages:** `journalctl --user -b | grep supertitle`.
- **Signals from the service:** `busctl --user monitor io.github.artu72.Supertitle`.

## Known limitations

- Captions what the default output plays, so any sound counts (notifications included); they are
  not separated per application.
- The immediate text writes numbers as words; the correction writes them as digits.
- After several minutes of streaming, the immediate text occasionally misses a sentence; the
  correction covers it.
- Only tested with one monitor and with Italian and English speech.

## Development

- `scripts/nested-shell.sh` starts a nested GNOME Shell in a window (needs `mutter-devkit`), with
  separate settings and the extension loaded straight from `extension/`, to test changes without
  logging out.
- Translations: interface strings are in English in the code; translations live in `po/`.
  To add a language: `msginit -i po/supertitle.pot -l XX -o po/XX.po`, translate, run
  `scripts/update-po.sh` and reinstall.

## Credits and licenses

- [NeMo-Speech.cpp](https://github.com/NVIDIA/NeMo-Speech.cpp) by NVIDIA: Apache-2.0.
- [Nemotron 3.5 ASR Streaming 0.6B](https://huggingface.co/nvidia/nemotron-3.5-asr-streaming-0.6b)
  by NVIDIA: OpenMDW-1.1.
- [Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) by NVIDIA: CC-BY-4.0.
- FLEURS (used only for the measurements): Google, CC-BY-4.0 (Conneau et al., 2022).

The models are downloaded separately and are not part of this repository.

## License

Copyright (C) 2026 Andrea Mastellone.

Supertitle is free software, released under the **GNU General Public License, version 3 or
later** (GPL-3.0-or-later): see [COPYING](COPYING). It comes with no warranty.

Under section 7(b) of the GPL, every copy, modified version or redistribution must keep the author
attribution (*Andrea Mastellone*) with the copyright notices, in [NOTICE](NOTICE) and in the
*About* section of the extension preferences; modified versions must also say that they were
modified, and when. See [NOTICE](NOTICE).
