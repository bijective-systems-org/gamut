// A model contract of one operation, and its requests, through the C
// interface, for the exchange tests. Test-only.
#ifndef GAMUT_EXCHANGE_ONE_OPERATION_HPP
#define GAMUT_EXCHANGE_ONE_OPERATION_HPP

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gamut/exchange.h"

namespace gamut_test {

using Contract = std::unique_ptr<gamut_exchange_contract, void (*)(gamut_exchange_contract*)>;
using Request = std::unique_ptr<gamut_exchange_request, void (*)(gamut_exchange_request*)>;

// An operation of `type` taking `inputs` in that order and giving each of
// `results` under its own name as the output key; numbers NULL for an empty
// dictionary.
struct OneOperation {
  std::string name;
  std::string type;
  std::vector<std::string> inputs;
  std::vector<std::string> results;
  const gamut_tree* numbers = nullptr;
};

// Publishes at `path` the contract of `op` over `layout`, identified as
// `file_id` at `revision`, without a parent.
inline int create_contract(const gamut_exchange* layout, const char* file_id, int64_t revision,
                           const OneOperation& op, const std::string& path, gamut_error* err) {
  std::vector<const char*> inputs, results;
  for (const std::string& s : op.inputs) inputs.push_back(s.c_str());
  for (const std::string& s : op.results) results.push_back(s.c_str());
  const gamut_exchange_operation o = {op.name.c_str(),
                                      op.type.c_str(),
                                      nullptr,
                                      inputs.data(),
                                      static_cast<int64_t>(inputs.size()),
                                      results.data(),
                                      results.data(),
                                      static_cast<int64_t>(results.size()),
                                      op.numbers};
  const gamut_exchange_contract_spec spec = {layout, file_id, revision, 0, 0, &o, 1};
  return gamut_exchange_create_contract(&spec, path.c_str(), err);
}

// The contract at `path`, or none.
inline Contract open_contract(const std::string& path, gamut_error* err) {
  gamut_exchange_contract* raw = nullptr;
  gamut_exchange_open_contract(path.c_str(), &raw, err);
  return Contract(raw, gamut_exchange_contract_release);
}

// The request to apply `c` to `rows` of `query`, or none.
inline Request prepare_request(const gamut_exchange_contract* c, const gamut_exchange* query,
                               const std::vector<int64_t>& rows, const char* result_id,
                               int64_t result_revision, gamut_error* err) {
  gamut_exchange_request* raw = nullptr;
  gamut_exchange_prepare_request(c, query, rows.data(), static_cast<int64_t>(rows.size()),
                                 result_id, result_revision, &raw, err);
  return Request(raw, gamut_exchange_request_release);
}

// The request's description of each result, its values those `values`
// holds for its name, NULL for another; none when there is no request.
inline std::vector<gamut_exchange_answer> answers(
    const gamut_exchange_request* r, const std::map<std::string, const void*>& values) {
  const gamut_exchange_request_info* info = nullptr;
  if (gamut_exchange_request_view(r, &info, nullptr) != 0) return {};
  std::vector<gamut_exchange_answer> out(info->answers, info->answers + info->n_answers);
  for (gamut_exchange_answer& a : out) {
    const auto at = values.find(a.result);
    if (at != values.end()) a.values = at->second;
  }
  return out;
}

// Publishes at `path` the answers for the request's own rows, as answers()
// makes them.
inline int publish_answers(const gamut_exchange_request* r,
                           const std::map<std::string, const void*>& values,
                           const std::string& path, gamut_error* err) {
  const gamut_exchange_request_info* info = nullptr;
  if (gamut_exchange_request_view(r, &info, err) != 0) return 1;
  const std::vector<gamut_exchange_answer> a = answers(r, values);
  return gamut_exchange_publish_prediction(r, info->rows, info->n_rows, a.data(),
                                           static_cast<int64_t>(a.size()), path.c_str(), err);
}

}  // namespace gamut_test

#endif  // GAMUT_EXCHANGE_ONE_OPERATION_HPP
