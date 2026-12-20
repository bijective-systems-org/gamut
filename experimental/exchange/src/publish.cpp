// Publishing a new gamut-draft/2 file (SPEC.md section 6.3): staged under a
// fresh name, read back and compared, flushed, then given its path in one
// step that never replaces a file. One algorithm for studies and models.
#include "publish.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include "contract.hpp"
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

const char kStagingSuffix[] = ".staging-";

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string quote_path(const std::string& s) { return "\"" + s + "\""; }

// --- reading back ----------------------------------------------------------

template <class T>
const T* named(const std::vector<T>& items, const std::string& name) {
  for (const T& item : items) {
    if (item.name == name) return &item;
  }
  return nullptr;
}

// Names are unique, and a file lists them in its own order.
template <class T, class Equal>
bool same_members(const std::vector<T>& a, const std::vector<T>& b, Equal equal) {
  if (a.size() != b.size()) return false;
  for (const T& x : a) {
    const T* y = named(b, x.name);
    if (y == nullptr || !equal(x, *y)) return false;
  }
  return true;
}

bool same_metadata(const Metadata& m, const Metadata& n) {
  return m.file_id == n.file_id && m.revision == n.revision &&
         m.parent_revision == n.parent_revision && m.note == n.note && m.marking == n.marking &&
         m.title == n.title && m.license == n.license && m.references == n.references &&
         m.source == n.source && same_keyed_notes(m.keyed_notes, n.keyed_notes);
}

// The same cells, in the same order: none on both, or every vector equal,
// a changing support's instance and row offsets included.
bool same_cells(const std::optional<Cells>& a, const std::optional<Cells>& b) {
  if (a.has_value() != b.has_value()) return false;
  return !a || (a->ids == b->ids && a->types == b->types && a->offsets == b->offsets &&
                a->node_ids == b->node_ids && a->instance_offsets == b->instance_offsets &&
                a->row_offsets == b->row_offsets);
}

// Supports of two kinds are never the same, whatever their sites; nor two
// supports of different widths, even with no site. A moving support's
// whole catalog of positions and its group link, or absence, are compared.
bool same_support(const Support& a, const Support& b) {
  return a.kind == b.kind && a.dimensions == b.dimensions && a.units == b.units &&
         a.site_ids == b.site_ids && same_bits(a.points, b.points) &&
         a.instance_ids == b.instance_ids && a.geometry == b.geometry &&
         a.selectors == b.selectors && a.row_offsets == b.row_offsets &&
         same_cells(a.cells, b.cells) && a.group == b.group;
}

bool same_axis(const Axis& a, const Axis& b) {
  return a.kind == b.kind && a.units == b.units && same_bits(a.coordinates, b.coordinates) &&
         a.labels == b.labels && a.size() == b.size();
}

bool same_values(const Quantity& a, const Quantity& b) {
  return a.units == b.units && a.association == b.association && a.support == b.support &&
         a.axes == b.axes && same_declaration(a, b) && a.relation == b.relation &&
         a.component == b.component && a.round_bits == b.round_bits && a.reasons == b.reasons &&
         same_bits(a.values, b.values);
}

bool same_pairs(const Correspondence& a, const Correspondence& b) {
  return a.from == b.from && a.to == b.to && a.from_sites == b.from_sites &&
         a.to_sites == b.to_sites;
}

// The same role, dictionary in the same order, stored width and codes.
bool same_label(const RowLabel& a, const RowLabel& b) {
  return a.role == b.role && a.categories == b.categories && a.dtype == b.dtype &&
         a.codes == b.codes;
}

// The same association, support, stored width, dictionary in the same order
// (or none on both) and code at each site or cell position.
bool same_mesh_label(const MeshLabel& a, const MeshLabel& b) {
  return a.association == b.association && a.support == b.support && a.dtype == b.dtype &&
         a.categories == b.categories && a.codes == b.codes;
}

bool same_port(const Port& a, const Port& b) {
  return a.quantity == b.quantity && a.units == b.units && a.support == b.support;
}

// The typed parts of publication, one overload per content.
void check(const Study& s) { validate(s); }
void check(const Model& m) { validate_model(m); }
void check(const Contract& c) { validate_contract(c); }

Study read_back(const Study&, const std::string& path) { return read_study(path); }
Model read_back(const Model&, const std::string& path) { return read_model(path); }

Contract read_back(const Contract&, const std::string& path) { return read_contract(path); }

bool same(const Contract& a, const Contract& b) { return same_contract(a, b); }

bool same(const Study& a, const Study& b) {
  return same_metadata(a.metadata, b.metadata) && a.attribution == b.attribution &&
         a.rows == b.rows && same_members(a.supports, b.supports, same_support) &&
         same_members(a.axes, b.axes, same_axis) &&
         same_members(a.quantities, b.quantities, same_values) &&
         same_members(a.correspondences, b.correspondences, same_pairs) &&
         same_members(a.labels, b.labels, same_label) &&
         same_members(a.mesh_labels, b.mesh_labels, same_mesh_label) &&
         a.generalisation_group == b.generalisation_group;
}

bool same(const Model& a, const Model& b) {
  return same_metadata(a.metadata, b.metadata) && a.op == b.op &&
         same_members(a.supports, b.supports, same_support) && same_port(a.input, b.input) &&
         same_port(a.output, b.output) && a.payload == b.payload;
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
  return Error("", "cannot create new file " + quote_path(path) +
                       "; an existing file is never replaced");
}

