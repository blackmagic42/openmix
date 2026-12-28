# OpenMix for Windows: privacy notice

_Last updated: 26 December 2026. Native version (0.3 and later)._
_Version française : PRIVACY.fr._

This notice explains what OpenMix does with data. It is written by the developer
of a free hobby project to be as accurate as possible, but it is not
legal advice.

## In short

- OpenMix runs on your PC. There is no OpenMix account, no OpenMix online server
  and no telemetry: no analytics, no crash reports sent, no ads. **The author
  receives no data at all.**
- What OpenMix stores stays on your PC, in its data folder: `%APPDATA%\OpenMix`.
- OpenMix contacts online services only when you use a feature that needs them:
  SoundCloud, YouTube through yt-dlp, GitHub to install yt-dlp. It does not look
  for a new version of itself.
- The phone console and the guest page are served to devices on the networks your
  PC is connected to.
- You can delete everything from Settings → Privacy & data, or when you
  uninstall.

## What OpenMix stores on your PC

Everything is in `%APPDATA%\OpenMix`: paste this into File Explorer's address bar
to open it.

- **Library** (`library.jsonl` and its backup): the paths of your audio files and
  their analyses (BPM, beat grids, keys, waveform previews, covers), your hot
  cues, grid edits and playlists, the last folder you opened, and the last 300
  tracks played, with date and time.
- **Settings** (`settings.json` and its backup): language, audio outputs, deck
  options, MIDI mappings, gamepads, sampler pads, VST3 plugins and their
  settings, the folders you chose, the Studio project, the last session, and your
  answers to OpenMix's consent questions.
- **SoundCloud sign-ins** (in `settings.json`): for each connected account, yours
  or a friend's for a back-to-back set, its name and its sign-in token. The token
  is **encrypted**.
- **YouTube sign-in** (`yt-native.bin`), optional, for age-restricted videos:
  YouTube cookies only, **encrypted**.
- **SoundCloud copies** (`sc-cache`): tracks you streamed, so they reload at once.
  2 GB and 30 days at most. Subscription-only (Go+) tracks are deleted when
  OpenMix closes.
- **Stems** (`stems`): the vocals, drums, bass and other parts of tracks you
  split. 10 GB at most, unless you change this limit; the least used go first.
- **Recordings** (`recordings`): your mixes, until you give them a place. OpenMix
  offers them to you when it starts and never deletes them on its own.
- **yt-dlp** (`bin`), if you agreed to install it.
- **Sign-in pages** (`web-soundcloud`, `web-youtube`): the working files of the
  browser built into Windows (WebView2). The session itself is private: it stays
  in memory and goes away with the window.
- **Log** (`openmix.log`): technical messages, names of devices and of the
  tracks you load. No token, no cookie, no password. 4 MB at most.
- **Detailed diagnostics** (`openmix-trace.log`), only if you turn them on in the
  settings: every command, MIDI message, name and place of the tracks you load,
  and the names of the sites contacted. No token, no cookie, no password. It stays
  on this PC. 16 MB at most.
- **Crash reports** (`crash-….dmp`), the last five: a piece of OpenMix's memory at
  the time of the crash, which may contain file names. OpenMix sends them to
  nobody. Windows may make a report of its own, depending on your Windows
  settings.
- **Temporary files** (`temp`): tracks converted to be played, deleted after use.

**About the encryption of sign-ins.** It uses the data protection of Windows tied
to your user account (DPAPI). That protects them if the folder is copied off your
PC or read from another Windows account; on a new PC, you simply sign in again. It
does **not** protect them from malware running under your own Windows account.

**Your own files** (music, downloads in `Music\OpenMix` or the folder you chose,
mixes you saved, USB exports) are yours: neither deleting the data nor
uninstalling touches them.

## Signing in

The SoundCloud and Google sign-in pages are those services' own: what you type
there (password, codes) goes to them, not to OpenMix. OpenMix keeps only the
result described above.

**A friend's SoundCloud account.** Their sign-in is stored on your PC like yours.
Tell them, and remove their account when the set is over (right-click their name
in the SoundCloud tab). This deletes it from this PC only: to end the session at
SoundCloud itself, they can sign out of their sessions from their account
settings, or change their password.

**YouTube, in two ways.** Both are optional, and OpenMix asks for your consent the
first time.

- *In an OpenMix window*: you sign in to Google in a window that presents itself
  as the Chrome browser, because Google refuses browsers embedded in apps. Only
  the YouTube cookies are kept. Consider using a secondary Google account.
- *With your browser's session*: for YouTube links only, yt-dlp reads your default
  browser's cookies. Like a browser, it sends each cookie only to the site it
  belongs to. OpenMix doesn't keep them.

## Online services: who is contacted, and when

