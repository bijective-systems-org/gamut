// A round trip for one class of gamut/1 file. This test program owns the
// receipt and the two encodings. Neither library opens the other's files.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include "capi_common.hpp"
#include "legacy.hpp"
#include "notice.hpp"
#include "publish.hpp"
#include "sha256.hpp"
#include "writer.hpp"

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
  if (!std::filesystem::is_regular_file(p)) throw runtime_error("expected a regular file");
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

void write_legacy(ex::Study study, const ex::LegacyPlan& source, const string& path) {
  // The study equals the source's projection, so a support is the one fixed
  // or moving mesh the mapping makes: site and cell IDs are positions, and a
  // cell's site IDs are node numbers. The writer derives its support_id. Its
  // mesh labels are on that support, one code per node or cell position. A
  // moving support's coordinates change per group when it links the group
  // label and per run otherwise.
  auto* mesh = study.supports.empty() ? nullptr : &study.supports.front();
  if (study.supports.size() > 1 ||
      (mesh && (mesh->name != ex::kLegacySupport || mesh->changing()))) {
    throw runtime_error("the draft holds a support gamut/1 cannot restore");
  }
  const bool moving = mesh && mesh->moving();
  const string per = !moving ? "fixed" : mesh->group ? "group:" + *mesh->group : "run";
  auto writer = core::Writer::create(path, source.writer, mesh ? "shared" : "", per);
  try {
    writer->keep_identity(source.file_id, source.created);
    if (mesh) {
      const int axes = static_cast<int>(mesh->dimensions);
      writer->declare_coordinates(mesh->units, DType::Float64, axes);
      core::Geometry g;
      g.n_nodes = static_cast<std::int64_t>(mesh->site_ids.size());
      g.axes = axes;
      // Coordinates that change come with the runs, never with the mesh.
      if (!moving) {
        g.points = core::Column::of(DType::Float64, mesh->points.data(),
                                    static_cast<std::int64_t>(mesh->points.size()));
      }
      if (mesh->cells) {
        g.types = std::move(mesh->cells->types);
        g.offsets = std::move(mesh->cells->offsets);
        g.connectivity = std::move(mesh->cells->node_ids);
      }
      // Mesh labels are declared before the mesh, each at its stored width,
      // and a dictionary is declared only for a label that has one.
      for (auto& l : study.mesh_labels) {
        core::MeshLabel ml;
        ml.name = l.name;
        ml.where = l.association == ex::Association::Cell ? "cell" : "node";
        ml.dtype = l.dtype;
        writer->declare_mesh_label(ml, l.categories);
        g.labels.emplace(l.name, std::move(l.codes));
      }
      writer->set_mesh(g);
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
    // Each catalog instance goes back once, from its own place in the
    // catalog: per run under the row selecting it, per group under the name
    // of the category its ID codes. The catalog is in first-appearance
    // order, which the writer numbers again. Without rows it is empty, and
    // the writer stores no instance.
    if (moving && batch.runs) {
      const std::size_t one = mesh->site_ids.size() * mesh->dimensions;
      const auto instance = [&](std::size_t k) {
        core::Geometry each;
        each.n_nodes = static_cast<std::int64_t>(mesh->site_ids.size());
        each.axes = static_cast<int>(mesh->dimensions);
        each.points = core::Column::of(DType::Float64, mesh->points.data() + k * one,
                                       static_cast<std::int64_t>(one));
        return each;
      };
      if (mesh->group) {
        const auto& names = study.find_label(*mesh->group)->categories;
        for (std::size_t k = 0; k < mesh->instance_ids.size(); ++k) {
          batch.member_geometry.emplace(
              names.at(static_cast<std::size_t>(mesh->instance_ids[k])), instance(k));
        }
      } else {
        for (const std::int64_t k : mesh->selectors) {
          batch.run_geometry.push_back(instance(static_cast<std::size_t>(k)));
        }
      }
      std::vector<double>().swap(mesh->points);  // the batch now holds the positions
    }
    if (batch.runs) writer->add_runs(batch);
    writer->close();
  } catch (...) {
    writer->abandon(true);
    throw;
  }
}

int run(int argc, char** argv) {
  const string command = argc > 1 ? argv[1] : "";
  const bool inspect = command == "inspect" && argc == 3;
  const bool lift = command == "lift" && argc == 5;
  const bool restore = command == "restore" && argc == 7;
  if (!inspect && !lift && !restore) {
    std::cerr << "usage: exchange_migrate inspect SOURCE\n"
                 "       exchange_migrate lift SOURCE NEW_DRAFT NEW_ID\n"
                 "       exchange_migrate restore SOURCE DRAFT NEW_COPY SOURCE_SHA256 DRAFT_SHA256\n";
    return 1;
  }

  core::DeliverNotices notices;
  core::Lock lock(core::hdf5_mutex());
  const string source = argv[2];
  const Stamp original = stamp(source);
  if (restore && original.digest != argv[5]) throw runtime_error("source differs from receipt");
  auto plan = ex::inspect_legacy(source);
  for (const auto& item : plan.items) {
    std::cout << item.status << '\t' << field(item.path) << '\t' << field(item.attribute)
              << '\t' << field(item.detail) << '\n';
  }
  if (!plan.study) return 2;
  record("source_bytes", original);
  auto& expected = *plan.study;
  const auto& old_id = plan.file_id;
  std::cout << "legacy\t" << field(old_id) << '\t' << field(plan.writer)
            << '\t' << field(plan.created) << '\n';
  if (inspect) return 0;

  const string draft = argv[3];
  Stamp projection;
  ex::Study actual;
  if (restore) {
    projection = stamp(draft);
    if (projection.digest != argv[6]) throw runtime_error("draft differs from receipt");
    actual = ex::read_study(draft);
  }
  const string new_id = lift ? argv[4] : actual.metadata.file_id.value_or("");
  if (new_id.empty() || new_id == old_id) throw runtime_error("the draft needs its own file ID");
  std::cout << "draft_id\t" << field(new_id) << '\n';
  expected.metadata.file_id = new_id;
  ex::validate(expected);
  if (restore) {
    if (!ex::same_study(actual, expected)) throw runtime_error("draft differs from source study");
    expected.metadata.file_id.reset();
  }

  // Compare the closed file and bind its bytes before taking the output
  // path. Inputs must stay immutable for the duration of the command.
  Stamp output;
  char note[1024]{};
  auto write = [&](const string& staged) {
    if (lift) {
      ex::write_fresh(expected, staged);
    } else {
      // Release the verified draft before reading the staged copy.
      write_legacy(std::move(actual), plan, staged);
    }
  };
  auto matches = [&](const string& staged) {
    output = stamp(staged);
    if (lift) return ex::same_study(ex::read_study(staged), expected);
    auto back = ex::inspect_legacy(staged);
    return back.study && back.file_id == old_id && back.writer == plan.writer &&
           back.created == plan.created && back.support_id == plan.support_id &&
           back.round_widths == plan.round_widths && ex::same_study(*back.study, expected);
  };
  if (!std::cout.flush()) throw runtime_error("cannot write the migration report");
  ex::publish_checked(lift ? draft : argv[4], note, sizeof(note), write, matches);
  if (*note) std::cerr << note << '\n';
  record("draft_bytes", lift ? output : projection);
  if (restore) record("copy_bytes", output);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const int status = run(argc, argv);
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
