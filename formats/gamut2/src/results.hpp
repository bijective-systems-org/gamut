// Results that arrive after their study (SPEC.md 6.4): a new revision of a
// study with values that a results file holds for some of its rows. Internal.
#ifndef GAMUT_EXCHANGE_RESULTS_HPP
#define GAMUT_EXCHANGE_RESULTS_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

struct ResultsOptions {
  // The caller states that the results belong to the base; needed when they
  // do not name it by a version id.
  bool belong = false;
  // Why a new quantity misses the rows without results: a reason code.
  std::optional<std::uint8_t> missing;
  // Rows of the results file and the category that the base's status label
  // gives them from now on.
  std::vector<std::pair<std::int64_t, std::string>> status;
  // What the caller says of the joined file, where the two say different things.
  Stated stated;
};

struct AddedResults {
  Study next;
  std::uint64_t added = 0;      // values the base did not have
  std::uint64_t repeated = 0;   // values it had, given again with equal bits
  // Inputs and row labels that both hold and that agree: with none, nothing
  // but the row IDs says that a result is in its row.
  std::uint64_t compared = 0;
  std::vector<std::string> told;   // what a person should know
};

// The study that revision `revision` of `base` holds with the results of
// `results`. Rows are joined by ID, instances, sites and cells by theirs.
// Throws an R, X or P rule when the two do not fit. Neither changes.
AddedResults add_results(const Study& base, const Study& results, std::int64_t revision,
                         const ResultsOptions& options);

// What a revision of a study with the metadata `base` is called: the base's
// identity at `revision`, with the versions it grew from. A base without a
// file_id, as 3.0 and other programs can write one, gets a new one here and
// counts as revision 1. Refuses a revision that is not later (R1).
Metadata continued(const Study& base, const Study& added, std::int64_t revision,
                   const Stated& stated, std::vector<std::string>* told);

// Text and origin of another contribution to the same unpublished revision.
Metadata with_batch(Metadata next, const Study& added, const Stated& stated,
                    std::vector<std::string>* told);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_RESULTS_HPP