Each one receives your IP address, like any website you visit, and handles your
data under its own policy.

- **SoundCloud**: when you sign in, search or play SoundCloud tracks, or when a
  guest searches there. It receives your searches and the tracks played, with your
  token if you are signed in. Guests' searches are sent anonymously, never with an
  account.
- **Google / YouTube**: when you search YouTube, download a YouTube link or sign
  in. It receives your searches, your links, and your YouTube cookies if you
  signed in.
- **Another website whose link you paste**: when you download that link, through
  yt-dlp.
- **GitHub**: when you install or reinstall yt-dlp; OpenMix asks first. No
  identifier, no data about you.
- **Meta** (dl.fbaipublicfiles.com): the first time Demucs separates stems,
  Demucs, not OpenMix, downloads its model.

**VST®3 plugins**, off until you turn them on, are programs from other publishers
that run inside OpenMix with the same access to your PC. Some contact their
publisher on their own: OpenMix doesn't control that.

Privacy policies:
SoundCloud <https://soundcloud.com/pages/privacy>,
Google / YouTube <https://policies.google.com/privacy>,
GitHub <https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement>,
Meta <https://www.facebook.com/privacy/policy/>.

## Your local network: phone console and guest page

OpenMix opens a small web server on port 8722 as soon as it starts, so that phones
and guests connect without pairing. **Every device on a network your PC is
connected to (Wi-Fi, Ethernet, hotspot, VPN) can therefore open, unless a firewall
blocks it:**

- the phone console, which shows the decks and the library view you have open
  (including your play history, when that is the one), and can control the mix;
- the guest page, which shows only the playable tracks of that view, names and
  BPM, and the votes.

So use the phone console on a network you trust. OpenMix refuses requests sent by
pages of other sites, limits the size of requests and the pace of votes, and never
shows guests' messages to other phones. The Android app stores only your PC's IP
address, on the phone.

## Guests

- **What a guest sends**: a vote for a track, or a message of 140 characters at
  most. No name, no account.
- **Where it goes**: to the DJ's PC, in memory only, until the DJ clears the
  requests or closes OpenMix. Never to the disk, never to the author.
- **Who sees what**: messages, the DJ only. Votes, every guest.
- **The SoundCloud tab**: the search is sent by the DJ's PC, without an account.
  The covers load from SoundCloud onto the guest's phone, so SoundCloud sees that
  phone's IP address.
- **On the guest's phone**: its browser remembers the tracks it voted for, for 12
  hours at most.
- The phone's address on the local network is kept in memory for about ten
  minutes, against spam. It is never written to disk.

## How to delete your data

1. **In OpenMix**: Settings → Privacy & data. There you can clear the history or
   the SoundCloud copies, forget the sign-ins, or delete all your data (done at
   the next start). Stems have a button of their own, in the stems settings.
2. **When uninstalling**: the uninstaller asks whether to delete your data too.
   Without an answer from you, it keeps them.
3. **By hand**: quit OpenMix, then delete the folder `%APPDATA%\OpenMix`.

The first two ways always leave the `recordings` folder: save or delete the mixes
in it yourself.

Signing out deletes the sign-in from this PC only: to end the session at
SoundCloud or Google, sign out of all sessions from that account's security
settings, or change the password.

## If you come from the old version (0.2 or earlier)

The old version, made with Electron, kept its data in `%APPDATA%\Turbo Mix`.
OpenMix reads your library there once, and uses the stems already made there,
without changing anything. Your SoundCloud sign-ins are taken over once too, and
encrypted again for OpenMix. The YouTube one is not: sign in again once.

The installer removes the old program but keeps this folder. When you no longer
need it, delete it by hand, after checking whether a mix is left in its
`recordings` folder. The oldest versions kept sign-ins there without encryption,
and saved SoundCloud tracks as MP3 files in `Music\TurboMix`.

## GDPR (EU General Data Protection Regulation)

- **The author receives no personal data** from OpenMix: the project is therefore
  neither a controller nor a processor of your data.
- **Personal use**: using OpenMix at home or at a private party is generally a
  "purely personal or household activity", to which the GDPR does not apply
  (Article 2(2)(c)).
- **DJs at professional or public events**: if you use the guest page, you are the
  controller of the guests' requests and messages. The page already tells them
  what happens to these requests, but not who is responsible: put your name and a
  contact next to the QR code, clear the requests at the end of the night, and
  don't reuse messages for anything else.
- **Online services** are responsible for the data they receive when you use them.

## Contact

Questions, or a mistake in this notice: open an issue at
<https://github.com/blackmagic42/openmix/issues>. Issues are public: never post
sign-in tokens, cookie files, crash reports, unchecked log files or guests'
messages there.

VST is a registered trademark of Steinberg Media Technologies GmbH.
