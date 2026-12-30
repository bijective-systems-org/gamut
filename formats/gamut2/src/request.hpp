// The request step of a prediction from a model contract (SPEC.md sections
// 7.4 and 8): the inputs its operations take, matched in a query and
// selected for the rows a caller names, and the answers checked against
// the results they declare. Nothing is evaluated, converted or written
// here. Internal.
#ifndef GAMUT_EXCHANGE_REQUEST_HPP
#define GAMUT_EXCHANGE_REQUEST_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "contract.hpp"
#include "study.hpp"

namespace gamut_core {
namespace exchange {

// What a request reads of a valid model contract (validate_contract),
// borrowed for the call: its layout, its identity and its operations. The
// identity is given apart from the layout, which need not hold it: a
// contract handle keeps it apart. Nothing else of the operations than their
// bindings is read.
struct ContractView {
  // The layout holds the version id in either case.
  ContractView(const Study& l, const std::string& id, std::int64_t revision,
               const std::map<std::string, Operation>& ops)
      : layout(l), model_id(id), model_revision(revision), operations(ops) {}
  // A contract whose layout holds its identity (M5).
  ContractView(const Contract& c);

  const Study& layout;
  const std::string& model_id;
  std::int64_t model_revision;
  const std::map<std::string, Operation>& operations;
};

// The inputs every operation of `model` takes, for the rows `rows` of
// `query` in the caller's order, as a new study that owns all it holds and
// validates. Both arguments are valid (validate_contract, validate). Neither
// changes.
//
// Decided in this order, before anything is sized for the selection: the
// query's file_id and revision, present and not the model's (P1); the
// marking of the prediction (P4); each input against the query (P2); the rows,
// one or more, each once and each a row of the query (P3); every value of
// each input present in the requested rows (P8); and the contract's whole
// domain, results included, within the limits for that many rows (X11).
//
// An input is found by name and is the model's exactly. A quantity has the
// same association, support, fixed axes in order, element type, units,
// vector component with its frame, and no relation or precision
// declaration. A query row
// quantity may leave the role and limits undeclared; those it declares are
// the model's, limits bit for bit, and it names no run group. A support has
// the same kind (fixed), units, width, site IDs in order, points by numeric
// equality, and cells in order or none on both. An axis has the same kind,
// units and positions in order. A frame that both have, the frame of a support
// and what an input was made with agree in what both state. A row label is categorical with the same
// stored width and categories in order. Nothing is realigned, converted or
// matched by size, and nothing else of the query is read, results and their
// namesakes included.
//
// The study holds the requested rows; the prediction's marking and no other
// metadata, no identity included; the model's supports and axes that the
// inputs use, with the model's bits; the model's frames, without an origin or
// an axis that its operations compute; each input with the model's
// declaration and the query's values for the rows, of the same type and
// bits, without a reason plane; each label with the model's dictionary and
// the query's codes; and the model's constants. Quantities, supports, axes
// and labels keep the layout's order. It is one selection whatever the
// operations: each operation's own input order stays in the contract.
Study select_inputs(const ContractView& model, const Study& query,
                    const std::vector<std::int64_t>& rows, const MarkingChoice& marking = {});

// `size` values of T at `data`, which the caller keeps for the call: what a
// C caller passes, a pointer and a count.
template <class T>
struct Borrowed {
  using value_type = T;
  const T* data = nullptr;
  std::size_t size = 0;
};

// Values of one element type; the alternative held is the type.
using AnswerValues = std::variant<Borrowed<double>, Borrowed<float>, Borrowed<std::int64_t>>;

// One result's answer, borrowed for the call. `result` names a result the
// layout declares, never an operation's output key, which results may
// share. `dims` are its dimensions in order as QuantityShape gives them,
// the row dimension first; `entities` a field's site IDs, or cell IDs for a
// cell result, in order, and none for a row result; `values` its values in
// C order.
struct Answer {
  std::string result;
  std::string units;
  std::vector<Dimension> dims;
  Borrowed<std::int64_t> entities;
  AnswerValues values;
};

// A prediction prepared from a model contract and a query: the inputs
// select_inputs selects, the results every operation is to give and the
// identities a published prediction names. It owns all it holds, so it
// outlives the model and the query, and nothing in it changes once made. It
// keeps each operation's binding, never its repr or numbers, and each
// result's declaration, never a value. The evaluator is the application's
// and runs outside.
class Request {
 public:
  // The sources' file_id and revision as they hold them, and the result's
  // as the caller gives it. The output marking is that of inputs().
  struct Identity {
    std::string model_id;
    std::int64_t model_revision = 0;
    std::string query_id;
    std::int64_t query_revision = 0;
    std::string result_id;
    std::int64_t result_revision = 0;
    // Of a source that has one.
    std::optional<std::string> model_version_id = std::nullopt;
    std::optional<std::string> query_version_id = std::nullopt;
  };

