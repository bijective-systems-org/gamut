// The gamut-draft/2 stored model (experimental/exchange/SPEC.md section 7)
// and the request and answer that make a predicted study from it (section
// 8). A model is inert data: two fixed supports, two ports, an operator
// identity and an opaque payload, none of which the library interprets.
// Internal; the C interface is include/gamut/exchange.h. The HDF5 mapping
// lives with the study's, in study_file.cpp.
#ifndef GAMUT_EXCHANGE_MODEL_HPP
#define GAMUT_EXCHANGE_MODEL_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The most bytes a model's payload holds: one value array of uint8.
const std::size_t kMaxPayloadBytes = kMaxValues;

// One end of a model: a node quantity, its units, and the support it lives
// on.
struct Port {
  std::string quantity;
  std::string units;
  std::string support;
};

struct Model {
  Metadata metadata;               // file_id and revision are the model's identity
  std::string op;                  // the application's operator identity, uninterpreted
  std::vector<Support> supports;   // the input's and the output's
  Port input;
  Port output;
  std::vector<std::uint8_t> payload;   // opaque bytes, uninterpreted

  const Support* find_support(const std::string& name) const;
  const Support& input_support() const;    // of a validated model
  const Support& output_support() const;
};

// The one validation that decides a model, before every write and after
// every read; throws gamut_core::Error with an M or X rule. The payload is
// counted, never read.
void validate_model(const Model& m);

// A model's ports from `layout`, a valid study holding `input` and
// `output` as node quantities on two different fixed supports: both
// supports whole, each with its own width (the two may differ), the two
// quantities' units, the layout's marking. No
// rows, values, labels, links, note, identity, operator or payload are taken (M3).
// A port's support has no cells: one with them is refused (M3), never
// taken without them.
Model model_ports(const Study& layout, const std::string& input, const std::string& output);

// Writes a validated model as write_fresh writes a study: the staging step
// of publication only (publish.hpp).
void write_fresh(const Model& m, const std::string& path);
// Reads a whole model file, checking its layout, then validates the model.
Model read_model(const std::string& path);

// A prediction an application is to compute (SPEC.md section 8): the
// result study complete but for the output's values. It owns copies of all
// it holds, so it outlives the model and query it was prepared from, and no
// member changes after preparation.
class Prediction {
 public:
  // Checks the request to apply `m` to `rows` of `query`, in the caller's
  // order, for a result identified as result_id, revision result_revision:
  // the sources' identities (P1), the input support and quantity (P2), the
  // rows (P3), the marking (P4), the result's identity (X10, P5), every
  // requested input present (P8) and the result's size (X11). Throws before
  // anything is sized for the result. Neither input changes.
  Prediction(const Model& m, const Study& query, const std::vector<std::int64_t>& rows,
             const std::string& result_id, std::int64_t result_revision);

  const std::vector<std::int64_t>& rows() const { return result_.rows; }
  // The input values of the rows, [row, input site] in C order: float64,
  // as a request is made only from a float64 input.
  const std::vector<double>& input() const {
    return float64_values(result_.quantities[0], "a prediction's input");
  }
  std::size_t inputs() const;    // the input support's sites
  std::size_t outputs() const;   // the output support's sites

  // Match the names, ordered IDs and counts (P9) before reading values.
  // Return a new, validated study. A refusal leaves the request intact.
  Study answered(const std::string& output, const std::string& support,
                 const std::int64_t* rows, std::size_t n_rows,
                 const std::int64_t* sites, std::size_t n_sites,
                 const double* values, std::size_t n_values) const;

 private:
  Study result_;   // quantities[0] the input, quantities[1] the output, without values
};

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_MODEL_HPP
