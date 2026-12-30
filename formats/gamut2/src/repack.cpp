#include "repack.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "contract.hpp"
#include "identify.hpp"
#include "publish.hpp"
#include "stored.hpp"

namespace gamut_core {
namespace exchange {

namespace {

// Whether a refusal under `rule` can come from how another program stored the
// file. Damage (V3), a file of a later version (V1), one over the memory
// budget (V2) and one of another format (X1) stay refused.
bool of_storage(const std::string& rule) {
  return rule != "V1" && rule != "V2" && rule != "V3" && rule != "X1" && !rule.empty();
}

bool is_model(const std::string& path, const ReadOptions& options) {
  switch (identify(path, options)) {
    case ReaderKind::Contract: return true;
    case ReaderKind::Study: return false;
    default: break;
  }
  throw Error("X1", "the file is gamut/1; repack writes gamut/2 files again");
}

}  // namespace

void repack(const std::string& from, const std::string& to, const std::set<std::string>& complete,
            const ReadOptions& read, const WriteOptions& write, char* note, std::size_t size,
            std::vector<std::string>& told) {
  if (!complete.empty()) {
    Foreign unknown;
    ReadOptions any;
    any.foreign = &unknown;
    identify(from, any);   // a file of another format, or none, is refused as such
    const internal::File f = internal::File::open_read(from);
    for (const std::string& name : complete) {
      if (f.is_dataset("/" + name)) continue;
      throw Error("", "\"" + name + "\" is named as complete, and the file has no such array");
    }
  }
  Foreign foreign;
  foreign.complete = complete;
  ReadOptions options = read;
  options.as_read = true;   // the study is checked whole, in bounded memory
  std::optional<Study> study;
  std::optional<Contract> model;
  const auto open = [&] {
    if (is_model(from, options)) {
      model = read_contract(from, options);
    } else {
      study = read_study(from, options);
      validate(*study);
    }
  };
  std::string gone;
  const auto leaves_out = [&] {
    return left_out(model ? model->layout : *study, write.version, model.has_value());
  };
  try {
    open();
    gone = leaves_out();
  } catch (const Error& e) {
    if (!of_storage(e.rule())) throw;
    options.foreign = &foreign;
    open();
    gone = leaves_out();   // before its ids are taken away
    // Another program may have changed what it saved. The file is a new
    // version, and a study names the one that it was.
    Metadata& m = model ? model->layout.metadata : study->metadata;
    if (m.version_id && write.version != Version::V3_0) {
      std::string text = "another program has saved this file since it had the version id " +
                         *m.version_id + ", so it has a new one";
      if (study && !study->attribution && !m.computed_from) {
        std::vector<std::string>& of = m.derived_from;
        of.erase(std::remove(of.begin(), of.end(), *m.version_id), of.end());
        of.insert(of.begin(), *m.version_id);
        if (of.size() > kMaxAncestors) of.resize(kMaxAncestors);
        text += " and names the earlier in derived_from_version_ids";
      }
      if (!m.ancestors.empty() || !m.added.empty()) text += ". It does not name the versions before that";
      if (study && !study->attribution && !m.computed_from) {
        text += ". Results computed from an earlier version fit only where you state that they belong";
      }
      told.push_back(std::move(text));
    }
    m.version_id.reset();
    m.ancestors.clear();
    m.ancestor_rows.clear();
    m.added.clear();
  }
  if (!gone.empty()) told.push_back(std::move(gone));
  if (model) {
    publish_contract(std::move(*model), to, note, size, write);
  } else {
    publish_study(*study, to, note, size, write);
  }
}

}  // namespace exchange
}  // namespace gamut_core
