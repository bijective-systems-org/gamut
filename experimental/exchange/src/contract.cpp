// The gamut-draft/2 model contract: its validation against its layout and
// its comparison. Nothing here runs, resolves or converts an operation.
#include "contract.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <set>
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

std::string quoted(const std::string& s) { return "\"" + s + "\""; }
std::string count(std::uint64_t n) { return std::to_string(n); }
std::string operation_path(const std::string& name) { return "operation/" + name; }

bool is_constant(const Quantity& q) { return q.association == Association::Constant; }
bool has_input_role(const Quantity& q) { return !q.role.empty(); }
bool is_field(const Quantity& q) {
  return q.association == Association::Node || q.association == Association::Cell;
}

// First apply the restrictions specific to a contract. The study owns
// geometry, quantity shapes and the meaning of roles and relationships.
void check_layout(const Study& s) {
  require_model_identity(s.metadata);
  need(s.rows.empty(), "M6",
       "the layout holds " + count(s.rows.size()) +
           " rows; a contract declares quantities and holds no observation",
       "row");
  std::set<std::string> carried;
  for (const Quantity& q : s.quantities) {
    if (is_field(q)) carried.insert(q.support);
  }
  for (const Support& p : s.supports) {
    const std::string path = support_path(p.name);
    need(p.fixed(), "M6",
         path + " is a " + support_kind_name(p) +
             " support; a contract has no rule selecting its geometry, so its supports are fixed",
         path);
    need(!p.site_ids.empty(), "M6", path + " has no site; a contract's support holds sites",
         path);
    need(carried.count(p.name) != 0, "M6",
         path + " carries no field; a contract declares only what it uses", path);
  }
  if (!s.correspondences.empty()) {
    throw Error("M6", "a contract holds no correspondence",
                correspondence_path(s.correspondences[0].name));
  }
  if (!s.mesh_labels.empty()) {
    throw Error("M6", "a contract holds no mesh label", mesh_label_path(s.mesh_labels[0].name));
  }
  need(!s.generalisation_group, "M6",
       "a contract names no generalisation group: which rows trained it is not its claim",
       kGeneralisationGroupPath);
  need(!s.attribution, "M6", "a contract is not a prediction and has no attribution",
       "attribution");
  validate(s);

  std::set<std::string> used_axes;
  for (const Quantity& q : s.quantities) {
    const std::string path = quantity_path(q.name);
    used_axes.insert(q.axes.begin(), q.axes.end());
    need(!q.round_bits, "M6", path + " declares round_bits, which a contract does not carry", path);
    if (!has_input_role(q)) continue;
    need(q.lower && q.upper, "M6",
         path + " declares the role " + quoted(q.role) +
             " without limits; a contract's input declares its domain",
         path);
  }
  for (const RowLabel& l : s.labels) {
    need(l.role == kCategoricalRole, "M6",
         label_path(l.name) + " has the role " + quoted(l.role) +
             "; a contract's row labels are categorical inputs",
         label_path(l.name));
  }
  for (const Axis& a : s.axes) {
    need(used_axes.count(a.name) != 0, "M6",
         axis_path(a.name) + " is used by no quantity; a contract declares only what it uses",
         axis_path(a.name));
  }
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

// What an operation takes, by name: an input quantity, a field or a
// categorical row label of the layout. Never a row result or a constant.
// Whether a field taken here is also given is decided once every operation
// is read.
void check_input(const Study& layout, const std::string& name, const std::string& path) {
  if (const Quantity* q = layout.find_quantity(name)) {
    need(q->association != Association::Row || has_input_role(*q), "M6",
         quantity_path(name) + " is a result; a result is never an input, so operations do not "
                               "chain",
         path);
    need(!is_constant(*q), "M6",
         quantity_path(name) + " is a constant; an operation takes declared inputs only", path);
    return;
  }
  need(layout.find_label(name) != nullptr, "M6",
       "the layout has no input or row label " + quoted(name), path);
}

void check_operation(const Study& layout, const std::string& name, const Operation& op,
                     std::map<std::string, std::string>& owners, std::set<std::string>& taken,
                     std::uint64_t& bytes) {
  const std::string path = operation_path(name);
  check_name(name, path);
  check_operator(op.type, "M2", path + "/type");
  if (op.repr) {
    const std::string rp = path + "/repr";
    need(op.repr->size() <= kMaxReprBytes, "X11",
         rp + " holds " + count(op.repr->size()) + " bytes; this draft reads at most " +
             count(kMaxReprBytes),
         rp);
    need(!op.repr->empty() && internal::valid_utf8(*op.repr), "M6",
         rp + " is 1 to " + count(kMaxReprBytes) + " bytes of UTF-8 without NUL", rp);
  }

  const std::string ip = path + "/inputs";
  need(!op.inputs.empty(), "M6", path + " takes no input; an operation takes one or more", ip);
  need(op.inputs.size() <= kMaxPorts, "X11",
       path + " takes " + count(op.inputs.size()) + " inputs; this draft reads at most " +
           count(kMaxPorts),
       ip);
  std::set<std::string> own;
  for (const std::string& in : op.inputs) {
    need(own.insert(in).second, "M6", path + " takes " + quoted(in) + " twice", ip);
    check_input(layout, in, ip);
    taken.insert(in);
  }

  const std::string op_out = path + "/outputs";
  need(!op.outputs.empty(), "M6", path + " gives no result; an operation gives one or more",
       op_out);
  need(op.outputs.size() <= kMaxPorts, "X11",
       path + " gives " + count(op.outputs.size()) + " results; this draft reads at most " +
           count(kMaxPorts),
       op_out);
  for (const auto& out : op.outputs) {
    const std::string& result = out.first;
    const Quantity* q = layout.find_quantity(result);
    need(q && !is_constant(*q) && !has_input_role(*q), "M6",
         path + " gives " + quoted(result) + ", which is not a result of the layout", op_out);
    check_name(out.second, op_out);
    const auto owner = owners.emplace(result, name);
    need(owner.second, "M6",
         quoted(result) + " is given by both " + quoted(owner.first->second) + " and " +
             quoted(name) + "; each result has one operation",
         quantity_path(result));
    // The input a derivative is taken with respect to is one the operation
    // takes, never an implicit one.
    const std::string& wrt = q->relation.with_respect_to;
    need(wrt.empty() || own.count(wrt) != 0, "M6",
         quantity_path(result) + " is a derivative with respect to " + quoted(wrt) + ", which " +
             path + " does not take",
         quantity_path(result));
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
  return a.type == b.type && a.repr == b.repr && a.inputs == b.inputs && a.outputs == b.outputs &&
         same_dict(a.numbers, b.numbers, 0);
}

}  // namespace

void validate_contract(const Contract& c) {
  check_layout(c.layout);
  need(!c.operations.empty(), "M6", "a contract holds at least one operation", "operation");
  need(c.operations.size() <= kMaxOperations, "X11",
       "the contract holds " + count(c.operations.size()) +
           " operations; this draft reads at most " + count(kMaxOperations),
       "operation");
  std::map<std::string, std::string> owners;
  std::set<std::string> taken;
  std::uint64_t bytes = 0;
  for (const auto& op : c.operations) {
    check_operation(c.layout, op.first, op.second, owners, taken, bytes);
  }
  // Only the bindings say which way a field is used. Check the complete
  // set so the order of the operations cannot hide a chain.
  for (const Quantity& q : c.layout.quantities) {
    if (is_constant(q)) continue;
    const std::string path = quantity_path(q.name);
    const bool input = taken.count(q.name) != 0;
    const bool result = owners.count(q.name) != 0;
    need(input || result, "M6", path + " is unused by every operation", path);
    need(!(input && result), "M6",
         path + " is both an input and a result; operations cannot feed one another", path);
    if (!q.relation.empty()) {
      need(result && owners.count(q.relation.of) != 0, "M6",
           path + " and the quantity it describes must both be results", path);
    }
  }
  for (const RowLabel& l : c.layout.labels) {
    need(taken.count(l.name) != 0, "M6", label_path(l.name) + " is an input no operation takes",
         label_path(l.name));
  }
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