std::string hex8(unsigned value) {
  char out[9];
  std::snprintf(out, sizeof out, "%08x", value);
  return out;
}

// A name beside `path` that nothing holds yet. Creating the file there is
// exclusive too, so a name taken meanwhile is refused, never reused.
std::string staging_name(const std::string& path) {
  // Even a repeatable random_device must not try the same orphan 16 times.
  const unsigned first = std::random_device{}();
  for (unsigned attempt = 0; attempt < 16; ++attempt) {
    const std::string candidate = path + kStagingSuffix + hex8(first + attempt);
    std::error_code ec;
    const bool taken = fs::exists(fs::u8path(candidate), ec);
    if (ec) {
      throw Error("", "cannot use the staging name " + quote_path(candidate) + ": " + ec.message());
    }
    if (!taken) return candidate;
  }
  throw Error("", "cannot find a free staging name beside " + quote_path(path));
}

// What a failure before publication adds to its message.
std::string unpublished(const char* what, const std::string& path, const fs::path& staged) {
  // A failed read-back can be a failed allocation. Try cleanup before
  // constructing the diagnostic, using the path prepared before writing.
  std::error_code ec;
  const bool removed = !staged.empty() && fs::remove(staged, ec);
  std::string out = std::string(what) + "; nothing was published at " + quote_path(path);
  if (!staged.empty()) {
    out += "; the incomplete " + quote_path(staged.u8string());
    out += removed ? " was removed" : " could not be removed";
  }
  return out;
}

// Runs `step`, work before publication. A failure keeps its rule and path
// and says that nothing was published; `staged`, when given, is removed.
template <class Step>
void before_publication(const std::string& path, const fs::path& staged, Step step) {
  try {
    step();
  } catch (const Error& e) {
    throw Error(e.rule(), unpublished(e.what(), path, staged), e.path());
  } catch (const std::exception& e) {
    throw Error("", unpublished(e.what(), path, staged));
  }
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
  if (!ok) throw Error("", "cannot write " + quote_path(staged) + " to disk: " + os_error(e));
}

// A move that replaces nothing: it fails when `path` exists.
void take_path(const std::string& staged, const std::string& path) {
  if (::MoveFileExW(wide(staged).c_str(), wide(path).c_str(), MOVEFILE_WRITE_THROUGH)) return;
  const DWORD e = ::GetLastError();
  if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) throw exists_error(path);
  throw Error("", "cannot move " + quote_path(staged) + " to " + quote_path(path) + ": " + os_error(e));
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
    throw Error("", "cannot write " + quote_path(staged) + " to disk: " + std::strerror(e));
  }
}

// A second name for the staged file, made in one step that fails when
// `path` exists.
void take_path(const std::string& staged, const std::string& path) {
  if (::link(staged.c_str(), path.c_str()) == 0) return;
  if (errno == EEXIST) throw exists_error(path);
  throw Error("", "cannot link " + quote_path(staged) + " as " + quote_path(path) + ": " + os_error() +
                      " (publishing needs a filesystem with hard links)");
}
#endif

template <class Content>
void publish(const Content& content, const std::string& path, char* note, std::size_t size) {
  clear_note(note, size);
  check(content);
  publish_checked(path, note, size,
                  [&](const std::string& staged) { write_fresh(content, staged); },
                  [&](const std::string& staged) { return same(read_back(content, staged), content); });
}

}  // namespace

bool same_study(const Study& a, const Study& b) { return same(a, b); }

void publish_checked(const std::string& path, char* note, std::size_t size,
                     const std::function<void(const std::string&)>& write,
                     const std::function<bool(const std::string&)>& matches) {
  clear_note(note, size);
  need(!path.empty(), "", "the path is empty", "");
  std::string staged;
  std::string folder;
  fs::path staged_file;
  before_publication(path, {}, [&] {
    std::error_code ec;
    if (fs::exists(fs::u8path(path), ec)) throw exists_error(path);
    staged = staging_name(path);
    staged_file = fs::u8path(staged);
    folder = folder_of(path);        // sized now, not once published
    write(staged);
  });
  before_publication(path, staged_file, [&] {
    need(matches(staged), "",
         "the staged " + quote_path(staged) + " did not read back as it was written", "");
    flush_staged(staged);
    take_path(staged, path);
  });
  // Published: a refusal now would misreport it, and a retry would find
  // the path taken. Nothing below throws or allocates.
  tidy_published(staged.c_str(), folder.c_str(), note, size);
}

#if defined(_WIN32)
void tidy_published(const char*, const char*, char* note, std::size_t size) noexcept {
  clear_note(note, size);
}
#else
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept {
  clear_note(note, size);
  const int removal = ::unlink(staged) == 0 ? 0 : errno;
  const int flush = sync_path(folder);
  if (removal == 0 && flush == 0) return;
  // Said first, so a notice is never read as a failure to create.
  append(note, size, "published; ");
  if (removal != 0) {
    append(note, size, "the staging name \"");
    append(note, size, staged);
    append(note, size, "\" could not be removed (");
    append(note, size, reason(removal));
    append(note, size, "); it is a second name of the published file");
  }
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

void publish_study(const Study& study, const std::string& path, char* note, std::size_t size) {
  publish(study, path, note, size);
}

void publish_contract(const Contract& c, const std::string& path, char* note, std::size_t size) {
  publish(c, path, note, size);
}

void publish_model(const Model& model, const std::string& path, char* note, std::size_t size) {
  publish(model, path, note, size);
}

}  // namespace exchange
}  // namespace gamut_core
