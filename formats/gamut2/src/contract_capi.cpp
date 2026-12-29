// The contract view borrows all its storage from one handle. The same
// description builds a new file, so a caller can copy an unfamiliar
// operation without understanding its numbers. A request prepared from a
// handle borrows the handle's layout, identity and bindings for the call
// and owns everything its own view points to.
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "contract.hpp"
#include "exchange_capi.hpp"
#include "notice.hpp"
#include "publish.hpp"
#include "request.hpp"

namespace ex = gamut_core::exchange;

struct gamut_exchange_contract {
  struct Ports : ex::capi::BindingNames {
    gamut_tree numbers;
  };

  gamut_exchange layout;
  std::string id;
  std::map<std::string, ex::Operation> operations;
  std::vector<Ports> ports;
  std::vector<gamut_exchange_operation> views;
  gamut_exchange_contract_spec spec{};

  // Construct in place. No string or vector changes once its address is
  // handed out. Only the model has an identity; a study made from its
  // layout must never be published under that identity.
  explicit gamut_exchange_contract(ex::Contract c)
      : operations(std::move(c.operations)), ports(operations.size()) {
    layout.study = std::move(c.layout);
    layout.opened = true;
    layout.of_contract = &spec;
    auto& m = layout.study.metadata;
    id = std::move(*m.file_id);
    for (auto& entry : operations) {
      auto& op = entry.second;
      auto& p = ports[views.size()];
      p.numbers.root = std::move(op.numbers);
      views.push_back(ex::capi::binding_view(entry.first, op, p));
      views.back().repr = op.repr ? op.repr->c_str() : nullptr;
      views.back().numbers = &p.numbers;
    }
    spec = {&layout, id.c_str(), *m.revision, m.parent_revision ? 1 : 0,
            m.parent_revision.value_or(0), views.data(), static_cast<int64_t>(views.size())};
    m.file_id.reset();
    m.revision.reset();
    m.parent_revision.reset();
  }

  gamut_exchange_contract(const gamut_exchange_contract&) = delete;
  gamut_exchange_contract& operator=(const gamut_exchange_contract&) = delete;
};

// A prepared request and its view. The selected study is reached through
// `inputs`, which borrows it read-only; each answer description points
// into the request.
struct gamut_exchange_request {
  explicit gamut_exchange_request(ex::Request r) : request(std::move(r)) {
    inputs.borrowed = &request.inputs();
    inputs.opened = true;
    const auto& results = request.results();
    dims.resize(results.size());
    for (std::size_t k = 0; k < results.size(); ++k) {
      const ex::Quantity& q = results[k];
      const ex::QuantityShape& shape = request.shape(k);
      for (const ex::Dimension& d : shape.dims) {
        dims[k].push_back({ex::capi::role_of(d.role), d.name.c_str(),
                           static_cast<int64_t>(d.extent)});
      }
      const std::vector<int64_t>& ids = request.entities(k);
      answers.push_back({q.name.c_str(), q.units.c_str(), dims[k].data(),
                         static_cast<int64_t>(dims[k].size()), ids.empty() ? nullptr : ids.data(),
                         static_cast<int64_t>(ids.size()), static_cast<int>(q.values.dtype()),
                         static_cast<int64_t>(shape.size.values()), nullptr});
    }
    const ex::Request::Identity& id = request.identity();
    const std::vector<int64_t>& rows = request.inputs().rows;
    view = {&inputs,
            rows.data(),
            static_cast<int64_t>(rows.size()),
            answers.data(),
            static_cast<int64_t>(answers.size()),
            id.model_id.c_str(),
            id.model_revision,
            id.query_id.c_str(),
            id.query_revision,
            id.result_id.c_str(),
            id.result_revision};
  }

  gamut_exchange_request(const gamut_exchange_request&) = delete;
  gamut_exchange_request& operator=(const gamut_exchange_request&) = delete;

  const ex::Request request;
  gamut_exchange inputs;
  std::vector<std::vector<gamut_exchange_dimension>> dims;
  ex::Metadata words;   // what the application says of the prediction
  std::vector<gamut_exchange_answer> answers;
  gamut_exchange_request_info view{};
};

