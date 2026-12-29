// A round trip for supported gamut/1 studies and models. The tool owns the
// receipt and the two encodings. Neither library opens the other's files.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "legacy.hpp"
#include "notice.hpp"
#include "publish.hpp"
#include "sha256.hpp"
#include "writer.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

namespace core = gamut_core::internal;
namespace ex = gamut_core::exchange;
using gamut_core::DType;
using std::runtime_error;
using std::string;

// Tab-separated records. Escape even names from private groups, which
// need not be UTF-8 and can contain a tab, a newline or a literal '%'.
string field(const string& text) {
  static constexpr char digits[] = "0123456789ABCDEF";
  string out;
  for (char c : text) {
    auto b = static_cast<unsigned char>(c);
    if (b >= 32 && b < 127 && c != '%') {
      out += c;
    } else {
      out += '%';
      out += digits[b >> 4];
      out += digits[b & 15];
    }
  }
  return out;
}

struct Stamp {
  std::uintmax_t bytes = 0;
  string digest;
};

Stamp stamp(const string& path) {
  const auto p = std::filesystem::u8path(path);
  if (!std::filesystem::is_regular_file(p)) throw runtime_error("\"" + path + "\" is not a file");
  std::ifstream in(p, std::ios::binary);
  gamut_core::Sha256 hash;
  Stamp result;
  char block[65536];
  while (in) {
    in.read(block, sizeof(block));
    const auto count = static_cast<std::size_t>(in.gcount());
    hash.update(block, count);
    result.bytes += count;
  }
  if (!in.eof() || in.bad()) throw runtime_error("could not read the entire file");
  result.digest = hash.hex();
  return result;
}

void record(const char* kind, const Stamp& file) {
  std::cout << kind << '\t' << file.bytes << '\t' << file.digest << '\n';
}

// A changing mesh numbers sites and cells from zero in each instance.
// Only the offsets into the concatenated connectivity need rebasing.
template <class T>
std::vector<T> portion(const std::vector<T>& v, ex::Segment span) {
  const auto begin = v.begin() + static_cast<std::ptrdiff_t>(span.first);
  return {begin, begin + static_cast<std::ptrdiff_t>(span.count)};
}

core::Geometry geometry_at(const ex::Study& study, const ex::Support& mesh, std::size_t k) {
  core::Geometry g;
  const std::size_t d = mesh.dimensions;
  const auto sites_per_mesh = mesh.site_ids.size();
  const ex::Segment sites = mesh.changing()
                                ? ex::instance_sites(mesh, k)
                                : ex::Segment{k * sites_per_mesh, sites_per_mesh};
  g.axes = static_cast<int>(d);
  g.n_nodes = static_cast<std::int64_t>(sites.count);
  g.points = core::Column::of(DType::Float64, mesh.points.data() + d * sites.first,
                              static_cast<std::int64_t>(d * sites.count));
  if (mesh.moving()) return g;  // the writer already has the shared mesh
  ex::Segment cells{};
  if (mesh.cells) {
    cells = ex::instance_cells(mesh, k);
    const auto& c = *mesh.cells;
    g.types = portion(c.types.held(), cells);
    g.offsets = portion(c.offsets.held(), {cells.first, cells.count + 1});
    const auto first = g.offsets.front();
    const auto count = g.offsets.back() - first;
    g.connectivity = portion(c.node_ids.held(), {static_cast<std::size_t>(first),
                                          static_cast<std::size_t>(count)});
    for (auto& offset : g.offsets) offset -= first;
  }
  for (const auto& l : study.mesh_labels) {
    const auto span = l.association == ex::Association::Cell ? cells : sites;
    g.labels.emplace(l.name, portion(l.codes.held(), span));
  }
  return g;
}

ex::Study& layout(ex::Projection& p) {
  if (auto* study = std::get_if<ex::Study>(&p)) return *study;
  return std::get<ex::Contract>(p).layout;
}

ex::Projection read_target(const string& path, const ex::Projection& expected) {
  if (std::holds_alternative<ex::Study>(expected)) return ex::read_study(path);
  return ex::read_contract(path);
}

bool same(const ex::Projection& a, const ex::Projection& b) {
  if (a.index() != b.index()) return false;
  if (const auto* s = std::get_if<ex::Study>(&a)) {
    return ex::same_study(*s, std::get<ex::Study>(b));
  }
  return ex::same_contract(std::get<ex::Contract>(a), std::get<ex::Contract>(b));
}

