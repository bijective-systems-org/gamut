// Receive a study and a model contract, decide whether this application
// evaluates the contract, and apply it to rows of the study.
//
//   exchange_receiver NEW_DIR
//
// The program first plays the producer and writes runs.nc and model.nc in
// NEW_DIR, a new directory it creates.  As the receiver it reads the study
// back exactly, inspects the contract without running anything, asks for
// two rows in its own order, computes example.duct/1 and publishes
// prediction.nc.  The library checks the declarations and publishes; this
// program alone computes.
//
// Exit status: 0 published and read back; 1 no prediction published; 2 a usage
// error; 3 published, but not read back as written.
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gamut/exchange.hpp>

namespace gx = gamut::exchange;

namespace {

const char kMarking[] = "Example data for the design team";
// Row IDs are int64 and stay exact: 2^53 + 1 is not a float64.
const int64_t kLargeRow = (int64_t(1) << 53) + 1;

const std::vector<int64_t> kRows = {7, kLargeRow, 12};
const std::vector<double> kSpeed = {2.5, 4.0, 3.0};   // m/s
const std::vector<double> kWall = {310, 312, 315,     // K, [row, station]
                                   305, 306, 308,
                                   320, 318, 316};

// Text from a file as a terminal shows it without acting on it: printable
// ASCII as is, backslash and every other byte as \xNN.
std::string shown(const std::string& text) {
  std::string out;
  for (const char byte : text) {
    const auto c = static_cast<unsigned char>(byte);
    if (c >= 0x20 && c < 0x7f && c != '\\') {
      out += static_cast<char>(c);
    } else {
      char hex[5];
      std::snprintf(hex, sizeof hex, "\\x%02X", static_cast<unsigned>(c));
      out += hex;
    }
  }
  return out;
}

void notice(const std::string& text) {
  if (!text.empty()) std::printf("  library notice: %s\n", shown(text).c_str());
}

// --- the producer -------------------------------------------------------------

void write_runs(const std::string& path) {
  gx::Study runs;
  runs.set_text("file_id", "duct-runs");
  runs.set_revision(1);
  runs.set_text("marking", kMarking);
  runs.set_rows(kRows);
  runs.add_index_axis("station", 3);
  runs.add_typed_quantity("speed", "m/s", {3}, kSpeed);
  runs.add_typed_quantity("wall", "K", {3, 3}, kWall, {"station"});
  notice(runs.create(path));
}

// A layout of no rows declares what the operation takes, in order, and
// supplies.  The conductances are data only this application interprets.
void write_model(const std::string& path) {
  gx::Study layout;
  layout.set_text("marking", kMarking);
  layout.add_index_axis("station", 3);
  layout.add_typed_quantity("speed", "m/s", {0}, std::vector<double>{});
  layout.declare_input("speed", "condition", 0.5, 50.0);
  layout.add_typed_quantity("wall", "K", {0, 3}, std::vector<double>{}, {"station"});
  layout.declare_input("wall", "condition", 280.0, 500.0);
  layout.add_typed_quantity("heat_flux", "W m-2", {0}, std::vector<double>{});
  gx::Numbers numbers;
  numbers.set_array("conductance", {3}, std::vector<double>{2.0, 1.5, 1.0});
  notice(layout.create_contract(
      "duct-model", 1, {{"cooling", "example.duct/1", {"speed", "wall"}, {{"heat_flux", "flux"}}, &numbers}},
      path));
}

// --- the receiver -------------------------------------------------------------

// The study as written: row IDs, values and units, bit for bit.
bool read_runs(const gx::StudyView& runs) {
  const std::string id = runs.text("file_id").value_or("");
  const std::optional<std::string> marking = runs.text("marking");
  const std::vector<int64_t> rows = runs.rows();
  const gx::Block<double> speed = runs.typed_values<double>("speed");
  const std::string units = runs.describe("speed").units;
  std::printf("study %s revision %" PRId64 ", %zu rows\n", shown(id).c_str(),
              runs.revision().first.value_or(0), rows.size());
  if (marking) std::printf("  marking: %s\n", shown(*marking).c_str());
  for (size_t r = 0; r < rows.size() && r < speed.values.size(); ++r)
    std::printf("  row %" PRId64 ": speed %g %s\n", rows[r], speed.values[r], shown(units).c_str());
  const auto wall = runs.typed_values<double>("wall");
  return id == "duct-runs" && runs.revision().first == 1 && marking == kMarking &&
         rows == kRows && speed.values == kSpeed && units == "m/s" &&
         runs.describe("wall").units == "K" && wall.shape == std::vector<int64_t>{3, 3} &&
         wall.values == kWall;
}

// Whether this application evaluates the contract, decided from its
// declarations alone; if so, the conductances.
std::vector<double> recognize(const gx::Contract& model) {
  const gx::Identity id = model.identity();
  const std::vector<gx::Operation> ops = model.operations();
  std::printf("model %s revision %" PRId64 "\n", shown(id.file_id).c_str(), id.revision);
  for (const gx::Operation& op : ops) std::printf("  operation %s, type %s\n", shown(op.name).c_str(), shown(op.type).c_str());
  const bool known = ops.size() == 1 && ops[0].type == "example.duct/1" &&
                     ops[0].inputs == std::vector<std::string>{"speed", "wall"} &&
                     ops[0].results == std::vector<std::pair<std::string, std::string>>{{"heat_flux", "flux"}};
  if (!known) throw std::runtime_error("unsupported operation; example.duct/1 takes speed and wall");

  const gx::StudyView layout = model.layout();
  const gx::Description wall = layout.describe("wall");
  const std::optional<gx::Input> input = layout.input("wall");
  if (wall.dtype != GAMUT_FLOAT64 || wall.units != "K" || wall.shape() != std::vector<int64_t>{0, 3} ||
      wall.dimensions[1].role != GAMUT_EXCHANGE_AXIS_DIMENSION || !input || !input->bounds)
    throw std::runtime_error("unsupported declaration of wall");
  std::printf("  wall takes 3 temperatures per run, each from %g to %g K\n", input->bounds->first,
              input->bounds->second);

  const gamut::Array<double> conductance = model.numbers(ops[0].name).get_array<double>("conductance");
  if (conductance.shape != std::vector<int64_t>{3}) throw std::runtime_error("invalid conductance data");
  return conductance.values;
}

// heat_flux = speed x sum over stations of conductance x (wall - 300 K), for
// the request's rows in its order.
std::vector<double> evaluate(const gx::Request& request, const std::vector<double>& conductance) {
  const gx::StudyView inputs = request.inputs();
  const gx::Block<double> speed = inputs.typed_values<double>("speed");
  const gx::Block<double> wall = inputs.typed_values<double>("wall");
  const int64_t n = inputs.row_count();
  if (speed.shape != std::vector<int64_t>{n} || wall.shape != std::vector<int64_t>{n, 3})
    throw std::runtime_error("the request does not match the recognized model");
  std::vector<double> flux;
  for (size_t r = 0; r < static_cast<size_t>(n); ++r) {
    double sum = 0;
    for (size_t k = 0; k < 3; ++k) sum += conductance[k] * (wall.values[3 * r + k] - 300.0);
    flux.push_back(speed.values[r] * sum);
  }
  return flux;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fputs("usage: exchange_receiver NEW_DIR\n", stderr);
    return 2;
  }
  const std::filesystem::path dir = argv[1];
  std::error_code ec;
  if (!std::filesystem::create_directory(dir, ec)) {
    std::fprintf(stderr, "exchange_receiver: %s\n",
                 ec ? ec.message().c_str() : "choose a new directory; an existing one is never reused");
    return 2;
  }
  const std::string runs_path = (dir / "runs.nc").string();
  const std::string model_path = (dir / "model.nc").string();
  const std::string result_path = (dir / "prediction.nc").string();

