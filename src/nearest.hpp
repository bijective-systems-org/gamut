// The stored data of a model of type `nearest` (spec section 7.5), checked
// as the format requires (E17).  Only the data is checked here: the core
// computes no model, and a nearest model is evaluated, like any other type,
// by software outside it.
#ifndef GAMUT_CORE_NEAREST_HPP
#define GAMUT_CORE_NEAREST_HPP

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "value.hpp"

namespace gamut_core {
namespace internal {

struct NearestLayout {
  std::vector<std::string> columns;
  std::vector<std::int64_t> widths;          // per column: 1, or an array's length
  std::vector<double> lower, upper;          // per column
  std::int64_t points = 0;
  std::map<std::string, std::int64_t> outputs;   // values per point of each output
};

// Reads and checks a nearest model's numbers (E17 for their structure).
NearestLayout nearest_from(const Dict& numbers);

// Values per point of an output (E17 when there is none).
std::int64_t nearest_output_size(const NearestLayout& m, const std::string& output);

struct Schema;

// A column's input as the file declaring the model declares it.
struct NearestInput {
  bool array = false;
  std::int64_t width = 1;                    // an array's length; -1 when it cannot be read
  std::optional<double> lower, upper;
};

// Every way a nearest model's columns disagree with the model's `inputs`
// and their declarations (E17, spec section 7.5): the columns are not the
// inputs as a set, or a column is neither a parameter nor an array (`find`
// gives nothing), has another width, or other bounds (either one missing
// counts).  Empty when they agree.  The writer, the validator and
// evaluation all check through this.
std::vector<std::string> nearest_input_problems(
    const NearestLayout& m, const std::vector<std::string>& inputs,
    const std::function<std::optional<NearestInput>(const std::string&)>& find);

// Writer and evaluator have a complete schema and refuse the first problem.
void check_nearest_inputs(const NearestLayout& m, const std::vector<std::string>& inputs,
                          const Schema& schema, const std::string& id);

// What a result asks its model for, by its relation: "std", "quantile"
// (with q), "derivative" (with_respect_to), otherwise "values".
std::string request_kind(const std::string& statistic, bool has_q,
                         const std::string& with_respect_to);

// Why a nearest model cannot answer a request of `kind` for `output` read
// with `per_row` values a row: it serves values only, no std, quantile or
// derivative (spec section 7.5), with exactly that width. Empty
// when it can.
std::string nearest_request_problem(const NearestLayout& m, const std::string& output,
                                    const std::string& kind, std::int64_t per_row);

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_NEAREST_HPP
