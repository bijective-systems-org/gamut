/* Evaluates a gamut-draft/2 model contract for rows of a query study file
 * and writes the prediction to a new study file (experimental/exchange/SPEC.md
 * sections 7.4 and 8), through the experimental C interface alone.
 *
 *   evaluate_model MODEL QUERY RESULT RESULT_ID RESULT_REVISION ROW_ID [ROW_ID...]
 *
 * Every choice is the caller's: the rows, their order, and the new study's
 * identity.  The program prints what the model and the query declare,
 * markings included.  The library checks the contract and prepares the
 * request; it runs nothing.  This application alone recognizes the
 * operation coupled.py writes, checks its coefficients, computes the
 * answers and returns them for the library to check and write.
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

/* What this application evaluates, as coupled.py writes it.  The library
 * gives none of these names a meaning. */
static const char kType[] = "example.affine/1";
static const char kInput[] = "T_left";
static const char kResult[] = "T_right";
static const char kOutput[] = "temperature";
static const char kUnits[] = "K";
static const char kCoefficients[] = "coefficients";

/* Large enough for any marking; one buffer, used for one marking at a time. */
static char marking[GAMUT_EXCHANGE_TEXT_SIZE];

/* The recognized model: a copy of the coefficient bytes, which outlives the
 * contract, and the site counts they were checked against. */
typedef struct {
  uint8_t* bytes;
  int64_t n_in, n_out;
} affine;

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

/* One name an operation binds, as the layout declares it.  A name that is
 * not a quantity is a categorical row label (SPEC.md section 7.4). */
