// Writes a gamut/2 file again as this library stores one, also when another
// program saved it (SPEC.md 3.3). Internal.
#ifndef GAMUT_EXCHANGE_REPACK_HPP
#define GAMUT_EXCHANGE_REPACK_HPP

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "storage.hpp"

namespace gamut_core {
namespace exchange {

// Reads the study or model at `from`, checks every value and publishes it at
// `to`. The arrays named in `complete` are taken for wholly written; naming
// one that the file does not have is refused. `told` gets what a person should
// know of the new file.
void repack(const std::string& from, const std::string& to, const std::set<std::string>& complete,
            const ReadOptions& read, const WriteOptions& write, char* note, std::size_t size,
            std::vector<std::string>& told);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_REPACK_HPP
