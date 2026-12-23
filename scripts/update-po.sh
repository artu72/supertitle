#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Aggiorna il catalogo dei testi dell'estensione (po/supertitle.pot) e le traduzioni po/*.po.
# Testi di partenza in inglese nel codice (gettext). Nuova lingua: msginit -i po/supertitle.pot -l XX -o po/XX.po
set -euo pipefail
cd "$(dirname "$0")/.."
xgettext --from-code=UTF-8 --language=JavaScript --keyword=_ --keyword=N_ \
    --package-name=supertitle --msgid-bugs-address= --add-comments=Translators \
    -f po/POTFILES -o po/supertitle.pot 2> >(grep -v -e vc-mtime -e msgid-bugs-address -e MSGID_BUGS_ADDRESS -e Makevars -e "command line option" >&2)
sed -i '/^"POT-Creation-Date:/d' po/supertitle.pot   # niente differenze a ogni esecuzione
for po in po/*.po; do
    [[ -e $po ]] || continue
    msgmerge --quiet --update --backup=none --no-fuzzy-matching "$po" po/supertitle.pot
    msgfmt --check --statistics -o /dev/null "$po"
done
