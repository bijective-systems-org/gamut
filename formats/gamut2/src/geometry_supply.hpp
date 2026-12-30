// The instances of a moving or changing support supplied one at a time, for
// geometry larger than memory (SPEC.md 2.8). Internal.
#ifndef GAMUT_EXCHANGE_GEOMETRY_SUPPLY_HPP
#define GAMUT_EXCHANGE_GEOMETRY_SUPPLY_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "study.hpp"

namespace gamut_core {
namespace exchange {

// An instance's part of the arrays, borrowed. A moving support takes the
// points alone. The offsets start at 0.
struct InstancePart {
  const std::int64_t* site_ids = nullptr;
  std::size_t sites = 0;
  const double* points = nullptr;
  std::size_t coordinates = 0;
  const std::int64_t* cell_ids = nullptr;
  const std::uint8_t* types = nullptr;
  std::size_t cells = 0;
  const std::int64_t* offsets = nullptr;
  std::size_t n_offsets = 0;
  const std::int64_t* node_ids = nullptr;
  std::size_t refs = 0;
};

class GeometrySupply {
 public:
  // `s` holds all but what the instances bring: its points and, when
  // changing, its site IDs. With `cells`, a changing support's cells hold
  // their instance offsets and refer to `refs` sites in all.
  GeometrySupply(const Study& study, Support s, std::uint64_t refs);
  ~GeometrySupply();
  GeometrySupply(GeometrySupply&&) noexcept;
  GeometrySupply& operator=(GeometrySupply&&) noexcept;

  const std::string& name() const { return s_.name; }
  // The next instance, which has the ID `instance`.
  void append(std::int64_t instance, const InstancePart& part);
  // The same for one that has no sites, with the reason code that says why.
  void append_none(std::int64_t instance, std::uint8_t reason);
  // Once every instance is supplied: checks the support and adds it.
  void add_to(Study& study);

 private:
  struct Arrays;
  void need_next(std::int64_t instance) const;
  Support s_;
  std::uint64_t refs_;
  std::string path_;
  std::size_t next_ = 0;
  std::uint64_t refs_given_ = 0;
  std::vector<std::uint8_t> reasons_;   // from the first instance without sites on
  std::unique_ptr<Arrays> arrays_;
};

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_GEOMETRY_SUPPLY_HPP