  // The request to apply `model` to `rows` of `query`, both valid as
  // select_inputs requires, for a result identified as `result_id` at
  // `result_revision`. The result's identity is decided first: legal (X10)
  // and neither the model's file_id nor the query's (P5); then the request,
  // as select_inputs decides it, its results' size included (X11). No
  // result's values are sized here.
  // What the query and the model both state, and state differently, is
  // refused (P2) unless the caller asks for `use_model_constants`. With `strict`,
  // everything else that remarks() would report is refused too.
  struct Differing {
    bool use_model_constants = false;
    bool strict = false;
    MarkingChoice marking{};
  };
  Request(const ContractView& model, const Study& query, const std::vector<std::int64_t>& rows,
          const std::string& result_id, std::int64_t result_revision, Differing how);
  Request(const ContractView& model, const Study& query, const std::vector<std::int64_t>& rows,
          const std::string& result_id, std::int64_t result_revision)
      : Request(model, query, rows, result_id, result_revision, Differing()) {}

  // What the query says that the request does not use, a sentence each: a
  // constant with another value than the model's, or a support or axis that
  // only results use and that is not the model's; then how many of the
  // requested rows its status label gives each category.
  const std::vector<std::string>& remarks() const { return remarks_; }
  // How many of them, from the first, a caller should see without asking.
  std::size_t told() const { return told_; }

  const Identity& identity() const { return identity_; }
  const Bindings& operations() const { return operations_; }
  // What select_inputs selects, held once.
  const Study& inputs() const { return inputs_; }
  // The results of every operation, in the layout's order: result k's
  // declaration, its shape for the request's rows, and its site IDs, or
  // cell IDs for a cell result, in order, none for a row result. An answer
  // gives exactly these.
  const std::vector<Quantity>& results() const { return results_.quantities; }
  const QuantityShape& shape(std::size_t k) const { return shapes_[k]; }
  const std::vector<std::int64_t>& entities(std::size_t k) const;

  // The complete content of a prediction from `answers`, one per result of
  // every operation, in any order, and `rows`, the row IDs of all of them.
  // Decided in this order, before any value is read: the rows are the
  // request's in order (P9); each answer names a result once (P9) and has
  // its units, element type, dimensions in order (role, name and extent
  // each), entity IDs in order and value count (P9); every result is
  // answered (P9). Then every value is present: finite and not the netCDF
  // fill value of its type (P6). Nothing is converted or realigned.
  //
  // Returns the prediction, validated: inputs(), then the supports and axes
  // only results use and the results with the values given, each in the
  // layout's order; the result's file_id and revision; and an attribution
  // naming the model's and the query's file_id and revision and operations().
  // Its builders and revisions refuse it (P7). A refusal leaves the request
  // as it was, to be answered again. Nothing shows which software computed
  // the values or that they belong to the rows and entities beside them.
  Study answered(Borrowed<std::int64_t> rows, const std::vector<Answer>& answers) const;
  // Where the model computed something else in `answered` than the query states for its rows, of the axes and
  // origins of their frames and what inputs or measurements depend on.
  // Strict refuses a difference affecting inputs or frames (P2). A
  // measurement's own basis is reported even when strict.
  // The model's are known only now.
  std::string other_meaning(const Study& answered) const;

 private:
  // What the query states for the requested rows and the model computes, of what values depend on.
  void take_meaning(const ContractView& contract, const Study& query, const std::vector<std::int64_t>& rows, std::vector<std::string>& told,
                    std::vector<std::string>& beside);

  struct Stated {
    std::string name;
    QuantityValues values;
    std::vector<std::uint8_t> reasons;
  };
  struct Basis {
    bool required = false;
    bool position = false;
    std::set<std::string> inputs, parts;
  };
  std::vector<Basis> meaning_;   // one comparison per reference and use
  std::map<std::string, Stated> stated_;  // selected values once per model column
  bool strict_ = false;
  Identity identity_;
  Bindings operations_;
  Study inputs_;
  // The results' declarations, the supports and axes only they use, and the
  // frames with all that the model says of them.
  Study results_;
  // What the model says that each quantity of inputs_ was made with.
  std::vector<ReferenceValues> made_with_;
  // Each result's shape for the request's rows, beside results_.quantities.
  std::vector<QuantityShape> shapes_;
  std::vector<std::string> remarks_;
  std::size_t told_ = 0;
};

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REQUEST_HPP
