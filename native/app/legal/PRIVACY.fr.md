# OpenMix pour Windows : vie privée et données personnelles

_Dernière mise à jour : 26 décembre 2026. Version native (0.3 et suivantes)._
_English version: PRIVACY.en._

Ce texte explique ce qu'OpenMix fait des données. Il est écrit par le
développeur d'un projet gratuit, fait sur son temps libre, pour être
aussi exact que possible, mais ce n'est pas un conseil juridique.

## En bref

- OpenMix tourne sur ton PC. Pas de compte OpenMix, pas de serveur OpenMix en
  ligne, pas de télémétrie : ni statistiques, ni envoi de rapports de
  plantage, ni pub. **L'auteur ne reçoit aucune donnée.**
- Ce qu'OpenMix enregistre reste sur ton PC, dans son dossier de données :
  `%APPDATA%\OpenMix`.
- OpenMix ne contacte des services en ligne que quand tu utilises une fonction
  qui en a besoin : SoundCloud, YouTube avec yt-dlp, GitHub pour installer
  yt-dlp. Il ne cherche pas de lui-même s'il existe une nouvelle version.
- La console téléphone et la page invités sont servies aux appareils des
  réseaux auxquels ton PC est connecté.
- Tu peux tout supprimer depuis Paramètres → Confidentialité et données, ou en
  désinstallant.

## Ce qu'OpenMix enregistre sur ton PC

Tout est dans `%APPDATA%\OpenMix` : colle ce chemin dans la barre d'adresse de
l'Explorateur de fichiers pour l'ouvrir.

- **Bibliothèque** (`library.jsonl` et sa copie de secours) : les chemins de tes
  fichiers audio et leurs analyses (BPM, grilles, tonalités, aperçus de vague,
  pochettes), tes hot cues, tes corrections de grille, tes playlists, le dernier
  dossier ouvert et l'historique des 300 derniers morceaux joués, avec date et
  heure.
- **Réglages** (`settings.json` et sa copie de secours) : langue, sorties audio,
  options des decks, mappings MIDI, manettes, pads du sampler, plugins VST3 et
  leurs réglages, dossiers choisis, projet du Studio, dernière séance, et tes
  réponses aux demandes d'accord d'OpenMix.
- **Connexions SoundCloud** (dans `settings.json`) : pour chaque compte connecté,
  le tien ou celui d'un pote pour un b2b, son nom et son jeton de connexion.
  Le jeton est **chiffré**.
- **Connexion YouTube** (`yt-native.bin`), facultative, pour les vidéos avec
  limite d'âge : les cookies YouTube seulement, **chiffrés**.
- **Copies SoundCloud** (`sc-cache`) : les morceaux écoutés, pour qu'ils se
  rechargent aussitôt. 2 Go et 30 jours au plus. Les morceaux réservés aux
  abonnés (Go+) sont effacés à la fermeture.
- **Stems** (`stems`) : voix, batterie, basse et reste des morceaux que tu
  sépares. 10 Go au plus, sauf si tu changes cette limite ; les moins utilisés
  partent d'abord.
- **Enregistrements** (`recordings`) : tes mixes, tant que tu ne leur as pas
  donné une place. OpenMix te les propose au démarrage et ne les efface jamais
  de lui-même.
- **yt-dlp** (`bin`), si tu as accepté de l'installer.
- **Pages de connexion** (`web-soundcloud`, `web-youtube`) : les fichiers de
  travail du navigateur intégré de Windows (WebView2). La session elle-même est
  privée : elle reste en mémoire et disparaît avec la fenêtre.
- **Journal** (`openmix.log`) : messages techniques, noms d'appareils et des
  morceaux que tu charges. Ni jeton, ni cookie, ni mot de passe. 4 Mo au plus.
- **Diagnostic détaillé** (`openmix-trace.log`), seulement si tu l'actives dans
  les réglages : chaque commande, message MIDI, nom et emplacement des morceaux
  chargés, et nom des sites contactés. Ni jeton, ni cookie, ni mot de passe. Il
  reste sur ce PC. 16 Mo au plus.
- **Rapports de plantage** (`crash-….dmp`), les cinq derniers : un morceau de la
  mémoire d'OpenMix au moment du plantage, qui peut contenir des noms de
  fichiers. OpenMix ne les envoie à personne. Windows peut faire son propre
  rapport, selon tes réglages de Windows.
