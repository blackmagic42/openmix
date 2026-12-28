#include "model/text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>

namespace omapp {
namespace {

struct Sentence {
  std::string_view key;
  std::string_view text[2];  // French, English
};

// Said by this application only (sorted by key).
constexpr Sentence kOwn[] = {
    {"app_add_to_playlist", {"Ajouter à une playlist…", "Add to a playlist…"}},
    {"app_added_many", {"{n} morceaux ajoutés à « {playlist} »", "{n} tracks added to “{playlist}”"}},
    {"app_already_running",
     {"OpenMix est déjà ouvert, mais ne répond pas. Fermez-le dans le Gestionnaire des tâches, puis réessayez.",
      "OpenMix is already open, but does not answer. Close it in the Task Manager, then try again."}},
    {"app_already_there", {"il est déjà dans ce dossier", "it is already in that folder"}},
    {"app_copy_failed", {"impossible de copier « {name} »", "“{name}” could not be copied"}},
    {"app_decoding_file", {"Conversion du fichier…", "Converting the file…"}},
    {"app_delete_playlist", {"Supprimer « {name} » ?", "Delete “{name}”?"}},
    {"app_delete_playlist_text",
     {"Seule la liste est supprimée : les fichiers des morceaux restent où ils sont.", "Only the list is deleted: the files of the tracks stay where they are."}},
    {"app_diagnostic", {"Diagnostic détaillé (openmix-trace.log)", "Detailed diagnostics (openmix-trace.log)"}},
    {"app_diagnostic_hint",
     {"Note chaque commande, message MIDI et mesure du son dans un fichier qui reste sur ce PC : à activer pour chercher une panne.",
      "Writes every command, MIDI message and sound measurement to a file that stays on this PC: turn it on to look for a fault."}},
    {"app_drive_slow", {"Deck {n} : le disque tarde à répondre pour « {name} » (en veille ?)", "Deck {n}: the drive is slow to answer for “{name}” (asleep?)"}},
    {"app_file_busy", {"fichier introuvable ou utilisé par un autre programme", "file missing or used by another program"}},
    {"app_fix_bpm", {"Corriger le BPM…", "Correct the BPM…"}},
    {"app_folder_not_here", {"ce dossier ne peut pas aller là", "this folder cannot go there"}},
    {"app_folder_unreadable", {"Dossier illisible : {dir}", "This folder cannot be read: {dir}"}},
    {"app_gpu_lost", {"Carte graphique réinitialisée", "Graphics card reset"}},
    {"app_help_cue", {"Cue : poser le repère, y revenir, écouter tant que la touche est tenue", "Cue: set the point, go back to it, listen while the key is held"}},
    {"app_help_deck", {"Choisir le deck actif", "Choose the active deck"}},
    {"app_help_f1", {"Cette aide", "This help"}},
    {"app_help_gamepad", {"Manette", "Gamepad"}},
    {"app_help_keys", {"Clavier et souris", "Keyboard and mouse"}},
    {"app_help_list", {"Se déplacer dans la bibliothèque", "Move through the library"}},
    {"app_help_load", {"Charger le morceau choisi sur le deck actif", "Load the selected track on the active deck"}},
    {"app_help_modes", {"Mode des pads : jump, loop, hot cue, tonalité, effets, sampler", "Mode of the pads: jump, loop, hot cue, key, effects, sampler"}},
    {"app_help_mouse",
     {"À la souris : double-clic sur un bouton rotatif ou sur le tempo = retour à zéro ; clic droit sur un pad = l’effacer ; clic droit sur un morceau = son menu.",
      "With the mouse: double-click a knob or the tempo to go back to zero; right-click a pad to clear it; right-click a track for its menu."}},
    {"app_help_pads", {"Les dix pads du deck actif", "The ten pads of the active deck"}},
    {"app_help_play", {"Lecture / pause", "Play / pause"}},
    {"app_help_screen", {"Plein écran", "Full screen"}},
    {"app_help_search", {"Chercher dans la liste", "Search the list"}},
    {"app_help_sync", {"Synchroniser avec le MASTER", "Sync with the MASTER"}},
    {"app_help_title", {"Raccourcis du clavier", "Keyboard shortcuts"}},
    {"app_help_zoom", {"Zoom des ondes", "Zoom of the waveforms"}},
    {"app_import_done", {"Bibliothèque reprise : {n} morceaux connus", "Library taken over: {n} known tracks"}},
    {"app_key_enter", {"Entrée", "Enter"}},
    {"app_key_space", {"Espace", "Space"}},
    {"app_library_repaired_text",
     {"Une partie du fichier de ta bibliothèque était abîmée. OpenMix a gardé tout ce qui se lisait encore et complété avec sa sauvegarde : rien à refaire, sauf peut-être tes "
      "tout derniers changements.",
      "Part of your library file was damaged. OpenMix kept everything that could still be read and filled in the rest from its backup: nothing to redo, except perhaps your very "
      "last changes."}},
    {"app_library_repaired_title", {"Bibliothèque réparée", "Library repaired"}},
    {"app_mode_exclusive", {"exclusif", "exclusive"}},
    {"app_mode_lowlatency", {"partagé faible latence", "low-latency shared"}},
    {"app_mode_shared", {"partagé", "shared"}},
    {"app_no_audio_file", {"Aucun fichier audio", "No audio file"}},
    {"app_no_card", {"Aucune carte son ouverte", "No sound card open"}},
    {"app_own_music", {"Musiques OpenMix", "OpenMix music"}},
    {"app_pfl", {"Écouter ce deck au casque", "Listen to this deck in the headphones"}},
    {"app_playlists_count", {"{n} playlists", "{n} playlists"}},
    {"app_privacy_old",
     {"L’ancienne version d’OpenMix a laissé {size} de données sur ce PC (bibliothèque, connexions, stems, mixes enregistrés) : rien ne les efface d’ici.",
      "The old version of OpenMix left {size} of data on this PC (library, sign-ins, stems, recorded mixes): nothing here erases them."}},
    {"app_quit", {"Quitter", "Quit"}},
    {"app_quit_playing", {"Un morceau joue encore : la musique s’arrêtera.", "A track is still playing: the music will stop."}},
    {"app_quit_recording",
     {"Un enregistrement est en cours : il s’arrêtera là et sera proposé au prochain démarrage.",
      "A recording is in progress: it will stop there and be offered at the next start."}},
    {"app_quit_title", {"Quitter OpenMix ?", "Quit OpenMix?"}},
    {"app_sc_failed", {"SoundCloud ne répond pas comme prévu ({code})", "SoundCloud does not answer as expected ({code})"}},
    {"app_sc_likes", {"Morceaux aimés", "Liked tracks"}},
    {"app_sc_login_failed", {"La connexion à SoundCloud n’a pas abouti", "The SoundCloud sign-in did not work"}},
    {"app_sc_memory_only",
     {"Windows n’a pas pu protéger cette connexion : elle ne sera gardée que jusqu’à la fermeture",
      "Windows could not protect this sign-in: it is kept only until OpenMix closes"}},
    {"app_sc_rate", {"SoundCloud demande d’attendre un peu avant de réessayer", "SoundCloud asks to wait a little before trying again"}},
    {"app_sc_search_failed", {"SoundCloud n’a pas répondu à la recherche", "SoundCloud did not answer the search"}},
    {"app_sc_unavailable", {"Ce morceau n’est pas disponible sur SoundCloud", "This track is not available on SoundCloud"}},
    {"app_shutdown", {"OpenMix joue de la musique", "OpenMix is playing music"}},
    {"app_start_failed", {"OpenMix n’a pas pu démarrer : {error}", "OpenMix could not start: {error}"}},
    {"app_unload", {"Vider le deck", "Unload the deck"}},
    {"stems_clear_confirm",
     {"Les stems déjà préparés seront effacés de ce PC. Ils se referont quand un morceau en aura besoin.",
      "The stems already prepared will be erased from this PC. They are made again when a track needs them."}},
    {"stems_clearing", {"Effacement…", "Clearing…"}},
    {"stems_demucs_failed", {"Les stems n’ont pas pu être préparés", "The stems could not be prepared"}},
    {"stems_demucs_missing",
     {"Demucs n’est pas installé sur ce PC : pas de stems pour ce morceau",
      "Demucs is not installed on this PC: no stems for this track"}},
    {"stems_python_found", {"Demucs trouvé ({device}) : {path}", "Demucs found ({device}): {path}"}},
    {"stems_python_missing",
     {"Demucs introuvable : installe Python puis « pip install demucs »",
      "Demucs not found: install Python, then “pip install demucs”"}},
};

constexpr Sentence kTable[] = {
#include "model/strings.inc"
};

int language = 1;

const Sentence* find(const Sentence* first, const Sentence* last, std::string_view key) {
  const Sentence* s = std::lower_bound(first, last, key, [](const Sentence& a, std::string_view k) { return a.key < k; });
  return s != last && s->key == key ? s : nullptr;
}

}  // namespace

std::string_view tr(std::string_view key) {
  const Sentence* s = find(std::begin(kTable), std::end(kTable), key);
  if (!s) s = find(std::begin(kOwn), std::end(kOwn), key);
  return s ? s->text[language] : key;
}

std::string tr(std::string_view key, std::initializer_list<TextVar> vars) {
  const std::string_view s = tr(key);
  std::string out;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '{') {
      const size_t end = s.find('}', i);
      const std::string_view name = end == std::string_view::npos ? std::string_view{} : s.substr(i + 1, end - i - 1);
      const auto v = std::find_if(vars.begin(), vars.end(), [&](const TextVar& x) { return !name.empty() && x.name == name; });
      if (v != vars.end()) {
        out += v->value;
        i = end + 1;
        continue;
      }
    }
    out += s[i++];
  }
  return out;
}