namespace {

using gamut_core::DType;
using gamut_core::Error;
using gamut_core::internal::clear;
using gamut_core::internal::fail;
using gamut_core::internal::hdf5_mutex;
using gamut_core::internal::Lock;
using namespace gamut_core::exchange::capi;

ex::Contract contract_in(const gamut_exchange_contract_spec& spec) {
  const auto& layout = study_of(spec.layout);
  need(spec.has_parent == 0 || spec.has_parent == 1, "has_parent must be 0 or 1");
  const auto count = count_in(spec.n_operations, limit(layout, ex::kMaxOperations), "operations");
  need(count == 0 || spec.operations != nullptr, "operations is NULL");

  ex::Contract c;
  c.layout = layout;
  auto& meta = c.layout.metadata;
  // A layout read from a file is not that file: the model has its own identity.
  meta.file_id.reset();
  meta.parent_revision.reset();
  // Only the contract published again as it is stays that version, with what
  // it says of its past.
  if (spec.layout->of_contract != &spec) {
    meta.version_id.reset();
    meta.created.reset();
    meta.ancestors.clear();
    meta.ancestor_rows.clear();
    meta.added.clear();
    if (spec.layout->opened) {
      meta.trained_on.clear();
      meta.derived_from.clear();
    }
  }
  meta.computed_from.reset();
  if (spec.file_id) meta.file_id = text_in(spec.file_id, kMaxInputBytes, "file_id");
  meta.revision = spec.revision;
  if (spec.has_parent) meta.parent_revision = spec.parent_revision;
  for (std::size_t k = 0; k < count; ++k) {
    const auto& item = spec.operations[k];
    const auto n = count_in(item.n_inputs, ex::kMaxPorts, "inputs");
    const auto r = count_in(item.n_outputs, ex::kMaxPorts, "outputs");
    need(n == 0 || item.inputs != nullptr, "inputs is NULL");
    need(r == 0 || (item.results && item.outputs), "results or outputs is NULL");
    const auto name = text_in(item.name, kMaxInputBytes, "operation name");
    const auto added = c.operations.try_emplace(name);
    if (!added.second) throw Error("M6", "duplicate operation " + name, "operation/" + name);
    auto& op = added.first->second;
    op.type = text_in(item.type, kMaxInputBytes, "operation type");
    if (item.repr) op.repr = text_in(item.repr, kMaxInputBytes, "operation description");
    for (std::size_t i = 0; i < n; ++i) {
      op.inputs.push_back(text_in(item.inputs[i], kMaxInputBytes, "input"));
    }
    for (std::size_t i = 0; i < r; ++i) {
      const auto result = text_in(item.results[i], kMaxInputBytes, "result");
      const auto key = text_in(item.outputs[i], kMaxInputBytes, "output key");
      if (!op.outputs.emplace(result, key).second) {
        throw Error("M6", "duplicate result " + result, "operation/" + name + "/outputs");
      }
    }
    if (item.numbers) op.numbers = item.numbers->root;
  }
  return c;
}

// The handle's layout, identity and bindings, as read and validated.
ex::ContractView contract_of(const gamut_exchange_contract* c) {
  need(c != nullptr, "the model contract is NULL");
  return {c->layout.study, c->id, c->spec.revision, c->operations};
}

const ex::Request& request_of(const gamut_exchange_request* r) {
  need(r != nullptr, "the request is NULL");
  return r->request;
}

// The caller's answers, borrowed: each count is checked against its limit
// before the array it describes is read, and no value is read here.
std::vector<ex::Answer> answers_in(const gamut_exchange_answer* answers, int64_t n,
                                   const ex::Study& inputs) {
  const std::size_t count = count_in(n, limit(inputs, ex::kMaxQuantities), "answers");
  need(count == 0 || answers != nullptr, "the pointer to the answers is NULL");
  std::vector<ex::Answer> out(count);
  for (std::size_t k = 0; k < count; ++k) {
    const gamut_exchange_answer& a = answers[k];
    ex::Answer& x = out[k];
    need(a.result != nullptr, "answer " + std::to_string(k) + " names no result");
    x.result = text_in(a.result, kMaxInputBytes, "the result");
    x.units = text_in(a.units, kMaxInputBytes, "the units");
    const std::size_t rank = count_in(a.rank, 2 + ex::kMaxQuantityAxes, "dimensions");
    need(rank == 0 || a.dimensions != nullptr, "the pointer to the dimensions is NULL");
    for (std::size_t d = 0; d < rank; ++d) {
      const gamut_exchange_dimension& dim = a.dimensions[d];
      x.dims.push_back({role_in(dim.role), text_in(dim.name, kMaxInputBytes, "the dimension"),
                        count_in(dim.extent, limit(inputs, ex::kMaxValues), "positions of a dimension")});
    }
    x.entities = {a.entities, count_in(a.n_entities, limit(inputs, ex::kMaxSites), "site or cell IDs")};
    const std::size_t nv = count_in(a.n_values, limit(inputs, ex::kMaxValues), "values");
    switch (quantity_dtype_in(a.dtype)) {
      case DType::Float32:
        x.values = ex::Borrowed<float>{static_cast<const float*>(a.values), nv};
        break;
      case DType::Int64:
        x.values = ex::Borrowed<std::int64_t>{static_cast<const std::int64_t*>(a.values), nv};
        break;
      default:
        x.values = ex::Borrowed<double>{static_cast<const double*>(a.values), nv};
        break;
    }
  }
  return out;
}

std::unique_ptr<const AttributionView> attribution_view_of(const ex::Attribution& a) {
  auto v = std::make_unique<AttributionView>();
  v->names.resize(a.operations.size());
  for (const auto& entry : a.operations) {
    BindingNames& names = v->names[v->operations.size()];
    v->operations.push_back(binding_view(entry.first, entry.second, names));
  }
  v->view = {a.model_id.c_str(), a.model_revision,       a.query_id.c_str(),
             a.query_revision,   v->operations.data(), count_of(v->operations.size())};
  return v;
}

}  // namespace