- **Fichiers temporaires** (`temp`) : morceaux convertis pour être lus, effacés
  après usage.

**Le chiffrement des connexions.** Il utilise la protection de données de
Windows liée à ton compte utilisateur (DPAPI). Elle protège les connexions si le
dossier est copié hors de ton PC ou lu depuis un autre compte Windows ; sur un
nouveau PC, il suffit de te reconnecter. Elle ne les protège **pas** d'un
logiciel malveillant qui tourne sous ton propre compte Windows.

**Tes propres fichiers** (musique, téléchargements dans `Musique\OpenMix` ou le
dossier de ton choix, mixes rangés, exports USB) sont à toi : ni l'effacement
des données ni la désinstallation n'y touchent.

## Se connecter

Les pages de connexion de SoundCloud et de Google sont celles de ces services :
ce que tu y tapes (mot de passe, codes) va chez eux, pas chez OpenMix. OpenMix
ne garde que le résultat décrit plus haut.

**Le compte SoundCloud d'un pote.** Sa connexion est enregistrée sur ton PC
comme la tienne. Préviens-le, et retire son compte à la fin du set (clic droit
sur son nom dans l'onglet SoundCloud). Cela ne l'efface que de ce PC : pour
fermer la session chez SoundCloud, il peut se déconnecter de ses sessions dans
les réglages de son compte, ou changer son mot de passe.

**YouTube, de deux façons.** Les deux sont facultatives, et OpenMix te demande
ton accord la première fois.

- *Dans une fenêtre d'OpenMix* : tu te connectes à Google dans une fenêtre qui
  se présente comme le navigateur Chrome, parce que Google refuse les
  navigateurs intégrés aux applications. Seuls les cookies YouTube sont gardés.
  Pense à utiliser un compte Google secondaire.
- *Avec la session de ton navigateur* : pour les liens YouTube seulement, yt-dlp
  lit les cookies de ton navigateur par défaut. Comme un navigateur, il
  n'envoie chaque cookie qu'au site auquel il appartient. OpenMix ne les garde
  pas.

## Services en ligne : qui est contacté, et quand

Chacun reçoit ton adresse IP, comme n'importe quel site que tu visites, et
traite tes données selon sa propre politique.

- **SoundCloud** : quand tu te connectes, cherches ou écoutes des morceaux
  SoundCloud, ou quand un invité y cherche un morceau. Il reçoit tes recherches
  et les morceaux écoutés, avec ton jeton si tu es connecté. Les recherches des
  invités partent de façon anonyme, jamais avec un compte.
- **Google / YouTube** : quand tu cherches sur YouTube, télécharges un lien
  YouTube ou te connectes. Il reçoit tes recherches, tes liens, et tes cookies
  YouTube si tu t'es connecté.
- **Un autre site dont tu colles le lien** : quand tu télécharges ce lien, avec
  yt-dlp.
- **GitHub** : quand tu installes ou réinstalles yt-dlp ; OpenMix te demande
  d'abord. Aucun identifiant, aucune donnée sur toi.
- **Meta** (dl.fbaipublicfiles.com) : la première fois que Demucs sépare des
  stems, Demucs, pas OpenMix, télécharge son modèle.

**Les plugins VST®3**, désactivés tant que tu ne les actives pas, sont des
programmes d'autres éditeurs qui tournent dans OpenMix avec le même accès à ton
PC. Certains contactent leur éditeur d'eux-mêmes : OpenMix n'a pas la main
là-dessus.

Politiques de confidentialité :
SoundCloud <https://soundcloud.com/pages/privacy>,
Google / YouTube <https://policies.google.com/privacy?hl=fr>,
GitHub <https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement>,
Meta <https://www.facebook.com/privacy/policy/>.

## Ton réseau local : console téléphone et page invités

OpenMix ouvre un petit serveur web sur le port 8722 dès son démarrage, pour que
téléphones et invités se connectent sans appairage. **Tous les appareils d'un
réseau auquel ton PC est connecté (Wi-Fi, Ethernet, partage de connexion, VPN)
peuvent donc ouvrir, sauf si un pare-feu les bloque :**

- la console téléphone, qui affiche les decks et la vue de bibliothèque que tu
  as ouverte (y compris ton historique, si c'est elle), et peut piloter le mix ;
- la page invités, qui n'affiche que les morceaux jouables de cette vue, noms et
  BPM, et les votes.

Utilise donc la console téléphone sur un réseau de confiance. OpenMix refuse les
requêtes venues de pages d'autres sites, limite la taille des requêtes et le
rythme des votes, et ne montre jamais les messages des invités aux autres
téléphones. L'appli Android n'enregistre que l'adresse IP de ton PC, sur le
téléphone.

## Les invités

- **Ce qu'un invité envoie** : un vote pour un morceau, ou un message de 140
  caractères au plus. Pas de nom, pas de compte.
- **Où ça va** : sur le PC du DJ, en mémoire seulement, jusqu'à ce que le DJ vide
  les demandes ou ferme OpenMix. Jamais sur le disque, jamais à l'auteur.
- **Qui voit quoi** : les messages, le DJ seulement. Les votes, tous les invités.
- **L'onglet SoundCloud** : la recherche part du PC du DJ, sans compte. Les
  pochettes se chargent depuis SoundCloud sur le téléphone de l'invité, dont
  SoundCloud voit donc l'adresse IP.
- **Sur le téléphone de l'invité** : son navigateur retient les morceaux pour
  lesquels il a voté, 12 heures au plus.
- L'adresse du téléphone sur le réseau local est gardée en mémoire une dizaine de
  minutes, contre le spam. Elle n'est jamais écrite sur le disque.

## Comment supprimer tes données

1. **Dans OpenMix** : Paramètres → Confidentialité et données. Tu peux y vider
   l'historique ou les copies SoundCloud, oublier les connexions, ou supprimer
   toutes tes données (c'est fait au démarrage suivant). Les stems ont leur
   propre bouton, dans les réglages des stems.
2. **À la désinstallation** : le désinstalleur te demande s'il doit aussi
   supprimer tes données. Sans réponse de ta part, il les garde.
3. **À la main** : quitte OpenMix, puis supprime le dossier `%APPDATA%\OpenMix`.

Les deux premières façons laissent toujours le dossier `recordings` : range ou
supprime toi-même les mixes qui s'y trouvent.

Se déconnecter supprime la connexion de ce PC seulement : pour fermer la session
chez SoundCloud ou Google, déconnecte toutes les sessions depuis les paramètres
de sécurité du compte, ou change le mot de passe.

## Si tu viens de l'ancienne version (0.2 ou plus ancienne)

L'ancienne version, faite avec Electron, gardait ses données dans
`%APPDATA%\Turbo Mix`. OpenMix y lit une fois ta bibliothèque, et y utilise les
stems déjà faits, sans rien y changer. Tes connexions SoundCloud en sont reprises
une fois aussi, et chiffrées de nouveau pour OpenMix. Celle de YouTube ne l'est
pas : reconnecte-toi une fois.

L'installateur retire l'ancien programme mais garde ce dossier. Quand tu n'en as
plus besoin, supprime-le à la main, après avoir regardé s'il reste un mix dans
son dossier `recordings`. Les versions les plus anciennes y gardaient les
connexions sans chiffrement, et mettaient des morceaux SoundCloud en MP3 dans
`Musique\TurboMix`.

## RGPD (Règlement général sur la protection des données)

- **L'auteur ne reçoit aucune donnée personnelle** d'OpenMix : le projet n'est
  donc ni responsable de traitement ni sous-traitant de tes données.
- **Usage personnel** : utiliser OpenMix chez toi ou à une soirée privée relève
  en général d'une « activité strictement personnelle ou domestique », à
  laquelle le RGPD ne s'applique pas (article 2, paragraphe 2, point c).
- **DJ en soirée professionnelle ou publique** : si tu utilises la page invités,
  tu es le responsable de traitement de leurs demandes et messages. La page leur
  explique déjà ce que deviennent ces demandes, mais pas qui en est
  responsable : affiche ton nom et un contact à côté du QR code, vide les
  demandes à la fin de la soirée, et ne réutilise pas les messages pour autre
  chose.
- **Les services en ligne** sont responsables des données qu'ils reçoivent quand
  tu les utilises.

## Contact

Une question, ou une erreur dans ce texte : ouvre une issue sur
<https://github.com/blackmagic42/openmix/issues>. Les issues sont publiques : n'y
poste jamais de jeton de connexion, de fichier de cookies, de rapport de
plantage, de journal non vérifié ni de message d'invité.

VST est une marque déposée de Steinberg Media Technologies GmbH.
