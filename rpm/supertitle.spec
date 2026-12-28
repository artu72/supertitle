# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
#
# Sources: the release tarball plus the two engine submodules (GitHub archives of the pinned
# commits, which `git archive` / the release tarball leave out). Local build without network:
# scripts/build-rpm.sh (same three tarballs, made from the checkout). Copr: .copr/Makefile.

# submodule commits (third_party/NeMo-Speech.cpp = tag v0.4.0, and its llama.cpp)
%global nemo_commit  0ebf18b708e45a699177cb90814f81217eb0e598
%global llama_commit 171527522610996f5f0acf12334e185156ca8f44

# Private copies of the engine libraries (ggml, NeMo-Speech.cpp) in %%{_libdir}/supertitle:
# never offered to other packages (Fedora's llama-cpp ships its own libggml.so.0) nor required
# from them.
%global __provides_exclude_from ^%{_libdir}/%{name}/.*$
%global __requires_exclude ^lib(ggml|ggml-base|ggml-cpu|ggml-vulkan|nemo_speech_asr|nemo_speech_asr_c)\\.so.*$

Name:           supertitle
Version:        0.4.4
Release:        1%{?dist}
Summary:        Offline live captions for GNOME (system audio or microphone)

# supertitle: GPL-3.0-or-later; bundled NeMo-Speech.cpp: Apache-2.0; ggml/llama.cpp: MIT;
# miniaudio (dr_flac, dr_mp3): Unlicense OR MIT-0
License:        GPL-3.0-or-later AND Apache-2.0 AND MIT AND (Unlicense OR MIT-0)
URL:            https://github.com/artu72/supertitle
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz
Source1:        https://github.com/NVIDIA/NeMo-Speech.cpp/archive/%{nemo_commit}/NeMo-Speech.cpp-%{sub %{nemo_commit} 1 7}.tar.gz
Source2:        https://github.com/ggml-org/llama.cpp/archive/%{llama_commit}/llama.cpp-%{sub %{llama_commit} 1 7}.tar.gz

# the engine is built for x86-64-v3 (AVX2)
ExclusiveArch:  x86_64

BuildRequires:  gcc-c++
BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  glslc
BuildRequires:  spirv-headers-devel
BuildRequires:  vulkan-headers
BuildRequires:  vulkan-loader-devel
BuildRequires:  sentencepiece-devel
BuildRequires:  pkgconfig(gio-2.0)
BuildRequires:  pkgconfig(gio-unix-2.0)
BuildRequires:  /usr/bin/glib-compile-schemas
BuildRequires:  gettext
BuildRequires:  systemd-rpm-macros

Requires:       gnome-shell >= 51
Requires:       pipewire-utils
# pipewire -c con il cancellatore d'eco (sorgente "Sistema e microfono"; modulo in pipewire-libs)
Requires:       pipewire
Requires:       curl
Recommends:     mesa-vulkan-drivers

# the project was called livecaptions up to 0.2.0
Obsoletes:      livecaptions < 0.3.0

Provides:       bundled(nemo-speech-cpp) = 0.4.0
Provides:       bundled(ggml)
Provides:       bundled(miniaudio)

%description
Real-time captions for whatever the computer is playing, fully offline, for
GNOME on Wayland. A systemd user service (supertitled) captures the default
audio output (or the microphone) through PipeWire and transcribes it with
NVIDIA Nemotron 3.5 ASR Streaming (immediate text) and Parakeet TDT
(correction), on Vulkan or on the CPU. A GNOME Shell extension adds a Captions
toggle to Quick Settings and a caption box above all windows; transcripts can
be saved as .srt and .txt files.

The speech models (about 1.4 GB) are not included: download them once per user
with supertitle-download-models. A CPU with AVX2 is required; recognition
takes about two cores of a recent desktop CPU with the default settings.

%prep
%autosetup
mkdir -p third_party/NeMo-Speech.cpp/llama.cpp
tar -xzf %{SOURCE1} -C third_party/NeMo-Speech.cpp --strip-components 1
tar -xzf %{SOURCE2} -C third_party/NeMo-Speech.cpp/llama.cpp --strip-components 1
# bundled licenses, with distinct names
cp -p third_party/NeMo-Speech.cpp/LICENSE LICENSE.NeMo-Speech
cp -p third_party/NeMo-Speech.cpp/NOTICE NOTICE.NeMo-Speech
cp -p third_party/NeMo-Speech.cpp/THIRD_PARTY_NOTICES.md THIRD_PARTY_NOTICES.NeMo-Speech.md
cp -p third_party/NeMo-Speech.cpp/llama.cpp/LICENSE LICENSE.ggml
cp -p third_party/NeMo-Speech.cpp/third_party/miniaudio/LICENSE LICENSE.miniaudio

%build
# 1. the speech engine (NeMo-Speech.cpp, Vulkan + CPU), portable x86-64-v3 instead of -march=native
pushd third_party/NeMo-Speech.cpp
CFLAGS="%{build_cflags}" CXXFLAGS="%{build_cxxflags}" LDFLAGS="%{build_ldflags}" \
scripts/configure.sh vulkan-asr -B ../../engine-build -DGGML_NATIVE=OFF
popd
cmake --build engine-build %{?_smp_mflags}
# 2. supertitled, the extension, translations
%cmake -G Ninja -DNEMO_BUILD_DIR=%{_builddir}/%{name}-%{version}/engine-build
%cmake_build

