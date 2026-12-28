// A file read forward through a window (owner: decoder): see byte_source.h.
#include "byte_source.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace om {
namespace formats {

bool ByteSource::open(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  const auto fail = [&](DecodeError e, const char* why) {
    if (err) *err = e;
    if (message) *message = why;
    return false;
  };
  std::error_code ec;
  const std::filesystem::path p(std::u8string(reinterpret_cast<const char8_t*>(pathUtf8.data()), pathUtf8.size()));
  if (!std::filesystem::exists(p, ec)) return fail(DecodeError::NotFound, "file not found");
  if (!std::filesystem::is_regular_file(p, ec)) return fail(DecodeError::Io, "not a regular file");
  f_.open(p, std::ios::binary);
  if (!f_) return fail(DecodeError::Io, "cannot open the file");
  f_.seekg(0, std::ios::end);
  const std::streamoff end = f_.tellg();
  f_.seekg(0);
  if (!f_ || end < 0) return fail(DecodeError::Io, "cannot read the file size");
  size_ = static_cast<int64_t>(end);
  base_ = 0;
  at_ = end_ = 0;
  failed_ = false;
  buffer_.assign(kGuard, 0);
  return true;
}

size_t ByteSource::need(size_t n) {
  const size_t have = end_ - at_;
  if (have >= n || failed_) return have;
  const int64_t next = base_ + static_cast<int64_t>(end_);
  if (next >= size_) return have;
  std::memmove(buffer_.data(), buffer_.data() + at_, have);
  base_ += static_cast<int64_t>(at_);
  at_ = 0;
  end_ = have;
  const auto want = static_cast<size_t>(std::min<int64_t>(size_ - next, static_cast<int64_t>(std::max(n - have, kBlock))));
  if (buffer_.size() < have + want + kGuard) buffer_.resize(have + want + kGuard);
  f_.read(reinterpret_cast<char*>(buffer_.data() + have), static_cast<std::streamsize>(want));
  const auto got = static_cast<size_t>(std::max<std::streamsize>(0, f_.gcount()));
  end_ += got;
  if (got < want) failed_ = true;  // the file shrank, or its drive went away
  std::memset(buffer_.data() + end_, 0, kGuard);
  return end_ - at_;
}

void ByteSource::consume(size_t n) noexcept { at_ = std::min(end_, at_ + n); }

bool ByteSource::seek(int64_t position) {
  if (position < 0 || position > size_ || failed_) return false;
  if (position >= base_ && position <= base_ + static_cast<int64_t>(end_)) {
    at_ = static_cast<size_t>(position - base_);
    return true;
  }
  f_.clear();
  f_.seekg(static_cast<std::streamoff>(position));
  if (!f_) {
    failed_ = true;
    return false;
  }
  base_ = position;
  at_ = end_ = 0;
  std::memset(buffer_.data(), 0, kGuard);
  return true;
}

int64_t id3v2Size(ByteSource& in) {
  const int64_t start = in.tell();
  int64_t size = 0;
  while (in.seek(start + size) && in.need(10) >= 10) {
    const uint8_t* h = in.data();
    if (std::memcmp(h, "ID3", 3) != 0 || h[3] == 0xFF || h[4] == 0xFF || ((h[6] | h[7] | h[8] | h[9]) & 0x80)) break;
    const int64_t tag = 10 + ((h[6] << 21) | (h[7] << 14) | (h[8] << 7) | h[9]) + ((h[5] & 0x10) ? 10 : 0);
    if (start + size + tag > in.size()) break;
    size += tag;
  }
  in.seek(start);
  return size;
}

}  // namespace formats
}  // namespace om
