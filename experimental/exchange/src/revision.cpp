// A new revision of a gamut-draft/2 study (SPEC.md section 6): the rules
// that decide whether a base and a batch compose, the composition, and its
// publication as a new file.
#include "revision.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <system_error>
#include <utility>
#include <vector>

#include "h5.hpp"
#include "names.hpp"
#include "types.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gamut_core {
namespace exchange {

namespace {

using internal::format_i64;

const char kStagingSuffix[] = ".staging-";

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

template <class T>
const T* named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

// --- composing -----------------------------------------------------------

void check_lineage(const Study& base, const Study& batch, std::int64_t revision) {
  const Metadata& m = base.metadata;
  need(m.file_id && m.revision, "R1",
       "the base has no file_id and revision; a revision continues an identified study",
       "revision");
  need(revision > *m.revision, "R1",
       "revision " + format_i64(revision) + " is not later than the base's revision " +
           format_i64(*m.revision),
       "revision");
  // A revision needs a file_id, and a parent a revision: no file_id, no
  // identity at all.
  need(!batch.metadata.file_id, "R1",
       "the batch carries an identity; a batch is built without file_id, revision or "
       "parent_revision and takes the base's",
       "file_id");
}

void check_annotation(const Study& base, const Study& batch) {
  need(batch.metadata.marking == base.metadata.marking, "R2",
       "the batch's marking is not the base's; a revision keeps the base's marking, and the batch "
       "must carry the same one, or none when the base has none",
       "marking");
  need(!batch.metadata.note, "R2",
       "the batch has a note; a revision keeps the base's note, so the batch's would be lost",
       "note");
}

void check_new_rows(const Study& base, const Study& batch) {
  need(!batch.rows.empty(), "R4", "the batch has no rows; a revision adds at least one", "row");
  const std::set<std::int64_t> known(base.rows.begin(), base.rows.end());
  for (const std::int64_t id : batch.rows) {
    if (known.count(id) == 0) continue;
    throw Error("R4",
                "row ID " + format_i64(id) +
                    " is already a row of the base; a new observation takes a new ID",
                "row");
  }
}

// Every member of one collection of the base is in the batch, and no other.
template <class T>
void same_names(const std::vector<T>& base, const std::vector<T>& batch,
                std::string (*path_of)(const std::string&), const std::string& kind) {
  for (const T& x : base) {
    if (named(batch, x.name) != nullptr) continue;
    throw Error("R3", path_of(x.name) + " is missing from the batch; it holds every " + kind +
                          " of the base",
                path_of(x.name));
  }
  for (const T& x : batch) {
    if (named(base, x.name) != nullptr) continue;
    throw Error("R3", path_of(x.name) + " of the batch is not a " + kind + " of the base",
                path_of(x.name));
  }
}

// For each site of the base's support, in its order, the index of the same
// site ID in the batch's: the same sites at the same points, in any order.
std::vector<std::size_t> site_order(const Support& base, const Support& batch) {
  const std::string path = support_path(base.name);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  std::map<std::int64_t, std::size_t> at;
  for (std::size_t k = 0; k < batch.site_ids.size(); ++k) at.emplace(batch.site_ids[k], k);
  std::vector<std::size_t> order(base.site_ids.size());
  for (std::size_t i = 0; i < base.site_ids.size(); ++i) {
    const std::int64_t id = base.site_ids[i];
    const auto found = at.find(id);
    if (found == at.end()) {
      throw Error("R3", path + ": site ID " + format_i64(id) + " is missing from the batch", path);
    }
    const std::size_t k = found->second;
    if (batch.points[2 * k] != base.points[2 * i] ||
        batch.points[2 * k + 1] != base.points[2 * i + 1]) {
      throw Error("R3", path + ": site ID " + format_i64(id) + " is at another point in the batch",
                  path);
    }
    order[i] = k;
  }
  if (batch.site_ids.size() != base.site_ids.size()) {
    const std::set<std::int64_t> known(base.site_ids.begin(), base.site_ids.end());
    for (const std::int64_t id : batch.site_ids) {
      if (known.count(id) == 1) continue;
      throw Error("R3", path + ": site ID " + format_i64(id) + " of the batch is not in the base",
                  path);
    }
  }
  return order;
}

std::string described(const Quantity& q) {
  return q.association == Association::Scalar ? std::string("a scalar quantity")
                                              : "a node quantity on " + quoted(q.support);
}

void same_quantity(const Quantity& base, const Quantity& batch) {
  const std::string path = quantity_path(base.name);
  need(batch.units == base.units, "R3",
       path + " is in " + quoted(base.units) + " in the base and " + quoted(batch.units) +
           " in the batch",
       path);
  need(batch.association == base.association && batch.support == base.support, "R3",
       path + " is " + described(base) + " in the base and " + described(batch) + " in the batch",
       path);
}

std::vector<std::pair<std::int64_t, std::int64_t>> pairs_of(const Correspondence& c) {
  std::vector<std::pair<std::int64_t, std::int64_t>> pairs;
  pairs.reserve(c.from_sites.size());
  for (std::size_t k = 0; k < c.from_sites.size(); ++k) {
    pairs.emplace_back(c.from_sites[k], c.to_sites[k]);
  }
  std::sort(pairs.begin(), pairs.end());
  return pairs;
}

// The same claim: the same supports, in the same direction, and the same
// pairs of site IDs in any order.
void same_correspondence(const Correspondence& base, const Correspondence& batch) {
  const std::string path = correspondence_path(base.name);
  need(batch.from == base.from && batch.to == base.to, "R3",
       path + " relates " + quoted(base.from) + " to " + quoted(base.to) + " in the base and " +
           quoted(batch.from) + " to " + quoted(batch.to) + " in the batch",
       path);
  need(pairs_of(batch) == pairs_of(base), "R3",
       path + " claims other pairs in the batch than in the base", path);
}

// --- reading back ----------------------------------------------------------

bool same_support(const Support& a, const Support& b) {
  return a.units == b.units && a.site_ids == b.site_ids && a.points == b.points;
}

bool same_values(const Quantity& a, const Quantity& b) {
  return a.units == b.units && a.association == b.association && a.support == b.support &&
         a.values == b.values;
}

bool same_pairs(const Correspondence& a, const Correspondence& b) {
  return a.from == b.from && a.to == b.to && a.from_sites == b.from_sites &&
         a.to_sites == b.to_sites;
}

// Names are unique, and a file lists them in its own order.
template <class T, class Same>
bool same_members(const std::vector<T>& a, const std::vector<T>& b, Same same) {
  if (a.size() != b.size()) return false;
  for (const T& x : a) {
    const T* y = named(b, x.name);
    if (y == nullptr || !same(x, *y)) return false;
  }
  return true;
}

bool same_study(const Study& a, const Study& b) {
  const Metadata& m = a.metadata;
  const Metadata& n = b.metadata;
  return m.file_id == n.file_id && m.revision == n.revision &&
         m.parent_revision == n.parent_revision && m.note == n.note && m.marking == n.marking &&
         a.attribution == b.attribution && a.rows == b.rows && same_members(a.supports, b.supports, same_support) &&
         same_members(a.quantities, b.quantities, same_values) &&
         same_members(a.correspondences, b.correspondences, same_pairs);
}

// --- publishing ------------------------------------------------------------

void clear_note(char* note, std::size_t size) noexcept {
  if (note != nullptr && size > 0) note[0] = '\0';
}

// The folder that holds `path`, sized before publication.
std::string folder_of(const std::string& path) {
  const std::string folder = fs::u8path(path).parent_path().u8string();
  return folder.empty() ? std::string(".") : folder;
}

Error exists_error(const std::string& path) {
  return Error("", "cannot create new file " + quoted(path) +
                       "; an existing file is never replaced");
}

std::string hex8() {
  std::random_device rd;
  char out[9];
  std::snprintf(out, sizeof out, "%08x", static_cast<unsigned>(rd()));
  return out;
}

// A name beside `path` that nothing holds yet. Creating the file there is
// exclusive too, so a name taken meanwhile is refused, never reused.
std::string staging_name(const std::string& path) {
  for (int attempt = 0; attempt < 16; ++attempt) {
    const std::string candidate = path + kStagingSuffix + hex8();
    std::error_code ec;
    if (!fs::exists(fs::u8path(candidate), ec) && !ec) return candidate;
  }
  throw Error("", "cannot find a free staging name beside " + quoted(path));
}

#if defined(_WIN32)
std::wstring wide(const std::string& path) { return fs::u8path(path).wstring(); }

std::string os_error(DWORD e) { return std::system_category().message(static_cast<int>(e)); }

void flush_staged(const std::string& staged) {
  HANDLE h = ::CreateFileW(wide(staged).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  const bool ok = h != INVALID_HANDLE_VALUE && ::FlushFileBuffers(h);
  const DWORD e = ok ? 0 : ::GetLastError();
  if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
  if (!ok) throw Error("", "cannot write " + quoted(staged) + " to disk: " + os_error(e));
}

// A move that replaces nothing: it fails when `path` exists.
void publish_new(const std::string& staged, const std::string& path) {
  if (::MoveFileExW(wide(staged).c_str(), wide(path).c_str(), MOVEFILE_WRITE_THROUGH)) return;
  const DWORD e = ::GetLastError();
  if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) throw exists_error(path);
  throw Error("", "cannot move " + quoted(staged) + " to " + quoted(path) + ": " + os_error(e));
}
#else
std::string os_error() { return std::strerror(errno); }

// Appends `text` to the NUL-terminated `note` of `size` bytes, cut short
// when it is full. Nothing is allocated, so it is safe after publication.
void append(char* note, std::size_t size, const char* text) noexcept {
  if (note == nullptr || size == 0 || text == nullptr) return;
  std::size_t n = 0;
  while (n + 1 < size && note[n] != '\0') ++n;
  while (n + 1 < size && *text != '\0') note[n++] = *text++;
  note[n] = '\0';
}

// The system's text for an errno, or a fixed one: never allocates.
const char* reason(int e) noexcept {
  const char* text = std::strerror(e);
  return text != nullptr ? text : "unknown error";
}

// Asks the system to write the file or folder at `path` to disk: 0, or the
// errno of the step that failed. Allocates nothing.
int sync_path(const char* path) noexcept {
  const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return errno;
  const int e = ::fsync(fd) == 0 ? 0 : errno;
  ::close(fd);
  return e;
}

void flush_staged(const std::string& staged) {
  const int e = sync_path(staged.c_str());
  if (e != 0) {
    throw Error("", "cannot write " + quoted(staged) + " to disk: " + std::strerror(e));
  }
}

// A second name for the staged file, made in one step that fails when
// `path` exists.
void publish_new(const std::string& staged, const std::string& path) {
  if (::link(staged.c_str(), path.c_str()) == 0) return;
  if (errno == EEXIST) throw exists_error(path);
  throw Error("", "cannot link " + quoted(staged) + " as " + quoted(path) + ": " + os_error() +
                      " (publishing needs a filesystem with hard links)");
}
#endif

}  // namespace

#if defined(_WIN32)
void tidy_published(const char*, const char*, char* note, std::size_t size) noexcept {
  clear_note(note, size);
}
#else
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept {
  clear_note(note, size);
  const int removal = ::unlink(staged) == 0 ? 0 : errno;
  if (removal != 0) {
    append(note, size, "the staging name \"");
    append(note, size, staged);
    append(note, size, "\" could not be removed (");
    append(note, size, reason(removal));
    append(note, size, "); it is a second name of the published file");
  }
  const int flush = sync_path(folder);
  if (flush != 0) {
    if (removal != 0) append(note, size, "; ");
    append(note, size, "the folder \"");
    append(note, size, folder);
    append(note, size, "\" could not be written to disk (");
    append(note, size, reason(flush));
    append(note, size, "); the new name may not survive a crash");
  }
}
#endif

Study compose_revision(const Study& base, const Study& batch, std::int64_t revision) {
  validate(base);
  validate(batch);
  // A prediction's rows are those it was made for (SPEC.md section 8).
  need(!base.attribution && !batch.attribution, "P7",
       "a prediction is not revised; its rows and quantities are fixed by its attribution",
       "attribution");
  check_lineage(base, batch, revision);
  check_annotation(base, batch);
  check_new_rows(base, batch);

  same_names(base.supports, batch.supports, support_path, "support");
  same_names(base.quantities, batch.quantities, quantity_path, "quantity");
  same_names(base.correspondences, batch.correspondences, correspondence_path, "correspondence");
  std::map<std::string, std::vector<std::size_t>> orders;
  for (const Support& s : base.supports) {
    orders[s.name] = site_order(s, *batch.find_support(s.name));
  }
  for (const Correspondence& c : base.correspondences) {
    same_correspondence(c, *batch.find_correspondence(c.name));
  }
  for (const Quantity& q : base.quantities) same_quantity(q, *batch.find_quantity(q.name));
  // The two share every support, quantity and correspondence now, so the
  // revision is the base's schema with both row counts, each at most
  // kMaxRows: decided before it is built.
  check_row_limits(base, std::uint64_t(base.rows.size()) + std::uint64_t(batch.rows.size()));

  Study next = base;
  next.metadata.revision = revision;
  next.metadata.parent_revision = *base.metadata.revision;
  next.rows.insert(next.rows.end(), batch.rows.begin(), batch.rows.end());
  for (Quantity& q : next.quantities) {
    const Quantity& in = *batch.find_quantity(q.name);
    if (q.association == Association::Scalar) {
      q.values.insert(q.values.end(), in.values.begin(), in.values.end());
      continue;
    }
    // The batch's values in the base's site order.
    const std::vector<std::size_t>& order = orders.at(q.support);
    const std::size_t sites = order.size();
    q.values.reserve(q.values.size() + in.values.size());
    for (std::size_t r = 0; r < batch.rows.size(); ++r) {
      for (const std::size_t k : order) q.values.push_back(in.values[r * sites + k]);
    }
  }
  validate(next);
  return next;
}

void publish_revision(const Study& next, const std::string& path, char* note, std::size_t size) {
  clear_note(note, size);
  std::error_code ec;
  if (fs::exists(fs::u8path(path), ec)) throw exists_error(path);
  const std::string staged = staging_name(path);
  const std::string folder = folder_of(path);   // sized now, not once published
  write_study(next, staged);   // exclusive; removes what it leaves incomplete
  try {
    need(same_study(read_study(staged), next), "",
         "the staged " + quoted(staged) + " did not read back as it was written", "");
    flush_staged(staged);
    publish_new(staged, path);
  } catch (const Error& e) {
    throw Error(e.rule(),
                std::string(e.what()) + "; nothing was published at " + quoted(path) + "; " +
                    internal::removed(staged),
                e.path());
  } catch (const std::exception& e) {
    throw Error("", std::string(e.what()) + "; nothing was published at " + quoted(path) + "; " +
                        internal::removed(staged));
  }
  // Published: a refusal now would misreport it, and a retry would find
  // the path taken. Nothing below throws or allocates.
  tidy_published(staged.c_str(), folder.c_str(), note, size);
}

}  // namespace exchange
}  // namespace gamut_core
