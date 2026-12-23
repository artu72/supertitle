#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Builds the source and binary rpm in build-rpm/ (no root needed), from the checkout: the
# tarballs named in the spec are made locally (current tree, tracked files including
# uncommitted changes; NeMo-Speech.cpp and llama.cpp from the submodules), so nothing is
# downloaded. rpmbuild runs without network (unshare -rn) when possible, to prove that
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
nemo_commit=$(git -C "$nemo" rev-parse HEAD)
llama_commit=$(git -C "$nemo/llama.cpp" rev-parse HEAD)
grep -q "^%global nemo_commit  $nemo_commit\$" rpm/supertitle.spec &&
grep -q "^%global llama_commit $llama_commit\$" rpm/supertitle.spec ||
    { echo "submodule commits differ from rpm/supertitle.spec (nemo_commit, llama_commit)" >&2; exit 1; }
mtime=$(git log -1 --format=%cI)
pack() {  # cartella → archivio riproducibile
    tar -C "$tmp" --sort=name --owner=0 --group=0 --numeric-owner --mtime="$mtime" -c "$1" | gzip -n > "$2"
}
# stessi nomi e struttura degli archivi di GitHub indicati nello spec
git archive --format=tar --prefix="$name/" "$tree" | tar -x -C "$tmp"
git -C "$nemo" archive --format=tar --prefix="NeMo-Speech.cpp-$nemo_commit/" HEAD | tar -x -C "$tmp"
git -C "$nemo/llama.cpp" archive --format=tar --prefix="llama.cpp-$llama_commit/" HEAD | tar -x -C "$tmp"
pack "$name" "$top/SOURCES/$name.tar.gz"
pack "NeMo-Speech.cpp-$nemo_commit" "$top/SOURCES/NeMo-Speech.cpp-${nemo_commit:0:7}.tar.gz"
pack "llama.cpp-$llama_commit" "$top/SOURCES/llama.cpp-${llama_commit:0:7}.tar.gz"
cp rpm/supertitle.spec "$top/SPECS/"
du -h "$top/SOURCES/"*.tar.gz

offline=()
if unshare -rn true 2>/dev/null; then offline=(unshare -rn); else echo "warning: building with network access" >&2; fi
"${offline[@]}" rpmbuild --define "_topdir $top" -ba "$top/SPECS/supertitle.spec" "$@"