std::string_view plain(std::string_view s) {
  // Arrows, shapes, emojis and full-width signs are U+2190 to U+2BFF and from
  // U+FE00 on; the spaces after them go too.
  size_t i = 0;
  while (i < s.size()) {
    const auto c = static_cast<uint8_t>(s[i]);
    const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (n > s.size() - i) break;
    uint32_t code = n == 1 ? c : c & (0x7Fu >> n);
    for (size_t k = 1; k < n; k++) code = code << 6 | (static_cast<uint8_t>(s[i + k]) & 63u);
    const bool picture = (code >= 0x2190 && code < 0x2C00) || code >= 0xFE00, space = code == ' ' || code == 0xA0;
    if (!picture && !space) break;
    i += n;
  }
  return i < s.size() ? s.substr(i) : s;
}

std::string upper(std::string_view s) {
  std::string out(s);
  uint8_t before = 0;
  for (char& c : out) {
    const auto b = static_cast<uint8_t>(c);
    // ASCII; U+00E0 to U+00FE but the division sign; the ligature oe
    if ((b >= 'a' && b <= 'z') || (before == 0xC3 && b >= 0xA0 && b <= 0xBE && b != 0xB7)) c = static_cast<char>(b - 32);
    else if (before == 0xC5 && b == 0x93) c = static_cast<char>(b - 1);
    before = b;
  }
  return out;
}

