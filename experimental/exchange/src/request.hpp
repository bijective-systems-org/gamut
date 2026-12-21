// The request step of a prediction from a model contract (SPEC.md sections
// 7.4 and 8): the inputs its operations take, matched in a query and
// selected for the rows a caller names. Nothing is evaluated, converted or
// answered here. Internal.
#ifndef GAMUT_EXCHANGE_REQUEST_HPP
#define GAMUT_EXCHANGE_REQUEST_HPP

#include <cstdint>
#include <vector>

#include "contract.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// The inputs every operation of `model` takes, for the rows `rows` of
// `query` in the caller's order, as a new study that owns all it holds and
// validates. Both arguments are valid (validate_contract, validate); the
// model keeps its identity. Neither changes.
//
// Decided in this order, before anything is sized for the selection: the
// query's file_id and revision, present and not the model's (P1); its
// marking, the model's (P4); each input against the query (P2); the rows,
// one or more, each once and each a row of the query (P3); every value of
// each input present in the requested rows (P8); and the contract's whole
// domain, results included, within the limits for that many rows (X11).
//
// An input is found by name and is the model's exactly. A quantity has the
// same association, support, fixed axes in order, element type, units,
// vector component, and no relation or precision declaration. A query row
// quantity may leave the role and limits undeclared; those it declares are
// the model's, limits bit for bit, and it names no run group. A support has
// the same kind (fixed), units, width, site IDs in order, points by numeric
// equality, and cells in order or none on both. An axis has the same kind,
// units and positions in order. A row label is categorical with the same
// stored width and categories in order. Nothing is realigned, converted or
// matched by size, and nothing else of the query is read, results and their
// namesakes included.
//
// The study holds the requested rows; the model's marking and no other
// metadata, no identity included; the model's supports and axes that the
// inputs use, with the model's bits; each input with the model's
// declaration and the query's values for the rows, of the same type and
// bits, without a reason plane; each label with the model's dictionary and
// the query's codes; and the model's constants. Quantities, supports, axes
// and labels keep the layout's order. It is one selection whatever the
// operations: each operation's own input order stays in the contract.
Study select_inputs(const Contract& model, const Study& query,
                    const std::vector<std::int64_t>& rows);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REQUEST_HPP
