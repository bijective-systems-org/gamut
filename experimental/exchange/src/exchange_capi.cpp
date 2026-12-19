// The C interface of the gamut-draft/2 exchange slice (gamut/exchange.h):
// each function checks the caller's counts and buffers, catches every
// exception at the boundary and turns it into a gamut_error.
#include "gamut/exchange.h"

#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "revision.hpp"
#include "study.hpp"
#include "types.hpp"

using gamut_core::Error;
namespace ex = gamut_core::exchange;

struct gamut_exchange {
  ex::Study study;
};

namespace {

using gamut_core::internal::clear;
using gamut_core::internal::fail;
using gamut_core::internal::hdf5_mutex;
using gamut_core::internal::Lock;

// Longest input strings read, a path and any other; longer ones are
// refused before they are copied, shorter ones by the draft's own limits.
const std::size_t kMaxInputBytes = std::size_t(1) << 16;
const std::size_t kMaxPathBytes = std::size_t(1) << 15;

void need(bool ok, const std::string& message) {
  if (!ok) throw Error("", message);
}

// A caller's string, NULL as empty, read no further than `most` bytes: a
// longer one is refused before it is copied.
std::string text_in(const char* s, std::size_t most, const char* what) {
  if (s == nullptr) return std::string();
  std::size_t n = 0;
  while (n <= most && s[n] != '\0') ++n;
  if (n > most) {
    throw Error("X11", std::string(what) + " is longer than " + std::to_string(most) + " bytes");
  }
  return std::string(s, n);
}

// A caller's array of `n` elements, checked against `most` before it is
// read.
template <class T>
std::vector<T> array_in(const T* p, int64_t n, std::size_t most, const char* what) {
  need(n >= 0, std::string("a negative count of ") + what);
  if (static_cast<std::uint64_t>(n) > most) {
    throw Error("X11", std::to_string(n) + " " + what + " are more than this draft takes (" +
                           std::to_string(most) + ")");
  }
  if (n == 0) return std::vector<T>();
  need(p != nullptr, std::string("the pointer to the ") + what + " is NULL");
  return std::vector<T>(p, p + static_cast<std::size_t>(n));
}

void text_out(const std::string& v, char* out, std::size_t size, const char* what) {
  if (out == nullptr) return;
  need(size > v.size(), std::string(what) + " needs a buffer of " + std::to_string(v.size() + 1) +
                            " bytes and was given " + std::to_string(size));
  std::memcpy(out, v.data(), v.size());
  out[v.size()] = '\0';
}

template <class T>
void array_out(const std::vector<T>& v, T* out, int64_t capacity, const char* what) {
  if (out == nullptr) return;
  need(capacity >= 0 && static_cast<std::uint64_t>(capacity) >= v.size(),
       std::string(what) + " need room for " + std::to_string(v.size()) +
           " values and the buffer holds " + std::to_string(capacity));
  if (!v.empty()) std::memcpy(out, v.data(), v.size() * sizeof(T));
}

template <class T>
void put(T* out, T value) {
  if (out != nullptr) *out = value;
}

int64_t count_of(std::size_t n) { return static_cast<int64_t>(n); }

ex::Study& study_of(gamut_exchange* s) {
  need(s != nullptr, "the study is NULL");
  return s->study;
}

const ex::Study& study_of(const gamut_exchange* s) {
  need(s != nullptr, "the study is NULL");
  return s->study;
}

void room(std::size_t have, std::size_t most, const char* what) {
  if (have >= most) {
    throw Error("X11", std::string("the study already holds ") + std::to_string(have) + " " +
                           what + ", the most this draft takes");
  }
}

template <class T>
const T& at_index(const std::vector<T>& items, int64_t index, const char* what) {
  need(index >= 0 && static_cast<std::uint64_t>(index) < items.size(),
       std::string("there is no ") + what + " " + std::to_string(index) + "; the study has " +
           std::to_string(items.size()));
  return items[static_cast<std::size_t>(index)];
}

// The metadata string a key names.
template <class M>
auto text_slot(M& m, const std::string& key) -> decltype(&m.file_id) {
  if (key == "file_id") return &m.file_id;
  if (key == "note") return &m.note;
  if (key == "marking") return &m.marking;
  throw Error("", "\"" + key + "\" is not a metadata key; the keys are file_id, note and marking");
}

}  // namespace

