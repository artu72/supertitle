#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Shell GNOME annidata (mutter-devkit) per provare l'estensione senza uscire dalla sessione.
#   scripts/nested-shell.sh
# - bus di sessione proprio (dbus-run-session): supertitled vi è avviato da D-Bus
#   (senza systemd, quindi senza PrivateNetwork e senza riavvio automatico);
# - impostazioni separate: database dconf "supertitle_nested", rimosso all'uscita;
# - l'estensione è presa direttamente da extension/ del repository: la shell annidata ha una
#   propria XDG_DATA_HOME (così la copia installata in ~/.local non ha la precedenza), con
#   collegamenti a ~/.local/share per modelli (supertitle) e attivazione D-Bus (dbus-1);
# - Eval su D-Bus attivo SOLO nella shell annidata (estensione di prova lc-unsafe@local),
#   per comandarla dal terminale: indirizzo del bus in $XDG_RUNTIME_DIR/supertitle-nested/bus.
# - SUPERTITLED=/percorso/supertitled: la shell annidata attiva questo programma invece di quello
#   installato (per provare un servizio appena compilato).
# - NO_SERVICE=1: nessun servizio Supertitle attivabile, come con la sola estensione presa da
#   extensions.gnome.org (bus con le cartelle dei servizi di sistema, tranne il nostro).
# - EXT_ZIP=/percorso/file.zip: estensione presa dallo zip (scripts/pack-extension.sh) invece che
#   da extension/, con lo schema compilato come fa la shell all'installazione.
# - A11Y=1: accessibilità attiva (bus AT-SPI e registro avviati a mano: dentro dbus-run-session
#   l'attivazione automatica fallisce); impostazioni di Orca mute (niente voce né suoni), per
#   lanciarlo con --debug-file e leggere cosa direbbe.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
run=${XDG_RUNTIME_DIR:?}/supertitle-nested
db=supertitle_nested
rm -rf "$run"
data_home=${XDG_DATA_HOME:-$HOME/.local/share}
ext=$run/data-home/gnome-shell/extensions
mkdir -p "$ext/lc-unsafe@local"
glib-compile-schemas --strict "$repo/extension/schemas"   # gschemas.compiled, ignorato da git
for po in "$repo"/po/*.po; do                               # traduzioni in extension/locale, ignorata da git
    lang=$(basename "$po" .po)
    mkdir -p "$repo/extension/locale/$lang/LC_MESSAGES"
    msgfmt --check -o "$repo/extension/locale/$lang/LC_MESSAGES/supertitle.mo" "$po"
done
if [[ -n ${EXT_ZIP:-} ]]; then
    unzip -q "$EXT_ZIP" -d "$ext/supertitle@artu72.github.io"
    glib-compile-schemas --strict "$ext/supertitle@artu72.github.io/schemas"
else
    ln -s "$repo/extension" "$ext/supertitle@artu72.github.io"
fi
ln -s "$data_home/supertitle" "$run/data-home/supertitle"
bus_conf=()
if [[ -n ${NO_SERVICE:-} ]]; then
    mkdir -p "$run/services"
    for f in /usr/share/dbus-1/services/*.service; do
        [[ $(basename "$f") == io.github.artu72.Supertitle.service ]] || ln -s "$f" "$run/services/"
    done
    sed "s|<standard_session_servicedirs */>|<servicedir>$run/services</servicedir>|" \
        /usr/share/dbus-1/session.conf > "$run/session.conf"
    bus_conf=(--config-file="$run/session.conf")
elif [[ -n ${SUPERTITLED:-} ]]; then
    mkdir -p "$run/data-home/dbus-1/services"
    printf '[D-BUS Service]\nName=io.github.artu72.Supertitle\nExec=%s --exit-when-idle 5\n' \
        "$SUPERTITLED" > "$run/data-home/dbus-1/services/io.github.artu72.Supertitle.service"
else
    ln -s "$data_home/dbus-1" "$run/data-home/dbus-1"
fi
cat > "$ext/lc-unsafe@local/metadata.json" <<'J'
{"uuid": "lc-unsafe@local", "name": "Supertitle: prove (unsafe mode)",
 "description": "Solo per la shell annidata di prova.", "shell-version": ["51"]}
J
cat > "$ext/lc-unsafe@local/extension.js" <<'J'
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
export default class extends Extension {
    enable() { global.context.unsafe_mode = true; }
    disable() { global.context.unsafe_mode = false; }
}
J
printf 'user-db:%s\n' "$db" > "$run/dconf-profile"
cleanup() {
    [[ -f $run/a11y.pids ]] && kill $(cat "$run/a11y.pids") 2>/dev/null
    rm -f "$HOME/.config/dconf/$db"; rm -rf "$run"
}
trap cleanup EXIT

export GIO_USE_VFS=local
export DCONF_PROFILE=$run/dconf-profile
export XDG_DATA_HOME=$run/data-home
dbus-run-session "${bus_conf[@]}" -- bash -c '
    run=$1
    gsettings set org.gnome.shell enabled-extensions "[\"supertitle@artu72.github.io\", \"lc-unsafe@local\"]"
    gsettings set org.gnome.shell welcome-dialog-last-shown-version "999"
    echo "$DBUS_SESSION_BUS_ADDRESS" > "$run/bus"
    if [[ -n ${A11Y:-} ]]; then
        gsettings set org.gnome.desktop.interface toolkit-accessibility true
        dconf write /org/gnome/orca/default/speech/enable false
        dconf write /org/gnome/orca/default/sound/enabled false
        /usr/libexec/at-spi-bus-launcher --launch-immediately &
        echo $! >> "$run/a11y.pids"
        sleep 1
        /usr/libexec/at-spi2-registryd &
        echo $! >> "$run/a11y.pids"
        sleep 1
    fi
    exec gnome-shell --devkit --wayland
' _ "$run"
