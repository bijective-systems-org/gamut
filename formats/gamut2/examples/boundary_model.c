/* Two boundary fields and a wall profile all have length three.
 * Only the fields have site IDs. No model software is needed to read them. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "gamut/exchange.h"

static int write_model(gamut_exchange* s, gamut_tree* data, const char* path, gamut_error* err) {
  const int64_t inlet[] = {INT64_C(9007199254740993), 7, 31};
  const int64_t outlet[] = {81, 14, 62};
  const double in_xy[] = {0, 0, 0, 0.5, 0, 1};
  const double out_xy[] = {2, 0, 2, 0.5, 2, 1};
  const double positions[] = {0.25, 1, 1.75};
  const uint8_t calibration[] = {0, 128, 255};
  const int64_t shape[] = {3};
  const char* axes[] = {"station"};
  const char* inputs[] = {"T_in", "wall", "speed"};
  const char* results[] = {"heat_flux", "T_out"};
  const char* keys[] = {"flux", "temperature"};
  const gamut_exchange_operation op = {
      "cooling", "example.boundary/1", NULL, inputs, 3, results, keys, 2, data};
  const gamut_exchange_contract_spec spec = {s, "duct-boundary", 1, 0, 0, &op, 1};

  return gamut_exchange_set_text(s, "marking", "Example for the design team", err) ||
         gamut_exchange_add_support(s, "inlet", "m", inlet, 3, in_xy, 6, err) ||
         gamut_exchange_add_support(s, "outlet", "m", outlet, 3, out_xy, 6, err) ||
         gamut_exchange_add_coordinate_axis(s, "station", "m", positions, 3, err) ||
         gamut_exchange_add_quantity(s, "T_in", "K", "inlet", NULL, 0, err) ||
         gamut_exchange_add_quantity_on_axes(s, "wall", "K", NULL, axes, 1, NULL, 0, err) ||
         gamut_exchange_declare_input(s, "wall", "condition", 1, 280, 500, err) ||
         gamut_exchange_add_quantity(s, "speed", "m/s", NULL, NULL, 0, err) ||
         gamut_exchange_declare_input(s, "speed", "condition", 1, 1, 50, err) ||
         gamut_exchange_add_quantity(s, "T_out", "K", "outlet", NULL, 0, err) ||
         gamut_exchange_add_quantity(s, "heat_flux", "W m-2", NULL, NULL, 0, err) ||
         gamut_tree_set_int(data, "order", 2, err) ||
         gamut_tree_set_array(data, "calibration", GAMUT_UINT8, calibration, 3, 1, shape, err) ||
         gamut_exchange_create_contract(&spec, path, err);
}

/* Follow a field to its support. Never match two fields by length. */
static int show_sites(const gamut_exchange* s, const char* field, const char* expected,
                      gamut_error* err) {
  int64_t index, n, ids[3];
  char name[GAMUT_EXCHANGE_NAME_SIZE];
  if (gamut_exchange_find(s, GAMUT_EXCHANGE_QUANTITIES, field, &index, err) ||
      gamut_exchange_quantity_info(s, index, NULL, 0, NULL, 0, name, sizeof name, NULL, NULL, err) ||
      strcmp(name, expected) ||
      gamut_exchange_find(s, GAMUT_EXCHANGE_SUPPORTS, name, &index, err) ||
      gamut_exchange_support(s, index, NULL, 0, NULL, 0, &n, err) || n != 3 ||
      gamut_exchange_support_sites(s, index, ids, 3, NULL, 0, err)) return 1;
  printf("%s on %s sites %" PRId64 ", %" PRId64 ", %" PRId64 "\n",
         field, expected, ids[0], ids[1], ids[2]);
  return 0;
}

int main(int argc, char** argv) {
  gamut_error err = {0};
  gamut_exchange* s = NULL;
  gamut_tree* data = NULL;
  gamut_exchange_contract* model = NULL;
  const gamut_exchange_contract_spec* view = NULL;
  if (argc != 2) {
    fputs("usage: exchange_boundary_model NEW_FILE\n", stderr);
    return 2;
  }
  const int failed = gamut_exchange_new(&s, &err) || gamut_tree_new(&data, &err) ||
                     write_model(s, data, argv[1], &err);
  gamut_tree_free(data);
  gamut_exchange_release(s);
  if (failed) {
    if (err.rule[0])
      fprintf(stderr, "The boundary model was refused under rule %s.\n", err.rule);
    else
      fputs("Could not write the boundary model. Choose a new file in a writable folder.\n", stderr);
    return 1;
  }
  if (err.message[0]) fputs("The model was published with a cleanup notice.\n", stderr);
  const int unreadable = gamut_exchange_open_contract(argv[1], &model, &err) ||
                         gamut_exchange_contract_view(model, &view, &err) ||
                         show_sites(view->layout, "T_in", "inlet", &err) ||
                         show_sites(view->layout, "T_out", "outlet", &err);
  gamut_exchange_contract_release(model);
  if (unreadable) fputs("The file was written but its boundaries could not be confirmed.\n", stderr);
  return unreadable ? 3 : 0;
}