extern "C" {

const char* gamut_exchange_format(void) { return ex::kDraftFormat; }

int gamut_exchange_new(gamut_exchange** out, gamut_error* err) {
  try {
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = new gamut_exchange();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_release(gamut_exchange* s) { delete s; }

int gamut_exchange_set_text(gamut_exchange* s, const char* key, const char* value,
                            gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    ex::Metadata next = study.metadata;
    auto* slot = text_slot(next, text_in(key, ex::kMaxNameBytes, "the key"));
    if (value == nullptr) {
      slot->reset();
    } else {
      *slot = text_in(value, kMaxInputBytes, "the value");
    }
    ex::check_metadata(next);
    study.metadata = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_revision(gamut_exchange* s, int64_t revision, int has_parent,
                                int64_t parent_revision, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    ex::Metadata next = study.metadata;
    next.revision = revision;
    next.parent_revision = has_parent != 0 ? std::optional<std::int64_t>(parent_revision)
                                           : std::nullopt;
    ex::check_metadata(next);
    study.metadata = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_set_rows(gamut_exchange* s, const int64_t* ids, int64_t n, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    need(study.quantities.empty(), "the rows are set before any quantity is added");
    std::vector<std::int64_t> rows = array_in(ids, n, ex::kMaxRows, "row IDs");
    ex::check_rows(rows);
    study.rows = std::move(rows);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_support(gamut_exchange* s, const char* name, const char* units,
                               const int64_t* site_ids, int64_t n_sites, const double* points,
                               int64_t n_point_values, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    room(study.supports.size(), ex::kMaxSupports, "supports");
    ex::Support sup;
    sup.name = text_in(name, kMaxInputBytes, "the name");
    sup.units = text_in(units, kMaxInputBytes, "the units");
    sup.site_ids = array_in(site_ids, n_sites, ex::kMaxSites, "site IDs");
    sup.points = array_in(points, n_point_values, 2 * ex::kMaxSites, "coordinates");
    ex::check_unused(study, sup.name, ex::support_path(sup.name));
    ex::check_support(sup);
    study.supports.push_back(std::move(sup));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_quantity(gamut_exchange* s, const char* name, const char* units,
                                const char* support, const double* values, int64_t n_values,
                                gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    room(study.quantities.size(), ex::kMaxQuantities, "quantities");
    ex::Quantity q;
    q.name = text_in(name, kMaxInputBytes, "the name");
    q.units = text_in(units, kMaxInputBytes, "the units");
    q.support = text_in(support, kMaxInputBytes, "the support");
    q.association = q.support.empty() ? ex::Association::Scalar : ex::Association::Node;
    q.values = array_in(values, n_values, ex::kMaxValues, "values");
    ex::check_unused(study, q.name, ex::quantity_path(q.name));
    ex::check_quantity(study, q);
    study.quantities.push_back(std::move(q));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_add_correspondence(gamut_exchange* s, const char* name,
                                      const char* from_support, const char* to_support,
                                      const int64_t* from_sites, const int64_t* to_sites,
                                      int64_t n_pairs, gamut_error* err) {
  try {
    clear(err);
    ex::Study& study = study_of(s);
    room(study.correspondences.size(), ex::kMaxCorrespondences, "correspondences");
    ex::Correspondence c;
    c.name = text_in(name, kMaxInputBytes, "the name");
    c.from = text_in(from_support, kMaxInputBytes, "the from support");
    c.to = text_in(to_support, kMaxInputBytes, "the to support");
    c.from_sites = array_in(from_sites, n_pairs, ex::kMaxSites, "from site IDs");
    c.to_sites = array_in(to_sites, n_pairs, ex::kMaxSites, "to site IDs");
    ex::check_unused(study, c.name, ex::correspondence_path(c.name));
    ex::check_correspondence(study, c);
    study.correspondences.push_back(std::move(c));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_create(const gamut_exchange* s, const char* path, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const ex::Study& study = study_of(s);
    ex::write_study(study, text_in(path, kMaxPathBytes, "the path"));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_open(const char* path, gamut_exchange** out, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    auto handle = std::make_unique<gamut_exchange>();
    handle->study = ex::read_study(text_in(path, kMaxPathBytes, "the path"));
    *out = handle.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_create_revision(const gamut_exchange* base, const gamut_exchange* batch,
                                   int64_t revision, const char* path, int64_t* appended,
                                   gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    const ex::Study& rows = study_of(batch);
    const ex::Study next = ex::compose_revision(study_of(base), rows, revision);
    // Once published, nothing here throws: what was left untidied goes
    // straight into the cleared message, and the count is set last.
    ex::publish_revision(next, target, err != nullptr ? err->message : nullptr,
                         err != nullptr ? sizeof err->message : 0);
    put(appended, count_of(rows.rows.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_count(const gamut_exchange* s, int what, int64_t* n, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    switch (what) {
      case GAMUT_EXCHANGE_SUPPORTS: put(n, count_of(study.supports.size())); break;
      case GAMUT_EXCHANGE_QUANTITIES: put(n, count_of(study.quantities.size())); break;
      case GAMUT_EXCHANGE_CORRESPONDENCES: put(n, count_of(study.correspondences.size())); break;
      default: throw Error("", "collection " + std::to_string(what) + " is unknown");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_find(const gamut_exchange* s, int what, const char* name, int64_t* index,
                        gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const std::string wanted = text_in(name, kMaxInputBytes, "the name");
    const auto search = [&](const auto& items, const char* kind) {
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].name == wanted) {
          put(index, count_of(i));
          return;
        }
      }
      throw Error("", std::string("the study has no ") + kind + " \"" + wanted + "\"");
    };
    switch (what) {
      case GAMUT_EXCHANGE_SUPPORTS: search(study.supports, "support"); break;
      case GAMUT_EXCHANGE_QUANTITIES: search(study.quantities, "quantity"); break;
      case GAMUT_EXCHANGE_CORRESPONDENCES:
        search(study.correspondences, "correspondence");
        break;
      default: throw Error("", "collection " + std::to_string(what) + " is unknown");
    }
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_get_text(const gamut_exchange* s, const char* key, char* value, size_t size,
                            size_t* length, int* present, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    const auto* slot = text_slot(study.metadata, text_in(key, ex::kMaxNameBytes, "the key"));
    const std::string v = slot->has_value() ? **slot : std::string();
    put(present, slot->has_value() ? 1 : 0);
    put(length, v.size());
    if (slot->has_value()) text_out(v, value, size, "the value");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_get_revision(const gamut_exchange* s, int* has_revision, int64_t* revision,
                                int* has_parent, int64_t* parent_revision, gamut_error* err) {
  try {
    clear(err);
    const ex::Metadata& m = study_of(s).metadata;
    put(has_revision, m.revision ? 1 : 0);
    put(revision, m.revision.value_or(0));
    put(has_parent, m.parent_revision ? 1 : 0);
    put(parent_revision, m.parent_revision.value_or(0));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_rows(const gamut_exchange* s, int64_t* ids, int64_t capacity, int64_t* n,
                        gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    put(n, count_of(study.rows.size()));
    array_out(study.rows, ids, capacity, "the row IDs");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                           char* units, size_t units_size, int64_t* n_sites, gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    text_out(sup.name, name, name_size, "the name");
    text_out(sup.units, units, units_size, "the units");
    put(n_sites, count_of(sup.site_ids.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_support_sites(const gamut_exchange* s, int64_t index, int64_t* site_ids,
                                 int64_t ids_capacity, double* points, int64_t points_capacity,
                                 gamut_error* err) {
  try {
    clear(err);
    const ex::Support& sup = at_index(study_of(s).supports, index, "support");
    array_out(sup.site_ids, site_ids, ids_capacity, "the site IDs");
    array_out(sup.points, points, points_capacity, "the coordinates");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity(const gamut_exchange* s, int64_t index, char* name, size_t name_size,
                            char* units, size_t units_size, char* support, size_t support_size,
                            int64_t* n_values, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = at_index(study_of(s).quantities, index, "quantity");
    text_out(q.name, name, name_size, "the name");
    text_out(q.units, units, units_size, "the units");
    text_out(q.support, support, support_size, "the support");
    put(n_values, count_of(q.values.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_quantity_values(const gamut_exchange* s, int64_t index, double* values,
                                   int64_t capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Quantity& q = at_index(study_of(s).quantities, index, "quantity");
    array_out(q.values, values, capacity, "the values");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_correspondence(const gamut_exchange* s, int64_t index, char* name,
                                  size_t name_size, char* from_support, size_t from_size,
                                  char* to_support, size_t to_size, int64_t* n_pairs,
                                  gamut_error* err) {
  try {
    clear(err);
    const ex::Correspondence& c =
        at_index(study_of(s).correspondences, index, "correspondence");
    text_out(c.name, name, name_size, "the name");
    text_out(c.from, from_support, from_size, "the from support");
    text_out(c.to, to_support, to_size, "the to support");
    put(n_pairs, count_of(c.from_sites.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_correspondence_pairs(const gamut_exchange* s, int64_t index,
                                        int64_t* from_sites, int64_t* to_sites, int64_t capacity,
                                        gamut_error* err) {
  try {
    clear(err);
    const ex::Correspondence& c =
        at_index(study_of(s).correspondences, index, "correspondence");
    array_out(c.from_sites, from_sites, capacity, "the from site IDs");
    array_out(c.to_sites, to_sites, capacity, "the to site IDs");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // extern "C"
