/* What does a wall heat flux model need from each run?
 * Write the declaration, close the layout and ask the file. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "gamut/exchange.h"

static int write_model(gamut_exchange* layout, const char* path, gamut_error* err) {
  const char* axes[] = {"station"};
  const char* inputs[] = {"speed", "wall"};
  const char* results[] = {"heat_flux"};
  const char* outputs[] = {"flux"};
  const gamut_exchange_operation fit = {
      "cooling", "example.duct/1", NULL, inputs, 2, results, outputs, 1, NULL};
  const gamut_exchange_contract_spec spec = {layout, "duct-model", 1, 0, 0, &fit, 1};

  /* Three temperatures per row. The model itself holds no observations. */
  return gamut_exchange_add_index_axis(layout, "station", 3, err) ||
         gamut_exchange_add_quantity(layout, "speed", "m/s", NULL, NULL, 0, err) ||
         gamut_exchange_declare_input(layout, "speed", "condition", 1, 1, 50, err) ||
         gamut_exchange_add_quantity_on_axes(layout, "wall", "K", NULL, axes, 1, NULL, 0, err) ||
         gamut_exchange_declare_input(layout, "wall", "condition", 1, 280, 500, err) ||
         gamut_exchange_add_quantity(layout, "heat_flux", "W m-2", NULL, NULL, 0, err) ||
         gamut_exchange_create_contract(&spec, path, err);
}

/* A recipient can check the profile before choosing any evaluator. */
static int describe_wall(const gamut_exchange_contract_spec* spec, gamut_error* err) {
  const gamut_exchange* layout = spec->layout;
  const gamut_exchange_operation* op = &spec->operations[0];
  int64_t index, width, rank;
  int declared, bounded, role;
  double low, high;
  char units[GAMUT_EXCHANGE_NAME_SIZE], axis[GAMUT_EXCHANGE_NAME_SIZE];
  if (spec->n_operations != 1 || strcmp(op->type, "example.duct/1") ||
      op->n_inputs != 2 || strcmp(op->inputs[0], "speed") || strcmp(op->inputs[1], "wall") ||
      op->n_outputs != 1 || strcmp(op->results[0], "heat_flux") || strcmp(op->outputs[0], "flux")) {
    return 1;
  }
  if (gamut_exchange_find(layout, GAMUT_EXCHANGE_QUANTITIES, "wall", &index, err) ||
      gamut_exchange_quantity_info(layout, index, NULL, 0, units, sizeof units, NULL, 0,
                                   &rank, NULL, err) || rank != 2 ||
      gamut_exchange_quantity_input(layout, index, &declared, NULL, 0, &bounded, &low, &high, err) ||
      gamut_exchange_quantity_dimension(layout, index, 1, &role, axis, sizeof axis, &width, err)) {
    return 1;
  }
  if (width != 3 || !declared || !bounded || strcmp(units, "K") || role != GAMUT_EXCHANGE_AXIS_DIMENSION ||
      strcmp(axis, "station")) return 1;
  printf("wall takes %" PRId64 " temperatures per run, each from %g to %g K.\n", width, low, high);
  return 0;
}

int main(int argc, char** argv) {
  gamut_exchange* layout = NULL;
  gamut_exchange_contract* model = NULL;
  const gamut_exchange_contract_spec* view = NULL;
  gamut_error err = {0};
  if (argc != 2) {
    fputs("usage: exchange_model_inputs NEW_FILE\n", stderr);
    return 2;
  }
  const int failed = gamut_exchange_new(&layout, &err) || write_model(layout, argv[1], &err);
  gamut_exchange_release(layout);
  if (failed) {
    fputs("Could not create the model. Use a new file in a writable folder.\n", stderr);
    return 1;
  }
  if (err.message[0]) fputs("The model was published with a cleanup notice.\n", stderr);
  const int unreadable = gamut_exchange_open_contract(argv[1], &model, &err) ||
                         gamut_exchange_contract_view(model, &view, &err) ||
                         describe_wall(view, &err);
  gamut_exchange_contract_release(model);
  if (unreadable) fputs("The file was written but its inputs could not be confirmed.\n", stderr);
  return unreadable ? 3 : 0;
}
