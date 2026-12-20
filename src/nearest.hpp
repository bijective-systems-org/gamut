// The stored data of a model of type `nearest` (spec section 7.5), checked
// as the format requires (E17).  Only the data is checked here: the core
// computes no model, and a nearest model is evaluated, like any other type,
// by software outside it.
#ifndef GAMUT_CORE_NEAREST_HPP
#define GAMUT_CORE_NEAREST_HPP

#include <cstdint>
#include <map>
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

// Why `output` cannot serve what reads `per_row` values a row (a result:
// 1 for a scalar, the node or cell count for a field; computed coordinates:
// nodes x axes): there is no such output, or each point holds another
// number of values.  Empty when it can.
std::string nearest_output_problem(const NearestLayout& m, const std::string& output,
                                   std::int64_t per_row);

}  // namespace internal
}  // namespace gamut_core

#endif  // GAMUT_CORE_NEAREST_HPP
