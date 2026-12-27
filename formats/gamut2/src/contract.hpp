// A gamut/2 model contract: the typed inputs and results a set of
// operations takes and gives, and each operation's type and numbers. Inert
// data: no operation is run, resolved or converted, and nothing says which
// rows trained it. Internal.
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

// The bytes of an operation's repr.
const std::size_t kMaxReprBytes = 4096;

// One operation, keyed by a local name in a namespace of its own: its
// binding (study.hpp), whose inputs are independent of any order in
// `numbers`; `repr` an optional description of it; and `numbers`, the
// operation's data as in gamut/1 section 12, which may also hold uint8
// arrays of raw bytes (Codec::Exchange), possibly empty, never interpreted.
struct Operation : Binding {
  std::optional<std::string> repr;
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
// of a result relationship must be results. All operations' numbers
// together stay within the limits of DataBudget (operator_data.hpp, X11).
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
void write_fresh(const Contract& c, const std::string& path, const WriteOptions& options);
// Reads a whole contract file, checking its layout, then validates it.
Contract read_contract(const std::string& path, const ReadOptions& options);
Contract read_contract(const std::string& path);
// Publishes a contract as publish_study publishes a study (publish.hpp).
void publish_contract(Contract c, const std::string& path, char* note, std::size_t size,
                      const WriteOptions& options);
void publish_contract(Contract c, const std::string& path, char* note, std::size_t size);
// As prepared for a study (publish.hpp).
Contract prepared(Contract c, Version version);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_CONTRACT_HPP
