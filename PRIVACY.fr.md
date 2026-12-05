# OpenMix : vie privée et données personnelles

🇬🇧 English version: [PRIVACY.md](PRIVACY.md)

_Dernière mise à jour : 19 octobre 2026._

> Ce texte explique ce qu'OpenMix fait des données. Il est écrit par le
> développeur d'un projet libre et gratuit, fait sur son temps libre, pour
> être aussi exact que possible, mais ce **n'est pas un conseil juridique**.

## En bref

- OpenMix tourne sur ton PC. Pas de compte OpenMix, pas de serveur OpenMix
  en ligne, pas de télémétrie : ni statistiques, ni rapports de plantage, ni
  pub.
  **L'auteur ne reçoit aucune donnée.**
- Ce qu'OpenMix enregistre reste sur ton PC, surtout dans le dossier de
  données `%APPDATA%\Turbo Mix` (l'ancien nom du projet). Depuis les sources
  sur macOS : le dossier de données est
  `~/Library/Application Support/Turbo Mix`, les téléchargements vont dans
  `~/Music/OpenMix` (ton dossier Musique), et les connexions sont protégées
  par le trousseau macOS au lieu de DPAPI.
- OpenMix ne contacte des services en ligne que quand tu utilises une
  fonction qui en a besoin : SoundCloud, YouTube via yt-dlp, GitHub. La
  console téléphone et la page invités sont servies aux appareils des
  réseaux auxquels ton PC est connecté.
- Tu peux tout supprimer depuis ⚙ Paramètres → Confidentialité et données, ou
  en désinstallant.

## Ce qu'OpenMix enregistre sur ton PC

Sauf mention contraire, tout est dans `%APPDATA%\Turbo Mix` (colle ce chemin
dans la barre d'adresse de l'Explorateur de fichiers pour l'ouvrir).

| Donnée | Où | Durée | Pour supprimer |
|---|---|---|---|
| **Bibliothèque** : les chemins de tes fichiers audio et leurs analyses (BPM, grilles, tonalités, aperçus de vague, pochettes), tes hot cues, tes corrections de grille et tes playlists, le dernier dossier ouvert et le dernier lien SoundCloud ouvert | `turbo-mix-cache.json` | Jusqu'à ce que tu la supprimes | ⚙ Paramètres → Confidentialité et données → tout supprimer |
| **Historique de lecture** : les 300 derniers morceaux joués, avec date et heure | `turbo-mix-cache.json` | Les 300 plus récents | ⚙ Paramètres → Confidentialité et données → vider l'historique |
| **Réglages** : préférences (langue, sorties audio, options des decks), mappings MIDI de chaque contrôleur, pads du sampler, dossiers de plugins VST®3, plugins qui y ont été trouvés et réglages du plugin de chaque deck, dossier de téléchargement, le Python trouvé pour Demucs, la dernière séance (les sons sur les decks et les réglages du mixer, qu'OpenMix recharge au démarrage si tu l'as activé), et tes réponses aux demandes d'accord d'OpenMix | `turbo-settings.json` et le dossier `Local Storage` | Jusqu'à ce que tu les changes ou les supprimes | ⚙ Paramètres → Confidentialité et données → tout supprimer |
| **Connexions SoundCloud** : pour chaque compte connecté (le tien, et celui d'un pote pour un b2b), le nom d'utilisateur et le jeton de connexion | Dossier de données, **chiffré** (voir plus bas) | Jusqu'à ce que tu retires le compte | Avec deux comptes connectés ou plus, l'onglet SoundCloud les liste : clic droit sur l'un d'eux → « Retirer ce compte ». Quel que soit le nombre de comptes : ⚙ Paramètres → Confidentialité et données → déconnecter tous les comptes |
| **Connexion YouTube** (optionnelle, pour les vidéos avec limite d'âge) : uniquement les cookies YouTube | Dossier de données, **chiffré** (voir plus bas) | Jusqu'à ce que tu te déconnectes | ⚙ Paramètres → compte YouTube → Se déconnecter |
| **Cache audio SoundCloud** : les morceaux écoutés en streaming, pour qu'ils se rechargent instantanément | `sc-cache` | Temporaire : limité en taille et en ancienneté, il se vide tout seul (les moins récemment utilisés d'abord). Les morceaux réservés aux abonnés (Go+) ne sont jamais gardés après la séance | ⚙ Paramètres → Confidentialité et données |
| **Stems** : les voix, la batterie, la basse et le reste séparés des morceaux que tu découpes | `stems` | Jusqu'à suppression (volumineux : souvent des centaines de Mo par morceau). Les stems des morceaux SoundCloud réservés aux abonnés (Go+) ne sont jamais gardés après la séance | ⚙ Paramètres → Confidentialité et données |
| **yt-dlp**, si tu as activé les téléchargements | `bin` | Jusqu'à suppression | ⚙ Paramètres → Confidentialité et données → tout supprimer |
| **Journaux (logs)** : messages techniques (erreurs, appareils détectés) pour aider à corriger les problèmes ; les jetons de connexion et les cookies en sont retirés | `logs` | Taille limitée, les anciennes lignes partent | Supprime le dossier, ou supprime toutes les données |
| **Fichiers de travail d'Electron** : les caches du moteur de navigation (pochettes affichées par OpenMix, code compilé, shaders GPU), son état réseau et son propre stockage | `Cache`, `Code Cache`, `GPUCache`, `Network`, `Session Storage`… | Gérés par Electron, recréés au besoin | ⚙ Paramètres → Confidentialité et données → tout supprimer |
| **Tes propres fichiers** : téléchargements, enregistrements de mix, exports USB | `Musique\OpenMix` ou le dossier choisi ; enregistrements et exports là où tu les enregistres | Ils sont à toi | Supprimer les données d'OpenMix ou le désinstaller n'y touche jamais. OpenMix ne déplace un fichier, ou ne le met à la corbeille, que si tu le lui demandes (voir [Comment supprimer tes données](#comment-supprimer-tes-données)) |

**Le chiffrement des connexions.** Les jetons SoundCloud et les cookies
YouTube sont chiffrés avec la protection de données de Windows liée à ton
compte utilisateur (DPAPI, via `safeStorage` d'Electron ; si tu lances
OpenMix depuis les sources sur macOS, c'est le trousseau macOS qui les
protège). Ça les protège si le dossier est copié hors de ton PC ou lu depuis
un autre compte Windows — après un changement de PC, il suffit de te
reconnecter. Ça ne les protège **pas** d'un logiciel malveillant qui tourne
sous ton propre compte Windows.

Les fenêtres de connexion SoundCloud et Google sont les pages de ces
services : ce que tu y tapes (mot de passe, codes) va chez eux, pas chez
OpenMix. Ces fenêtres utilisent des sessions temporaires, effacées à leur
fermeture ; OpenMix ne garde que le résultat décrit plus haut.

### SoundCloud : les comptes de tes potes (b2b)

Quand un pote se connecte à son compte SoundCloud sur ton PC pour un b2b, sa
connexion est enregistrée sur ton PC comme la tienne. Préviens-le, et retire
son compte à la fin du set (clic droit dessus dans la liste des comptes de
l'onglet SoundCloud → « Retirer ce compte »).
Retirer un compte le supprime de ce PC seulement : pour fermer la session
chez SoundCloud, ton pote peut se déconnecter de ses sessions dans les
réglages de son compte SoundCloud, ou changer son mot de passe.

### YouTube : les deux façons de se connecter

Les vidéos avec limite d'âge demandent une connexion YouTube. Les deux
options sont facultatives, et chacune te demande ton accord la première
fois ; ta réponse est mémorisée et se change dans ⚙ Paramètres.

- **Se connecter dans une fenêtre OpenMix** : tu te connectes à Google dans
  une fenêtre d'OpenMix. Cette fenêtre se présente à Google comme le
  navigateur Chrome, parce que Google refuse les connexions depuis les
  navigateurs intégrés aux applis. Seuls les cookies YouTube sont gardés,
  chiffrés. Pense à utiliser un compte Google secondaire.
- **Utiliser la session de ton navigateur par défaut** : pour les liens
  YouTube uniquement, yt-dlp lit les cookies de ton navigateur par défaut sur
  ce PC pour utiliser la session YouTube que tu y as déjà. Comme un
  navigateur, il n'envoie chaque cookie qu'au site auquel il appartient :
  seuls les cookies de YouTube et de Google partent, vers YouTube et Google.
  OpenMix ne les garde pas.

## Services en ligne : qui est contacté, et quand

OpenMix ne contacte ces services que pour les fonctions listées ci-dessous.
Chacun reçoit ton adresse IP, comme n'importe quel site que tu visites, et
traite tes données selon sa propre politique de confidentialité.

| Service | Contacté quand | Ce qu'il reçoit |
|---|---|---|
| **SoundCloud** (soundcloud.com, api-v2.soundcloud.com, sndcdn.com) | Tu te connectes, parcours, cherches ou écoutes des morceaux SoundCloud ; un invité cherche dans l'onglet ☁ SOUNDCLOUD de la page invités | Tes recherches et les morceaux que tu écoutes — avec le jeton de connexion de ton compte quand tu es connecté. Les recherches des invités partent de façon anonyme, jamais avec un compte |
| **Google / YouTube** (accounts.google.com, youtube.com, googlevideo.com, i.ytimg.com) | Seulement si les téléchargements sont activés : tu cherches sur YouTube, télécharges un lien YouTube ou te connectes | Tes recherches et tes liens ; tes cookies YouTube si tu t'es connecté |
| **Tout site dont tu colles le lien** | Tu télécharges ce lien (via yt-dlp) | Le lien |
| **GitHub** (github.com et ses serveurs de téléchargement) | Tu installes ou mets à jour yt-dlp (OpenMix te demande d'abord) ; OpenMix vérifie s'il existe une nouvelle version, si cette vérification est activée dans ⚙ Paramètres | Aucun identifiant ni aucune donnée sur toi |
| **Meta** (dl.fbaipublicfiles.com) | La première fois que Demucs sépare des stems, Demucs (pas OpenMix) télécharge son modèle | Rien d'autre |

**Les plugins VST®3** (désactivés tant que tu ne les actives pas) sont des
programmes d'autres éditeurs qui tournent dans OpenMix, avec le même accès à
ton PC. Certains contactent leur éditeur d'eux-mêmes (vérification de
licence, mises à jour) : OpenMix n'a pas la main là-dessus.

Politiques de confidentialité : [SoundCloud](https://soundcloud.com/pages/privacy) ·
[Google / YouTube](https://policies.google.com/privacy?hl=fr) ·
[GitHub](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) ·
[Meta](https://www.facebook.com/privacy/policy/).

## Ton réseau local : console téléphone et page invités

OpenMix démarre un petit serveur web sur le port 8722 dès son ouverture,
pour que téléphones et invités se connectent instantanément, sans
appairage. **Tous les appareils d'un réseau auquel ton PC est connecté
(Wi-Fi, Ethernet, un partage de connexion offert par ton PC, un VPN comme
Tailscale) peuvent donc ouvrir, sauf si un pare-feu les bloque :**

- la console téléphone, qui affiche les decks (titres, BPM, position…) et la
  vue de bibliothèque que tu as ouverte (noms des morceaux, des dossiers et
  des playlists, BPM — y compris ton historique, ou les noms des comptes
  SoundCloud, quand c'est la vue ouverte), et peut piloter le mix ;
- la page invités, qui n'affiche que les morceaux jouables de cette vue (noms
  et BPM — jamais tes dossiers, tes playlists ni ton historique) et les
  votes.

Utilise donc la console téléphone sur un réseau de confiance. OpenMix refuse
les requêtes envoyées par des pages web d'autres sites (un site que tu
visites ne peut pas piloter ton mix), limite la taille des requêtes et le
rythme des votes et des recherches des invités, et ne montre jamais les
messages des invités aux autres téléphones.

L'appli Android n'enregistre que l'adresse IP de ton PC, sur le téléphone.

## Les invités (demandes du public)

- **Ce qu'un invité envoie** : un vote pour un morceau (son nom et son BPM ;
  pour un résultat SoundCloud, aussi le lien du morceau et celui de sa
  pochette) ou un court message (140 caractères max). Pas de nom, pas de
  compte.
- **Où ça va** : sur le PC du DJ uniquement, gardé en mémoire — jamais écrit
  sur le disque, jamais envoyé à l'auteur ni à personne d'autre.
- **Qui voit quoi** : les messages ne sont montrés qu'au DJ. Les votes (noms
  des morceaux et nombre de votes) sont visibles par tous les invités sur la
  page.
- **Combien de temps** : jusqu'à ce que le DJ vide les demandes ou ferme
  OpenMix.
- **L'onglet ☁ SOUNDCLOUD** : la recherche d'un invité est envoyée à
  SoundCloud par le PC du DJ, de façon anonyme (jamais avec le compte du DJ
  ni celui d'un pote). Les pochettes se chargent directement depuis les
  serveurs de SoundCloud sur le téléphone de l'invité : SoundCloud voit donc
  l'adresse IP de ce téléphone.
- **Sur le téléphone de l'invité** : la page invités retient, dans le
  navigateur de ce téléphone, les morceaux pour lesquels il a déjà voté —
  12 heures au plus, et oubliés dès que le DJ démarre une nouvelle liste.
  Effacer les données du site dans le navigateur les supprime aussi.
- Comme tout serveur web, OpenMix voit l'adresse du téléphone d'un invité sur
  le réseau local. Il la garde en mémoire seulement, une dizaine de minutes,
  pour bloquer le spam (le vote d'un téléphone pour un morceau compte une
  fois toutes les 10 minutes), puis l'oublie ; elle n'est jamais écrite sur
  le disque ni dans un journal.
- La page invités explique tout ça aux invités (ⓘ Confidentialité, sous son
  en-tête).

## Comment supprimer tes données

1. **Dans OpenMix** : ⚙ Paramètres → Confidentialité et données — vider
   l'historique, le cache SoundCloud ou les stems, déconnecter tous les
   comptes, ou supprimer toutes les données d'OpenMix (OpenMix redémarre
   alors à vide). Aussi : ⚙ Paramètres → compte YouTube → Se déconnecter ;
   avec deux comptes SoundCloud ou plus, clic droit sur l'un d'eux dans la
   liste des comptes de l'onglet SoundCloud → « Retirer ce compte » ; le
   bouton Vider du panneau DEMANDES pour les demandes des invités.
2. **À la désinstallation** : le désinstalleur te demande s'il doit aussi
   supprimer tes données OpenMix.
3. **À la main** : quitte OpenMix, puis supprime le dossier
   `%APPDATA%\Turbo Mix` (sur macOS, `~/Library/Application Support/Turbo Mix`).

Supprimer les données d'OpenMix ou le désinstaller ne touche jamais à ta
musique, tes téléchargements, tes enregistrements ni tes exports USB.
OpenMix ne déplace ou ne supprime des fichiers de musique que quand tu
ranges « Ma musique OpenMix » : « Mettre à la corbeille » envoie un fichier
ou un dossier à la corbeille, et un fichier que tu déplaces dans un dossier
qui contient déjà le même fichier part à la corbeille au lieu de faire un
doublon. Se déconnecter supprime la connexion de
ce PC seulement : pour fermer la session chez SoundCloud ou Google,
déconnecte toutes les sessions depuis les paramètres de sécurité du compte,
ou change le mot de passe.

## Si tu as utilisé OpenMix 0.2.0 ou plus ancien

- Les anciennes versions enregistraient les morceaux SoundCloud ajoutés aux
  playlists en MP3 dans `Musique\TurboMix`. Ce dossier est dans ton dossier
  Musique et OpenMix ne le supprime pas : supprime-le toi-même si tu n'en as
  plus besoin.
- Les anciennes versions gardaient les connexions sans chiffrement. Pour être
  sûr qu'il ne reste rien d'ancien, utilise ⚙ Paramètres → Confidentialité et
  données → tout supprimer, ou supprime `%APPDATA%\Turbo Mix` à la main, puis
  reconnecte-toi.

## RGPD (Règlement général sur la protection des données)

- **L'auteur ne reçoit aucune donnée personnelle** d'OpenMix : pas de
  serveur OpenMix en ligne, pas de compte, pas de statistiques, pas de
  télémétrie. Le
  projet OpenMix n'est donc ni responsable de traitement ni sous-traitant de
  tes données.
- **Usage personnel** : utiliser OpenMix pour toi, chez toi ou à une soirée
  privée entre potes, relève en général d'une « activité strictement
  personnelle ou domestique », à laquelle le RGPD ne s'applique pas
  (article 2, paragraphe 2, point c).
- **DJ en soirée pro ou publique** : si tu utilises la page invités lors
  d'événements où tu es payé ou qui sont ouverts au public (bars, clubs,
  mariages en tant que DJ prestataire, festivals…), c'est toi qui décides
  pourquoi et comment les demandes et messages des invités sont traités : tu
  es le responsable de traitement de ces données. En pratique :
  - la page invités explique déjà aux invités ce que deviennent leurs
    demandes (ⓘ Confidentialité). Ce qu'elle ne peut pas dire, c'est qui en
    est responsable : affiche ton nom et un contact à côté du QR code, par
    exemple « Demandes : DJ _nom_ — _contact_ ; voir ⓘ Confidentialité sur la
    page » ;
  - vide les demandes à la fin de la soirée, et ne réutilise pas les messages
    pour autre chose.
- **Les comptes de tes potes (b2b)** : leur connexion est enregistrée sur ton
  PC. Préviens-les, et retire-la à la fin du set.
- **Les services en ligne** (SoundCloud, Google/YouTube, GitHub, les sites
  depuis lesquels tu télécharges) sont responsables des données qu'ils
  reçoivent quand tu les utilises ; l'auteur d'OpenMix n'y a pas accès.

## Contact

Une question, ou une erreur dans ce texte : ouvre une issue sur
<https://github.com/blackmagic42/openmix/issues>. Les issues sont publiques :
n'y poste jamais de jeton de connexion, de fichier de cookies, de journal non
vérifié ni de message d'invité.

## Modifications

Ce texte fait partie du code source : chaque modification est visible dans
l'historique Git du projet.

---

VST est une marque déposée de Steinberg Media Technologies GmbH. *(VST is a
registered trademark of Steinberg Media Technologies GmbH.)*
