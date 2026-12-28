<p align="center">
  <img src="build/logo.png" alt="OpenMix" width="360">
</p>

# OpenMix

🇬🇧 English version: [README.md](README.md)

**Le logiciel DJ gratuit, au code visible — 4 decks, contrôleurs Pioneer DJ DDJ et
tout matériel DJ USB-MIDI, manettes de jeu, téléphones.**

![OpenMix — 4 decks, vagues 3 bandes, mixer 4 voies, bibliothèque](docs/screenshot-main.png)

OpenMix est un logiciel DJ complet et gratuit : détection de BPM et
grilles de temps précises, mix à 4 platines, **jusqu'à 4 joueurs qui mixent
ensemble à la manette**, une console tactile sur téléphone et un système de
demandes du public. Il tourne sur ton PC : pas de compte OpenMix, pas
d'abonnement, pas de télémétrie — rien n'est jamais envoyé à l'auteur. Les
services en ligne (SoundCloud, YouTube via yt-dlp, GitHub) ne sont contactés
que quand tu utilises les fonctions qui en ont besoin : voir
[Vie privée et données](#vie-privée-et-données).

L'interface est en anglais par défaut : passe-la en français dans
⚙ Settings → Language. Bugs et idées bienvenus dans les
[Issues](https://github.com/blackmagic42/openmix/issues).

## Fonctionnalités

- **4 decks** avec vagues 3 bandes, grilles de temps rigides (analyse v13 :
  balayage BPM double-score, verrouillage entier, ancrage kick), sync
  intelligent (le master n'est jamais recalé, ton placement au jog est
  respecté), key shift, beat jump, boucles calées **et** manuelles IN/OUT,
  hot cues persistants (10 par piste)
- **Multi-joueurs à la manette** (PS/Xbox) : matrice de contrôle navigable,
  modes JUMP/LOOP/CUE/KEY par joueur, sélections par joueur avec effets FX
  personnels, bascule de basses exclusive, reset du mix sur R1
- **STEMS** : séparation voix/batterie/basse/instru avec Demucs, qui tourne
  sur ton PC, avec mute par groupe (optionnel : il faut Python et Demucs, voir
  [Installation](#installation-pc))
- **SoundCloud** : connexion à ton compte (et à celui d'un pote pour un b2b),
  playlists, et recherche dans TOUT le catalogue (Entrée dans la barre de
  recherche) — voir [SoundCloud](#soundcloud)
- **Console téléphone** (dans le navigateur du téléphone) : 2 platines
  paysage, jog wheels, pads, EQ, faders, bibliothèque — pilote le PC en Wi-Fi
- **Demandes du public** : tes invités scannent un QR code, votent les
  morceaux et t'envoient des messages — sans appli à installer, sans compte ;
  votes et messages restent dans la mémoire de ton PC
- **Import de grilles** : lit les fichiers d'analyse (ANLZ) déjà présents sur
  ton disque pour reprendre tes grilles existantes sans tout ré-analyser
  (bouton d'import dans ⚙ Paramètres)
- **Platines & contrôleurs DJ** : préréglage intégré pour la Pioneer DJ
  DDJ-FLX6, et tout matériel DJ USB-MIDI — chaque bouton est mappable (voir
  ci-dessous)
- **Tonalités** détectées dans le son (notation Camelot), KEY SYNC en un
  appui, key shift avec keylock
- **Plage de tempo** ±6 / ±16 / WIDE par deck (clic sur la plage du
  disque) et boutons − / + au 0,1 BPM ; un deck syncé fait suivre tout le groupe
- **Passation du master** : quand le son master se termine, le master passe
  au deck qui a les basses, sans changer le BPM — les decks syncés le restent
- **Bibliothèque** : aperçus de vague sans charger, tri par BPM / tonalité /
  durée, sons déjà joués pendant la soirée écrits en vert, rangement par
  glisser-déposer dans « Ma musique OpenMix »
- **Studio** : un petit studio de création dans le logiciel DJ — piano roll,
  rack de pas, arrangement 8 pistes, synthé, batterie et éditeur de samples,
  calés sur le tempo et la mesure du mix. Voir [Studio](#studio-windows)
- **Le Studio en 5e piste** : ses notes défilent sous les quatre decks, sur la
  même tête de lecture, avec son bouton play et ses boucles de 4/8/16/32 temps
- **Effets VST®3** sur chaque deck et sur le master (Windows ; optionnel,
  désactivé par défaut)
- **Téléchargement par lien** (yt-dlp) — optionnel et désactivé par défaut,
  pour ce que tu as le droit de télécharger : voir
  [Téléchargement par lien](#téléchargement-par-lien-optionnel)
- Enregistrement du mix, mode 2 ou 4 decks

## Platines & contrôleurs DJ (MIDI)

OpenMix fonctionne avec **n'importe quel contrôleur DJ USB-MIDI** — aucun
driver à installer, branche et c'est parti :

- **Pioneer DJ DDJ-FLX6 : préréglage 4 voies intégré**, relevé sur une vraie
  DDJ-FLX6 — jogs à deux surfaces (dessus = scratch, côté = calage fin),
  volumes, trim, EQ 3 bandes, filtres, tempo, play/cue/sync, boucles
  IN/OUT/reloop, pads performance, section FX, channel select, crossfader, et
  navigation complète de la bibliothèque à l'encodeur (entrer/sortir des
  dossiers et playlists, bouton VIEW). Les autres modèles Pioneer DJ DDJ sont
  détectés et démarrent sur ce préréglage : remappe ce qui diffère par
  apprentissage MIDI (ci-dessous)
- **Tout autre matériel** (Numark, Hercules, Native Instruments Traktor
  Kontrol, Denon DJ, claviers MIDI…) : **chaque bouton, fader, knob ou jog
  est mappable par apprentissage** — ouvre ⚙ Paramètres, clique l'action
  voulue, touche le contrôle physique, c'est lié. Le mapping est mémorisé PAR
  appareil et survit aux redémarrages
- Notes, CC (absolus et relatifs) et pitch bend 14 bits sont gérés — les
  faders tempo haute résolution marchent aussi

## Installation (PC)

### Le plus simple : l'installeur Windows

1. Va sur la page [Releases](https://github.com/blackmagic42/openmix/releases)
2. Télécharge **`OpenMix-Setup-x.y.z.exe`**
3. Double-clique : OpenMix s'installe et se lance tout seul (raccourci créé)

> **Tout ce qu'il faut pour mixer est inclus** (installeur de 2 Mo) : ni Node.js, ni npm,
> ni Python à installer. Deux extras optionnels ne s'installent que si tu les
> veux :
> - **Téléchargement par lien** : désactivé par défaut. Quand tu l'actives
>   dans ⚙ Paramètres, OpenMix t'explique d'abord ce que tu as le droit de
>   télécharger, puis récupère l'outil yt-dlp (environ 18 Mo) sur sa page
>   GitHub officielle, après te l'avoir demandé.
> - **Stems** : installe [Python](https://www.python.org) 3.10 ou plus
>   récent, puis lance `py -m pip install demucs` (OpenMix t'affiche cette
>   commande si Demucs manque). La première séparation télécharge le modèle de
>   Demucs depuis les serveurs de Meta. La séparation tourne en arrière-plan,
>   en priorité basse.

> **Windows SmartScreen** peut afficher « Windows a protégé votre
> ordinateur » : OpenMix n'est pas encore signé ([docs/SIGNING.md](docs/SIGNING.md)
> explique pourquoi, et la suite). Avant de cliquer sur « Informations
> complémentaires » → « Exécuter quand même », vérifie que le fichier vient
> de [github.com/blackmagic42/openmix/releases](https://github.com/blackmagic42/openmix/releases)
> et que son SHA-256 correspond à celui que GitHub affiche à côté — dans
> PowerShell : `Get-FileHash .\OpenMix-Setup-x.y.z.exe`. Si ça ne correspond
> pas, ne le lance pas. Sur les PC où le contrôle intelligent des
> applications (Smart App Control) est activé, Windows bloque les applis non
> signées sans contournement possible : OpenMix ne pourra pas y tourner tant
> que les versions ne sont pas signées.

> **La désinstallation** se fait normalement depuis « Applications » de
> Windows. Le désinstalleur te demande s'il doit aussi supprimer tes données
> OpenMix (connexions, playlists, cues, historique, caches) : réponds Non pour
> les garder en vue d'une réinstallation. Il ne touche jamais à tes fichiers
> de musique, tes téléchargements ni tes enregistrements.

### Depuis les sources (développeurs, macOS)

Prérequis : [Node.js](https://nodejs.org) 22.12 ou plus récent (la version
LTS actuelle convient) et git. Il n'y a pas encore d'installeur macOS : sur
Mac, lance OpenMix depuis les sources avec les commandes ci-dessous (les
plugins VST®3 sont pour Windows uniquement).

```bash
git clone https://github.com/blackmagic42/openmix.git
cd openmix
npm ci
npm start
```

### Application Windows native (C++)

Depuis la version 0.3.0, OpenMix pour Windows est un seul programme en C++20,
sans Electron : son code est dans `native/app`, au-dessus du moteur audio de
`native/engine`. C'est la version des Releases. Pour la
compiler (Visual Studio 2022 avec le C++, CMake 3.25 ou plus récent et
Node.js ; `npm ci` n'est pas nécessaire) :

```bash
node tools/build-app.js          # → native/app/build/Release/OpenMix.exe
node tools/build-app.js --tests  # la même chose, avec ses tests
node tools/build-installer.js    # → dist/OpenMix-Setup-0.3.0.exe (demande NSIS 3)
```

Les plugins VST®3 ne sont inclus que si le SDK de Steinberg est dans
`native/vst3sdk` (`npm run build:vst` le télécharge).

### Construire l'ancien installeur Electron

```bash
cd openmix
npm ci                 # versions exactes des dépendances (package-lock.json)
npm run icon           # (optionnel) régénère build/icon.ico depuis build/logo.png
npm run dist           # → dist/OpenMix-Setup-x.y.z.exe (installeur NSIS)
npm run dist:portable  # → version portable sans installation
```

Avant d'empaqueter, `npm run dist` compile l'hôte VST3 (`npm run build:vst`,
qui demande Visual Studio 2022 : voir plus bas) et régénère
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) (`npm run notices`) ; il
s'arrête si la licence d'un paquet embarqué n'est pas dans la liste autorisée
de `tools/gen-notices.js`, ou si `node_modules` ne correspond pas à
`package-lock.json` (lance `npm ci`).

> ⚠️ Si la fenêtre ne s'ouvre pas : vérifie que la variable d'environnement
> `ELECTRON_RUN_AS_NODE` n'est pas définie dans ton terminal.

> Pour enquêter sur un bug : les outils de développement (F12) marchent
> quand OpenMix tourne depuis les sources ; un OpenMix installé ne les active
> que s'il est lancé avec `--devtools` (dans PowerShell :
> `& "$env:LOCALAPPDATA\Programs\turbo-mix\OpenMix.exe" --devtools`).

## Plugins VST®3 (Windows)

<!-- Le logo officiel « VST Compatible » de Steinberg viendra ici quand le
     fichier sera dans src/img/ (sans modification, au moins 76 px de large) :
     voir les règles d'usage livrées avec le SDK (VST3_Usage_Guidelines.pdf,
     sections 1 à 4 et 14). -->

**Désactivés par défaut** : active-les depuis le menu d'un bouton **VST3**, ou
dans ⚙ Paramètres → Plugins VST3. Les plugins tournent dans OpenMix avec le
même accès à ton PC : n'utilise que des plugins de confiance. OpenMix héberge
des effets, pas des instruments VST.

Il y a cinq boutons **VST3** : un sous le fader de chaque voie, un sur le
master. Chacun insère un effet VST3 installé ; sur un deck, il passe après
l'EQ et le filtre (le casque l'entend aussi). Re-clique sur le bouton pour
ouvrir l'interface du plugin, le bypasser, enregistrer ses réglages, le
changer ou le retirer. Le plugin et ses réglages sont gardés et reviennent au
prochain lancement.

![Le menu VST3 d'un deck](docs/screenshot-vst.png)

- OpenMix liste les plugins quand tu le demandes : la recherche regarde dans
  `C:\Program Files\Common Files\VST3` et dans les dossiers que tu ajoutes,
  et la liste est gardée pour les lancements suivants. Chaque plugin est
  examiné dans un processus à part : un plugin cassé ne fait pas tomber
  OpenMix pendant la recherche.
- Le menu du bouton affiche la latence annoncée par le plugin, en
  échantillons.
- Les effets calés sur le tempo (delays, LFO…) reçoivent le BPM du deck.
- Un plugin qui plante est en général juste coupé, sans faire tomber
  OpenMix ; un plugin qui a fait planter OpenMix pendant son chargement,
  l'enregistrement de ses réglages ou l'ouverture de son interface n'est pas
  rechargé automatiquement au lancement suivant.

Compiler l'hôte natif depuis les sources : `npm run build:vst` (Visual Studio
2022 avec le C++, CMake et git ; le SDK VST 3 de Steinberg, licence MIT, est
téléchargé la première fois). Sans Visual Studio, définis `OPENMIX_NO_VST=1`
(dans PowerShell : `$env:OPENMIX_NO_VST = "1"`) : `npm run dist` construit
alors un installeur sans les inserts VST3. `OPENMIX_VST_PATH` ajoute des
dossiers de plugins (séparés par `;`) pour les tests.

VST est une marque déposée de Steinberg Media Technologies GmbH. *(VST is a
registered trademark of Steinberg Media Technologies GmbH.)*

## Studio (Windows)

Le bouton **STUDIO** ouvre un studio qui joue avec les decks, calé sur le
tempo et la mesure du master.

![Le Studio : arrangement, piano roll et synthé](docs/screenshot-studio.png)

- **Patterns** (jusqu'à 64, de 16 mesures) : un rack de pas pour la batterie,
  un piano roll pour les mélodies, swing, annuler et rétablir
- **Arrangement** : 8 pistes, jusqu'à 512 mesures
- **Sons** : un synthé intégré avec 10 presets, une batterie de 8 sons, et tes
  propres fichiers audio (MP3, WAV, FLAC, OGG, M4A)
- **Éditeur de samples** : découpe, fondus, inversion, normalisation, hauteur,
  calage sur un nombre de temps
- **Sur scène** : les notes défilent en 5e piste sous les decks, avec
  play/stop, boucles de 4, 8, 16 ou 32 temps et décalage d'un temps. Le bouton
  **ST** la garde à l'écran

## SoundCloud

- Connecte ton compte depuis l'onglet SoundCloud de la bibliothèque
  (« Se connecter ») — et celui d'un pote pour un b2b : chaque compte joue
  avec son propre abonnement. Retire le compte de ton pote à la fin du set :
  l'onglet SoundCloud liste les comptes dès que deux sont connectés, clic
  droit sur celui de ton pote → « Retirer ce compte » ; voir
  [PRIVACY.fr.md](PRIVACY.fr.md).
- Les morceaux sont lus en streaming. Pour qu'un morceau se recharge
  instantanément, OpenMix garde un cache temporaire qui se vide tout seul
  (limité en taille et en ancienneté, les moins récemment utilisés partent
  en premier) ; les morceaux réservés aux abonnés (Go+), et les stems qui en
  sont tirés, ne sont jamais gardés après la séance. Les morceaux SoundCloud
  ne s'exportent pas sur clé USB.
- Les morceaux SoundCloud sont crédités à SoundCloud, avec des liens vers la
  page du morceau et vers l'artiste.
- Les flux que SoundCloud livre chiffrés (DRM) sont signalés 🔒 et ne sont
  ni lus ni téléchargés.
- Cette intégration n'est pas officielle : OpenMix passe par la même
  interface web que le site soundcloud.com, pas par une application
  enregistrée auprès de l'API SoundCloud. Elle n'est pas approuvée par
  SoundCloud et peut cesser de marcher si SoundCloud modifie son site.

## Téléchargement par lien (optionnel)

Désactivé par défaut. Quand tu l'actives dans ⚙ Paramètres, OpenMix
t'explique d'abord ce que tu as le droit de télécharger, puis installe
[yt-dlp](https://github.com/yt-dlp/yt-dlp) (un outil open source séparé)
depuis sa page GitHub officielle quand tu confirmes. Les fichiers téléchargés
vont dans le dossier `Musique\OpenMix` (modifiable dans ⚙ Paramètres).

- **Ne télécharge que ce que tu as le droit de télécharger** : tes propres
  uploads, les morceaux que l'artiste propose en téléchargement gratuit, la
  musique sous Creative Commons… Ce que tu as le droit de télécharger dépend
  des conditions du site et de la loi de ton pays : les conditions de
  YouTube, par exemple, n'autorisent le téléchargement que là où YouTube le
  propose.
- Pour YouTube, yt-dlp a besoin d'un moteur JavaScript, qu'OpenMix ne fournit
  pas : si tu installes [Deno](https://deno.com), yt-dlp le trouve tout seul
  (relance OpenMix après l'avoir installé).
- Les vidéos avec une limite d'âge demandent une connexion YouTube : soit tu
  te connectes à Google dans une fenêtre OpenMix, soit tu laisses yt-dlp
  utiliser la session YouTube de ton navigateur par défaut. Chaque option te
  demande ton accord la première fois, et ton choix se change dans
  ⚙ Paramètres. Seuls les cookies YouTube sont gardés, chiffrés. La fenêtre
  OpenMix se présente à Google comme le navigateur Chrome, parce que Google
  refuse les connexions depuis les navigateurs intégrés aux applis ; un
  compte Google secondaire est une bonne idée. Détails dans
  [PRIVACY.fr.md](PRIVACY.fr.md).

## Console téléphone

Le serveur démarre automatiquement avec l'app (port **8722**), pour que
téléphones et invités se connectent sans appairage : **tous les appareils
d'un réseau auquel ton PC est connecté (Wi-Fi, Ethernet, un VPN comme
Tailscale) peuvent ouvrir la console et la page invités.** Utilise la console
sur un réseau de confiance (ta box ou le partage de connexion de ton
téléphone). Au premier lancement, le pare-feu Windows peut te demander
l'autorisation : autorise les réseaux privés, et vérifie que Windows
considère le réseau où tu mixes comme privé (Paramètres → Réseau et Internet
→ Wi-Fi ou Ethernet → ce réseau → Type de profil réseau → Réseau privé). Par
défaut, Windows classe les nouveaux réseaux, partage de connexion du
téléphone compris, en public, et le pare-feu empêche alors les téléphones
d'arriver jusqu'à OpenMix.

- **Navigateur** : ouvre `http://IP_DU_PC:8722` sur le téléphone (même Wi-Fi)
- **Invités / demandes** : fais scanner `http://IP_DU_PC:8722/guest` (QR code
  sous le bouton DEMANDES de la barre du haut) — votes et messages arrivent
  là. Les messages ne sont montrés qu'à toi ; les votes sont visibles par tous
  les invités. Les invités voient les morceaux jouables de la vue de
  bibliothèque que tu as ouverte (noms et BPM), jamais tes dossiers, tes
  playlists ni ton historique. Dans l'onglet ☁ SOUNDCLOUD de la page invités,
  les recherches des invités partent vers SoundCloud depuis ton PC, de façon
  anonyme (jamais avec ton compte), et les pochettes viennent de SoundCloud

L'interface téléphone est servie depuis `src/remote.html` et relue à chaque
chargement : les téléphones voient un changement au
rechargement suivant, sans rien réinstaller sur le téléphone (à modifier en
lançant OpenMix depuis les sources).

## Manette

Branche une manette (jusqu'à 4). Appui long sur Share/View = aide complète
des commandes à l'écran. Chaque joueur a sa couleur, son mode de pads, ses
sélections et son unité FX personnelle.

### Les boutons

La croix directionnelle déplace ton curseur sur la **matrice de contrôle** :
les colonnes sont les decks (+ le rack FX à droite), les rangées sont les
knobs (TRIM → HI → MID → LOW → FILTER), la rangée du haut est le MASTER, et
sous FILTER on passe en **navigation bibliothèque**.

| Bouton | Action |
|---|---|
| **Croix ◀▶▲▼** | Se déplacer sur la matrice (decks × knobs, MASTER en haut, rack FX à droite, bibliothèque en bas) |
| **Croix / A** | Play/Pause · en navigation : ouvrir une playlist ou **charger et lancer** le morceau (re-appui = pause) |
| **Rond / B** (court) | FX + FILTRE à 0 (la sélection est conservée) + knob survolé remis au neutre · en navigation : retour |
| **Rond / B** (long) | Sélection **CUT** (voir plus bas) |
| **Carré / X** (court) | Durée du FX : 1/2 → 3/4 → 1 → 2 temps |
| **Carré / X** (enfoncé) | La liste des effets s'affiche et défile — relâche sur celui que tu veux |
| **Triangle / Y** | **CUT** : coupe d'un coup les decks sélectionnés — re-appui, tout revient d'un coup |
| **L1 / R1** | Volume de la piste − / + (maintenir) · rangée MASTER : le knob master survolé · **R1 avec une sélection : TOUT à 0 + désélection** |
| **L2 / R2** | Les **pads** : moitié gauche / droite, la rangée donne la force (TRIM = fort → FILTER = fin) · colonne FX : durée ÷2 / ×2 · rangée MASTER : BPM − / + (les decks syncés suivent) |
| **Share/View** (court) | Changer TON mode de pads : JUMP → LOOP → CUE → KEY → PAD FX → SAMPLER (chaque joueur garde le sien) |
| **Share/View** (long) | L'aide complète à l'écran |
| **Options/Menu** | BEAT SYNC du deck ON/OFF |
| **Stick gauche ▲▼** | Le knob survolé · **avec une sélection : les FILTRES de toutes tes tracks sélectionnées** |
| **Stick gauche ◀▶** (maintenu ½ s) | Décaler le son façon jog CDJ (au relâcher, le calage auto garde ton alignement) · **boucle active : régler la boucle** (▶ +1 segment, ◀ réduire) |
| **Stick droit ▲▼** | **Niveau du FX** de la track (rangée MASTER = tous) |
| **Stick droit ◀▶** (maintenu ½ s) | Zoom / dézoom des vagues |
| **L3** (clic stick gauche) | FILTRE général ON/OFF (COLOR) |
| **R3** (clic stick droit) | **Sélectionner la track** (voir plus bas) · colonne FX : unité ON/OFF |
| **Bouton PS/Xbox** | Couper / remettre le knob survolé · sur LOW : les **basses passent à ce deck** (jamais deux basses en même temps) |

### Le mode SÉLECTION (le cœur du jeu à plusieurs)

Appuie sur **R3** sur un deck : la track est **sélectionnée** dans ta couleur
— son FX et son filtre sont armés d'un coup. Re-appuie pour la retirer, et tu
peux en sélectionner plusieurs (elles réagissent alors toutes ensemble).

Tant que tu as une sélection :

- **Stick gauche ▲▼ = le FILTRE** de toutes tes tracks sélectionnées en même
  temps (le stick droit reste le FX — jamais l'inverse) ;
- **Stick droit ▲▼ = le niveau du FX** appliqué à ta sélection, avec TON
  unité FX personnelle (chaque joueur a la sienne) ;
- **L2 / R2 = la durée du FX** (÷2 / ×2) au lieu des pads — sauf en mode
  LOOP, où les pads de boucle gardent la priorité ;
- **Rond court = tout à zéro** (FX coupé, filtre au neutre) mais la sélection
  et l'armement RESTENT : tu peux relancer un effet aussitôt ;
- **R1 = le grand reset** : FX à zéro, filtres au neutre ET désélection —
  retour immédiat à un mix propre ;
- **Triangle = CUT** : les decks sélectionnés se coupent net, re-appui et
  tout revient — l'effet « drop » classique ;
- Deux joueurs peuvent sélectionner **le même deck** : leurs effets se
  combinent, l'affichage montre la couleur de chacun.

## L'API HTTP (le « SDK » d'OpenMix)

Tout OpenMix se pilote par HTTP sur le port 8722 — de quoi construire tes
propres télécommandes, bots ou intégrations :

| Route | Méthode | Description |
|---|---|---|
| `/` | GET | Console téléphone (HTML) |
| `/guest` | GET | Page invités : votes + messages (HTML) |
| `/state` | GET | État complet du mix (JSON, ~400 ms de fraîcheur) : decks (titre, BPM, position, tempo, volume, filtre, EQ, boucle, cues, master, sync), crossfader, BPM master, volume master |
| `/wave?d=N` | GET | Vague compacte du deck N (24 pts/s, 3 bandes 0-255) |
| `/lib` | GET | La vue de bibliothèque ouverte sur le PC (noms + BPM) |
| `/guest/lib` | GET | Ce que les invités voient de la bibliothèque : les morceaux jouables seulement (noms + BPM) |
| `/requests` | GET | Votes des invités (JSON) ; leurs messages ne sont inclus que pour les requêtes faites depuis le PC lui-même |
| `/cmd` | POST | Commande JSON — voir ci-dessous |
| `/vote` | POST | `{"name": "titre", "bpm": 128}` pour voter, `{"msg": "texte"}` pour un message |

Adresse le serveur par son IP (`http://192.168.x.y:8722`), par `localhost`
ou par le nom du PC. Les requêtes envoyées par des pages web d'autres sites
sont refusées, la taille des requêtes est limitée, et les votes et
recherches des invités ont un débit limité (le vote d'un téléphone pour un
morceau compte une fois toutes les 10 minutes) : les scripts et applis qui
n'envoient pas d'en-tête `Origin` (curl, Python, Node…) marchent normalement,
et les scripts lancés sur le PC lui-même ne sont pas dédoublonnés.

### Commandes `/cmd`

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

## Structure du code

```
openmix/
├── main.js            Processus principal Electron : fenêtre, serveur HTTP
│                      (console/invités), SoundCloud, Demucs, grilles rekordbox
├── preload.js         Pont sécurisé renderer ↔ main
├── src/
│   ├── index.html     Interface principale
│   ├── styles.css     Design system « noir total, un accent »
│   ├── remote.html    Console téléphone (2 decks paysage)
│   ├── guest.html     Page invités (votes/messages)
│   └── js/
│       ├── app.js     UI, decks, mixer, manettes multi-joueurs, FX
│       ├── engine.js  Moteur audio Web Audio : decks, sync/PLL, FX, stems
│       ├── bpm.js     Analyse BPM/grille v13
│       ├── key.js     Détection de tonalité, roue Camelot
│       ├── library.js Bibliothèque, cache, SoundCloud, analyse en file
│       ├── gamepad.js Mapping manettes (jusqu'à 4 joueurs)
│       ├── waveform.js Rendu des vagues (zoom + minimap)
│       ├── midi.js    Mapping MIDI par apprentissage
│       ├── vst*.js    Inserts VST3 (worker + audio worklet)
│       └── i18n.js    Textes anglais / français
├── native/app/        Application Windows native (C++20, sans Electron)
├── native/engine/     Moteur audio en C++ (libopenmix)
├── native/vsthost/    Hôte VST3 natif (C++, SDK VST 3 de Steinberg)
├── tools/             Outils de build (hôte VST3, icône, promo, notices)
└── docs/SIGNING.md    Plan de signature du code (installeur Windows)
```

## Vie privée et données

OpenMix n'a ni compte, ni serveur en ligne, ni télémétrie : l'auteur ne
reçoit rien.
Ce qu'il enregistre reste sur ton PC, dans `%APPDATA%\Turbo Mix` (l'ancien
nom du projet ; sur Mac, `~/Library/Application Support/Turbo Mix`) :

- les données de ta bibliothèque (analyses, cues, playlists, les 300 derniers
  morceaux joués) et tes réglages ;
- les comptes SoundCloud que tu connectes — le tien, et celui d'un pote pour
  un b2b — et, si tu te connectes pour les vidéos avec limite d'âge, tes
  cookies YouTube. Ces connexions sont chiffrées avec la protection de
  Windows liée à ton compte utilisateur (DPAPI ; le trousseau sur Mac) ;
- des caches : l'audio SoundCloud (temporaire, il se vide tout seul), les
  stems, et yt-dlp si tu utilises les téléchargements.

Les votes et messages des invités restent dans la mémoire de ton PC : ils
disparaissent quand tu les effaces ou quand tu fermes OpenMix.

**Pour effacer** : ⚙ Paramètres → Confidentialité et données (historique,
caches, déconnexion de tous les comptes, tout supprimer), ou laisse le
désinstalleur supprimer tes données. Retirer le compte SoundCloud d'un pote le
supprime de ce PC ; ça ne le déconnecte pas chez SoundCloud.

Tous les détails — ce qui est stocké et où, quels services sont contactés et
quand, les invités, le RGPD : **[PRIVACY.fr.md](PRIVACY.fr.md)**.

## Usage responsable

- OpenMix ne déchiffre jamais de DRM : les flux SoundCloud livrés chiffrés
  sont signalés 🔒 et ne sont ni lus ni téléchargés. Aucun échantillon
  sonore, aucun préréglage et aucun fichier provenant d'un logiciel
  commercial n'est distribué avec OpenMix.
- Le téléchargement par lien passe par yt-dlp, un outil séparé installé
  seulement à ta demande, et il est désactivé par défaut. Ne télécharge que
  ce que tu as le droit de télécharger : ça dépend des conditions du site et
  de la loi de ton pays.
- Diffuser de la musique en public (bars, clubs, événements, lives en
  streaming) demande les autorisations adaptées (en France, la SACEM) —
  celles de l'organisateur ou les tiennes. Tes enregistrements de mix
  contiennent la musique des autres : vérifie les droits avant de les publier.

## Remerciements

OpenMix s'appuie sur le travail des autres — merci à :

- [Electron](https://www.electronjs.org), [music-metadata](https://github.com/Borewit/music-metadata)
  et [qrcode](https://github.com/soldair/node-qrcode) (MIT) avec leurs
  dépendances — licences dans [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)
- le [SDK VST 3 de Steinberg](https://github.com/steinbergmedia/vst3sdk)
  (MIT) — héberge les plugins VST®3
- [yt-dlp](https://github.com/yt-dlp/yt-dlp) (Unlicense) — téléchargement
  par lien ; installé séparément, à ta demande
- [Demucs](https://github.com/facebookresearch/demucs) d'Alexandre Défossez
  et Meta AI (MIT) — séparation des stems ; installé séparément avec pip
- les profils de tonalité de [KeyFinder](https://github.com/ibsh/libKeyFinder)
  d'Ibrahim Sha'ath (libKeyFinder, GPL-3.0) — la détection de tonalité
  utilise une approximation des valeurs de ses profils v2.1 (des nombres
  seulement, aucun code)
- la DDJ-FLX6 MIDI Message List publiée par Pioneer DJ et le mapping
  DDJ-FLX6 du projet [Mixxx](https://mixxx.org) — références pour les numéros
  MIDI du préréglage DDJ-FLX6, vérifiés sur une vraie platine
- [crate-digger](https://github.com/Deep-Symmetry/crate-digger) de Deep
  Symmetry — documentation du format des fichiers d'analyse ANLZ utilisé par
  l'import de grilles
- Contributeurs : Johannes Eckert (traduction anglaise et choix de la langue,
  saut aligné sur la mesure, correctifs macOS et 2 decks), et tous ceux qui
  signalent des bugs

## Licence

[PolyForm Strict 1.0.0, avec une permission en plus](LICENSE). En résumé
(c'est le fichier LICENSE qui fait foi) :

- utilisation gratuite pour tout usage non commercial, et le code est visible ;
- un DJ peut jouer avec dans une soirée payée et garder ce qu'il gagne ;
- interdit de vendre OpenMix ou de gagner de l'argent avec le logiciel ;
- interdit d'en faire des variantes, d'en tirer un autre logiciel ou de le
  redistribuer : partage plutôt le lien de cette page.

Le code est donc visible, mais ce n'est pas de l'« open source » au sens
habituel. Les versions jusqu'à la 0.3.0 ont été publiées sous licence MIT et y
restent. Les composants tiers gardent leurs propres licences :
voir [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). La licence ne
donne aucun droit sur les marques citées ci-dessous ni sur leurs logos (y
compris le logo VST Compatible de Steinberg).
**OpenMix : libérer le mix.**

## Marques citées

- Pioneer DJ est une marque de Pioneer Corporation, utilisée sous licence
  par AlphaTheta Corporation. rekordbox est une marque commerciale ou une
  marque déposée d'AlphaTheta Corporation.
- YouTube, Google et Android sont des marques de Google LLC.
- PlayStation et PS sont des marques déposées ou des marques de Sony
  Interactive Entertainment Inc.
- Xbox et Windows sont des marques du groupe Microsoft.
- VST est une marque déposée de Steinberg Media Technologies GmbH. *(VST is a
  registered trademark of Steinberg Media Technologies GmbH.)*
- SoundCloud, DDJ, CDJ, Serato, Traktor, Numark, Denon DJ, Hercules, macOS,
  Python, Deno et tous les autres noms de produits et de sociétés cités sont
  des marques ou des marques déposées de leurs propriétaires respectifs.

OpenMix est un projet indépendant : il n'est ni affilié à ces sociétés, ni
sponsorisé, ni approuvé, ni soutenu par elles. Leurs noms ne sont cités que
pour indiquer avec quel matériel, quel logiciel ou quel service OpenMix sait
fonctionner.
