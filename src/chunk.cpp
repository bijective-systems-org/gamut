#include "chunk.hpp"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <utility>

namespace gamut_core {
namespace internal {
namespace {

// A gzip (zlib) stream of stored blocks and of repeated zeros (RFC 1950 and 1951).
class Stream {
 public:
  explicit Stream(std::size_t room) {
    out_.reserve(room);
    out_ = {0x78, 0x01};
  }
  void bytes(const unsigned char* p, std::size_t n) {
    sum_ = adler32_combine(sum_, adler32_z(adler32(0, nullptr, 0), p, n), static_cast<z_off_t>(n));
    while (n > 0) {
      const std::size_t part = std::min<std::size_t>(n, 65535);
      bits(0, 3);
      align();
      for (const std::size_t v : {part, ~part}) {
        out_.push_back(static_cast<unsigned char>(v & 0xff));
        out_.push_back(static_cast<unsigned char>(v >> 8 & 0xff));
      }
      out_.insert(out_.end(), p, p + part);
      p += part;
      n -= part;
    }
  }
  // `n` zeros, after bytes() with at least one, so at the start of a byte.
  void zeros(std::size_t n) {
    if (n == 0) return;
    sum_ = adler32_combine(sum_, static_cast<uLong>(n % 65521) << 16 | 1, static_cast<z_off_t>(n));
    if (n != repeated_) {                                // the same for every plane of a shuffled chunk
      const std::size_t from = out_.size();
      bits(2, 3);                                        // fixed codes
      const auto zero = [&] { bits(0x0c, 8); };          // the literal 0, 00110000 from its first bit
      zero();
      std::size_t left = n - 1;
      for (; left >= 258; left -= 258) bits(0xa3, 13);   // 258 more of it: 11000101, and 00000 for the byte before
      for (; left >= 10; left -= 10) bits(0x08, 12);     // 10 more: 0001000 and 00000
      for (; left >= 3; left -= 3) bits(0x40, 12);       // 3 more: 0000001 and 00000
      for (; left > 0; --left) zero();
      bits(0, 7);
      repeated_ = n;
      block_.assign(out_.begin() + static_cast<std::ptrdiff_t>(from), out_.end());
      ends_ = {held_, count_};
      return;
    }
    out_.insert(out_.end(), block_.begin(), block_.end());
    std::tie(held_, count_) = ends_;
  }
  std::vector<unsigned char> end() {
    bits(3, 3);
    bits(0, 7);
    align();
    for (int shift = 24; shift >= 0; shift -= 8) out_.push_back(static_cast<unsigned char>(sum_ >> shift & 0xff));
    return std::move(out_);
  }

 private:
  void bits(unsigned v, int n) {                       // the first bit is the lowest
    held_ |= static_cast<std::uint32_t>(v) << count_;
    for (count_ += n; count_ >= 8; count_ -= 8, held_ >>= 8) out_.push_back(static_cast<unsigned char>(held_ & 0xff));
  }
  void align() {
    if (count_ > 0) bits(0, 8 - count_);
  }
  std::vector<unsigned char> out_;
  std::uint32_t held_ = 0;
  int count_ = 0;
  uLong sum_ = adler32(0, nullptr, 0);
  std::size_t repeated_ = 0;                             // of the last zeros(), and what it wrote
  std::vector<unsigned char> block_;
  std::pair<std::uint32_t, int> ends_;
};

}  // namespace

std::vector<unsigned char> stored_quickly(const unsigned char* data, std::size_t used, std::size_t room,
                                          std::size_t whole, std::size_t item, bool shuffle) {
  Stream s(room + whole / 64 + 512);
  if (!shuffle) item = 1;
  // Byte b of every element, for each b.
  const std::size_t n = used / item, first = room / item, all = whole / item;
  std::vector<unsigned char> plane(first, 0);
  for (std::size_t b = 0; b < item; ++b) {
    const unsigned char* from = data + b;
    for (std::size_t i = 0; i < n; ++i) plane[i] = from[i * item];
    s.bytes(plane.data(), first);
    s.zeros(all - first);
  }
  return s.end();
}


namespace {

hsize_t product(const std::vector<hsize_t>& v, std::size_t from) {
  // Held at a bound a shape from a file cannot take past 64 bits, which
  // would wrap to 0; every chunk rule only asks how it compares with T.
  const hsize_t most = hsize_t(1) << 31;
  hsize_t n = 1;
  for (std::size_t i = from; i < v.size(); ++i) {
    const hsize_t x = v[i] == 0 ? 1 : v[i];
    n = x > most / n ? most : n * x;
  }
  return n;
}

}  // namespace

std::vector<hsize_t> leading_chunk(std::size_t item,
                                   const std::vector<hsize_t>& trailing) {
  std::vector<hsize_t> chunk;
  const hsize_t b = static_cast<hsize_t>(item) * product(trailing, 0);
  if (b <= kChunkBytes) {
    hsize_t c = kChunkBytes / b > 0 ? kChunkBytes / b : 1;
    if (c > kMaxLeadingEntries) c = kMaxLeadingEntries;
    chunk.push_back(c);
    for (const hsize_t t : trailing) chunk.push_back(t == 0 ? 1 : t);
    return chunk;
  }
  chunk.push_back(1);
  if (trailing.empty()) return chunk;
  const hsize_t rest = static_cast<hsize_t>(item) * product(trailing, 1);
  hsize_t m = kChunkBytes / rest;
  if (m < 1) m = 1;
  const hsize_t n = trailing[0];
  chunk.push_back(m < n ? m : n);
  for (std::size_t i = 1; i < trailing.size(); ++i) {
    chunk.push_back(trailing[i] == 0 ? 1 : trailing[i]);
  }
  return chunk;
}

std::vector<hsize_t> end_to_end_chunk(std::size_t item,
                                      const std::vector<hsize_t>& trailing) {
  std::vector<hsize_t> chunk;
  const hsize_t b = static_cast<hsize_t>(item) * product(trailing, 0);
  chunk.push_back(kChunkBytes / b > 0 ? kChunkBytes / b : 1);
  for (const hsize_t t : trailing) chunk.push_back(t == 0 ? 1 : t);
  return chunk;
}

bool chunk_larger_than_default(const std::vector<hsize_t>& chunk,
                               const std::vector<hsize_t>& dflt) {
  if (chunk.size() != dflt.size()) return true;
  for (std::size_t i = 0; i < chunk.size(); ++i) {
    if (chunk[i] > dflt[i]) return true;
  }
  return false;
}

}  // namespace internal
}  // namespace gamut_core