%install
%cmake_install

%check
%{buildroot}%{_bindir}/supertitled --version
glib-compile-schemas --strict --dry-run %{buildroot}%{_datadir}/gnome-shell/extensions/supertitle@artu72.github.io/schemas

%post
%systemd_user_post supertitle.service

%preun
%systemd_user_preun supertitle.service

%files
%license COPYING NOTICE LICENSE.NeMo-Speech NOTICE.NeMo-Speech
%license THIRD_PARTY_NOTICES.NeMo-Speech.md LICENSE.ggml LICENSE.miniaudio
%doc README.md README.it.md
%{_bindir}/supertitled
%{_bindir}/supertitle-download-models
%{_libdir}/%{name}/
%{_userunitdir}/supertitle.service
%{_datadir}/dbus-1/services/io.github.artu72.Supertitle.service
%{_datadir}/gnome-shell/extensions/supertitle@artu72.github.io/
%{_datadir}/%{name}/

%changelog
* Mon Dec 28 2026 Andrea Mastellone - 0.4.4-1
- Captions: words already confirmed by the correction are shown in white, only
  the words that may still change in gray (before, the whole line being
  recognized was a very light gray, hard to tell from white)
- Captions: the first line of a session and "Listening..." are gray as intended
- Service: new D-Bus signal PartialSplit(ss), the provisional line in two parts
  (final, still subject to change), sent before Partial(s)

* Sun Dec 27 2026 Andrea Mastellone - 0.4.3-1
- Speech engine: NeMo-Speech.cpp 0.4.0 (with ggml from llama.cpp 1.1.0). Same
  accuracy and latency, slightly less CPU
- Captions: no more "<unk>" (a character the model cannot write) in the text,
  which the new engine no longer removes

* Sun Dec 27 2026 Andrea Mastellone - 0.4.2-1
- Captions: the correction no longer loses whole sentences that Parakeet skips on
  some audio windows (a known issue of the model): after a window without new words
  the next one starts later, and stays there until the new words are confirmed by
  two transcriptions. FLEURS English, 150 sentences: 10.8% to 6.8% WER; dialogue
  with background chatter, live: 20.6% to 13.7%
- Captions: bursts of words in a single instant (Parakeet on background chatter)
  are ignored

* Fri Dec 25 2026 Andrea Mastellone - 0.4.1-1
- Captions: a word is no longer confirmed twice when the correction writes it
  differently at the boundary between two passes ("SWAPO." then "suapo.")
- Captions: no full stop in the middle of a sentence after a short pause; the
  full stop is shown at once and confirmed when the next word is heard
- README: comparison with Windows 11 Live Captions, with the scripts to repeat it

* Fri Dec 25 2026 Andrea Mastellone - 0.4.0-1
- New audio source "System and microphone": captions for what the computer plays
  and for the microphone together; PipeWire's echo canceller (WebRTC) removes from
  the microphone what the speakers play, so nothing is captioned twice. The service
  runs it in a process of its own while captions are on, without changing the
  PipeWire configuration
- Requires pipewire (the pipewire program hosts the echo canceller)

* Thu Dec 24 2026 Andrea Mastellone - 0.3.4-1
- Extension: turning captions off while the service is starting no longer leaves
  the capture running
- Extension: Start is retried once when the service exits without replying
  (captions turned on again just as the idle service was exiting)
- Extension: caption colours and italics are kept after moving or resizing the box;
  hiding the box ends a drag in progress; no error when disabled during a drag
- Preferences: Shift alone is not accepted as the modifier of a shortcut;
  Save Transcripts reads 1, yes and on as the service does
- Core: a forced line break no longer splits a UTF-8 character
- supertitle-download-models: a download with a wrong checksum is discarded
  instead of being left under the model's name

* Wed Dec 23 2026 Andrea Mastellone - 0.3.3-1
- Extension: small code consistency fixes, no change in behaviour

* Wed Dec 23 2026 Andrea Mastellone - 0.3.2-1
- Without the supertitled service the extension shows how to install it
- Extension ready for extensions.gnome.org: English comments, log messages and settings
  descriptions; every timer is removed when the extension is disabled

* Wed Dec 23 2026 Andrea Mastellone - 0.3.1-1
- Keyboard shortcuts: Super+Ctrl+L turns captions on and off, Super+Ctrl+M moves or
  resizes the caption box from the keyboard; both can be changed in the preferences
- Screen reader support (Orca): announcements, names for every preference
- The caption box keeps its number of lines when the Large Text setting changes

* Wed Dec 23 2026 Andrea Mastellone - 0.3.0-1
- Renamed from livecaptions to Supertitle; new D-Bus name, extension UUID and paths
- Microphone as audio source, with pauses detected from the signal level
- Optional transcripts (.srt and .txt per session)
- Settings button in the caption box; engine settings applied without re-login
- The service makes way for a new version installed while it is running

* Tue Dec 22 2026 Andrea Mastellone - 0.2.0-1
- First package: supertitled service, GNOME Shell extension, English and Italian interface
