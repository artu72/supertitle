#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Removes a `cmake --install` of this project (e.g. into ~/.local) using the list CMake wrote in
# the build directory. Models (~/.local/share/supertitle/models), settings and engine.conf are
# kept. Reinstall with: cmake --install BUILD_DIR && systemctl --user daemon-reload
#   scripts/uninstall-local.sh [BUILD_DIR]   (default build-lc-vulkan)  [-n: only list]
set -euo pipefail
cd "$(dirname "$0")/.."
dry=0; [[ ${1:-} == -n ]] && { dry=1; shift; }
manifest=${1:-build-lc-vulkan}/install_manifest.txt
[[ -f $manifest ]] || { echo "not found: $manifest (run cmake --install first)" >&2; exit 1; }
(( dry )) || systemctl --user stop supertitle.service 2>/dev/null || true
dirs=()
# (the manifest has no final newline: read the last line too)
while IFS= read -r f || [[ -n $f ]]; do
    [[ -e $f || -L $f ]] || continue
    case $f in */supertitle/models/*) continue ;; esac
    echo "remove $f"
    (( dry )) || rm -f -- "$f"
    dirs+=("$(dirname "$f")")
done < "$manifest"
(( dry )) && exit 0
# empty directories left behind (deepest first), only below the project's own folders
printf '%s\n' "${dirs[@]}" | sort -u -r | while IFS= read -r d; do
    case $d in *supertitle*) rmdir -p --ignore-fail-on-non-empty -- "$d" 2>/dev/null || true ;; esac
done
systemctl --user daemon-reload