extern "C" {

int gamut_exchange_create_contract(const gamut_exchange_contract_spec* spec, const char* path,
                                   gamut_error* err) {
  return gamut_exchange_create_contract_with(spec, path, nullptr, err);
}

int gamut_exchange_create_contract_with(const gamut_exchange_contract_spec* spec, const char* path,
                                        const gamut_exchange_options* options, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(spec != nullptr, "the contract description is NULL");
    const auto target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    const ex::Contract made = contract_in(*spec);
    const ex::WriteOptions how = write_options(options);
    ex::publish_contract(made, target, message_of(err), message_size(err), how);
    tell_left_out(target, made.layout, how.version, true);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_open_contract(const char* path, gamut_exchange_contract** out, gamut_error* err) {
  return gamut_exchange_open_contract_with(path, nullptr, out, err);
}

int gamut_exchange_open_contract_with(const char* path, const gamut_exchange_options* options,
                                      gamut_exchange_contract** out, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    const std::string from = text_in(path, kMaxPathBytes, "the path");
    auto model = ex::read_contract(from, read_options(options));
    const ex::Metadata& m = model.layout.metadata;
    gamut_core::internal::marking_opened(m.marking.value_or(""), m.file_id.value_or(""), from);
    if (auto issue = ex::repeated_statistic(model.layout)) gamut_core::internal::tell(from, issue->what());
    *out = new gamut_exchange_contract(std::move(model));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_contract_view(const gamut_exchange_contract* c,
                                 const gamut_exchange_contract_spec** out, gamut_error* err) {
  try {
    clear(err);
    need(c && out, "the model handle or view output is NULL");
    *out = &c->spec;
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_contract_release(gamut_exchange_contract* c) { delete c; }

int gamut_exchange_prepare_request(const gamut_exchange_contract* c, const gamut_exchange* query,
                                   const int64_t* rows, int64_t n_rows, const char* result_id,
                                   int64_t result_revision, gamut_exchange_request** out,
                                   gamut_error* err) {
  return gamut_exchange_prepare_request_with(c, query, rows, n_rows, result_id, result_revision,
                                             nullptr, out, err);
}

int gamut_exchange_prepare_request_with(const gamut_exchange_contract* c,
                                        const gamut_exchange* query, const int64_t* rows,
                                        int64_t n_rows, const char* result_id,
                                        int64_t result_revision,
                                        const gamut_exchange_options* options,
                                        gamut_exchange_request** out, gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    const ex::ContractView model = contract_of(c);
    const ex::Study q = saved_study(query);
    const std::vector<int64_t> ids = rows_in(q, rows, n_rows, "P3");
    ex::Request::Differing how;
    if (options != nullptr) {
      need(!options->stated.fill_missing_results, "fill_missing_results is for append and create_revision");
      how.use_model_constants = options->use_model_constants;
      how.strict = options->strict;
      how.marking = options->stated.marking;
    }
    const std::string id = text_in(result_id, kMaxInputBytes, "the result_id");
    auto made = std::make_unique<gamut_exchange_request>(
        ex::Request(model, q, ids, id, result_revision, how));
    // Seen without asking for the remarks, as a marking is.
    const std::vector<std::string>& remarks = made->request.remarks();
    const std::size_t told = made->request.told(), most = 8;
    if (told != 0) {
      std::string text = "the request \"" + id + "\" to the model \"" + model.model_id + "\"";
      for (std::size_t k = 0; k < std::min(told, most); ++k) text += "\n  " + remarks[k];
      if (told > most) text += "\n  and " + std::to_string(told - most) + " more remarks";
      gamut_core::internal::tell(q.metadata.file_id.value_or(""), text);
    }
    *out = made.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_request_view(const gamut_exchange_request* r,
                                const gamut_exchange_request_info** out, gamut_error* err) {
  try {
    clear(err);
    need(r && out, "the request or view output is NULL");
    *out = &r->view;
    return 0;
  } catch (...) {
    return fail(err);
  }
}

const char* gamut_exchange_request_remark(const gamut_exchange_request* r, int64_t k) {
  if (r == nullptr || k < 0) return nullptr;
  const std::vector<std::string>& remarks = r->request.remarks();
  const auto at = static_cast<std::uint64_t>(k);
  return at < remarks.size() ? remarks[at].c_str() : nullptr;
}

int gamut_exchange_request_set_text(gamut_exchange_request* r, const char* key, const char* value,
                                    gamut_error* err) {
  try {
    clear(err);
    need(r != nullptr, "the request is NULL");
    const std::string given = text_in(key, ex::kMaxNameBytes, "the key");
    need(given == "title" || given == "license" || given == "source" || given == "references" ||
             given == "note",
         "a prediction has the texts title, license, source, references and note, and not " + given +
             "; its identity and marking are the request's");
    ex::Metadata next = r->words;
    std::optional<std::string> text;
    if (value != nullptr) text = text_in(value, kMaxInputBytes, "the value");
    *ex::capi::text_slot(next, given) = std::move(text);
    ex::check_metadata(next);
    r->words = std::move(next);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_request_set_notes(gamut_exchange_request* r, const gamut_exchange_note* notes,
                                     int64_t count, gamut_error* err) {
  try {
    clear(err);
    need(r != nullptr, "the request is NULL");
    r->words.keyed_notes = notes_in(notes, count, ex::kLatest);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_publish_prediction(const gamut_exchange_request* r, const int64_t* rows,
                                      int64_t n_rows, const gamut_exchange_answer* answers,
                                      int64_t n_answers, const char* path, gamut_error* err) {
  return gamut_exchange_publish_prediction_with(r, rows, n_rows, answers, n_answers, path, nullptr,
                                                err);
}

int gamut_exchange_publish_prediction_with(const gamut_exchange_request* r, const int64_t* rows,
                                           int64_t n_rows, const gamut_exchange_answer* answers,
                                           int64_t n_answers, const char* path,
                                           const gamut_exchange_options* options,
                                           gamut_error* err) {
  const gamut_core::internal::DeliverNotices notices;
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    const ex::Request& request = request_of(r);
    const std::size_t nr = count_in(n_rows, limit(request.inputs(), ex::kMaxRows), "row IDs");
    ex::Study result = request.answered({rows, nr}, answers_in(answers, n_answers, request.inputs()));
    const std::string other = request.other_meaning(result);
    ex::Metadata& m = result.metadata;
    m.title = r->words.title;
    m.license = r->words.license;
    m.source = r->words.source;
    m.references = r->words.references;
    m.note = r->words.note;
    m.keyed_notes = r->words.keyed_notes;
    const ex::WriteOptions how = write_options(options);
    ex::publish_study(result, target, message_of(err), message_size(err), how);
    tell_left_out(target, result, how.version);
    if (!other.empty()) gamut_core::internal::tell(target, other);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_request_release(gamut_exchange_request* r) { delete r; }

int gamut_exchange_attribution_view(const gamut_exchange* s,
                                    const gamut_exchange_attribution** out, gamut_error* err) {
  try {
    clear(err);
    need(out != nullptr, "the view output is NULL");
    *out = nullptr;
    const ex::Study& study = study_of(s);
    if (!study.attribution) return 0;
    if (!s->attribution) s->attribution = attribution_view_of(*study.attribution);
    *out = &s->attribution->view;
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // extern "C"
