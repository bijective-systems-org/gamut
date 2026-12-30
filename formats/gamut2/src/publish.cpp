// Publishing a new gamut/2 file (SPEC.md section 6.3): staged under a
// fresh name, read back and compared, flushed, then given its path in one
// step that never replaces a file. One algorithm for studies and models.
#include "publish.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "contract.hpp"
#include "frames.hpp"
#include "gamut/gamut.h"
#include "h5.hpp"
#include "held.hpp"
#include "spool.hpp"
#include "types.hpp"

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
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
         m.source == n.source && m.computed_from == n.computed_from &&
         m.derived_from == n.derived_from && m.trained_on == n.trained_on &&
         same_keyed_notes(m.keyed_notes, n.keyed_notes);
}

// The version ids of a file and of the versions it grew from.
bool same_versions(const Study& a, const Study& b) {
  const Metadata &m = a.metadata, &n = b.metadata;
  return m.version_id == n.version_id && m.created == n.created && m.ancestors == n.ancestors &&
         m.ancestor_rows == n.ancestor_rows && m.added == n.added &&
         m.writer == n.writer;
}
bool same_versions(const Contract& a, const Contract& b) {
  return same_versions(a.layout, b.layout);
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
         same_cells(a.cells, b.cells) && a.group == b.group && a.shown == b.shown &&
         a.position_vector == b.position_vector && a.reference == b.reference &&
         a.reasons == b.reasons &&
         a.frame == b.frame && a.directions == b.directions;
}

bool same_axis(const Axis& a, const Axis& b) {
  return a.kind == b.kind && a.units == b.units && same_bits(a.coordinates, b.coordinates) &&
         a.labels == b.labels && a.size() == b.size() && a.shown == b.shown;
}

bool same_values(const Quantity& a, const Quantity& b) {
  return a.units == b.units && a.association == b.association && a.support == b.support &&
         a.axes == b.axes && same_declaration(a, b) && a.relation == b.relation &&
         a.component == b.component && a.round_bits == b.round_bits && a.shown == b.shown &&
         a.reference_values == b.reference_values && a.reasons == b.reasons &&
         same_bits(a.values, b.values);
}

bool same_pairs(const Correspondence& a, const Correspondence& b) {
  return a.from == b.from && a.to == b.to && a.shown == b.shown && a.from_sites == b.from_sites &&
         a.to_sites == b.to_sites;
}

// The same role, dictionary in the same order, stored width and codes.
bool same_label(const RowLabel& a, const RowLabel& b) {
  return a.role == b.role && a.categories == b.categories && a.dtype == b.dtype &&
         a.codes == b.codes && a.shown == b.shown;
}

// The same association, support, stored width, dictionary in the same order
// (or none on both) and code at each site or cell position.
bool same_mesh_label(const MeshLabel& a, const MeshLabel& b) {
  return a.association == b.association && a.support == b.support && a.dtype == b.dtype &&
         a.categories == b.categories && a.codes == b.codes && a.shown == b.shown;
}

bool same_frame(const Frame& a, const Frame& b) {
  return a.parent == b.parent && a.origin == b.origin && a.axes == b.axes &&
         a.cylindrical_axis == b.cylindrical_axis && a.shown == b.shown;
}

// The typed parts of publication, one overload per content.
// A marked file is read in parts, so that a study larger than memory can be
// compared.
Study read_back(const Study& expected, const std::string& path) {
  ReadOptions options;
  options.as_read = expected.version != Version::V3_0;
  return read_study(path, options);
}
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
         same_members(a.frames, b.frames, same_frame) &&
         a.generalisation_group == b.generalisation_group;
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

