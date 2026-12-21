// A gamut-draft/2 model contract: the typed inputs and results a set of
// operations takes and gives, and each operation's type and numbers. Inert
// data: no operation is run, resolved or converted, and nothing says which
// rows trained it. Separate from the stored model of model.hpp, which it
// leaves unchanged. Internal.
#ifndef GAMUT_EXCHANGE_CONTRACT_HPP
#define GAMUT_EXCHANGE_CONTRACT_HPP

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "study.hpp"
#include "value.hpp"

namespace gamut_core {
namespace exchange {

// Operations a contract holds, the inputs and the results of one operation
// each, and the bytes of an operation's repr.
const std::size_t kMaxOperations = 64;
const std::size_t kMaxPorts = 256;
const std::size_t kMaxReprBytes = 4096;

// One operation, keyed by a local name in a namespace of its own. `type` is
// the application's identity for it, compared exactly and never resolved;
// `repr` an optional description of it. `inputs` names input quantities,
// fields and categorical row labels of the layout in the order the
// operation takes them, independent of any order in `numbers`. `outputs`
// maps each result quantity or field it gives to the operation's own key
// for it; two results may share a key. A field's direction is its binding
// alone. `numbers` holds the operation's data as in gamut/1 section 12,
// which may also hold uint8 arrays of raw bytes (Codec::Draft), possibly
// empty, never interpreted.
struct Operation {
  std::string type;
  std::optional<std::string> repr;
  std::vector<std::string> inputs;
  std::map<std::string, std::string> outputs;
  internal::Dict numbers;
};

// `layout` is a study of no rows declaring the inputs, results, fields,
// fixed supports, constants, axes and labels the operations use, with the
// contract's identity and metadata. It holds no observation.
struct Contract {
  Study layout;
  std::map<std::string, Operation> operations;
};

// Before writing or after reading, validate the study and the operation
// bindings together (section 7.4). Row inputs have a role and bounds.
// Fields use fixed supports. Each nonconstant quantity is taken by one
// or more operations or supplied by exactly one, never both. Both ends
// of a result relationship must be results.
void validate_contract(const Contract& c);

// The same contract: the same layout as same_study decides it, the same
// operation names, and for each the same type, repr or none on both, inputs
// in the same order, outputs and numbers. Numbers are the same keys with
// values of the same kind: scalars equal bit for bit (0 and -0 differ),
// text byte for byte, arrays of the same dtype, shape and bytes, string
// lists of the same shape and items, dictionaries recursively.
bool same_contract(const Contract& a, const Contract& b);

// Writes a validated contract to a file created exclusively at `path`, as
// write_fresh writes a study: the staging step of publication only.
void write_fresh(const Contract& c, const std::string& path);
// Reads a whole contract file, checking its layout, then validates it.
Contract read_contract(const std::string& path);
// Publishes a contract as publish_study publishes a study (publish.hpp).
void publish_contract(const Contract& c, const std::string& path, char* note, std::size_t size);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_CONTRACT_HPP
