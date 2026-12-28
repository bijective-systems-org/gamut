#include "storage.hpp"

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <optional>
#include <random>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "types.hpp"

namespace gamut_core {
namespace exchange {

namespace {

// The largest decoded chunk, and the most an attribute counts, name and
// stored value together, when the object keeps attributes outside its header.
const std::uint64_t kMaxChunk = std::uint64_t(1) << 26;
const std::size_t kMaxOutsideAttribute = 3900;

std::uint64_t physical_memory() {
#if defined(_WIN32)
  MEMORYSTATUSEX status;
  status.dwLength = sizeof status;
  return GlobalMemoryStatusEx(&status) != 0 ? status.ullTotalPhys : 0;
#else
  const long pages = ::sysconf(_SC_PHYS_PAGES), page = ::sysconf(_SC_PAGESIZE);
  return pages > 0 && page > 0 ? std::uint64_t(pages) * std::uint64_t(page) : 0;
#endif
}

// The dtype whose one stored form `type` is.
std::optional<DType> stored_as(hid_t type) {
  const std::pair<hid_t, DType> forms[] = {
      {H5T_STD_U8LE, DType::UInt8},     {H5T_STD_I8LE, DType::Int8},
      {H5T_STD_I32LE, DType::Int32},    {H5T_STD_I64LE, DType::Int64},
      {H5T_IEEE_F32LE, DType::Float32}, {H5T_IEEE_F64LE, DType::Float64}};
  for (const auto& form : forms) {
    if (H5Tequal(type, form.first) > 0) return form.second;
  }
  return std::nullopt;
}

// Whether `dcpl` sets netCDF's default fill value for the stored `type`,
// byte for byte.
bool fills_as_netcdf(hid_t dcpl, hid_t type) {
  H5D_fill_value_t state = H5D_FILL_VALUE_ERROR;
  const auto dtype = stored_as(type);
  if (!dtype || H5Pfill_value_defined(dcpl, &state) < 0 || state != H5D_FILL_VALUE_USER_DEFINED) {
    return false;
  }
  const std::vector<unsigned char> want = internal::netcdf_fill_bytes(*dtype);
  std::vector<unsigned char> given(want.size());
  return H5Pget_fill_value(dcpl, type, given.data()) >= 0 && given == want;
}

std::atomic<Version>& writing() {
  static std::atomic<Version> version{kLatest};
  return version;
}

}  // namespace

Version writing_version() { return writing(); }
void set_writing_version(Version version) { writing() = version; }

std::string new_version_id() {
  std::random_device random;
  std::uint32_t words[4];
  for (std::uint32_t& w : words) w = static_cast<std::uint32_t>(random());
  // Version 4 and the variant of RFC 9562, section 5.4.
  words[1] = (words[1] & 0xffff0fffu) | 0x00004000u;
  words[2] = (words[2] & 0x3fffffffu) | 0x80000000u;
  char out[37];
  std::snprintf(out, sizeof out, "%08x-%04x-%04x-%04x-%04x%08x", unsigned(words[0]),
                unsigned(words[1] >> 16), unsigned(words[1] & 0xffff), unsigned(words[2] >> 16),
                unsigned(words[2] & 0xffff), unsigned(words[3]));
  return out;
}

std::string utc_now() {
  const std::time_t now = std::time(nullptr);
  std::tm at{};
#if defined(_WIN32)
  gmtime_s(&at, &now);
#else
  gmtime_r(&now, &at);
#endif
  char out[32];
  std::strftime(out, sizeof out, "%Y-%m-%dT%H:%M:%SZ", &at);
  return out;
}

bool utc_time(const std::string& text) {
  const std::string form = "dddd-dd-ddTdd:dd:ddZ";
  if (text.size() != form.size()) return false;
  for (std::size_t i = 0; i < form.size(); ++i) {
    if (form[i] == 'd' ? text[i] < '0' || text[i] > '9' : text[i] != form[i]) return false;
  }
  const auto two = [&](std::size_t at) { return 10 * (text[at] - '0') + (text[at + 1] - '0'); };
  const int year = 100 * two(0) + two(2), month = two(5), day = two(8);
  if (month < 1 || month > 12) return false;
  const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  return day >= 1 && day <= days[month - 1] + (month == 2 && leap ? 1 : 0) && two(11) < 24 &&
         two(14) < 60 && two(17) < 60;
}

std::uint64_t default_memory() {
  static const std::uint64_t memory =
      std::max<std::uint64_t>(physical_memory() / 2, std::uint64_t(3) << 30);
  return memory;
}

std::string bytes_text(std::uint64_t bytes) {
  if (bytes < 1000) return std::to_string(bytes) + " bytes";
  const char* const units[] = {"kB", "MB", "GB", "TB", "PB", "EB"};
  double value = static_cast<double>(bytes) / 1000.0;
  std::size_t unit = 0;
  while (value >= 999.5 && unit + 1 < sizeof units / sizeof *units) {
    value /= 1000.0;
    ++unit;
  }
  char out[32];
  std::snprintf(out, sizeof out, value < 9.95 ? "%.1f %s" : "%.0f %s", value, units[unit]);
  return out;
}

void Checksum::add(const void* data, std::size_t bytes) {
  value_ = static_cast<std::uint32_t>(
      crc32_z(value_, static_cast<const unsigned char*>(data), bytes));
}

int read_threads(std::uint64_t bytes) {
  // Starting a thread pays off from a few chunks on.
  const std::uint64_t wanted = bytes >> 20;
  const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
  return static_cast<int>(
      std::min<std::uint64_t>(std::max<std::uint64_t>(1, wanted), std::min(cores, 8u)));
}

bool shows_unwritten(hid_t dcpl, hid_t type) {
  H5D_fill_time_t time = H5D_FILL_TIME_ERROR;
  if (H5Pget_fill_time(dcpl, &time) < 0 || time == H5D_FILL_TIME_NEVER) return false;
  if (fills_as_netcdf(dcpl, type)) return true;
  H5D_fill_value_t state = H5D_FILL_VALUE_ERROR;
  double fill = 0.0;
  return H5Tget_class(type) == H5T_FLOAT && H5Pfill_value_defined(dcpl, &state) >= 0 &&
         state == H5D_FILL_VALUE_USER_DEFINED &&
         H5Pget_fill_value(dcpl, H5T_NATIVE_DOUBLE, &fill) >= 0 && std::isnan(fill);
}

std::string marked_storage_problem(hid_t dcpl, hid_t type, const internal::DsetInfo& info,
                                   bool text) {
  const H5D_layout_t layout = H5Pget_layout(dcpl);
  if (text) {
    if (info.has_fill_value_set) return "is text and sets a fill value";
  } else {
    if (!fills_as_netcdf(dcpl, type)) return "does not set netCDF's default fill value for its type";
    H5D_fill_time_t time = H5D_FILL_TIME_ERROR;
    if (H5Pget_fill_time(dcpl, &time) < 0 ||
        (time != H5D_FILL_TIME_ALLOC && time != H5D_FILL_TIME_IFSET)) {
      return "never writes its fill value, so values that were not written would not show";
    }
  }
  if (info.shape.empty()) {
    return layout == H5D_COMPACT ? "" : "is a single value stored outside its object header";
  }
  if (layout != H5D_CHUNKED || info.chunk.size() != info.shape.size()) {
    return "is not stored in chunks, as an array of a file of version 3.1 is";
  }
  std::uint64_t bytes = info.type.size;
  for (std::size_t a = 0; a < info.shape.size(); ++a) {
    if (info.chunk[a] == 0 || info.chunk[a] > info.shape[a]) {
      return "has chunks longer than its axis " + std::to_string(a);
    }
    if (bytes == 0 || info.chunk[a] > kMaxChunk / bytes) {
      return "has chunks of more than " + std::to_string(kMaxChunk) + " bytes";
    }
    bytes *= info.chunk[a];
  }
  if (!internal::checked_filters(info)) {
    return "is not stored with gzip and a Fletcher32 checksum, after shuffle or not";
  }
  unsigned options = 0;
  if (H5Pget_chunk_opts(dcpl, &options) < 0 || options != 0) {
    return "leaves the chunks at its edge without a checksum";
  }
  return "";
}

std::string marked_header_problem(const internal::File& f, const std::string& path,
                                  const std::vector<internal::RawAttr>& attrs) {
  bool outside = false;
  const unsigned version = f.header_version(path, &outside);
  if (version != 2) {
    return "has an object header of version " + std::to_string(version) +
           ", without the checksum that version 2 has; gamut repack rewrites such a file";
  }
  if (!outside) return "";
  for (const internal::RawAttr& a : attrs) {
    const std::size_t value = a.type.klass == H5T_STRING ? a.raw_bytes.size()
                                                         : a.type.size * a.type.points;
    if (a.name.size() + value > kMaxOutsideAttribute) {
      return "keeps the attribute \"" + a.name + "\" of " + std::to_string(value) +
             " bytes outside its header, where nothing protects it";
    }
  }
  return "";
}

bool names_no_value(const internal::RawAttr& a, const internal::AttrType& type) {
  if (!a.as_stored || a.type.klass != type.klass) return false;
  if (type.klass == H5T_FLOAT) {
    const double v = a.value.as_float();
    return std::isnan(v) || v == kNetcdfFillDouble || v == static_cast<double>(kNetcdfFillFloat);
  }
  if (type.klass != H5T_INTEGER || a.type.size != type.size) return false;
  if (type.size == 1) return !a.type.is_signed && a.value.as_int() == kNetcdfFillUByte;
  return a.value.as_int() == (type.size == 8 ? kNetcdfFillInt64 : kNetcdfFillInt32);
}

}  // namespace exchange
}  // namespace gamut_core
