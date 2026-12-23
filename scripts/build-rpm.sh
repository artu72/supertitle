#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Builds the source and binary rpm in build-rpm/ (no root needed). The source tarball holds the
# current tree (tracked files, including uncommitted changes) plus the NeMo-Speech.cpp and
# llama.cpp submodules. rpmbuild runs without network (unshare -rn) when possible, to prove that
# the build downloads nothing.
#   scripts/build-rpm.sh [rpmbuild options]
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
version=$(sed -n 's/^project(supertitle VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
spec_version=$(sed -n 's/^Version:[[:space:]]*//p' rpm/supertitle.spec)
[[ $version == "$spec_version" ]] || { echo "version mismatch: CMakeLists $version, spec $spec_version" >&2; exit 1; }
name=supertitle-$version
top=$root/build-rpm
mkdir -p "$top"/{SOURCES,SPECS,BUILD,RPMS,SRPMS}
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

# tracked files as they are now (git stash create: a commit of the working tree, nothing changes)
tree=$(git stash create); tree=${tree:-HEAD}
untracked=$(git ls-files --others --exclude-standard -- src extension po data scripts CMakeLists.txt)
[[ -z $untracked ]] || echo "warning: untracked files not in the tarball:"$'\n'"$untracked" >&2
nemo=third_party/NeMo-Speech.cpp
mkdir -p "$tmp/src"
git archive --format=tar --prefix="$name/" "$tree" | tar -x -C "$tmp/src"
git -C "$nemo" archive --format=tar --prefix="$name/$nemo/" HEAD | tar -x -C "$tmp/src"
git -C "$nemo/llama.cpp" archive --format=tar --prefix="$name/$nemo/llama.cpp/" HEAD | tar -x -C "$tmp/src"
[[ -f $tmp/src/$name/$nemo/llama.cpp/ggml/CMakeLists.txt ]] || { echo "llama.cpp missing from the tarball" >&2; exit 1; }
# reproducible: sorted names, fixed owner, time of the last commit
mtime=$(git log -1 --format=%cI)
tar -C "$tmp/src" --sort=name --owner=0 --group=0 --numeric-owner --mtime="$mtime" \
    -c "$name" | gzip -n > "$top/SOURCES/$name.tar.gz"
cp rpm/supertitle.spec "$top/SPECS/"
echo "source: $top/SOURCES/$name.tar.gz ($(du -h "$top/SOURCES/$name.tar.gz" | cut -f1))"

offline=()
if unshare -rn true 2>/dev/null; then offline=(unshare -rn); else echo "warning: building with network access" >&2; fi
"${offline[@]}" rpmbuild --define "_topdir $top" -ba "$top/SPECS/supertitle.spec" "$@"