// Whether anything has the name `path`, a link that leads nowhere included.
bool occupied(const std::string& path) {
  std::error_code ec;
  const fs::file_type type = fs::symlink_status(fs::u8path(path), ec).type();
  return type != fs::file_type::not_found && type != fs::file_type::none;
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

std::string new_staging_name_of(const std::string& path) {
  if (occupied(path)) throw exists_error(path);
  internal::check_new_name(path);
  return staging_name(path);
}

// Runs `step`, work before publication. A failure keeps its rule and path
// and says that nothing was published; `staged`, when given, is removed.
template <class Step>
void before_publication(const std::string& path, const fs::path& staged, Step step) {
  try {
    step();
  } catch (const Error& e) {
    throw Error(e.rule(), unpublished(e.what(), path, staged), e.path());
  } catch (const std::bad_alloc&) {
    throw Error("", unpublished("out of memory", path, staged));
  } catch (const std::exception& e) {
    throw Error("", unpublished(e.what(), path, staged));
  }
}

#if defined(_WIN32)
std::wstring wide(const std::string& path) { return fs::u8path(path).wstring(); }

void flush_staged(const std::string& staged) {
  const DWORD e = internal::flush_error(wide(staged));
  if (e != 0) {
    throw Error("", "cannot write " + quote_path(staged) + " to disk: " + internal::windows_reason(e));
  }
}

// A move that replaces nothing: it fails when `path` exists.
bool take_path(const std::string& staged, const std::string& path) {
  const std::wstring from = wide(staged), to = wide(path);
  const DWORD e = internal::error_after_waiting(
      [&] { return ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0; });
  if (e == 0) return false;
  if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) throw exists_error(path);
  throw Error("", "cannot move " + quote_path(staged) + " to " + quote_path(path) + ": " +
                      internal::windows_reason(e));
}
#else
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
// `path` exists. Some filesystems, exFAT among them, have no second names.
// There the name is taken first with an empty file, which fails too when
// `path` exists, and the staged file then moves onto that. Whether the
// staging name is still there.
bool take_path(const std::string& staged, const std::string& path) {
  if (::link(staged.c_str(), path.c_str()) == 0) return true;
  if (errno == EEXIST) throw exists_error(path);
  const int link_failed = errno;
  if (link_failed == ENOTSUP || link_failed == EOPNOTSUPP || link_failed == EPERM ||
      link_failed == ENOSYS) {
    const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0666);
    if (fd < 0 && errno == EEXIST) throw exists_error(path);
    if (fd >= 0) {
      // Another program could have replaced the empty file meanwhile. What is
      // there is then left as it is.
      struct stat mine, there;
      const bool known = ::fstat(fd, &mine) == 0;
      ::close(fd);
      const auto still_mine = [&] {
        return known && ::lstat(path.c_str(), &there) == 0 && there.st_dev == mine.st_dev &&
               there.st_ino == mine.st_ino && there.st_size == 0;
      };
      if (!still_mine()) throw exists_error(path);
      if (::rename(staged.c_str(), path.c_str()) == 0) return false;
      const int e = errno;
      if (still_mine()) ::unlink(path.c_str());
      throw Error("", "cannot move " + quote_path(staged) + " to " + quote_path(path) + ": " +
                          std::strerror(e));
    }
  }
  throw Error("", "cannot link " + quote_path(staged) + " as " + quote_path(path) + ": " +
                      std::strerror(link_failed));
}
#endif

template <class Content>
void publish(Content content, const std::string& path, char* note, std::size_t size,
             const WriteOptions& options) {
  clear_note(note, size);
  const Content ready = prepared(std::move(content), options.version);
  publish_checked(path, note, size,
                  [&](const std::string& staged) { write_fresh(ready, staged, options); },
                  [&](const std::string& staged) {
                    const Content back = read_back(ready, staged);
                    return same(back, ready) && same_versions(back, ready);
                  });
}

}  // namespace

bool same_study(const Study& a, const Study& b) { return same(a, b); }

std::string new_staging_name(const std::string& path) { return new_staging_name_of(path); }
std::string further_staging_name(const std::string& path) { return staging_name(path); }

bool same_path(const std::string& a, const std::string& b) {
  if (a == b) return true;
  const auto place = [](const std::string& path, std::error_code& ec) {
    const fs::path given = fs::absolute(fs::u8path(path), ec);
    const fs::path folder = ec ? given : fs::canonical(given.parent_path(), ec);
    return folder / given.filename();
  };
  std::error_code ec, ed;
  const fs::path x = place(a, ec), y = place(b, ed);
  return !ec && !ed && x == y;
}

void publish_spooled(const Study& study, Spool& spool, char* note, std::size_t size) {
  const Study ready = prepared(study, kLatest);
  try {
    publish_checked(
        spool.path(), note, size,
        [&](const std::string&) {
          try {
            finish_spooled(ready, spool.file());
          } catch (...) {
            spool.finish();   // the values are still there to be read
            throw;
          }
          spool.finish();
        },
        [&](const std::string& staged) {
          const Study back = read_back(ready, staged);
          return same(back, ready) && same_versions(back, ready);
        },
        spool.staged());
  } catch (...) {
    if (spool.finished()) spool.unpublished();
    throw;
  }
  spool.published();
}