std::string safeName(std::string_view text, size_t longest) {
  std::string out;
  for (const char c : text) out += static_cast<uint8_t>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ? '_' : c;
  if (out.size() > longest) {
    while (longest > 0 && (static_cast<uint8_t>(out[longest]) & 0xC0) == 0x80) longest--;  // whole characters
    out.resize(longest);
  }
  const size_t from = out.find_first_not_of(' '), to = out.find_last_not_of(" .");
  out = from == std::string::npos || to == std::string::npos ? std::string() : out.substr(from, to - from + 1);
  // Names of devices since MS-DOS, whatever follows the dot.
  std::string stem = out.substr(0, out.find('.'));
  for (char& c : stem) c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
  const bool port = stem.size() == 4 && (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0) && stem[3] >= '0' && stem[3] <= '9';
  if (out.empty() || port || stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") out.insert(0, 1, '_');
  return out;
}

void setLanguage(std::string_view code) { language = code.substr(0, 2) == "fr" ? 0 : 1; }
bool french() { return language == 0; }

std::string fixed(double v, int decimals) {
  char b[64];
  std::snprintf(b, sizeof b, "%.*f", decimals, v);
  // "-0.0" is 0
  if (b[0] == '-' && std::none_of(b + 1, b + std::char_traits<char>::length(b), [](char c) { return c >= '1' && c <= '9'; })) return b + 1;
  return b;
}

std::string timeText(double seconds) {
  const long long s = seconds > 0 && std::isfinite(seconds) ? static_cast<long long>(seconds) : 0;
  char b[32];
  if (s >= 3600) std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
  else std::snprintf(b, sizeof b, "%lld:%02lld", s / 60, s % 60);
  return b;
}

std::string sizeText(double bytes) {
  static const char* const kUnits[2][4] = {{"Ko", "Mo", "Go", "To"}, {"KB", "MB", "GB", "TB"}};
  int u = 0;
  double v = bytes / 1024;
  while (v >= 1000 && u < 3) v /= 1024, u++;
  return fixed(v, v < 10 && u > 0 ? 1 : 0) + " " + kUnits[language][u];
}

}  // namespace omapp
