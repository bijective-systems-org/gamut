/* Evaluates a gamut-draft/2 model file for rows of a query study file and
 * writes the prediction to a new study file (experimental/exchange/SPEC.md
 * sections 7 and 8), through the experimental C interface alone.
 *
 *   evaluate_model MODEL QUERY RESULT RESULT_ID RESULT_REVISION ROW_ID [ROW_ID...]
 *
 * Every choice is the caller's: the rows, their order, and the new study's
 * identity.  The program prints what the model and the query declare,
 * markings included. The library prepares the request. This example
 * evaluates example.affine/1 and returns the answers for the library
 * to check and write.
 * Text from a file or the command line reaches the terminal only through
 * put_text, which never passes a control byte on.
 *
 * Exit status: 0 published and read back; 1 not published; 2 a usage error;
 * 3 published, but the prediction could not be read back or has no
 * attribution. */
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gamut/exchange.h"

static const char kUsage[] =
    "usage: evaluate_model MODEL QUERY RESULT RESULT_ID RESULT_REVISION ROW_ID [ROW_ID...]\n"
    "  evaluates the model file MODEL for one or more rows of the study file QUERY,\n"
    "  named by ROW_ID in the order given, and writes the prediction to the new\n"
    "  study file RESULT under the identity RESULT_ID, revision RESULT_REVISION\n";

/* Large enough for any marking; one buffer, used for one marking at a time. */
static char marking[GAMUT_EXCHANGE_TEXT_SIZE];

/* Writes text as a terminal shows it without acting on it: printable ASCII
 * as is, and backslash and every other byte (control bytes, ESC, DEL, the
 * bytes of non-ASCII UTF-8) as \xNN.  Every name, marking, message and
 * argument this program prints goes through it. */
static void put_text(FILE* f, const char* text) {
  const unsigned char* p;
  for (p = (const unsigned char*)text; *p != '\0'; ++p) {
    if (*p >= 0x20 && *p < 0x7f && *p != '\\') {
      fputc(*p, f);
    } else {
      fprintf(f, "\\x%02X", (unsigned)*p);
    }
  }
}

static void report(const char* what, const gamut_error* err) {
  fprintf(stderr, "evaluate_model: %s", what);
  if (err->rule[0] != '\0') {
    fputs(" [", stderr);
    put_text(stderr, err->rule);
    fputc(']', stderr);
  }
  if (err->path[0] != '\0') {
    fputs(" at ", stderr);
    put_text(stderr, err->path);
  }
  fputs(": ", stderr);
  put_text(stderr, err->message);
  fputc('\n', stderr);
}

static int not_an_integer(const char* label, const char* arg) {
  fprintf(stderr, "evaluate_model: %s \"", label);
  put_text(stderr, arg);
  fprintf(stderr, "\" is not a 64-bit integer\n%s", kUsage);
  return 2;
}

