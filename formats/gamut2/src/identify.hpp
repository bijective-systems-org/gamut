// Choosing the one reader a local file needs, from its declared structure
// alone. Internal. Defined with the gamut/2 readers in study_file.cpp, whose
// root check it shares.
#ifndef GAMUT_EXCHANGE_IDENTIFY_HPP
#define GAMUT_EXCHANGE_IDENTIFY_HPP

#include <string>

#include "storage.hpp"

namespace gamut_core {
namespace exchange {

// A gamut/1 data or model file; a gamut/2 study (a prediction included)
// or model contract.
enum class ReaderKind { LegacyData, LegacyModel, Study, Contract };

// Caller holds the HDF5 lock inside a notice scope. The value of the root
// attribute format selects gamut/1 or gamut/2; any other value, none, or
// the retired draft marker gamut_draft is refused (X1). Reads the root
// once, leaving dataset contents and nested groups to the selected reader.
ReaderKind identify(const std::string& path);
ReaderKind identify(const std::string& path, const ReadOptions& options);

// Whether the root of the file says that it is gamut/2; false for one that cannot
// be read. No marking notice.
bool declares_exchange(const std::string& path);
// Check every value within the reader's budget and return the first rule broken, if any.
// If valid, a reader advisory may still apply.
std::optional<Error> first_error(const std::string& path, std::optional<Error>& warning,
                                 std::uint64_t memory = default_memory());

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_IDENTIFY_HPP
