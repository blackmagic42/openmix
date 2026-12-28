// What Rekordbox knows of its tracks (owner: app): the XML export of its
// collection and its analysis files (ANLZ0000.DAT). Only reads text and bytes
// already in memory; every size is checked. Any thread.
#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace omapp::rekordbox {

struct XmlTrack {
  std::string path;  // "" = a streaming service
  std::string name;  // "Artist - Title"
  double bpm = 0, seconds = 0;
};
struct XmlPlaylist {
  std::string name;                 // "Folder / Playlist"
  std::vector<std::string> tracks;  // ids
};
struct Collection {
  std::unordered_map<std::string, XmlTrack> tracks;  // by id
  std::vector<XmlPlaylist> playlists;                // those that are not empty
};
// False when this is not an export of Rekordbox.
bool readXml(std::string_view text, const std::string& untitled, Collection& out);

struct Grid {
  std::string file;  // path of the audio file where it was analysed
  double bpm = 0;
  std::vector<double> beats;  // seconds
  int barAnchor = 0;          // the first beat 1
};
// False when the file is damaged or has no usable grid.
bool readGrid(std::string_view bytes, Grid& out);

}  // namespace omapp::rekordbox