  bool published = false;
  try {
    write_runs(runs_path);
    write_model(model_path);

    const gx::Study runs = gx::open(runs_path);
    if (!read_runs(runs)) throw std::runtime_error("the study did not read back as written");
    std::puts("read back exactly");
    const gx::Contract model = gx::open_contract(model_path);
    const std::vector<double> conductance = recognize(model);

    // The rows and their order are this program's choice.
    const gx::Request request = model.prepare_request(runs, {12, kLargeRow}, "duct-flux", 1);
    const std::vector<int64_t> rows = request.rows();
    const std::vector<double> flux = evaluate(request, conductance);
    // The answer states its own shape and units; the library compares them
    // with the contract before it reads a value.
    const gx::Answer answer{"heat_flux", "W m-2", {{GAMUT_EXCHANGE_ROW_DIMENSION, "row", int64_t(rows.size())}},
                            {}, flux};
    const std::string said = request.publish(rows, {answer}, result_path);
    published = true;
    notice(said);

    const gx::Study result = gx::open(result_path);
    const std::optional<gx::Attribution> claim = result.attribution();
    const gx::Block<double> read = result.typed_values<double>("heat_flux");
    if (!claim || result.rows() != rows || read.values != flux)
      throw std::runtime_error("the prediction did not read back as written");
    std::printf("prediction duct-flux revision 1, rows in the requested order\n");
    for (size_t r = 0; r < rows.size(); ++r)
      std::printf("  row %" PRId64 ": heat_flux %g W m-2\n", rows[r], read.values[r]);
    // The attribution is this program's claim; no reader verifies it.
    std::printf("  claims model %s revision %" PRId64 ", query %s revision %" PRId64 "\n",
                shown(claim->model.file_id).c_str(), claim->model.revision, shown(claim->query.file_id).c_str(),
                claim->query.revision);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "exchange_receiver: %s%s\n", published ? "prediction published, but " : "no prediction published: ",
                 shown(e.what()).c_str());
    return published ? 3 : 1;
  }
  return 0;
}
