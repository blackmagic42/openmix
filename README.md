<p align="center">
  <img src="build/logo.png" alt="OpenMix" width="360">
</p>

# OpenMix

🇫🇷 Version française : [README.fr.md](README.fr.md)

**Free DJ software, source visible — 4 decks, Pioneer DJ DDJ controllers and
any USB-MIDI DJ gear, gamepads, phones.**

![OpenMix — 4 decks, 3-band waveforms, 4-channel mixer, library](docs/screenshot-main.png)

OpenMix is complete DJ software, free of charge: BPM detection and
accurate beat grids, 4-deck mixing, **up to 4 players mixing together on
gamepads**, a touch console on your phone and an audience request system.
It runs on your PC: no OpenMix account, no subscription, no telemetry —
nothing is ever sent to the author. Online services (SoundCloud, YouTube
through yt-dlp, GitHub) are contacted only when you use the features that
need them: see [Privacy & your data](#privacy--your-data).

The interface is in English by default (French is available in ⚙ Settings).
Bugs and ideas are welcome in the [Issues](https://github.com/blackmagic42/openmix/issues).

## Features

- **4 decks** with 3-band waveforms, rigid beat grids (v13 analysis:
  dual-score BPM sweep, integer lock, kick anchoring), smart sync (the master
  is never re-aligned, and your jog-wheel placement is kept), key shift, beat
  jump, beat-snapped **and** manual IN/OUT loops, persistent hot cues (10 per
  track)
- **Multiplayer on gamepads** (PS/Xbox): navigable control grid,
  JUMP/LOOP/CUE/KEY modes per player, per-player selections with personal FX,
  exclusive bass switching, mix reset on R1
- **STEMS**: vocals/drums/bass/instrumental separation with Demucs, running on
  your PC, with per-group mute (optional: needs Python and Demucs, see
  [Installation](#installation-pc))
- **SoundCloud**: connect your account (and a friend's for a back-to-back
  set), playlists, and search the ENTIRE catalog (Enter in the search bar) —
  see [SoundCloud](#soundcloud)
- **Phone console** (in the phone's browser): 2 landscape decks, jog wheels,
  pads, EQ, faders, library — controls the PC over Wi-Fi
- **Audience requests**: your guests scan a QR code, vote for tracks and send
  you messages — no app to install, no account; votes and messages stay in
  your PC's memory
- **Grid import**: reads the analysis files (ANLZ) already on your drive so
  you can reuse your existing grids without re-analyzing everything (import
  button in ⚙ Settings)
- **DJ decks & controllers**: built-in preset for the Pioneer DJ DDJ-FLX6,
  and any USB-MIDI DJ gear — every button can be mapped (see below)
- **Keys** detected from the audio (Camelot notation), one-press KEY SYNC,
  key shift with keylock
- **Tempo range** ±6 / ±16 / WIDE per deck (click the range on the jog
  wheel) and − / + buttons in 0.1 BPM steps; a synced deck makes the whole
  group follow
- **Master handoff**: when the master track ends, master passes to the deck
  that has the bass, without changing the BPM — synced decks stay synced
- **Library**: waveform previews without loading, sort by BPM / key /
  duration, tracks already played during the night shown in green,
  drag-and-drop organizing into "My OpenMix music"
- **Studio**: a small music workstation inside the DJ software — piano roll,
  step rack, 8-track arrangement, synth, drum kit and sample editor, locked to
  the tempo and the bar of the mix. See [Studio](#studio-windows)
- **The Studio as a 5th track**: its notes scroll under the four decks, on the
  same playhead, with its own play button and 4/8/16/32-beat loops
- **VST®3 effects** on each deck and on the master (Windows; optional, off by
  default)
- **Download by link** (yt-dlp) — optional and off by default, for what you
  are allowed to download: see [Downloads by link](#downloads-by-link-optional)
- Mix recording, 2- or 4-deck mode

## DJ decks & controllers (MIDI)

OpenMix works with **any USB-MIDI DJ controller** — no driver to install,
just plug it in and play:

- **Pioneer DJ DDJ-FLX6: built-in 4-deck preset**, mapped on a real
  DDJ-FLX6 — two-surface jogs (top = scratch, side = fine nudge), volumes,
  trim, 3-band EQ, filters, tempo, play/cue/sync, IN/OUT/reloop loops,
  performance pads, FX section, channel select, crossfader, and full library
  navigation with the encoder (enter/leave folders and playlists, VIEW
  button). Other Pioneer DJ DDJ models are detected and start from this
  preset: remap anything that differs with MIDI learn (below)
- **Any other hardware** (Numark, Hercules, Native Instruments Traktor
  Kontrol, Denon DJ, MIDI keyboards…): **every button, fader, knob or jog can
  be mapped by MIDI learn** — open ⚙ Settings, click the action you want,
  touch the physical control, and it's linked. The mapping is saved PER device
  and survives restarts
- Notes, CC (absolute and relative) and 14-bit pitch bend are supported —
  high-resolution tempo faders work too

## Installation (PC)

### Easiest: the Windows installer

1. Go to the [Releases](https://github.com/blackmagic42/openmix/releases) page
2. Download **`OpenMix-Setup-x.y.z.exe`**
3. Double-click it: OpenMix installs and starts on its own (a shortcut is created)

> **Everything you need to mix is included** (a 2 MB installer): no Node.js, no npm and
> no Python to install. Two optional extras are installed only if you want
> them:
> - **Downloads by link**: off by default. Turning them on in ⚙ Settings
>   first shows what you may download; OpenMix then fetches the yt-dlp tool
>   (about 18 MB) from its official GitHub page, after asking you.
> - **Stems**: install [Python](https://www.python.org) 3.10 or newer, then
>   run `py -m pip install demucs` (OpenMix shows this command when Demucs is
>   missing). The first separation downloads Demucs's model from Meta's
>   servers. Separation runs in the background, at low priority.

> **Windows SmartScreen** may say "Windows protected your PC": OpenMix isn't
> code-signed yet ([docs/SIGNING.md](docs/SIGNING.md) explains why and the
> plan). Before clicking "More info" → "Run anyway", check that the file
> comes from [github.com/blackmagic42/openmix/releases](https://github.com/blackmagic42/openmix/releases)
> and that its SHA-256 matches the one GitHub shows next to it — in
> PowerShell: `Get-FileHash .\OpenMix-Setup-x.y.z.exe`. If it doesn't match,
> don't run it. On PCs where Smart App Control is on, Windows blocks unsigned
> apps with no way around it, so OpenMix can't run there until releases are
> signed.

> **Uninstalling** works the usual way from Windows "Apps". The uninstaller
> asks whether to also delete your OpenMix data (sign-ins, playlists, cues,
> history, caches): answer No to keep it for a later reinstall. It never
> touches your music files, downloads or recordings.

### From source (developers, macOS)

Prerequisites: [Node.js](https://nodejs.org) 22.12 or newer (the current LTS
version is fine) and git. There is no macOS installer yet: Mac users can run
OpenMix from source with the commands below (VST®3 plugins are
Windows-only).

```bash
git clone https://github.com/blackmagic42/openmix.git
cd openmix
npm ci
npm start
```

### Native Windows application (C++)

Since version 0.3.0, OpenMix for Windows is a single C++20 program, without
Electron: its source is in `native/app`, on top of the audio engine in
`native/engine`. This is the version in the Releases. To build it (Visual Studio 2022
with the C++ workload, CMake 3.25 or newer and Node.js; no `npm ci` needed):

```bash
node tools/build-app.js          # → native/app/build/Release/OpenMix.exe
node tools/build-app.js --tests  # the same, plus its tests
node tools/build-installer.js    # → dist/OpenMix-Setup-0.3.0.exe (needs NSIS 3)
```

VST®3 plugins are included only if Steinberg's SDK is in `native/vst3sdk`
(`npm run build:vst` downloads it).

### Building the former Electron installer

```bash
cd openmix
npm ci                 # exact dependency versions from package-lock.json
npm run icon           # (optional) regenerates build/icon.ico from build/logo.png
npm run dist           # → dist/OpenMix-Setup-x.y.z.exe (NSIS installer)
npm run dist:portable  # → portable version, no installation needed
```

Before packaging, `npm run dist` builds the VST3 host (`npm run build:vst`,
which needs Visual Studio 2022: see below) and regenerates
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) (`npm run notices`); it
stops if a bundled package's licence isn't on the allowlist in
`tools/gen-notices.js`, or if `node_modules` doesn't match
`package-lock.json` (run `npm ci`).

> ⚠️ If the window doesn't open: make sure the `ELECTRON_RUN_AS_NODE`
> environment variable isn't set in your terminal.

> To look into a bug: the developer tools (F12) work when OpenMix runs from
> source; an installed OpenMix turns them on only when started with
> `--devtools` (in PowerShell:
> `& "$env:LOCALAPPDATA\Programs\turbo-mix\OpenMix.exe" --devtools`).

## VST®3 plugins (Windows)

<!-- Steinberg's official "VST Compatible" logo goes here once the file is in
     src/img/ (unaltered, at least 76 px wide): see the VST usage guidelines
     shipped with the SDK (VST3_Usage_Guidelines.pdf, sections 1-4 and 14). -->

**Off by default**: turn them on from the menu of any **VST3** button, or in
⚙ Settings → VST3 plugins. Plugins run inside OpenMix with the same access to
your PC: only use plugins you trust. OpenMix hosts effects, not VST
instruments.

There are five **VST3** buttons: one under each mixer channel's fader, one on
the master. Each inserts an installed VST3 effect; on a deck it comes after
the EQ and the filter (the headphone cue hears it too). Click the button again
to open the plugin's own editor, bypass it, save its settings, swap it or
remove it. The plugin and its settings are kept and come back at the next
launch.

![The VST3 menu of a deck](docs/screenshot-vst.png)

- OpenMix lists the plugins when you ask: "Scan for VST3" looks in
  `C:\Program Files\Common Files\VST3` and in the folders you add, and the
  list is kept for the next launches. Each plugin is examined in a separate
  process, so a broken one can't take OpenMix down during the scan.
- The button's menu shows the latency the plugin declares, in samples.
- Tempo-synced effects (delays, LFOs…) receive the deck's BPM.
- A plugin that crashes is usually just switched off, without taking OpenMix
  down with it; one that crashed OpenMix while loading, saving its settings
  or opening its editor is not reloaded automatically at the next launch.

Building the native host from source: `npm run build:vst` (Visual Studio 2022
with the C++ workload, CMake and git; Steinberg's VST 3 SDK, MIT license, is
downloaded the first time). Without Visual Studio, set `OPENMIX_NO_VST=1` (in
PowerShell: `$env:OPENMIX_NO_VST = "1"`): `npm run dist` then builds an
installer without VST3 inserts. `OPENMIX_VST_PATH` adds plugin folders
(separated by `;`) for testing.

VST is a registered trademark of Steinberg Media Technologies GmbH.

## Studio (Windows)

The **STUDIO** button opens a workstation that plays along with the decks,
locked to the master's tempo and bar.

![The Studio: arrangement, piano roll and synth](docs/screenshot-studio.png)

- **Patterns** (up to 64, 16 bars each): a step rack for drums, a piano roll
  for melodies, swing, undo and redo
- **Arrangement**: 8 tracks, up to 512 bars
- **Sounds**: a built-in synth with 10 presets, an 8-sound drum kit, and your
  own audio files (MP3, WAV, FLAC, OGG, M4A)
- **Sample editor**: trim, fades, reverse, normalize, pitch, fit to a number
  of beats
- **On stage**: the notes scroll as a 5th track under the decks, with
  play/stop, loops of 4, 8, 16 or 32 beats and a shift by one beat. The **ST**
  button keeps it on screen

## SoundCloud

- Connect your account from the library's SoundCloud tab ("Log in") — and a
  friend's for a back-to-back set: each account plays with its own
  subscription. Remove a friend's account at the end of the set: the
  SoundCloud tab lists the accounts once two are connected, right-click the
  friend's → "Remove this account"; see [PRIVACY.md](PRIVACY.md).
- Tracks are streamed. So that a track reloads instantly, OpenMix keeps a
  temporary cache that empties itself (limited in size and age, least
  recently used first); subscription-only (Go+) tracks, and stems made from
  them, are never kept after the session. SoundCloud tracks can't be exported
  to USB.
- SoundCloud tracks are credited to SoundCloud, with links to the track's
  page and to the artist.
- Streams that SoundCloud delivers encrypted (DRM) are flagged 🔒 and are
  neither played nor downloaded.
- This integration is unofficial: OpenMix talks to SoundCloud through the
  same web interface as the soundcloud.com website, not through a registered
  SoundCloud API application. It is not endorsed by SoundCloud and may stop
  working if SoundCloud changes its site.

## Downloads by link (optional)

Off by default. When you turn them on in ⚙ Settings, OpenMix first explains
what you may download, then installs [yt-dlp](https://github.com/yt-dlp/yt-dlp)
(a separate open-source tool) from its official GitHub page when you confirm.
Downloaded files go to `Music\OpenMix` (changeable in ⚙ Settings).

- **Only download what you have the right to download**: your own uploads,
  tracks the artist offers as free downloads, Creative Commons music… Whether
  you may download something depends on the site's terms and on your local
  law: YouTube's terms, for example, don't allow downloading except where
  YouTube offers it.
- For YouTube, yt-dlp needs a JavaScript runtime, which OpenMix doesn't
  provide: if you install [Deno](https://deno.com), yt-dlp finds it on its
  own (restart OpenMix after installing it).
- Age-restricted videos need a YouTube sign-in: either sign in to Google in an
  OpenMix window, or let yt-dlp use your default browser's YouTube session.
  Each route asks for your consent the first time, and your choice can be
  changed in ⚙ Settings. Only YouTube cookies are kept, encrypted. The OpenMix
  window presents itself to Google as the Chrome browser, because Google
  refuses sign-ins from embedded browsers; a secondary Google account is a
  good idea. Details in [PRIVACY.md](PRIVACY.md).

## Phone console

The server starts automatically with the app (port **8722**), so phones and
guests connect with no pairing: **every device on a network your PC is
connected to (Wi-Fi, Ethernet, a VPN such as Tailscale) can open the console
and the guest page.** Use it on a network you trust (your own router or phone
hotspot). On first launch, Windows Firewall may ask: allow private networks,
and make sure Windows treats the network you mix on as private (Settings →
Network & internet → Wi-Fi or Ethernet → that network → Network profile type
→ Private network). By default, Windows marks new networks, phone hotspots
included, as public, and the firewall then keeps phones away from OpenMix.

- **Browser**: open `http://PC_IP:8722` on the phone (same Wi-Fi)
- **Guests / requests**: have your guests scan `http://PC_IP:8722/guest` (QR
  code under the REQUESTS button in the top bar) — votes and messages arrive
  there. Messages are shown only to you; votes are visible to all guests.
  Guests see the playable tracks of the library view you have open (names
  and BPM), never your folders, playlists or history. On the guest page's
  ☁ SOUNDCLOUD tab, guests' searches are sent to SoundCloud from your PC,
  anonymously (never with your account), and cover images come from
  SoundCloud

The phone interface is served from `src/remote.html` and re-read on every
load: phones get a change on their next reload, with
nothing to reinstall on the phone (edit it when running OpenMix from source).

## Gamepad

Plug in a gamepad (up to 4). Long-press Share/View = full on-screen controls
help. Each player has their own color, pad mode, selections and personal FX
unit.

### The buttons

The D-pad moves your cursor around the **control grid**: columns are the
decks (+ the FX rack on the right), rows are the knobs (TRIM → HI → MID →
LOW → FILTER), the top row is MASTER, and below FILTER you switch to
**library navigation**.

| Button | Action |
|---|---|
| **D-pad ◀▶▲▼** | Move around the grid (decks × knobs, MASTER at the top, FX rack on the right, library at the bottom) |
| **Cross / A** | Play/Pause · in navigation: open a playlist or **load and play** the track (press again = pause) |
| **Circle / B** (short) | FX + FILTER to 0 (the selection is kept) + hovered knob back to neutral · in navigation: back |
| **Circle / B** (long) | **CUT** selection (see below) |
| **Square / X** (short) | FX duration: 1/2 → 3/4 → 1 → 2 beats |
| **Square / X** (held) | The effect list appears and scrolls — release on the one you want |
| **Triangle / Y** | **CUT**: cuts the selected decks all at once — press again and everything comes back at once |
| **L1 / R1** | Track volume − / + (hold) · MASTER row: the hovered master knob · **R1 with a selection: EVERYTHING to 0 + deselect** |
| **L2 / R2** | The **pads**: left / right half, the row sets the strength (TRIM = strong → FILTER = fine) · FX column: duration ÷2 / ×2 · MASTER row: BPM − / + (synced decks follow) |
| **Share/View** (short) | Change YOUR pad mode: JUMP → LOOP → CUE → KEY → PAD FX → SAMPLER (each player keeps their own) |
| **Share/View** (long) | Full on-screen help |
| **Options/Menu** | Deck BEAT SYNC ON/OFF |
| **Left stick ▲▼** | The hovered knob · **with a selection: the FILTERS of all your selected tracks** |
| **Left stick ◀▶** (held ½ s) | Nudge the track like a CDJ jog wheel (on release, auto-snap keeps your alignment) · **active loop: adjust the loop** (▶ +1 segment, ◀ shrink) |
| **Right stick ▲▼** | Track **FX level** (MASTER row = all) |
| **Right stick ◀▶** (held ½ s) | Zoom the waveforms in / out |
| **L3** (left stick click) | Overall FILTER ON/OFF (COLOR) |
| **R3** (right stick click) | **Select the track** (see below) · FX column: unit ON/OFF |
| **PS/Xbox button** | Cut / restore the hovered knob · on LOW: the **bass switches to this deck** (never two basses at once) |

### SELECTION mode (the heart of multiplayer)

Press **R3** on a deck: the track is **selected** in your color — its FX and
filter are armed in one go. Press again to remove it; you can select several
tracks (they then all react together).

While you have a selection:

- **Left stick ▲▼ = the FILTER** of all your selected tracks at once (the
  right stick stays on FX — never the other way round);
- **Right stick ▲▼ = the FX level** applied to your selection, with YOUR
  personal FX unit (each player has their own);
- **L2 / R2 = the FX duration** (÷2 / ×2) instead of the pads — except in
  LOOP mode, where the loop pads keep priority;
- **Short Circle = everything to zero** (FX cut, filter to neutral) but the
  selection and arming STAY: you can fire an effect again right away;
- **R1 = the big reset**: FX to zero, filters to neutral AND deselect —
  straight back to a clean mix;
- **Triangle = CUT**: the selected decks cut out instantly, press again and
  everything comes back — the classic "drop" effect;
- Two players can select **the same deck**: their effects combine, and the
  display shows each player's color.

## The HTTP API (OpenMix's "SDK")

All of OpenMix can be controlled over HTTP on port 8722 — enough to build
your own remotes, bots or integrations:

| Route | Method | Description |
|---|---|---|
| `/` | GET | Phone console (HTML) |
| `/guest` | GET | Guest page: votes + messages (HTML) |
| `/state` | GET | Full mix state (JSON, ~400 ms freshness): decks (title, BPM, position, tempo, volume, filter, EQ, loop, cues, master, sync), crossfader, master BPM, master volume |
| `/wave?d=N` | GET | Compact waveform of deck N (24 pts/s, 3 bands 0-255) |
| `/lib` | GET | The library view open on the PC (names + BPM) |
| `/guest/lib` | GET | What guests see of the library: playable tracks only (names + BPM) |
| `/requests` | GET | Guest votes (JSON); guests' messages are only included for requests made from the PC itself |
| `/cmd` | POST | JSON command — see below |
| `/vote` | POST | `{"name": "title", "bpm": 128}` to vote, `{"msg": "text"}` for a message |

Address the server by IP (`http://192.168.x.y:8722`), as `localhost` or by
the PC's name. Requests sent by web pages from other sites are refused,
request bodies are size-limited, and guests' votes and searches are
rate-limited (a phone's vote for a track counts once every 10 minutes):
scripts and apps that send no `Origin` header (curl, Python, Node…) work
normally, and scripts on the PC itself aren't de-duplicated.

### `/cmd` commands

```json
{"action": "play",    "deck": 0}
{"action": "cue",     "deck": 0}
{"action": "sync",    "deck": 0}
{"action": "vol",     "deck": 0, "value": 0.8}
{"action": "filter",  "deck": 0, "value": -0.3}
{"action": "trim",    "deck": 0, "value": 0.1}
{"action": "eq",      "deck": 0, "band": "low", "value": -1}
{"action": "bass",    "deck": 1}
{"action": "jump",    "deck": 0, "value": -1}
{"action": "hotcue",  "deck": 0, "value": 2}
{"action": "pad",     "deck": 0, "mode": "loop", "value": 7}
{"action": "loopin",  "deck": 0}
{"action": "loopout", "deck": 0}
{"action": "tempo",   "deck": 0, "value": 1.02}
{"action": "load",    "deck": 0, "value": 12}
{"action": "mbpm",    "value": 1}
{"action": "mvol",    "value": 0.9}
{"action": "xf",      "value": 0.5}
```

## Code structure

```
openmix/
├── main.js            Electron main process: window, HTTP server
│                      (console/guests), SoundCloud, Demucs, rekordbox grids
├── preload.js         Secure renderer ↔ main bridge
├── src/
│   ├── index.html     Main interface
│   ├── styles.css     "All black, one accent" design system
│   ├── remote.html    Phone console (2 landscape decks)
│   ├── guest.html     Guest page (votes/messages)
│   └── js/
│       ├── app.js     UI, decks, mixer, multiplayer gamepads, FX
│       ├── engine.js  Web Audio engine: decks, sync/PLL, FX, stems
│       ├── bpm.js     BPM/grid analysis v13
│       ├── key.js     Key detection, Camelot wheel
│       ├── library.js Library, cache, SoundCloud, queued analysis
│       ├── gamepad.js Gamepad mapping (up to 4 players)
│       ├── waveform.js Waveform rendering (zoom + minimap)
│       ├── midi.js    MIDI learn mapping
│       ├── vst*.js    VST3 inserts (worker + audio worklet)
│       └── i18n.js    English / French texts
├── native/app/        Native Windows application (C++20, no Electron)
├── native/engine/     Audio engine in C++ (libopenmix)
├── native/vsthost/    Native VST3 host (C++, Steinberg VST 3 SDK)
├── tools/             Build helpers (VST3 host, icon, promo, notices)
└── docs/SIGNING.md    Code signing plan (Windows installer)
```

## Privacy & your data

OpenMix has no account, no online server and no telemetry: the author
receives nothing. What it stores stays on your PC, in `%APPDATA%\Turbo Mix`
(the project's former name; on a Mac, `~/Library/Application Support/Turbo Mix`):

- your library data (analyses, cues, playlists, the last 300 tracks played)
  and your settings;
- the SoundCloud accounts you connect — yours, and a friend's for a
  back-to-back set — and, if you sign in for age-restricted videos, your
  YouTube cookies. These sign-ins are encrypted with Windows' per-user
  protection (DPAPI; the Keychain on a Mac);
- caches: SoundCloud audio (temporary, it empties itself), stems, and
  yt-dlp if you use downloads.

Guests' votes and messages stay in your PC's memory: they disappear when you
clear them or close OpenMix.

**To erase**: ⚙ Settings → Privacy & data (history, caches, sign out of all
accounts, delete everything), or let the uninstaller delete your data.
Removing a friend's SoundCloud account deletes it from this PC; it doesn't
sign them out at SoundCloud.

All the details — what is stored where, which services are contacted and
when, guests, GDPR: **[PRIVACY.md](PRIVACY.md)**.

## Responsible use

- OpenMix never decrypts DRM: SoundCloud streams delivered encrypted are
  flagged 🔒 and are neither played nor downloaded. No audio samples, presets
  or files from any commercial software are distributed with OpenMix.
- Downloads by link use yt-dlp, a separate tool installed only at your
  request, and are off by default. Download only what you have the right to
  download; whether you may depends on the site's terms and your local law.
- Playing music in public (bars, clubs, events, live streams) requires the
  appropriate licences (in France, SACEM) — the organizer's or yours. Mix
  recordings contain other people's music: check the rights before
  publishing them.

## Credits

OpenMix stands on the shoulders of others — thank you:

- [Electron](https://www.electronjs.org), [music-metadata](https://github.com/Borewit/music-metadata)
  and [qrcode](https://github.com/soldair/node-qrcode) (MIT) with their
  dependencies — licences in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
- [Steinberg VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) (MIT) —
  hosts VST®3 plugins
- [yt-dlp](https://github.com/yt-dlp/yt-dlp) (Unlicense) — downloads by
  link; installed separately, at your request
- [Demucs](https://github.com/facebookresearch/demucs) by Alexandre Défossez
  and Meta AI (MIT) — stem separation; installed separately with pip
- [KeyFinder](https://github.com/ibsh/libKeyFinder) key profiles by Ibrahim
  Sha'ath (libKeyFinder, GPL-3.0) — the key detection uses an approximation of
  its v2.1 tone-profile values (numbers only, no code)
- Pioneer DJ's published DDJ-FLX6 MIDI Message List and the
  [Mixxx](https://mixxx.org) project's DDJ-FLX6 mapping — references for the
  MIDI numbers of the DDJ-FLX6 preset, checked on a real device
- [crate-digger](https://github.com/Deep-Symmetry/crate-digger) by Deep
  Symmetry — documentation of the ANLZ analysis-file format used by the grid
  import
- Contributors: Johannes Eckert (English translation and language switcher,
  bar-aligned seeking, macOS and 2-deck fixes), and everyone who reports bugs

## License

[PolyForm Strict 1.0.0, with one additional permission](LICENSE). In short
(the LICENSE file is what counts):

- free to use for any noncommercial purpose, and the source is there to read;
- DJs may play paid gigs with it and keep what they earn;
- no selling OpenMix or making money from the software itself;
- no modified versions, no new software based on it, no redistribution: share
  the link to this page instead.

This is "source available", not open source in the usual sense. Versions up to
0.3.0 were published under the MIT license and stay under it. Third-party
components keep their own licences: see
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). The license grants
no rights to the trademarks listed below or to their logos (including
Steinberg's VST Compatible logo).
**OpenMix: free the mix.**

## Trademarks

- Pioneer DJ is a trademark of Pioneer Corporation, used under license by
  AlphaTheta Corporation. rekordbox is a trademark or registered trademark of
  AlphaTheta Corporation.
- YouTube, Google and Android are trademarks of Google LLC.
- PlayStation and PS are registered trademarks or trademarks of Sony
  Interactive Entertainment Inc.
- Xbox and Windows are trademarks of the Microsoft group of companies.
- VST is a registered trademark of Steinberg Media Technologies GmbH.
- SoundCloud, DDJ, CDJ, Serato, Traktor, Numark, Denon DJ, Hercules, macOS,
  Python, Deno and all other product and company names mentioned are
  trademarks or registered trademarks of their respective owners.

OpenMix is an independent project: it is not affiliated with, sponsored,
approved or endorsed by any of these companies. Their names are used only
to say which hardware, software or services OpenMix works with.
