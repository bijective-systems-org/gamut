// The gamut-draft/2 model contract: its validation against its layout and
// its comparison. Nothing here runs, resolves or converts an operation.
#include "contract.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

#include "codec.hpp"
#include "names.hpp"
#include "publish.hpp"
#include "types.hpp"
#include "writer.hpp"

namespace gamut_core {
namespace exchange {

namespace {

using internal::Dict;
using internal::Value;

void need(bool ok, const char* rule, const std::string& message, const std::string& path) {
  if (!ok) throw Error(rule, message, path);
}

std::string count(std::uint64_t n) { return std::to_string(n); }

// First apply the restrictions specific to a contract. The study owns
// geometry, quantity shapes and the meaning of roles and relationships.
void check_layout(const Study& s) {
  require_model_identity(s.metadata);
  need(s.rows.empty(), "M6",
       "the layout holds " + count(s.rows.size()) +
           " rows; a contract declares quantities and holds no observation",
       "row");
  need(!s.attribution, "M6", "a contract is not a prediction and has no attribution",
       "attribution");
  check_bound_layout(s, "M6");
  validate(s);
}

// Adds `n` items of `width` bytes to `bytes`, at most kMaxTotalBytes before
// and after; refused before anything overflows.
void add_bytes(std::uint64_t& bytes, std::uint64_t n, std::uint64_t width,
               const std::string& path) {
  need(width == 0 || n <= (kMaxTotalBytes - bytes) / width, "X11",
       "the operations' numbers hold more than " + count(kMaxTotalBytes) +
           " bytes of arrays; this draft reads at most that",
       path);
  bytes += n * width;
}

// Apply the draft's layout limits to a dictionary accepted by the
// codec. Scalars occupy attributes. Arrays and dictionaries
// occupy links, in the same namespace as their generated dimensions.
void check_storage(const Dict& d, std::uint64_t& bytes, const std::string& path) {
  for (const auto& entry : d) {
    const Value& v = entry.second;
    const auto& key = entry.first;
    need(key.size() <= kMaxNameBytes, "X3", "a dictionary key exceeds the name limit", path);
    const bool array = v.kind() == Value::Kind::Numbers || v.kind() == Value::Kind::Strings;
    if (!array && v.kind() != Value::Kind::Dict) {
      need(!internal::kMachinery.count(key), "X2",
           "a scalar key is reserved for file metadata", path + "/" + key);
    }
    if (v.kind() == Value::Kind::Str) {
      need(v.as_text().size() <= internal::max_root_text_bytes(key), "X11",
           "a text value exceeds the attribute limit", path + "/" + key);
    }
    if (array) {
      need(v.shape().size() <= 8, "X11", "model arrays have at most eight axes",
           path + "/" + entry.first);
      ExtentProduct count;
      for (const auto n : v.shape()) count.multiply(static_cast<std::uint64_t>(n));
      need(count.fits(), "X11", "an array exceeds the value limit", path + "/" + entry.first);
    }
    if (v.kind() == Value::Kind::Numbers) {
      if (v.dtype() == DType::Int8) {
        need(std::all_of(v.bytes().begin(), v.bytes().end(), [](unsigned char x) { return x <= 1; }),
             "E18", "a boolean array holds only 0 and 1", path + "/" + entry.first);
      }
      add_bytes(bytes, v.bytes().size(), 1, path);
    } else if (v.kind() == Value::Kind::Strings) {
      std::size_t width = 1;
      for (const std::string& s : v.items()) width = std::max(width, s.size());
      add_bytes(bytes, v.items().size(), width, path);
    } else if (v.kind() == Value::Kind::Dict) {
      check_storage(v.as_dict(), bytes, path + "/" + entry.first);
    }
  }
}

// What an operation holds beside its binding: its repr and its numbers.
void check_stored(const std::string& name, const Operation& op, std::uint64_t& bytes) {
  const std::string path = "operation/" + name;
  if (op.repr) {
    const std::string rp = path + "/repr";
    need(op.repr->size() <= kMaxReprBytes, "X11",
         rp + " holds " + count(op.repr->size()) + " bytes; this draft reads at most " +
             count(kMaxReprBytes),
         rp);
    need(!op.repr->empty() && internal::valid_utf8(*op.repr), "M6",
         rp + " is 1 to " + count(kMaxReprBytes) + " bytes of UTF-8 without NUL", rp);
  }
  const std::string np = path + "/numbers";
  internal::check_dict(op.numbers, true, 0, np, internal::Codec::Draft);
  check_storage(op.numbers, bytes, np);
}

// Bit for bit: 0 and -0 differ, and so do two NaNs of different payloads.
bool same_number(double a, double b) { return std::memcmp(&a, &b, sizeof a) == 0; }

bool same_dict(const Dict& a, const Dict& b, int depth);

bool same_value(const Value& a, const Value& b, int depth) {
  if (a.kind() != b.kind()) return false;
  switch (a.kind()) {
    case Value::Kind::Null: return true;
    case Value::Kind::Bool: return a.as_bool() == b.as_bool();
    case Value::Kind::Int: return a.as_int() == b.as_int();
    case Value::Kind::Float: return same_number(a.as_float(), b.as_float());
    case Value::Kind::Str: return a.as_text() == b.as_text();
    case Value::Kind::Numbers:
      return a.dtype() == b.dtype() && a.shape() == b.shape() && a.bytes() == b.bytes();
    case Value::Kind::Strings: return a.shape() == b.shape() && a.items() == b.items();
    case Value::Kind::Dict: return same_dict(a.as_dict(), b.as_dict(), depth + 1);
  }
  return false;
}

// Keys are held in one order, so the two are walked together. Nothing
// nests past what check_dict accepts.
bool same_dict(const Dict& a, const Dict& b, int depth) {
  if (depth >= internal::kMaxDictDepth || a.size() != b.size()) return false;
  auto j = b.begin();
  for (auto i = a.begin(); i != a.end(); ++i, ++j) {
    if (i->first != j->first || !same_value(i->second, j->second, depth)) return false;
  }
  return true;
}

bool same_operation(const Operation& a, const Operation& b) {
  return static_cast<const Binding&>(a) == b && a.repr == b.repr &&
         same_dict(a.numbers, b.numbers, 0);
}

}  // namespace

void validate_contract(const Contract& c) {
  check_layout(c.layout);
  BindingCheck bindings(c.layout, c.operations.size(), "M6", "M2");
  std::uint64_t bytes = 0;
  for (const auto& op : c.operations) {
    bindings.add(op.first, op.second);
    check_stored(op.first, op.second, bytes);
  }
  bindings.finish();
}

bool same_contract(const Contract& a, const Contract& b) {
  if (!same_study(a.layout, b.layout) || a.operations.size() != b.operations.size()) return false;
  auto j = b.operations.begin();
  for (auto i = a.operations.begin(); i != a.operations.end(); ++i, ++j) {
    if (i->first != j->first || !same_operation(i->second, j->second)) return false;
  }
  return true;
}

}  // namespace exchange
}  // namespace gamut_core