namespace {

void stamp(Study& study, Version version) {
  study.version = version;
  Metadata& m = study.metadata;
  if (version == Version::V3_0) {
    m.version_id.reset();
    m.ancestors.clear();
    m.ancestor_rows.clear();
    m.added.clear();
    m.computed_from.reset();
    if (study.attribution) {
      study.attribution->model_version_id.reset();
      study.attribution->query_version_id.reset();
    }
    m.created.reset();
    m.writer.reset();
    m.trained_on.clear();
    m.derived_from.clear();
    if (study.attribution) {   // which has no words of its own there
      m.note.reset();
      m.keyed_notes.clear();
      m.title = m.source = m.license = m.references = std::nullopt;
    }
    return;
  }
  // What was read and is written again unchanged is still that version.
  if (!m.version_id) {
    m.version_id = new_version_id();
    m.created = utc_now();
  }
  m.writer = std::string("Gamut ") + gamut_version();
}

// A study is saved with an identity, so that it can be extended and asked
// about later. Results for another study's rows have none of their own.
// Nor does a file for 3.0 get one, which takes no batch or layout that has.
void identify_study(Metadata& m, Version version) {
  // One that has a version is a file already. Another writer's can have no
  // identity beside it, and a copy is the same version.
  if (m.computed_from || m.version_id || version == Version::V3_0) return;
  if (!m.file_id) m.file_id = new_version_id();
  if (!m.revision) m.revision = 1;
}

}  // namespace

namespace {

// What the producer added first comes first. Only a study that was built here
// has an order that nobody stated yet.
// A file for 3.0 has no places, long names and descriptions, and says of no
// quantity that it is a result and of no category whether it was set or found.
// It has no frames either, nor reference values.
void state_places(Study& study, Version version) {
  const bool none = version == Version::V3_0;
  if (!study.ordered && !none) return;
  const auto number = [&](auto& items) {
    for (std::size_t i = 0; i < items.size(); ++i) {
      items[i].shown.place.reset();
      if (none) items[i].shown = Shown();
      else items[i].shown.place = static_cast<std::int64_t>(i);
    }
  };
  if (none) {
    leave_out_frames(study);
    for (Quantity& q : study.quantities) q.result = false;
    for (RowLabel& l : study.labels) {
      if (names_category(l.role)) l.role = kCategoricalRole;
    }
  }
  number(study.supports);
  number(study.axes);
  number(study.quantities);
  number(study.correspondences);
  number(study.labels);
  number(study.mesh_labels);
  number(study.frames);
}

}  // namespace

std::string left_out(const Study& study, Version version, bool model) {
  if (version != Version::V3_0) return "";
  std::vector<std::string> what;
  const Metadata& m = study.metadata;
  if (m.version_id) what.push_back("its version id");
  if (!m.ancestors.empty() || !m.added.empty()) what.push_back("the version ids of the files it grew from");
  if (study.attribution && (study.attribution->model_version_id || study.attribution->query_version_id)) {
    what.push_back("the version ids of the model and the query");
  }
  if (m.computed_from) what.push_back("the version id of the study its results were computed from");
  if (!m.derived_from.empty()) what.push_back("the version ids of the files it was made from");
  if (!m.trained_on.empty()) what.push_back("the version ids of the studies it was trained on");
  if (m.created || m.writer) what.push_back("when and with what it was written");
  if (study.attribution && (m.has_description() || m.note || !m.keyed_notes.empty())) {
    what.push_back("the prediction's title, source, license, references and notes");
  }
  bool by_name = true;
  const auto look = [&](const auto& items) {
    by_name = by_name && std::is_sorted(items.begin(), items.end(),
                                        [](const auto& a, const auto& b) { return a.name < b.name; });
  };
  look(study.supports);
  look(study.axes);
  look(study.quantities);
  look(study.correspondences);
  look(study.labels);
  look(study.mesh_labels);
  if (!by_name) what.push_back("the order of its objects");
  const auto list = [&](const auto& items, const auto& lost, const std::string& of) {
    std::string names;
    for (const auto& x : items) {
      if (lost(x)) names += (names.empty() ? "\"" : ", \"") + x.name + "\"";
    }
    if (!names.empty()) what.push_back(of + names);
  };
  if (!model && !study.attribution) {
    list(study.quantities, [](const Quantity& q) { return q.result; }, "which quantities are results: ");
  }
  list(study.labels, [](const RowLabel& l) {
    return names_category(l.role) && l.role != kCategoricalRole;
  }, "which categories were set or found: ");
  std::string described;
  const auto shown = [&](const auto& items) {
    for (const auto& x : items) {
      if (x.shown.name.empty() && x.shown.description.empty()) continue;
      described += (described.empty() ? "\"" : ", \"") + x.name + "\"";
    }
  };
  shown(study.supports);
  shown(study.axes);
  shown(study.quantities);
  shown(study.correspondences);
  shown(study.labels);
  shown(study.mesh_labels);
  if (!described.empty()) what.push_back("the long names and descriptions of " + described);
  for (std::string& phrase : frames_left_out(study)) what.push_back(std::move(phrase));
  std::string out;
  for (const std::string& w : what) out += (out.empty() ? "" : "; ") + w;
  return out.empty() ? out : "a file for Gamut 3.0 cannot say these, so they are left out: " + out;
}