static int print_binding(const gamut_exchange* layout, const char* label, const char* name,
                         gamut_error* err) {
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  char support[GAMUT_EXCHANGE_NAME_SIZE];
  char support_units[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t index = 0, n_sites = 0;
  printf("    %s ", label);
  put_text(stdout, name);
  if (gamut_exchange_find(layout, GAMUT_EXCHANGE_QUANTITIES, name, &index, NULL) != 0) {
    fputs(", a row label\n", stdout);
    return 0;
  }
  if (gamut_exchange_quantity_info(layout, index, NULL, 0, units, sizeof units, support,
                                   sizeof support, NULL, NULL, err) != 0) {
    return 1;
  }
  fputs(" [", stdout);
  put_text(stdout, units);
  fputc(']', stdout);
  if (support[0] != '\0') {
    if (gamut_exchange_find(layout, GAMUT_EXCHANGE_SUPPORTS, support, &index, err) != 0 ||
        gamut_exchange_support(layout, index, NULL, 0, support_units, sizeof support_units,
                               &n_sites, err) != 0) {
      return 1;
    }
    fputs(" on support ", stdout);
    put_text(stdout, support);
    printf(", %" PRId64 " sites, coordinates in ", n_sites);
    put_text(stdout, support_units);
  }
  return 0;
}

/* What the contract declares, before anything is evaluated. */
static int print_model(const gamut_exchange_contract_spec* spec, gamut_error* err) {
  int64_t k, i;
  int present = 0;
  if (gamut_exchange_get_text(spec->layout, "marking", marking, sizeof marking, NULL, &present,
                              err) != 0) {
    return 1;
  }
  fputs("model ", stdout);
  put_text(stdout, spec->file_id);
  printf(" revision %" PRId64 "\n", spec->revision);
  print_marking(present);
  for (k = 0; k < spec->n_operations; ++k) {
    const gamut_exchange_operation* op = &spec->operations[k];
    fputs("  operation ", stdout);
    put_text(stdout, op->name);
    fputs(", type ", stdout);
    put_text(stdout, op->type);
    fputc('\n', stdout);
    for (i = 0; i < op->n_inputs; ++i) {
      if (print_binding(spec->layout, "input", op->inputs[i], err) != 0) return 1;
      fputc('\n', stdout);
    }
    for (i = 0; i < op->n_outputs; ++i) {
      if (print_binding(spec->layout, "result", op->results[i], err) != 0) return 1;
      fputs(", key ", stdout);
      put_text(stdout, op->outputs[i]);
      fputc('\n', stdout);
    }
  }
  return 0;
}

/* The site count of `name` when it is what example.affine/1 takes or
 * supplies: a float64 field in kelvin on sites, without fixed axes; -1
 * otherwise. */
static int64_t field_sites(const gamut_exchange* layout, const char* name) {
  char units[GAMUT_EXCHANGE_NAME_SIZE];
  int64_t index = 0, rank = 0, extent = 0;
  int dtype = 0, role = 0;
  if (gamut_exchange_find(layout, GAMUT_EXCHANGE_QUANTITIES, name, &index, NULL) != 0 ||
      gamut_exchange_quantity_info(layout, index, NULL, 0, units, sizeof units, NULL, 0, &rank,
                                   NULL, NULL) != 0 ||
      gamut_exchange_quantity_dtype(layout, index, &dtype, NULL) != 0 || rank != 2 ||
      dtype != GAMUT_FLOAT64 || strcmp(units, kUnits) != 0 ||
      gamut_exchange_quantity_dimension(layout, index, 1, &role, NULL, 0, &extent, NULL) != 0 ||
      role != GAMUT_EXCHANGE_SITE_DIMENSION) {
    return -1;
  }
  return extent;
}

/* The application and coupled.py agree on this encoding of the coefficient
 * bytes.  The library treats them as data and never selects an evaluator. */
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

/* Decides from the contract alone whether this application evaluates it,
 * and if so copies and checks the coefficients. */
static int recognize(const gamut_exchange_contract_spec* spec, affine* m, gamut_error* err) {
  const gamut_exchange_operation* op = &spec->operations[0];
  int kind = GAMUT_TREE_ABSENT, dtype = 0, rank = 0;
  int64_t shape[8];
  int64_t size;

  if (spec->n_operations != 1) {
    fprintf(stderr, "evaluate_model: unsupported contract of %" PRId64 " operations\n",
            spec->n_operations);
    return 1;
  }
  if (strcmp(op->type, kType) != 0) {
    fputs("evaluate_model: unsupported operator ", stderr);
    put_text(stderr, op->type);
    fputc('\n', stderr);
    return 1;
  }
  if (op->n_inputs != 1 || op->n_outputs != 1 || strcmp(op->inputs[0], kInput) != 0 ||
      strcmp(op->results[0], kResult) != 0 || strcmp(op->outputs[0], kOutput) != 0) {
    fprintf(stderr, "evaluate_model: unsupported binding: %s takes %s and supplies %s as %s\n",
            kType, kInput, kResult, kOutput);
    return 1;
  }
  m->n_in = field_sites(spec->layout, kInput);
  m->n_out = field_sites(spec->layout, kResult);
  if (m->n_in < 0 || m->n_out < 0) {
    fprintf(stderr,
            "evaluate_model: unsupported declaration: %s takes and supplies float64 fields "
            "in %s on sites\n",
            kType, kUnits);
    return 1;
  }

  /* The checked site counts are at most 2^24 each.  Two extents, then a
   * row-major matrix and one bias per output, all little-endian. */
  if (op->numbers == NULL || gamut_tree_kind(op->numbers, kCoefficients, &kind, err) != 0 ||
      kind != GAMUT_TREE_NUMBERS ||
      gamut_tree_array_info(op->numbers, kCoefficients, &dtype, &rank, shape, 8, err) != 0 ||
      dtype != GAMUT_UINT8 || rank != 1) {
    fputs("evaluate_model: invalid coefficient data: no coefficients byte array\n", stderr);
    return 1;
  }
  size = shape[0];
  if (sizeof(double) != 8 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 ||
      size != 16 + 8 * m->n_out * (m->n_in + 1)) {
    fputs("evaluate_model: invalid coefficient data or unsupported numeric format\n", stderr);
    return 1;
  }
  m->bytes = (uint8_t*)malloc((size_t)size);
  if (m->bytes == NULL) {
    fputs("evaluate_model: out of memory\n", stderr);
    return 1;
  }
  if (gamut_tree_array(op->numbers, kCoefficients, m->bytes, size, err) != 0) {
    report("cannot read the coefficients", err);
    return 1;
  }
  if (little_u64(m->bytes) != (uint64_t)m->n_out || little_u64(m->bytes + 8) != (uint64_t)m->n_in) {
    fputs("evaluate_model: invalid coefficient data for these ports\n", stderr);
    return 1;
  }
  return 0;
}

/* Computes the answer from the request alone and hands it back.  The
 * answer copies the request's description of the result: its units,
 * dimensions and site IDs in order. */
static int solve(const affine* m, const gamut_exchange_request* request, const char* path,
                 gamut_error* err) {
  const gamut_exchange_request_info* info = NULL;
  const gamut_exchange_answer* want;
  gamut_exchange_answer answer;
  int64_t index = 0, n_in = 0, n_rows, row, i, j;
  double *input = NULL, *values = NULL;
  int status = 1;

  if (gamut_exchange_request_view(request, &info, err) != 0 ||
      gamut_exchange_find(info->inputs, GAMUT_EXCHANGE_QUANTITIES, kInput, &index, err) != 0 ||
      gamut_exchange_quantity_dimension(info->inputs, index, 1, NULL, NULL, 0, &n_in, err) != 0) {
    report("cannot read the request", err);
    return 1;
  }
  n_rows = info->n_rows;
  want = info->n_answers == 1 ? &info->answers[0] : NULL;
  if (want == NULL || strcmp(want->result, kResult) != 0 || want->rank != 2 ||
      want->dtype != GAMUT_FLOAT64 || n_in != m->n_in || want->dimensions[1].extent != m->n_out ||
      want->n_values != n_rows * m->n_out) {
    fputs("evaluate_model: the request does not match the recognized model\n", stderr);
    return 1;
  }
  input = (double*)malloc((size_t)(n_rows * n_in) * sizeof *input);
  values = (double*)malloc((size_t)want->n_values * sizeof *values);
  if (input == NULL || values == NULL) {
    fputs("evaluate_model: out of memory\n", stderr);
    goto done;
  }
  if (gamut_exchange_quantity_values(info->inputs, index, input, n_rows * n_in, err) != 0) {
    report("cannot read the request", err);
    goto done;
  }
  for (row = 0; row < n_rows; ++row) {
    for (j = 0; j < m->n_out; ++j) {
      double y = coefficient(m->bytes + 16 + 8 * (m->n_out * n_in + j));
      for (i = 0; i < n_in; ++i) {
        y += coefficient(m->bytes + 16 + 8 * (j * n_in + i)) * input[row * n_in + i];
      }
      values[row * m->n_out + j] = y;
    }
  }
  answer = *want;
  answer.values = values;
  if (gamut_exchange_publish_prediction(request, info->rows, n_rows, &answer, 1, path, err) != 0) {
    report("not published", err);
    goto done;
  }
  status = 0;
done:
  free(values);
  free(input);
  return status;
}

static void print_claim(const gamut_exchange_attribution* a) {
  int64_t k, i;
  /* The attribution is the evaluator's claim; no reader verifies it. */
  fputs("  claims model ", stdout);
  put_text(stdout, a->model_id);
  printf(" revision %" PRId64 "\n  claims query ", a->model_revision);
  put_text(stdout, a->query_id);
  printf(" revision %" PRId64 "\n", a->query_revision);
  for (k = 0; k < a->n_operations; ++k) {
    const gamut_exchange_operation* op = &a->operations[k];
    fputs("  claims operation ", stdout);
    put_text(stdout, op->name);
    fputs(", type ", stdout);
    put_text(stdout, op->type);
    fputs(":", stdout);
    for (i = 0; i < op->n_inputs; ++i) {
      fputc(' ', stdout);
      put_text(stdout, op->inputs[i]);
    }
    fputs(" ->", stdout);
    for (i = 0; i < op->n_outputs; ++i) {
      fputc(' ', stdout);
      put_text(stdout, op->results[i]);
      fputs(" (", stdout);
      put_text(stdout, op->outputs[i]);
      fputc(')', stdout);
    }
    fputc('\n', stdout);
  }
}

int main(int argc, char** argv) {
  gamut_error err;
  gamut_exchange_contract* contract = NULL;
  const gamut_exchange_contract_spec* spec = NULL;
  gamut_exchange_request* request = NULL;
  gamut_exchange* query = NULL;
  gamut_exchange* result = NULL;
  const gamut_exchange_attribution* claim = NULL;
  affine model = {NULL, 0, 0};
  int64_t* rows = NULL;
  int64_t n_rows = 0;
  int64_t result_revision = 0;
  int64_t query_revision = 0;
  int64_t n_query_rows = 0;
  int64_t n_predicted = 0;
  int64_t found = 0;
  int64_t k;
  int present = 0;
  int has_revision = 0;
  char query_id[GAMUT_EXCHANGE_NAME_SIZE];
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

  if (gamut_exchange_open_contract(argv[1], &contract, &err) != 0 ||
      gamut_exchange_contract_view(contract, &spec, &err) != 0) {
    report("cannot open the model", &err);
    goto done;
  }
  if (print_model(spec, &err) != 0) {
    report("cannot inspect the model", &err);
    goto done;
  }
  if (recognize(spec, &model, &err) != 0) goto done;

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
  if (gamut_exchange_prepare_request(contract, query, rows, n_rows, argv[4], result_revision,
                                     &request, &err) != 0) {
    report("not published", &err);
    goto done;
  }
  /* The request is a snapshot, and the coefficients a copy: neither source
   * is needed to compute or publish. */
  gamut_exchange_contract_release(contract);
  contract = NULL;
  spec = NULL;
  gamut_exchange_release(query);
  query = NULL;
  if (solve(&model, request, argv[3], &err) != 0) goto done;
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
      gamut_exchange_attribution_view(result, &claim, &err) != 0) {
    report("published, but cannot read the prediction back", &err);
    goto done;
  }
  if (claim == NULL) {
    fputs("evaluate_model: published, but the result read back has no attribution, "
          "so it is not the expected prediction\n", stderr);
    goto done;
  }
  if (gamut_exchange_find(result, GAMUT_EXCHANGE_QUANTITIES, kResult, &found, &err) != 0 ||
      gamut_exchange_quantity_info(result, found, NULL, 0, units, sizeof units, support,
                                   sizeof support, NULL, NULL, &err) != 0) {
    report("published, but cannot read the prediction back", &err);
    goto done;
  }
  fputs("wrote ", stdout);
  put_text(stdout, argv[3]);
  fputs(": study ", stdout);
  put_text(stdout, argv[4]);
  printf(" revision %" PRId64 ", %" PRId64 " rows\n", result_revision, n_predicted);
  fputs("  result ", stdout);
  put_text(stdout, kResult);
  fputs(" [", stdout);
  put_text(stdout, units);
  fputs("] on support ", stdout);
  put_text(stdout, support);
  fputc('\n', stdout);
  print_claim(claim);
  status = 0;

done:
  gamut_exchange_request_release(request);
  gamut_exchange_release(result);
  gamut_exchange_release(query);
  gamut_exchange_contract_release(contract);
  free(model.bytes);
  free(rows);
  return status;
}
