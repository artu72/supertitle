# Supertitle (italiano)

> English version: [README.md](README.md). Questo file riassume installazione e uso in italiano.

![Il riquadro con tre righe di sottotitoli in italiano sopra un video sfocato, accanto alla finestra delle preferenze](docs/screenshot-it.png)

<sub>Sottotitoli di un audiolibro di pubblico dominio (Manzoni, *I promessi sposi*); il video è
sfocato apposta. Sfondo: GNOME "balls" (CC BY-SA 3.0).</sub>

Sottotitoli automatici in tempo reale dell'audio di sistema, in italiano, completamente offline,
per Fedora / GNOME su Wayland (in stile Live Captions di Windows 11).

Il nome: i *supertitles* (sopratitoli) sono i sottotitoli proiettati sopra il palco all'opera;
Supertitle tiene i sottotitoli sopra tutto, anche video e giochi a schermo intero.

- Motore: [NeMo-Speech.cpp](https://github.com/NVIDIA/NeMo-Speech.cpp) (Apache-2.0), CPU o Vulkan.
- Testo immediato: Nemotron 3.5 ASR Streaming 0.6B (NVIDIA, OpenMDW-1.1).
- Correzione dopo ~1,5 s: Parakeet TDT 0.6B v3 (NVIDIA, CC-BY-4.0) su finestra scorrevole.
- Cattura: monitor dell'uscita audio predefinita con `pw-record` (PipeWire), oppure il microfono,
  oppure entrambi: in questo caso il cancellatore d'eco di PipeWire (`libpipewire-module-echo-cancel`)
  toglie dal microfono quello che esce dalle casse, così niente viene sottotitolato due volte.

Componenti: `supertitled` (servizio utente systemd su D-Bus, `io.github.artu72.Supertitle`),
`lc-stream` (strumento da terminale), estensione GNOME Shell `supertitle@artu72.github.io`
(interruttore "Sottotitoli" nelle impostazioni rapide e riquadro dei sottotitoli sopra le finestre:
si sposta trascinandolo, si ridimensiona dall'angolo in basso a destra).

## Confronto con gli altri progetti

Su Linux esistono altri due progetti open source di sottotitoli: [LiveCaptions](https://github.com/abb128/LiveCaptions)
(solo inglese, Flatpak, CPU) e [Live Translation](https://github.com/fmadore/Live-translation) (Whisper o
servizi cloud, multipiattaforma, su Linux "X11 first" e Wayland non ancora provato). Questo progetto
punta a ciò che manca: sottotitoli che funzionano davvero **su GNOME con Wayland** (riquadro disegnato
dalla shell, sopra lo schermo intero), in italiano e nelle altre lingue europee, con riconoscimento in
streaming e precisione misurata, sempre offline. Tabella completa in `README.md`.

## Confronto con Live Captions di Windows 11

Anche i sottotitoli integrati in Windows 11 funzionano offline, con modelli Microsoft compatti. Sullo
stesso computer, con Windows 11 26H2 (build 26300.10253), abbiamo riprodotto gli stessi file a
entrambi e catturato i sottotitoli dal vivo (dicembre 2026), in italiano e in inglese americano.

### In italiano

| Windows / Supertitle 0.4.1 | errore sulle parole | con punteggiatura e maiuscole |
|---|---|---|
| frasi nuove (150) | 5,8% / **3,7%** | 14,9% / **10,2%** |
| dialogo con rumore (40) | 6,1% / **3,6%** | 16,1% / **9,1%** |
| frasi dello sviluppo (40) | 4,9% / **2,1%** | 15,1% / **8,4%** |

In ogni casella prima Live Captions di Windows 11, poi Supertitle; più basso è meglio.

Le frasi nuove (FLEURS, 37 minuti) non sono mai state usate nello sviluppo e sono state scelte con
una regola scritta prima di guardarle; il dialogo alterna parlanti diversi sopra un brusio di 8 voci.
Il vantaggio viene dalla correzione con Parakeet: il solo testo immediato sbaglia più di Windows.

I campioni sono ancora piccoli (a parità di scrittura dei numeri la differenza è di 1,7 punti sulle
frasi nuove, intervallo di confidenza al 95% da 0,9 a 2,6), il parlato è letto, il dialogo è montato
da registrazioni separate e il brusio è artificiale; il ritardo non è stato confrontato.
Supertitle 0.4.1 contiene due correzioni nate da questo confronto. Dettagli in `README.md`.

### In inglese

Con Supertitle 0.4.2 e due campioni FLEURS in inglese americano, scelti con una regola scritta prima
di scaricarli, i due sono alla pari:

| Windows / Supertitle 0.4.2 | errore sulle parole | numeri scritti allo stesso modo |
|---|---|---|
| frasi (150) | **7,0%** / 7,1% | 6,3% / **5,2%** |
| dialogo con rumore (40) | **11,5%** / 13,7% | **9,7%** / 9,9% |

Nessuna differenza è significativa: FLEURS scrive i numeri in cifre come Windows, Supertitle spesso
in lettere. Le registrazioni inglesi di FLEURS sono molto più deboli di quelle italiane: al livello
originale Live Captions ha perso circa due terzi delle parole, quindi ogni frase è stata portata
allo stesso livello. Supertitle 0.4.2 contiene una correzione nata da questo confronto (Parakeet a
volte salta frasi intere). Dettagli in `README.md`.

## Requisiti

**Carico della CPU:** il riconoscimento lavora di continuo mentre i sottotitoli sono accesi. Con le
impostazioni predefinite usa circa **2 core** di un Ryzen 7 5800X più il 20% di una GPU di fascia media;
senza GPU circa 3,5 core. Su computer più vecchi o portatili può essere troppo: spostare la correzione
sulla GPU, oppure scegliere la correzione Nemotron 1,12 s (molto più leggera) o nessuna correzione.
Serve una CPU x86-64 con **AVX2** (Intel dal 2013, AMD dal 2015, tutti i Ryzen). Tabella completa in
`README.md` ("Hardware requirements").

## Installazione da Copr (Fedora 45)

```bash
sudo dnf copr enable artu72/supertitle
sudo dnf install supertitle
supertitle-download-models      # una volta per utente: i modelli (~1,4 GB, verificati con SHA-256)
```

Poi uscire e rientrare (GNOME Shell vede un'estensione appena installata solo dopo un nuovo login)
e abilitare l'estensione dall'app Estensioni o con `gnome-extensions enable supertitle@artu72.github.io`.

## Installazione (in ~/.local)

Comandi di build del motore e risultati delle misure: vedi `README.md` (in inglese).

```bash
cmake -S . -B build-lc-vulkan -G Ninja -DNEMO_BUILD_DIR=build-vulkan -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build-lc-vulkan
cmake --install build-lc-vulkan
~/.local/bin/supertitle-download-models   # modelli (~1,4 GB, SHA-256) in ~/.local/share/supertitle/models
systemctl --user daemon-reload
```

L'estensione viene installata in `~/.local/share/gnome-shell/extensions/supertitle@artu72.github.io`;
su Wayland GNOME Shell la vede **dopo un nuovo login**, poi:

```bash
gnome-extensions enable supertitle@artu72.github.io
```

Per provarla senza uscire dalla sessione: `scripts/nested-shell.sh` (richiede `mutter-devkit`)
apre una shell GNOME annidata in una finestra, con impostazioni separate.

## Uso

- **Interruttore "Sottotitoli"** nelle impostazioni rapide (in alto a destra). La scelta viene ricordata:
  i sottotitoli si riaccendono dopo lo sblocco dello schermo o un nuovo accesso.
- **Riquadro:** testo definitivo in bianco, in grigio le parole che possono ancora essere corrette
  (alla fine della riga in corso). Si sposta trascinandolo, si ridimensiona dall'angolo in basso a
  destra (altezza a righe intere); posizione e dimensioni vengono ricordate. Resta sopra le
  finestre, anche a schermo intero.
- **Tastiera:** Super+Ctrl+L accende e spegne i sottotitoli (come Win+Ctrl+L su Windows);
  Super+Ctrl+M attiva la modalità tastiera del riquadro: le frecce lo spostano (con Ctrl a piccoli
  passi), Maiusc+frecce lo ridimensionano, Invio conferma, Esc annulla. Le due scorciatoie si
  cambiano o si disattivano nelle preferenze.
- **Accessibilità:** tutto è usabile da tastiera; con Orca l'accensione e lo spegnimento da
  scorciatoia vengono annunciati, il riquadro in modalità tastiera viene letto con i comandi, ogni
  riga delle preferenze ha un nome. I sottotitoli non vengono letti ad alta voce (si sovrapporrebbero
  all'audio che trascrivono). Il testo segue l'impostazione "Testo grande" di GNOME.
- **Preferenze** (`gnome-extensions prefs supertitle@artu72.github.io`, o dall'app Estensioni): dimensione del
  testo, opacità dello sfondo, riposizionamento in basso al centro; **sorgente audio** (audio di
  sistema, cioè quello che il computer riproduce; il microfono predefinito; oppure "Sistema e
  microfono", con la cancellazione dell'eco: mentre è attiva, nelle impostazioni audio compare un
  ingresso in più, *Supertitle echo-cancelled microphone*; se due persone parlano insieme, una nella
  stanza e una nell'audio, si possono perdere parole); **lingua** (italiano, inglese e le
  altre lingue europee, oppure "Automatica", che segue i cambi di lingua); dispositivo (GPU/CPU) e
  latenza del testo immediato, tipo e dispositivo della correzione. Le scelte del motore vengono scritte in
  `~/.config/supertitle/engine.conf` e, se i sottotitoli sono accesi, li riavviano subito.

**Trascrizioni** (spente di default, voce "Salva le trascrizioni" nelle preferenze): ogni sessione
viene salvata nella cartella documenti, sottocartella `Supertitle` (es. `~/Documenti/Supertitle/`),
in un file `.srt` con i tempi dall'inizio della sessione e un `.txt` con il solo testo, nominati con
l'ora d'inizio (es. `Supertitle 2026-12-23 12-08-33.srt`). I file nascono alla prima riga e sono
scritti dopo ogni riga; un cambio delle impostazioni del motore a sottotitoli accesi apre una
nuova sessione.

Il file `~/.config/supertitle/engine.conf` si può anche scrivere a mano
(esempio commentato in `~/.local/share/supertitle/engine.conf.example`).

L'interfaccia dell'estensione segue la lingua di GNOME: inglese (testi di partenza) e italiano.
Per aggiungere una lingua: `msginit -i po/supertitle.pot -l XX -o po/XX.po`, tradurre, poi
`scripts/update-po.sh` (controlla e aggiorna) e reinstallare.

I messaggi del servizio nel journal sono sempre in inglese.

Se compare la notifica "Sottotitoli fermati" ("Captions stopped"), il motivo è nel registro: `journalctl --user -u supertitle`.

## Uso senza estensione

```bash
gdbus call --session -d io.github.artu72.Supertitle -o /io/github/artu72/Supertitle -m io.github.artu72.Supertitle1.Start
busctl --user monitor io.github.artu72.Supertitle      # segnali Partial / PartialSplit / Line / Error
gdbus call --session -d io.github.artu72.Supertitle -o /io/github/artu72/Supertitle -m io.github.artu72.Supertitle1.Stop
journalctl --user -u supertitle                     # registro del servizio
```

## Licenze dei modelli e dei dati

- Nemotron 3.5 ASR Streaming 0.6B: NVIDIA, OpenMDW-1.1.
- Parakeet TDT 0.6B v3: NVIDIA, CC-BY-4.0.
- FLEURS (solo per le misure): Google, CC-BY-4.0 (Conneau et al., 2022).

## Licenza

Copyright (C) 2026 Andrea Mastellone. Software libero con licenza **GNU General Public License,
versione 3 o successiva** (GPL-3.0-or-later, testo in `COPYING`), senza alcuna garanzia. Termine
aggiuntivo (sezione 7(b) della GPL, vedi `NOTICE`): ogni copia, versione modificata o
ridistribuzione deve mantenere l'attribuzione all'autore insieme alle note di copyright.
