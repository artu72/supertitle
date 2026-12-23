# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
#
# Build with scripts/build-rpm.sh (it makes the source tarball, engine submodules included).

# Private copies of the engine libraries (ggml, NeMo-Speech.cpp) in %%{_libdir}/supertitle:
# never offered to other packages (Fedora's llama-cpp ships its own libggml.so.0) nor required
# from them.
%global __provides_exclude_from ^%{_libdir}/%{name}/.*$
%global __requires_exclude ^lib(ggml|ggml-base|ggml-cpu|ggml-vulkan|nemo_speech_asr|nemo_speech_asr_c)\\.so.*$

Name:           supertitle
Version:        0.3.0
Release:        1%{?dist}
Summary:        Offline live captions for system audio on GNOME

# supertitle: GPL-3.0-or-later; bundled NeMo-Speech.cpp: Apache-2.0; ggml/llama.cpp: MIT;
# miniaudio (dr_flac, dr_mp3): Unlicense OR MIT-0
License:        GPL-3.0-or-later AND Apache-2.0 AND MIT AND (Unlicense OR MIT-0)
URL:            https://github.com/artu72/supertitle
Source0:        %{name}-%{version}.tar.gz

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
Requires:       curl
Recommends:     mesa-vulkan-drivers

# the project was called livecaptions up to 0.2.0
Obsoletes:      livecaptions < 0.3.0

Provides:       bundled(nemo-speech-cpp) = 0.3.1
Provides:       bundled(ggml)
Provides:       bundled(miniaudio)

%description
Real-time captions for whatever the computer is playing, fully offline, for
GNOME on Wayland. A systemd user service (supertitled) captures the default
audio output through PipeWire and transcribes it with NVIDIA Nemotron 3.5 ASR
Streaming (immediate text) and Parakeet TDT (correction), on Vulkan or on the
CPU. A GNOME Shell extension adds a Captions toggle to Quick Settings and a
caption box above all windows.

The speech models (about 1.4 GB) are not included: download them once per user
with supertitle-download-models. A CPU with AVX2 is required; recognition
takes about two cores of a recent desktop CPU with the default settings.

%prep
%autosetup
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
* Wed Dec 23 2026 Andrea Mastellone - 0.3.0-1
- Renamed from livecaptions to Supertitle; new D-Bus name, extension UUID and paths

* Tue Dec 22 2026 Andrea Mastellone - 0.2.0-1
- First package: supertitled service, GNOME Shell extension, English and Italian interface
