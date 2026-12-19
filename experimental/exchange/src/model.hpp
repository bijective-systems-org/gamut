// The gamut-draft/2 stored model (experimental/exchange/SPEC.md section 7)
// and its evaluation into a predicted study (section 8): one affine
// operator between two distinct supports, held as plain numbers. Internal;
// the C interface is include/gamut/exchange.h. The HDF5 mapping lives with
// the study's, in study_file.cpp.
#ifndef GAMUT_EXCHANGE_MODEL_HPP
#define GAMUT_EXCHANGE_MODEL_HPP

#include <cstdint>
#include <string>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The one operator this draft defines and evaluates, with its version:
// y[o] = bias[o] + sum over i of weights[o, i] x[i] (SPEC.md 7.2).
extern const char kAffineOperator[];

// One end of the operator: a node quantity, its units, and the support it
// lives on.
struct Port {
  std::string quantity;
  std::string units;
  std::string support;
};

struct Model {
  Metadata metadata;           // file_id and revision are the model's identity
  std::string op;              // the operator's versioned identity
  std::vector<Support> supports;   // the input's and the output's
  Port input;
  Port output;
  std::vector<double> weights;     // [output site, input site], C order
  std::vector<double> bias;        // [output site]

  const Support* find_support(const std::string& name) const;
  const Support& input_support() const;    // of a validated model
  const Support& output_support() const;
};

// The one validation that decides a model, before every write and after
// every read; throws gamut_core::Error with an M or X rule.
void validate_model(const Model& m);

// A model's ports from `layout`, a valid study holding `input` and
// `output` as node quantities on two different supports: both supports
// whole, the two quantities' units, the layout's marking, the operator.
// No rows, values, note or identity are taken; no numbers are set (M3).
Model model_ports(const Study& layout, const std::string& input, const std::string& output);

// n_outputs x n_inputs, as a caller states them, are the site counts of
// the output's and the input's supports, in that order (M4).
void check_extents(const Model& m, std::int64_t n_outputs, std::int64_t n_inputs);

// Writes a validated model to a new file; an existing file is never
// replaced, and a file left incomplete by a failure is removed.
void write_model(const Model& m, const std::string& path);
// Reads a whole model file, checking its layout, then validates the model.
Model read_model(const std::string& path);

// The predicted study for `rows` of `query`, in the caller's order, under
// the new identity result_id, revision result_revision (SPEC.md 8.1).
// Throws (a P, M or X rule) before anything is sized for the result when
// the inputs do not fit. Neither input changes.
Study predict(const Model& m, const Study& query, const std::vector<std::int64_t>& rows,
              const std::string& result_id, std::int64_t result_revision);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_MODEL_HPP