void write_legacy(ex::Projection actual, const ex::LegacyPlan& source, const string& path) {
  auto& study = layout(actual);
  const auto* model = std::get_if<ex::Contract>(&actual);
  // The study matches the source's projection. Its site and cell IDs are
  // local positions, and each instance is present in first-use order.
  auto* mesh = study.supports.empty() ? nullptr : &study.supports.front();
  if (study.supports.size() > 1 || (mesh && mesh->name != ex::kLegacySupport)) {
    throw runtime_error("the target holds a support gamut/1 cannot restore");
  }
  const string kind = !mesh ? "" : mesh->changing() ? "changing" : "shared";
  const string per = !mesh || mesh->fixed() ? "fixed" : mesh->group ? "group:" + *mesh->group : "run";
  auto writer = model ? core::Writer::create_model(path, source.writer, kind, per)
                      : core::Writer::create(path, source.writer, kind, per);
  try {
    writer->keep_identity(source.file_id, source.created);
    if (mesh) {
      const int axes = static_cast<int>(mesh->dimensions);
      writer->declare_coordinates(mesh->units, DType::Float64, axes);
      for (const auto& l : study.mesh_labels) {
        core::MeshLabel ml;
        ml.name = l.name;
        ml.where = l.association == ex::Association::Cell ? "cell" : "node";
        ml.dtype = l.dtype;
        writer->declare_mesh_label(ml, l.categories);
      }
      if (!mesh->changing()) {
        core::Geometry g;
        g.n_nodes = static_cast<std::int64_t>(mesh->site_ids.size());
        g.axes = axes;
        if (mesh->fixed()) {
          g.points = core::Column::of(DType::Float64, mesh->points.data(),
                                      static_cast<std::int64_t>(mesh->points.size()));
        }
        if (mesh->cells) {
          g.types = std::move(mesh->cells->types);
          g.offsets = std::move(mesh->cells->offsets);
          g.connectivity = std::move(mesh->cells->node_ids);
        }
        for (auto& l : study.mesh_labels) g.labels.emplace(l.name, std::move(l.codes));
        writer->set_mesh(g);
      }
    }
    if (study.metadata.marking) {
      writer->set_attribute("portion_marking", *study.metadata.marking);
    }
    const auto& m = study.metadata;
    if (m.title) writer->set_attribute("title", *m.title);
    if (m.license) writer->set_attribute("license", *m.license);
    if (m.source) writer->set_attribute("source", *m.source);
    if (m.references) writer->set_attribute("references", *m.references);
    // Each keyed note in its own type; its key names nothing else.
    for (const auto& note : m.keyed_notes) {
      writer->set_note(note.first, ex::note_attribute(note.second));
    }
    core::Batch batch;
    batch.runs = static_cast<std::int64_t>(study.rows.size());
    batch.ids = study.rows;
    for (const auto& l : study.labels) {
      writer->declare_label(l.name, l.role, l.categories, l.dtype);
      if (batch.runs) {
        batch.values.emplace(l.name, core::Column::of(DType::Int64, l.codes.data(), batch.runs));
      }
    }
    if (study.generalisation_group) {
      writer->set_generalisation_group(*study.generalisation_group);
    }
    for (const auto& q : study.quantities) {
      const DType type = q.values.dtype();
      if (q.association == ex::Association::Constant) {
        core::Constant c;
        c.name = q.name;
        c.units = q.units;
        c.dtype = type;
        if (type == DType::Int64) c.i = q.values.as<std::int64_t>()->front();
        if (type == DType::Float32) c.f = q.values.as<float>()->front();
        if (type == DType::Float64) c.f = q.values.as<double>()->front();
        writer->set_constant(c);
        continue;
      }
      if (q.role.empty()) {
        core::Result r;
        r.name = q.name;
        r.where = q.association == ex::Association::Node   ? "node"
                  : q.association == ex::Association::Cell ? "cell"
                                                           : "scalar";
        r.units = q.units;
        r.dtype = type;
        r.relation.of = q.relation.of;
        r.relation.statistic = q.relation.statistic;
        r.relation.q = q.relation.q;
        r.relation.method = q.relation.method;
        r.relation.with_respect_to = q.relation.with_respect_to;
        // The component as lifted; no coordinate derivative is restored.
        r.vector = q.component.vector;
        r.axis = q.component.axis;
        // The study already matches the original. Restore the attribute
        // width without asking the writer to round the values again.
        if (q.round_bits) {
          r.rounding = core::RoundDeclaration{*q.round_bits, source.round_widths.at(q.name)};
        }
        if (model) {
          // Validation requires exactly one binding for each result.
          for (const auto& entry : model->operations) {
            const auto& outputs = entry.second.outputs;
            const auto producer = outputs.find(q.name);
            if (producer == outputs.end()) continue;
            r.model = entry.first;
            r.output = producer->second;
            break;
          }
        }
        writer->declare_result(r);
      } else if (q.axes.empty()) {
        writer->declare_parameter(
            {q.name, q.role, q.units, type, q.lower, q.upper, q.run_group.value_or("")});
      } else {
        const auto length = static_cast<std::int64_t>(study.find_axis(q.axes.front())->size());
        writer->declare_array({q.name, q.role, q.units, type, length, q.lower, q.upper});
      }
      if (batch.runs) {
        q.values.visit([&](const auto& values) {
          const auto n = static_cast<std::int64_t>(values.size());
          batch.values.emplace(q.name, core::Column::of(type, values.data(), n));
        });
      }
    }
    // Let the original writer number each group once in first-use
    // order. Each instance contributes its geometry exactly once.
    if (mesh && !mesh->fixed() && batch.runs) {
      if (mesh->group) {
        const auto& names = study.find_label(*mesh->group)->categories;
        for (std::size_t k = 0; k < mesh->instance_ids.size(); ++k) {
          batch.member_geometry.emplace(
              names.at(static_cast<std::size_t>(mesh->instance_ids[k])), geometry_at(study, *mesh, k));
        }
      } else {
        for (const std::int64_t k : mesh->selectors) {
          batch.run_geometry.push_back(geometry_at(study, *mesh, static_cast<std::size_t>(k)));
        }
      }
      mesh->points = {};  // the batch now holds the positions
    }
    if (model) {
      for (const auto& entry : model->operations) {
        const auto& op = entry.second;
        writer->add_model(entry.first, op.type, op.inputs, op.numbers, op.repr.value_or(""));
      }
    }
    if (batch.runs) writer->add_runs(batch);
    writer->close();
  } catch (...) {
    writer->abandon(true);
    throw;
  }
}