void assign_new_version(Metadata& m) {
  identify_study(m, kLatest);
  m.version_id = new_version_id();
  m.created = utc_now();
}

Study prepared(Study study, Version version) {
  need(study.metadata.trained_on.empty(), "X2",
       "trained_on_version_ids belongs to a model, and this is a study", "trained_on_version_ids");
  identify_study(study.metadata, version);
  state_places(study, version);
  stamp(study, version);
  validate(study);
  return study;
}

Contract prepared(Contract c, Version version) {
  need(c.layout.metadata.derived_from.empty(), "X2",
       "derived_from_version_ids belongs to a study, and this is a model, which names the studies "
       "it was trained on (trained_on_version_ids)",
       "derived_from_version_ids");
  // What a file for 3.0 leaves out is checked too.
  if (version == Version::V3_0) validate_contract(c);
  state_places(c.layout, version);
  stamp(c.layout, version);
  validate_contract(c);
  return c;
}

void publish_checked(const std::string& path, char* note, std::size_t size,
                     const std::function<void(const std::string&)>& write,
                     const std::function<bool(const std::string&)>& matches,
                     const std::string& begun) {
  clear_note(note, size);
  need(!path.empty(), "", "the path is empty", "");
  std::string staged;
  std::string folder;
  bool linked = true;
  fs::path staged_file;
  before_publication(path, {}, [&] {
    if (occupied(path)) throw exists_error(path);
    internal::check_new_name(path);
    staged = begun.empty() ? staging_name(path) : begun;
    folder = folder_of(path);        // sized now, not once published
    if (begun.empty()) {
      staged_file = fs::u8path(staged);
      write(staged);
    }
  });
  // A file begun earlier belongs to its study, which keeps it when this fails.
  if (!begun.empty()) before_publication(path, {}, [&] { write(staged); });
  before_publication(path, staged_file, [&] {
    const auto read_back = [&] {
      const ReadingBack comparing;
      return matches(staged);
    };
    need(read_back(), "",
         "the staged " + quote_path(staged) + " did not read back as it was written", "");
    flush_staged(staged);
    linked = take_path(staged, path);
  });
  // Published: a refusal now would misreport it, and a retry would find
  // the path taken. Nothing below throws or allocates.
  tidy_published(linked ? staged.c_str() : nullptr, folder.c_str(), note, size);
}

#if defined(_WIN32)
void tidy_published(const char*, const char*, char* note, std::size_t size) noexcept {
  clear_note(note, size);
}
#else
void tidy_published(const char* staged, const char* folder, char* note,
                    std::size_t size) noexcept {
  clear_note(note, size);
  const int removal = staged == nullptr || ::unlink(staged) == 0 ? 0 : errno;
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

void publish_study(const Study& study, const std::string& path, char* note, std::size_t size,
                   const WriteOptions& options) {
  publish(study, path, note, size, options);
}

void publish_contract(Contract c, const std::string& path, char* note, std::size_t size,
                      const WriteOptions& options) {
  publish(std::move(c), path, note, size, options);
}

void publish_contract(Contract c, const std::string& path, char* note, std::size_t size) {
  publish(std::move(c), path, note, size, WriteOptions());
}

}  // namespace exchange
}  // namespace gamut_core
