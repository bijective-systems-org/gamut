// The gamut-draft/2 coupled study (experimental/exchange/SPEC.md): its
// in-memory form, the one validation that decides it, and its HDF5 mapping.
// Internal; the C interface is include/gamut/exchange.h.
#ifndef GAMUT_EXCHANGE_STUDY_HPP
#define GAMUT_EXCHANGE_STUDY_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gamut_core {
namespace exchange {

// The draft's wire marker, the value of the root attribute `gamut_draft`.
extern const char kDraftFormat[];

// netCDF's default fill value for double (NC_FILL_DOUBLE), which netCDF
// tools read as missing; no stored number may equal it (SPEC.md 2.2).
const double kNetcdfFillDouble = 0x1.ep+122;

// The limits of SPEC.md sections 2 and 5.
const std::size_t kMaxNameBytes = 128;
const std::size_t kMaxUnitsBytes = 255;
const std::size_t kMaxFileIdBytes = 255;
// note and marking: the longest that HDF5 1.14 both writes and reopens as
// two root attributes beside the others.
const std::size_t kMaxTextBytes = 65496;
const std::size_t kMaxRows = std::size_t(1) << 24;
const std::size_t kMaxSites = std::size_t(1) << 24;
const std::size_t kMaxSupports = 64;
const std::size_t kMaxQuantities = 1024;
const std::size_t kMaxCorrespondences = 64;
const std::size_t kMaxValues = std::size_t(1) << 28;
const std::size_t kMaxTotalBytes = std::size_t(1) << 31;
const std::size_t kMaxRootLinks = 4096;
const std::size_t kMaxAttributes = 16;

struct Metadata {
  std::optional<std::string> file_id;
  std::optional<std::int64_t> revision;
  std::optional<std::int64_t> parent_revision;
  std::optional<std::string> note;
  std::optional<std::string> marking;
};

// A fixed point set: site i has site_ids[i] and the point
// (points[2 i], points[2 i + 1]).
struct Support {
  std::string name;
  std::string units;
  std::vector<std::int64_t> site_ids;
  std::vector<double> points;
};

enum class Association { Scalar, Node };

// Scalar: one value per row. Node: rows x sites of `support`, C order.
struct Quantity {
  std::string name;
  std::string units;
  Association association = Association::Scalar;
  std::string support;
  std::vector<double> values;
};

// Pair k claims that site from_sites[k] of support `from` is site
// to_sites[k] of support `to`.
struct Correspondence {
  std::string name;
  std::string from;
  std::string to;
  std::vector<std::int64_t> from_sites;
  std::vector<std::int64_t> to_sites;
};

// What a predicted study declares about its making (SPEC.md section 8):
// the operator, the revisions of the model and of the query it names, the
// quantity taken from the query and the one computed. Claims a reader
// records, never verifies.
struct Attribution {
  std::string op;
  std::string model_id;
  std::int64_t model_revision = 0;
  std::string query_id;
  std::int64_t query_revision = 0;
  std::string input;
  std::string output;
};

bool operator==(const Attribution& a, const Attribution& b);

struct Study {
  Metadata metadata;
  std::vector<std::int64_t> rows;
  std::vector<Support> supports;
  std::vector<Quantity> quantities;
  std::vector<Correspondence> correspondences;
  // Present only in a prediction; it fixes the study's content.
  std::optional<Attribution> attribution;

  const Support* find_support(const std::string& name) const;
  const Quantity* find_quantity(const std::string& name) const;
  const Correspondence* find_correspondence(const std::string& name) const;
};

// The paths refusals carry: "support/<name>" and so on.
std::string support_path(const std::string& name);
std::string quantity_path(const std::string& name);
std::string correspondence_path(const std::string& name);

// --- validation (SPEC.md section 2) ----------------------------------
// Each throws gamut_core::Error with an X rule. The parts check one piece
// against the study it joins, so a builder refuses a piece as it is added;
// validate decides a whole study, before every write and after every read.
void check_name(const std::string& name, const std::string& path);
void check_units(const std::string& units, const std::string& path);
// Every number is finite and not netCDF's default fill value (X8).
void check_numbers(const std::vector<double>& values, const std::string& what,
                   const std::string& path);
void check_metadata(const Metadata& m);
// A model and a query are two artifacts: a file_id and revision name one,
// so the pairs differ. The same file_id at another revision is another
// artifact and is allowed. Throws P1 with `path` otherwise.
void check_distinct_sources(const std::string& model_id, std::int64_t model_revision,
                            const std::string& query_id, std::int64_t query_revision,
                            const std::string& path);
// A prediction's attribution fits its study (P1, P5, P7); nothing without
// one.
void check_attribution(const Study& study);
void check_rows(const std::vector<std::int64_t>& rows);
void check_support(const Support& s);
void check_quantity(const Study& study, const Quantity& q);
void check_correspondence(const Study& study, const Correspondence& c);
// `name` is legal and names nothing in `study` yet.
void check_unused(const Study& study, const std::string& name, const std::string& path);
// The limits of section 5 that grow with the rows (rows, values per
// quantity, bytes read in total) for `study`'s supports, quantities and
// correspondences holding `rows` rows, decided from counts alone: what a
// study not yet built would hold, refused before anything is sized for it.
// `study` is valid apart from its rows and values, which are not read.
void check_row_limits(const Study& study, std::uint64_t rows);
void validate(const Study& study);

// --- the file (SPEC.md section 3) ------------------------------------
// Writes a validated study straight to a file created exclusively at
// `path`; a file left incomplete by a failure is removed. The staging step
// of publication only: a public write goes through publish.hpp.
void write_fresh(const Study& study, const std::string& path);
// Reads a whole file, checking its layout, then validates the study.
Study read_study(const std::string& path);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_STUDY_HPP