// The program's arguments in UTF-8, after its own name.
std::vector<string> arguments(int argc, char** argv) {
#if defined(_WIN32)
  // Those main gets are in the system's code page, which lacks most letters.
  (void)argc;
  (void)argv;
  int count = 0;
  wchar_t** wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
  if (wide == nullptr) throw runtime_error("cannot read the command line");
  std::vector<string> out;
  for (int i = 1; i < count; ++i) out.push_back(std::filesystem::path(wide[i]).u8string());
  ::LocalFree(wide);
  return out;
#else
  return argc > 1 ? std::vector<string>(argv + 1, argv + argc) : std::vector<string>();
#endif
}

int run(std::vector<string> args) {
  // For the tests of restoring what the program of Gamut 3.0 lifted. A file for its reader is
  // lifted and then written by gamut repack.
  if (args.size() >= 2 && args[0] == "--for-reader") {
    if (args[1] != "3.0" && args[1] != "3.1") throw runtime_error("--for-reader is 3.0 or 3.1");
    ex::set_writing_version(args[1] == "3.0" ? ex::Version::V3_0 : ex::Version::V3_1);
    args.erase(args.begin(), args.begin() + 2);
  }
  const string command = args.empty() ? "" : args[0];
  const bool inspect = command == "inspect" && args.size() == 2;
  const bool lift = command == "lift" && args.size() == 4;
  const bool restore = command == "restore" && args.size() == 6;
  if (!inspect && !lift && !restore) {
    std::cerr << "usage: exchange_migrate inspect SOURCE\n"
                 "       exchange_migrate lift SOURCE NEW_TARGET NEW_ID\n"
                 "       exchange_migrate restore SOURCE TARGET NEW_COPY SOURCE_SHA256 TARGET_SHA256\n";
    return 1;
  }

  core::DeliverNotices notices;
  core::Lock lock(core::hdf5_mutex());
  const string source = args[1];
  const Stamp original = stamp(source);
  if (restore && original.digest != args[4]) throw runtime_error("source differs from receipt");
  auto plan = ex::inspect_legacy(source);
  for (const auto& item : plan.items) {
    std::cout << item.status << '\t' << field(item.path) << '\t' << field(item.attribute)
              << '\t' << field(item.detail) << '\n';
  }
  if (!plan.projection) {   // said on the terminal too: the list above often goes to a file
    std::size_t blocked = 0;
    for (const auto& item : plan.items) blocked += string(item.status) == "blocked";
    std::cerr << "exchange_migrate: " << (inspect ? "this file cannot be converted" : "nothing was written")
              << ": " << blocked << (blocked == 1 ? " item is" : " items are")
              << " blocked; each line marked blocked says why\n";
    return 2;
  }
  record("source_bytes", original);
  auto& expected = *plan.projection;
  const auto& old_id = plan.file_id;
  std::cout << "legacy\t" << field(old_id) << '\t' << field(plan.writer)
            << '\t' << field(plan.created) << '\n';
  if (inspect) return 0;

  const string target = args[2];
  Stamp projection;
  ex::Projection actual;
  if (restore) {
    projection = stamp(target);
    if (projection.digest != args[5]) throw runtime_error("target differs from receipt");
    actual = read_target(target, expected);
  }
  const string new_id = lift ? args[3] : layout(actual).metadata.file_id.value_or("");
  if (new_id.empty() || new_id == old_id) throw runtime_error("the target needs its own file ID");
  std::cout << "target_id\t" << field(new_id) << '\n';
  layout(expected).metadata.file_id = new_id;
  if (const auto* c = std::get_if<ex::Contract>(&expected)) ex::validate_contract(*c);
  else ex::validate(std::get<ex::Study>(expected));
  if (restore) {
    // A target for 3.0 cannot say which quantities are results.
    ex::Projection held = expected;
    if (layout(actual).version == ex::Version::V3_0) {
      for (ex::Quantity& q : layout(held).quantities) q.result = false;
    }
    if (!same(actual, held)) {
      throw runtime_error(std::holds_alternative<ex::Contract>(expected)
                              ? "target differs from source model"
                              : "target differs from source study");
    }
    layout(expected).metadata.file_id.reset();
  }

  if (lift) {
    const std::string gone = ex::left_out(layout(expected), ex::writing_version(),
                                          std::holds_alternative<ex::Contract>(expected));
    if (!gone.empty()) std::cerr << "exchange_migrate: " << gone << '\n';
    std::visit([](auto& content) { content = ex::prepared(std::move(content), ex::writing_version()); },
               expected);
  }

  // Compare the closed file and bind its bytes before taking the output
  // path. Inputs must stay immutable for the duration of the command.
  Stamp output;
  char note[1024]{};
  auto write = [&](const string& staged) {
    if (lift) {
      std::visit([&](const auto& content) { ex::write_fresh(content, staged, ex::WriteOptions()); }, expected);
    } else {
      // Release the verified target before reading the staged copy.
      write_legacy(std::move(actual), plan, staged);
    }
  };
  auto matches = [&](const string& staged) {
    output = stamp(staged);
    if (lift) return same(read_target(staged, expected), expected);
    auto back = ex::inspect_legacy(staged);
    return back.projection && back.file_id == old_id && back.writer == plan.writer &&
           back.created == plan.created && back.support_id == plan.support_id &&
           back.round_widths == plan.round_widths && same(*back.projection, expected);
  };
  if (!std::cout.flush()) throw runtime_error("cannot write the migration report");
  ex::publish_checked(lift ? target : args[3], note, sizeof(note), write, matches);
  if (*note) std::cerr << note << '\n';
  record("target_bytes", lift ? output : projection);
  if (restore) record("copy_bytes", output);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const int status = run(arguments(argc, argv));
    if (!std::cout.flush()) {
      std::cerr << "incomplete report, check the destination before retrying\n";
      return 1;
    }
    return status;
  } catch (const std::exception& e) {
    std::cerr << core::shown_text(e.what()) << '\n';
    return 1;
  }
}
