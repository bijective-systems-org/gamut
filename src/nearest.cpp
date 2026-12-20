#include "nearest.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <set>

namespace gamut_core {
namespace internal {

namespace {

void need(bool ok, const std::string& rule, const std::string& message) {
  if (!ok) throw Error(rule, message);
}

std::vector<double> as_doubles(const Value& v, const std::string& what) {
  need(v.kind() == Value::Kind::Numbers, "E17", "nearest: " + what + " is a numeric array");
  std::vector<double> out(static_cast<std::size_t>(v.size()));
  const auto& b = v.bytes();
  for (std::size_t i = 0; i < out.size(); ++i) {
    switch (v.dtype()) {
      case DType::Float64: std::memcpy(&out[i], &b[i * 8], 8); break;
      case DType::Int64: {
        std::int64_t x;
        std::memcpy(&x, &b[i * 8], 8);
        out[i] = static_cast<double>(x);
        break;
      }
      case DType::Int32: {
        std::int32_t x;
        std::memcpy(&x, &b[i * 4], 4);
        out[i] = static_cast<double>(x);
        break;
      }
      default: out[i] = static_cast<double>(static_cast<signed char>(b[i])); break;
    }
  }
  return out;
}

}  // namespace

NearestLayout nearest_from(const Dict& numbers) {
  NearestLayout m;
  const Value* columns = find_path(numbers, "columns");
  need(columns != nullptr && columns->kind() == Value::Kind::Strings, "E17",
       "nearest: columns is a list of the input names");
  m.columns = columns->items();
  std::set<std::string> seen(m.columns.begin(), m.columns.end());
  need(seen.size() == m.columns.size() && !m.columns.empty(), "E17",
       "nearest: columns names each input once");
  const std::size_t c = m.columns.size();
  const Value* lower = find_path(numbers, "lower");
  const Value* upper = find_path(numbers, "upper");
  need(lower != nullptr && upper != nullptr, "E17", "nearest: lower and upper are required");
  m.lower = as_doubles(*lower, "lower");
  m.upper = as_doubles(*upper, "upper");
  need(m.lower.size() == c && m.upper.size() == c, "E17",
       "nearest: lower and upper give one bound per column");
  for (std::size_t j = 0; j < c; ++j) {
    need(std::isfinite(m.lower[j]) && std::isfinite(m.upper[j]) && m.lower[j] <= m.upper[j], "E17",
         "nearest: bounds are finite with lower <= upper");
  }
  // widths: absent, one value per column (every input a parameter).
  const Value* widths = find_path(numbers, "widths");
  m.widths.assign(c, 1);
  if (widths != nullptr) {
    need(widths->kind() == Value::Kind::Numbers && widths->shape().size() == 1 &&
             static_cast<std::size_t>(widths->shape()[0]) == c && widths->dtype() == DType::Int64,
         "E17", "nearest: widths is an int64 array with one entry per column");
    const auto& b = widths->bytes();
    for (std::size_t j = 0; j < c; ++j) std::memcpy(&m.widths[j], &b[j * 8], 8);
  }
  std::int64_t values = 0;
  for (const std::int64_t w : m.widths) {
    need(w >= 1 && w <= std::numeric_limits<std::int64_t>::max() - values, "E17",
         "nearest: each width is at least 1");
    values += w;
  }
  const Value* x = find_path(numbers, "x");
  need(x != nullptr && x->kind() == Value::Kind::Numbers && x->shape().size() == 2 &&
           x->shape()[1] == values,
       "E17", "nearest: x is points x columns, " + std::to_string(values) +
                  (values == 1 ? " value" : " values") + " a point (the columns' widths summed)");
  m.points = x->shape()[0];
  need(m.points >= 1, "E17", "nearest: a model holds at least one point");
  const Value* outputs = find_path(numbers, "outputs");
  need(outputs != nullptr && outputs->kind() == Value::Kind::Dict, "E17",
       "nearest: outputs is a dictionary of arrays");
  for (const auto& kv : outputs->as_dict()) {
    need(kv.second.kind() == Value::Kind::Numbers && !kv.second.shape().empty() &&
             kv.second.shape()[0] == m.points,
         "E17", "nearest: the output " + kv.first + " is an array whose first axis is the points");
    m.outputs[kv.first] = kv.second.size() / m.points;
  }
  return m;
}

std::int64_t nearest_output_size(const NearestLayout& m, const std::string& output) {
  const auto it = m.outputs.find(output);
  need(it != m.outputs.end(), "E17", "nearest: there is no output called " + output);
  return it->second;
}

std::string nearest_output_problem(const NearestLayout& m, const std::string& output,
                                   std::int64_t per_row) {
  const auto it = m.outputs.find(output);
  if (it == m.outputs.end()) return "there is no output called " + output;
  if (it->second == per_row) return std::string();
  return "the output " + output + " holds " + std::to_string(it->second) +
         (it->second == 1 ? " value" : " values") + " a point, not " + std::to_string(per_row);
}

}  // namespace internal
}  // namespace gamut_core
