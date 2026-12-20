// The contract view borrows all its storage from one handle. The same
// description builds a new file, so a caller can copy an unfamiliar
// operation without understanding its numbers.
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "contract.hpp"
#include "exchange_capi.hpp"

namespace ex = gamut_core::exchange;

struct gamut_exchange_contract {
  struct Ports {
    std::vector<const char*> inputs, results, outputs;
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
    auto& m = layout.study.metadata;
    id = std::move(*m.file_id);
    for (auto& entry : operations) {
      auto& op = entry.second;
      auto& p = ports[views.size()];
      for (const auto& in : op.inputs) p.inputs.push_back(in.c_str());
      for (const auto& pair : op.outputs) {
        p.results.push_back(pair.first.c_str());
        p.outputs.push_back(pair.second.c_str());
      }
      p.numbers.root = std::move(op.numbers);
      views.push_back({entry.first.c_str(), op.type.c_str(), op.repr ? op.repr->c_str() : nullptr,
                       p.inputs.data(), static_cast<int64_t>(p.inputs.size()), p.results.data(),
                       p.outputs.data(), static_cast<int64_t>(p.outputs.size()), &p.numbers});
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

namespace {

using gamut_core::Error;
using gamut_core::internal::clear;
using gamut_core::internal::fail;
using gamut_core::internal::hdf5_mutex;
using gamut_core::internal::Lock;
using namespace gamut_core::exchange::capi;

ex::Contract contract_in(const gamut_exchange_contract_spec& spec) {
  const auto& layout = study_of(spec.layout);
  const auto& m = layout.metadata;
  need(!m.file_id && !m.revision && !m.parent_revision,
       "the layout already has an identity; give the model identity separately");
  need(spec.has_parent == 0 || spec.has_parent == 1, "has_parent must be 0 or 1");
  const auto count = count_in(spec.n_operations, ex::kMaxOperations, "operations");
  need(count == 0 || spec.operations != nullptr, "operations is NULL");

  ex::Contract c;
  c.layout = layout;
  auto& meta = c.layout.metadata;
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

}  // namespace

extern "C" {

int gamut_exchange_create_contract(const gamut_exchange_contract_spec* spec, const char* path,
                                   gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(spec != nullptr, "the contract description is NULL");
    const auto target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    ex::publish_contract(contract_in(*spec), target, message_of(err), message_size(err));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_open_contract(const char* path, gamut_exchange_contract** out, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    auto model = ex::read_contract(text_in(path, kMaxPathBytes, "the path"));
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

}  // extern "C"