/* A whole decimal integer; 0 when `text` is not one or is out of range. */
static int parse_int64(const char* text, int64_t* out) {
  char* end = NULL;
  long long value;
  errno = 0;
  value = strtoll(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0') return 0;
  *out = (int64_t)value;
  return 1;
}

static void print_marking(int present) {
  if (!present) return;
  fputs("  marking: ", stdout);
  put_text(stdout, marking);
  fputc('\n', stdout);
}

static int print_port(const gamut_exchange_model* m, int which, const char* label,
                      gamut_error* err) {
  char quantity[GAMUT_EXCHANGE_NAME_SIZE];
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  char support[GAMUT_EXCHANGE_NAME_SIZE];
  char support_units[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t n_sites = 0;
  if (gamut_exchange_model_port(m, which, quantity, sizeof quantity, units, sizeof units, support,
                                sizeof support, support_units, sizeof support_units, &n_sites,
                                err) != 0) {
    return 1;
  }
  printf("  %s: ", label);
  put_text(stdout, quantity);
  fputs(" [", stdout);
  put_text(stdout, units);
  fputs("] on support ", stdout);
  put_text(stdout, support);
  printf(", %" PRId64 " sites, coordinates in ", n_sites);
  put_text(stdout, support_units);
  fputc('\n', stdout);
  return 0;
}

/* The application and coupled.py agree on this encoding. The library
 * treats the entire payload as data and never selects an evaluator. */
static uint64_t little_u64(const uint8_t* p) {
  uint64_t value = 0;
  int i;
  for (i = 7; i >= 0; --i) value = (value << 8) | p[i];
  return value;
}

static double coefficient(const uint8_t* p) {
  const uint64_t bits = little_u64(p);
  double value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static int solve(const gamut_exchange_model* model, const gamut_exchange_prediction* request,
                 const char* op, const char* path, gamut_error* err) {
  int64_t n_rows, n_in, n_out, size;
  int64_t *rows = NULL, *sites = NULL;
  uint8_t* payload = NULL;
  double *input = NULL, *answer = NULL;
  char output[GAMUT_EXCHANGE_NAME_SIZE], support[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t row, i, j;
  int status = 1;

  if (strcmp(op, "example.affine/1") != 0) {
    fputs("evaluate_model: unsupported operator ", stderr);
    put_text(stderr, op);
    fputc('\n', stderr);
    return 1;
  }
  if (gamut_exchange_prediction_input(request, NULL, 0, NULL, 0, &n_rows, &n_in, &n_out, err) ||
      gamut_exchange_model_port(model, GAMUT_EXCHANGE_OUTPUT, output, sizeof output, NULL, 0,
                                support, sizeof support, NULL, 0, NULL, err) ||
      gamut_exchange_model_payload(model, NULL, 0, &size, err)) {
    report("cannot inspect the request", err);
    return 1;
  }

  /* The checked port counts are at most 2^24 each. Only the example
   * requires two extents, a row-major matrix and one bias per output. */
  if (sizeof(double) != 8 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 ||
      size != 16 + 8 * n_out * (n_in + 1)) {
    fputs("evaluate_model: invalid coefficient data or unsupported numeric format\n", stderr);
    return 1;
  }
  payload = (uint8_t*)malloc((size_t)size);
  rows = (int64_t*)malloc((size_t)n_rows * sizeof *rows);
  sites = (int64_t*)malloc((size_t)n_out * sizeof *sites);
  input = (double*)malloc((size_t)(n_rows * n_in) * sizeof *input);
  answer = (double*)malloc((size_t)(n_rows * n_out) * sizeof *answer);
  if (!payload || !rows || !sites || !input || !answer) {
    fputs("evaluate_model: out of memory\n", stderr);
    goto done;
  }
  if (gamut_exchange_model_payload(model, payload, size, NULL, err) ||
      gamut_exchange_model_port_sites(model, GAMUT_EXCHANGE_OUTPUT, sites, n_out, NULL, 0, err) ||
      gamut_exchange_prediction_input(request, rows, n_rows, input, n_rows * n_in,
                                      NULL, NULL, NULL, err)) {
    report("cannot read the request", err);
    goto done;
  }
  if (little_u64(payload) != (uint64_t)n_out || little_u64(payload + 8) != (uint64_t)n_in) {
    fputs("evaluate_model: invalid coefficient data for these ports\n", stderr);
    goto done;
  }
  for (row = 0; row < n_rows; ++row) {
    for (j = 0; j < n_out; ++j) {
      double y = coefficient(payload + 16 + 8 * (n_out * n_in + j));
      for (i = 0; i < n_in; ++i) {
        y += coefficient(payload + 16 + 8 * (j * n_in + i)) * input[row * n_in + i];
      }
      answer[row * n_out + j] = y;
    }
  }
  if (gamut_exchange_write_prediction(request, output, support, rows, n_rows, sites, n_out,
                                      answer, n_rows * n_out, path, err)) {
    report("not published", err);
    goto done;
  }
  status = 0;
done:
  free(answer);
  free(input);
  free(sites);
  free(rows);
  free(payload);
  return status;
}

int main(int argc, char** argv) {
  gamut_error err;
  gamut_exchange_model* model = NULL;
  gamut_exchange_prediction* request = NULL;
  gamut_exchange* query = NULL;
  gamut_exchange* result = NULL;
  int64_t* rows = NULL;
  int64_t n_rows = 0;
  int64_t result_revision = 0;
  int64_t model_revision = 0;
  int64_t query_revision = 0;
  int64_t n_query_rows = 0;
  int64_t n_predicted = 0;
  int64_t found = 0;
  int64_t k;
  int present = 0;
  int has_revision = 0;
  char op[GAMUT_EXCHANGE_NAME_SIZE];
  char model_id[GAMUT_EXCHANGE_NAME_SIZE];
  char query_id[GAMUT_EXCHANGE_NAME_SIZE];
  char output[GAMUT_EXCHANGE_NAME_SIZE];
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  char support[GAMUT_EXCHANGE_NAME_SIZE];
  int status = 1;

  if (argc < 6) {
    fputs(kUsage, stderr);
    return 2;
  }
  if (argc == 6) {
    fprintf(stderr, "evaluate_model: no ROW_ID given; name one or more rows of QUERY\n%s", kUsage);
    return 2;
  }
  if (!parse_int64(argv[5], &result_revision)) {
    return not_an_integer("RESULT_REVISION", argv[5]);
  }
  n_rows = argc - 6;
  rows = (int64_t*)malloc((size_t)n_rows * sizeof *rows);
  if (rows == NULL) {
    fprintf(stderr, "evaluate_model: out of memory for %" PRId64 " row IDs\n", n_rows);
    return 1;
  }
  for (k = 0; k < n_rows; ++k) {
    if (!parse_int64(argv[6 + k], &rows[k])) {
      free(rows);
      return not_an_integer("ROW_ID", argv[6 + k]);
    }
  }

  /* What the model and the query declare, before anything is evaluated. */
  if (gamut_exchange_open_model(argv[1], &model, &err) != 0) {
    report("cannot open the model", &err);
    goto done;
  }
  if (gamut_exchange_model_operator(model, op, sizeof op, &err) != 0 ||
      gamut_exchange_model_get_text(model, "file_id", model_id, sizeof model_id, NULL, NULL,
                                    &err) != 0 ||
      gamut_exchange_model_get_revision(model, &model_revision, NULL, NULL, &err) != 0 ||
      gamut_exchange_model_get_text(model, "marking", marking, sizeof marking, NULL, &present,
                                    &err) != 0) {
    report("cannot inspect the model", &err);
    goto done;
  }
  fputs("model ", stdout);
  put_text(stdout, model_id);
  printf(" revision %" PRId64 ", operator ", model_revision);
  put_text(stdout, op);
  fputc('\n', stdout);
  print_marking(present);
  if (print_port(model, GAMUT_EXCHANGE_INPUT, "input", &err) != 0 ||
      print_port(model, GAMUT_EXCHANGE_OUTPUT, "output", &err) != 0) {
    report("cannot inspect the model's ports", &err);
    goto done;
  }

  if (gamut_exchange_open(argv[2], &query, &err) != 0) {
    report("cannot open the query", &err);
    goto done;
  }
  if (gamut_exchange_get_text(query, "file_id", query_id, sizeof query_id, NULL, &present,
                              &err) != 0 ||
      gamut_exchange_get_revision(query, &has_revision, &query_revision, NULL, NULL, &err) != 0 ||
      gamut_exchange_rows(query, NULL, 0, &n_query_rows, &err) != 0) {
    report("cannot inspect the query", &err);
    goto done;
  }
  fputs("query ", stdout);
  if (present) {
    put_text(stdout, query_id);
  } else {
    fputs("without file_id", stdout);
  }
  if (has_revision) printf(" revision %" PRId64, query_revision);
  printf(", %" PRId64 " rows\n", n_query_rows);
  if (gamut_exchange_get_text(query, "marking", marking, sizeof marking, NULL, &present, &err) !=
      0) {
    report("cannot inspect the query", &err);
    goto done;
  }
  print_marking(present);

  memset(&err, 0, sizeof err);
  if (gamut_exchange_prepare_prediction(model, query, rows, n_rows, argv[4], result_revision,
                                        &request, &err)) {
    report("not published", &err);
    goto done;
  }
  if (solve(model, request, op, argv[3], &err)) goto done;
  /* Published.  From here on, nothing undoes that: an issue is reported as
   * one after publication. */
  status = 3;
  if (err.message[0] != '\0') {
    fputs("evaluate_model: library notice: ", stderr);
    put_text(stderr, err.message);
    fputc('\n', stderr);
  }

  if (gamut_exchange_open(argv[3], &result, &err) != 0 ||
      gamut_exchange_rows(result, NULL, 0, &n_predicted, &err) != 0 ||
      gamut_exchange_get_attribution(result, &present, NULL, 0, model_id, sizeof model_id,
                                     &model_revision, query_id, sizeof query_id, &query_revision,
                                     NULL, 0, output, sizeof output, &err) != 0) {
    report("published, but cannot read the prediction back", &err);
    goto done;
  }
  if (!present) {
    fputs("evaluate_model: published, but the result read back has no attribution, "
          "so it is not the expected prediction\n", stderr);
    goto done;
  }
  if (gamut_exchange_find(result, GAMUT_EXCHANGE_QUANTITIES, output, &found, &err) != 0 ||
      gamut_exchange_quantity(result, found, NULL, 0, units, sizeof units, support,
                              sizeof support, NULL, &err) != 0) {
    report("published, but cannot read the prediction back", &err);
    goto done;
  }
  fputs("wrote ", stdout);
  put_text(stdout, argv[3]);
  fputs(": study ", stdout);
  put_text(stdout, argv[4]);
  printf(" revision %" PRId64 ", %" PRId64 " rows\n", result_revision, n_predicted);
  fputs("  output ", stdout);
  put_text(stdout, output);
  fputs(" [", stdout);
  put_text(stdout, units);
  fputs("] on support ", stdout);
  put_text(stdout, support);
  /* The attribution is the evaluator's claim; no reader verifies it. */
  fputs("\n  claims model ", stdout);
  put_text(stdout, model_id);
  printf(" revision %" PRId64 "\n  claims query ", model_revision);
  put_text(stdout, query_id);
  printf(" revision %" PRId64 "\n", query_revision);
  status = 0;

done:
  gamut_exchange_prediction_release(request);
  gamut_exchange_release(result);
  gamut_exchange_release(query);
  gamut_exchange_model_release(model);
  free(rows);
  return status;
}
