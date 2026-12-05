# OpenMix privacy notice

🇫🇷 Version française : [PRIVACY.fr.md](PRIVACY.fr.md)

_Last updated: 19 October 2026._

> This notice explains what OpenMix does with data. It is written by the
> developer of a free, open-source hobby project to be as accurate as
> possible, but it is **not legal advice**.

## In short

- OpenMix runs on your PC. There is no OpenMix account, no OpenMix online
  server and no telemetry: no analytics, no crash reports, no ads. **The
  author receives no data at all.**
- What OpenMix stores stays on your PC, mostly in the data folder
  `%APPDATA%\Turbo Mix` (the project's former name). Running from source on
  macOS: the data folder is `~/Library/Application Support/Turbo Mix`,
  downloads go to `~/Music/OpenMix`, and sign-ins are protected by the macOS
  Keychain instead of DPAPI.
- OpenMix contacts online services only when you use a feature that needs
  them: SoundCloud, YouTube through yt-dlp, GitHub. The phone console and the
  guest page are served to devices on the networks your PC is connected to.
- You can delete everything from ⚙ Settings → Privacy & data, or when you
  uninstall.

## What OpenMix stores on your PC

Unless noted, everything is in `%APPDATA%\Turbo Mix` (paste this into File
Explorer's address bar to open it).

| Data | Where | Kept | How to delete |
|---|---|---|---|
| **Library**: the paths of your audio files and their analyses (BPM, beat grids, keys, waveform previews, covers), your hot cues, grid edits and playlists, the last folder you opened and the last SoundCloud link you opened | `turbo-mix-cache.json` | Until you delete it | ⚙ Settings → Privacy & data → delete all OpenMix data |
| **Play history**: the last 300 tracks played, with date and time | `turbo-mix-cache.json` | The 300 most recent | ⚙ Settings → Privacy & data → clear the history |
| **Settings**: preferences (language, audio outputs, deck options), MIDI mappings for each controller, sampler pads, VST®3 plugin folders, the plugins found in them and each deck's plugin settings, the download folder, the Python found for Demucs, the last session (the tracks on the decks and the mixer settings, which OpenMix reloads on startup if you turned that on), and your choices in OpenMix's consent dialogs | `turbo-settings.json` and the `Local Storage` folder | Until you change or delete them | ⚙ Settings → Privacy & data → delete all OpenMix data |
| **SoundCloud sign-ins**: for each connected account (yours, and a friend's added for a back-to-back set), the username and the sign-in token | Data folder, **encrypted** (see below) | Until you remove the account | With two or more accounts connected, the SoundCloud tab lists them: right-click one → "Remove this account". Any number of accounts: ⚙ Settings → Privacy & data → sign out of all accounts |
| **YouTube sign-in** (optional, for age-restricted videos): YouTube cookies only | Data folder, **encrypted** (see below) | Until you sign out | ⚙ Settings → YouTube account → Sign out |
| **SoundCloud audio cache**: tracks you streamed, so they reload instantly | `sc-cache` | Temporary: limited in size and age, it empties itself (least recently used first). Subscription-only (Go+) tracks are never kept after the session | ⚙ Settings → Privacy & data |
| **Stems**: the separated vocals, drums, bass and other parts of tracks you split | `stems` | Until deleted (large: often hundreds of MB per track). Stems of subscription-only (Go+) SoundCloud tracks are never kept after the session | ⚙ Settings → Privacy & data |
| **yt-dlp**, if you turned downloads on | `bin` | Until deleted | ⚙ Settings → Privacy & data → delete all OpenMix data |
| **Log files**: technical messages (errors, devices detected) to help fix problems; sign-in tokens and cookies are removed from them | `logs` | Size-limited, old lines are dropped | Delete the folder, or delete all OpenMix data |
| **Electron's working files**: the browser engine's caches (cover images OpenMix displayed, compiled code, GPU shaders), its network state and its own storage | `Cache`, `Code Cache`, `GPUCache`, `Network`, `Session Storage`… | Managed by Electron, rebuilt as needed | ⚙ Settings → Privacy & data → delete all OpenMix data |
| **Your own files**: downloads, mix recordings, USB exports | `Music\OpenMix` or the folder you chose; recordings and exports where you save them | They're yours | Deleting OpenMix data or uninstalling never touches them. OpenMix moves a file, or puts one in the Recycle Bin, only when you ask it to (see [How to delete your data](#how-to-delete-your-data)) |

**About the encryption of sign-ins.** SoundCloud tokens and YouTube cookies
are encrypted with Windows' per-user data protection (DPAPI, through
Electron's `safeStorage`; when you run OpenMix from source on macOS, the
macOS Keychain protects them instead). That protects them if the folder is
copied off your PC or read from another Windows account — after moving to a
new PC, you simply sign in again. It does **not** protect them from malware
running under your own Windows account.

The SoundCloud and Google sign-in windows are those services' own pages:
what you type there (password, codes) goes to them, not to OpenMix. These
windows use temporary sessions that are discarded when they close; OpenMix
keeps only the result described above.

### SoundCloud: friends' accounts (back-to-back)

When a friend signs in to their SoundCloud account on your PC for a b2b set,
their sign-in is stored on your PC like yours. Tell them, and remove their
account when the set is over (right-click it in the SoundCloud tab's account
list → "Remove this account"). Removing an account deletes it from this PC
only: to end the session at SoundCloud itself, they can sign out of their
sessions from their SoundCloud account settings, or change their password.

### YouTube: the two sign-in routes

Age-restricted videos need a YouTube sign-in. Both routes are optional, and
each one asks for your consent the first time; your answer is remembered and
can be changed in ⚙ Settings.

- **Sign in through an OpenMix window**: you sign in to Google in a window of
  OpenMix. That window presents itself to Google as the Chrome browser,
  because Google refuses sign-ins from browsers embedded in apps. Only the
  YouTube cookies are kept, encrypted. Consider using a secondary Google
  account.
- **Use your default browser's session**: for YouTube links only, yt-dlp
  reads your default browser's cookies on this PC to use the YouTube session
  you already have there. Like a browser, it sends each cookie only to the
  site it belongs to, so only YouTube's and Google's cookies go out, to
  YouTube and Google. OpenMix doesn't keep them.

## Online services: who is contacted, and when

OpenMix contacts these services only for the features listed below. Each
one receives your IP address, like any website you visit, and handles your
data under its own privacy policy.

| Service | Contacted when | What it receives |
|---|---|---|
| **SoundCloud** (soundcloud.com, api-v2.soundcloud.com, sndcdn.com) | You sign in, browse, search or play SoundCloud tracks; a guest searches the guest page's ☁ SOUNDCLOUD tab | Your searches and the tracks you play — with your account's sign-in token when you're signed in. Guests' searches are sent anonymously, never with an account |
| **Google / YouTube** (accounts.google.com, youtube.com, googlevideo.com, i.ytimg.com) | Only with downloads turned on: you search YouTube, download a YouTube link, or sign in | Your searches and links; your YouTube cookies if you signed in |
| **Any website whose link you paste** | You download that link (through yt-dlp) | The link |
| **GitHub** (github.com and its download servers) | You install or update yt-dlp (OpenMix asks first); OpenMix checks for a new version, if that check is on in ⚙ Settings | No identifier and no data about you |
| **Meta** (dl.fbaipublicfiles.com) | The first time Demucs separates stems, Demucs (not OpenMix) downloads its model | Nothing else |

**VST®3 plugins** (off until you turn them on) are programs from other
publishers that run inside OpenMix, with the same access to your PC. Some
contact their publisher on their own (licence checks, updates): OpenMix
doesn't control that.

Privacy policies: [SoundCloud](https://soundcloud.com/pages/privacy) ·
[Google / YouTube](https://policies.google.com/privacy) ·
[GitHub](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) ·
[Meta](https://www.facebook.com/privacy/policy/).

## Your local network: phone console and guest page

OpenMix starts a small web server on port 8722 as soon as it opens, so that
phones and guests connect instantly, without pairing. **Every device on a
network your PC is connected to (Wi-Fi, Ethernet, a hotspot your PC shares, a
VPN such as Tailscale) can therefore open, unless a firewall blocks it:**

- the phone console, which shows the decks (titles, BPM, position…) and the
  library view you have open (track, folder and playlist names, BPM —
  including your play history, or the SoundCloud account names, when that is
  the view you have open), and can control the mix;
- the guest page, which shows only the playable tracks of that view (names
  and BPM — never your folders, playlists or history) and the votes.

So use the phone console on a network you trust. OpenMix refuses requests
sent by web pages from other sites (a website you visit can't drive your mix),
limits the size of requests and the pace of guests' votes and searches, and
never shows guests' messages to other phones.

The Android app stores only your PC's IP address, on the phone.

## Guests (audience requests)

- **What a guest sends**: a vote for a track (its name and BPM; for a
  SoundCloud result, also the track's link and its cover image's link) or a
  short message (up to 140 characters). No name, no account.
- **Where it goes**: to the DJ's PC only, kept in memory — never written to
  disk, never sent to the author or anyone else.
- **Who sees what**: messages are shown only to the DJ. Votes (track names
  and vote counts) are visible to every guest on the page.
- **How long**: until the DJ clears the requests or closes OpenMix.
- **The ☁ SOUNDCLOUD tab**: a guest's search is sent to SoundCloud by the
  DJ's PC, anonymously (never with the DJ's or a friend's account). The cover
  images load straight from SoundCloud's servers onto the guest's phone, so
  SoundCloud sees that phone's IP address.
- **On the guest's phone**: the guest page remembers, in that phone's
  browser, which tracks it already voted for — for 12 hours at most, and
  forgotten as soon as the DJ starts a new list. Clearing the browser's site
  data removes it too.
- Like any web server, OpenMix sees a guest phone's address on the local
  network. It keeps it in memory only, for about ten minutes, to block spam
  (a phone's vote for a track counts once every 10 minutes), then forgets
  it; it is never written to disk or to a log.
- The guest page explains all this to guests (ⓘ Privacy, under its header).

## How to delete your data

1. **In OpenMix**: ⚙ Settings → Privacy & data — clear the history, the
   SoundCloud cache or the stems, sign out of all accounts, or delete all
   OpenMix data (OpenMix then restarts empty). Also: ⚙ Settings → YouTube
   account → Sign out; with two or more SoundCloud accounts, right-click one
   in the SoundCloud tab's account list → "Remove this account"; the Clear
   button in the REQUESTS panel for guests' requests.
2. **When uninstalling**: the uninstaller asks whether to delete your
   OpenMix data too.
3. **By hand**: quit OpenMix, then delete the folder `%APPDATA%\Turbo Mix`
   (on macOS, `~/Library/Application Support/Turbo Mix`).

Deleting OpenMix data or uninstalling never touches your music, downloads,
recordings or USB exports. OpenMix moves or deletes music files only when
you organize "My OpenMix music": "Move to recycle bin" sends a file or
folder to the Recycle Bin, and a file you move into a folder that already
holds the same file goes to the Recycle Bin instead of becoming a duplicate.
Signing out deletes the sign-in from this PC only: to end the session at
SoundCloud or Google, sign out of all sessions from that account's security
settings, or change the password.

## If you used OpenMix 0.2.0 or earlier

- Older versions saved SoundCloud tracks added to playlists as MP3 files in
  `Music\TurboMix`. That folder is in your Music folder and OpenMix doesn't
  delete it: remove it yourself if you don't need it.
- Older versions stored sign-ins without encryption. To be sure nothing old
  remains, use ⚙ Settings → Privacy & data → delete all OpenMix data, or
  delete `%APPDATA%\Turbo Mix` by hand, then sign in again.

## GDPR (EU General Data Protection Regulation)

- **The author receives no personal data** from OpenMix: there is no OpenMix
  online server, account, analytics or telemetry. The OpenMix project is therefore
  neither a controller nor a processor of your data.
- **Personal use**: using OpenMix for yourself, at home or at a private
  party with friends, is generally a "purely personal or household
  activity", to which the GDPR does not apply (Article 2(2)(c)).
- **DJs at professional or public events**: if you use the guest page at
  events you're paid for or that are open to the public (bars, clubs,
  weddings as a hired DJ, festivals…), you decide why and how guests'
  requests and messages are processed, so you are the controller of that
  data. In practice:
  - the guest page already tells guests what happens to their requests
    (ⓘ Privacy). What it can't say is who is responsible: put your name and
    a contact next to the QR code, for example "Requests: DJ _name_ —
    _contact_; see ⓘ Privacy on the page";
  - clear the requests at the end of the night, and don't reuse messages for
    anything else.
- **Friends' accounts (b2b)**: their sign-in is stored on your PC. Tell them,
  and remove it when the set is over.
- **Online services** (SoundCloud, Google/YouTube, GitHub, websites you
  download from) are responsible for the data they receive when you use them;
  OpenMix's author has no access to it.

## Contact

Questions, or a mistake in this notice: open an issue at
<https://github.com/blackmagic42/openmix/issues>. Issues are public: never
post sign-in tokens, cookie files, unchecked log files or guests' messages
there.

## Changes to this notice

This notice is part of the source code: every change is visible in the
project's Git history.

---

VST is a registered trademark of Steinberg Media Technologies GmbH.
