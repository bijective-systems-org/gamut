// The C interface of gamut-draft/2 models and predictions
// (gamut/exchange.h): each function checks the caller's counts and buffers,
// catches every exception at the boundary and turns it into a gamut_error.
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "capi_common.hpp"
#include "exchange_capi.hpp"
#include "gamut/exchange.h"
#include "model.hpp"
#include "publish.hpp"
#include "study.hpp"
#include "types.hpp"

using gamut_core::Error;
namespace ex = gamut_core::exchange;

struct gamut_exchange_model {
  ex::Model model;
};

// A prepared prediction: a snapshot that owns everything it holds and
// never changes.
struct gamut_exchange_prediction {
  explicit gamut_exchange_prediction(ex::Prediction p) : prediction(std::move(p)) {}
  const ex::Prediction prediction;
};

namespace {

using gamut_core::internal::clear;
using gamut_core::internal::fail;
using gamut_core::internal::hdf5_mutex;
using gamut_core::internal::Lock;
using namespace gamut_core::exchange::capi;

const ex::Model& model_of(const gamut_exchange_model* m) {
  need(m != nullptr, "the model is NULL");
  return m->model;
}

const ex::Prediction& prediction_of(const gamut_exchange_prediction* p) {
  need(p != nullptr, "the prediction request is NULL");
  return p->prediction;
}

const ex::Port& port_of(const ex::Model& m, int which) {
  switch (which) {
    case GAMUT_EXCHANGE_INPUT: return m.input;
    case GAMUT_EXCHANGE_OUTPUT: return m.output;
    default:
      throw Error("", "port " + std::to_string(which) +
                          " is unknown; it is GAMUT_EXCHANGE_INPUT or GAMUT_EXCHANGE_OUTPUT");
  }
}

}  // namespace

extern "C" {

int gamut_exchange_create_model(const gamut_exchange* layout, const char* input,
                                const char* output, const char* model_id, int64_t revision,
                                const char* op, const uint8_t* payload, int64_t n_bytes,
                                const char* path, gamut_error* err) {
  return gamut_exchange_create_model_with_notes(layout, input, output, model_id, revision, op,
                                                payload, n_bytes, nullptr, 0, path, err);
}

int gamut_exchange_create_model_with_notes(
    const gamut_exchange* layout, const char* input, const char* output, const char* model_id,
    int64_t revision, const char* op, const uint8_t* payload, int64_t n_bytes,
    const gamut_exchange_note* notes, int64_t count, const char* path, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    ex::Model m = ex::model_ports(study_of(layout), text_in(input, kMaxInputBytes, "the input"),
                                  text_in(output, kMaxInputBytes, "the output"));
    if (model_id != nullptr) m.metadata.file_id = text_in(model_id, kMaxInputBytes, "the model_id");
    m.metadata.keyed_notes = notes_in(notes, count);
    m.metadata.revision = revision;
    m.op = text_in(op, kMaxInputBytes, "the operator");
    m.payload = array_in(payload, n_bytes, ex::kMaxPayloadBytes, "payload bytes");
    // Published as a study is; once published nothing here throws, and what
    // was left untidied goes into the cleared message.
    ex::publish_model(m, target, message_of(err), message_size(err));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_open_model(const char* path, gamut_exchange_model** out, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    auto handle = std::make_unique<gamut_exchange_model>();
    handle->model = ex::read_model(text_in(path, kMaxPathBytes, "the path"));
    *out = handle.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_model_release(gamut_exchange_model* m) { delete m; }

int gamut_exchange_model_note_count(const gamut_exchange_model* m, int64_t* count, gamut_error* err) {
  try {
    clear(err);
    put(count, count_of(model_of(m).metadata.keyed_notes.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_note_at(
    const gamut_exchange_model* m, int64_t index, char* key, size_t key_size, int* kind,
    char* text, size_t text_size, int64_t* integer, double* real, gamut_error* err) {
  try {
    clear(err);
    note_out(model_of(m).metadata.keyed_notes, index, key, key_size, kind, text, text_size,
             integer, real);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_operator(const gamut_exchange_model* m, char* op, size_t op_size,
                                  gamut_error* err) {
  try {
    clear(err);
    text_out(model_of(m).op, op, op_size, "the operator");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_get_text(const gamut_exchange_model* m, const char* key, char* value,
                                  size_t size, size_t* length, int* present, gamut_error* err) {
  try {
    clear(err);
    metadata_out(model_of(m).metadata, key, value, size, length, present);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_get_revision(const gamut_exchange_model* m, int64_t* revision,
                                      int* has_parent, int64_t* parent_revision,
                                      gamut_error* err) {
  try {
    clear(err);
    const ex::Metadata& md = model_of(m).metadata;
    put(revision, md.revision.value_or(0));
    put(has_parent, md.parent_revision ? 1 : 0);
    put(parent_revision, md.parent_revision.value_or(0));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_port(const gamut_exchange_model* m, int which, char* quantity,
                              size_t quantity_size, char* units, size_t units_size, char* support,
                              size_t support_size, char* support_units, size_t support_units_size,
                              int64_t* n_sites, gamut_error* err) {
  try {
    clear(err);
    const ex::Model& model = model_of(m);
    const ex::Port& p = port_of(model, which);
    const ex::Support& s = *model.find_support(p.support);
    text_fits(p.quantity, quantity, quantity_size, "the quantity");
    text_fits(p.units, units, units_size, "the units");
    text_fits(p.support, support, support_size, "the support");
    text_fits(s.units, support_units, support_units_size, "the support's units");
    text_out(p.quantity, quantity, quantity_size, "the quantity");
    text_out(p.units, units, units_size, "the units");
    text_out(p.support, support, support_size, "the support");
    text_out(s.units, support_units, support_units_size, "the support's units");
    put(n_sites, count_of(s.site_ids.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_port_dimensions(
    const gamut_exchange_model* m, int which, int64_t* dimensions, gamut_error* err) {
  try {
    clear(err);
    const ex::Model& model = model_of(m);
    const ex::Support& s = *model.find_support(port_of(model, which).support);
    put(dimensions, count_of(s.dimensions));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_port_sites(const gamut_exchange_model* m, int which, int64_t* site_ids,
                                    int64_t ids_capacity, double* points,
                                    int64_t points_capacity, gamut_error* err) {
  return gamut_exchange_model_port_sites_nd(m, which, 2, site_ids, ids_capacity, points,
                                            points_capacity, err);
}

int gamut_exchange_model_port_sites_nd(
    const gamut_exchange_model* m, int which, int64_t dimensions, int64_t* site_ids,
    int64_t ids_capacity, double* points, int64_t points_capacity, gamut_error* err) {
  try {
    clear(err);
    const ex::Model& model = model_of(m);
    const ex::Support& s = *model.find_support(port_of(model, which).support);
    expect_dimensions(s, dimensions);
    fits(site_ids, ids_capacity, s.site_ids.size(), "the site IDs");
    fits(points, points_capacity, s.points.size(), "the coordinates");
    array_out(s.site_ids, site_ids, ids_capacity, "the site IDs");
    array_out(s.points, points, points_capacity, "the coordinates");
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_model_payload(const gamut_exchange_model* m, uint8_t* buffer,
                                 int64_t capacity, int64_t* n_bytes, gamut_error* err) {
  try {
    clear(err);
    const std::vector<std::uint8_t>& payload = model_of(m).payload;
    array_out(payload, buffer, capacity, "the payload bytes");
    put(n_bytes, count_of(payload.size()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_prepare_prediction(const gamut_exchange_model* m, const gamut_exchange* query,
                                      const int64_t* rows, int64_t n_rows, const char* result_id,
                                      int64_t result_revision, gamut_exchange_prediction** out,
                                      gamut_error* err) {
  try {
    clear(err);
    need(out != nullptr, "out is NULL");
    *out = nullptr;
    const ex::Model& model = model_of(m);
    const ex::Study& q = study_of(query);
    const std::vector<int64_t> ids = array_in(rows, n_rows, ex::kMaxRows, "row IDs");
    auto handle = std::make_unique<gamut_exchange_prediction>(
        ex::Prediction(model, q, ids, text_in(result_id, kMaxInputBytes, "the result_id"),
                       result_revision));
    *out = handle.release();
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_prediction_input(const gamut_exchange_prediction* p, int64_t* rows,
                                    int64_t row_capacity, double* input, int64_t input_capacity,
                                    int64_t* n_rows, int64_t* n_inputs, int64_t* n_outputs,
                                    gamut_error* err) {
  try {
    clear(err);
    const ex::Prediction& request = prediction_of(p);
    // Both outputs are decided before either is written.
    fits(rows, row_capacity, request.rows().size(), "the row IDs");
    fits(input, input_capacity, request.input().size(), "the input values");
    array_out(request.rows(), rows, row_capacity, "the row IDs");
    array_out(request.input(), input, input_capacity, "the input values");
    put(n_rows, count_of(request.rows().size()));
    put(n_inputs, count_of(request.inputs()));
    put(n_outputs, count_of(request.outputs()));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

int gamut_exchange_write_prediction(const gamut_exchange_prediction* p, const char* output,
                                    const char* support, const int64_t* rows, int64_t n_rows,
                                    const int64_t* sites, int64_t n_sites, const double* values,
                                    int64_t n_values, const char* path, gamut_error* err) {
  try {
    const Lock lock(hdf5_mutex());
    clear(err);
    const std::string target = text_in(path, kMaxPathBytes, "the path");
    need(!target.empty(), "the path is empty");
    const ex::Prediction& request = prediction_of(p);
    const std::size_t nr = count_in(n_rows, ex::kMaxRows, "row IDs");
    const std::size_t ns = count_in(n_sites, ex::kMaxSites, "site IDs");
    const std::size_t nv = count_in(n_values, ex::kMaxValues, "values");
    const ex::Study result = request.answered(text_in(output, kMaxInputBytes, "the output"),
                                              text_in(support, kMaxInputBytes, "the support"),
                                              rows, nr, sites, ns, values, nv);
    ex::publish_study(result, target, message_of(err), message_size(err));
    return 0;
  } catch (...) {
    return fail(err);
  }
}

void gamut_exchange_prediction_release(gamut_exchange_prediction* p) { delete p; }

int gamut_exchange_get_attribution(const gamut_exchange* s, int* present, char* op,
                                   size_t op_size, char* model_id, size_t model_id_size,
                                   int64_t* model_revision, char* query_id, size_t query_id_size,
                                   int64_t* query_revision, char* input, size_t input_size,
                                   char* output, size_t output_size, gamut_error* err) {
  try {
    clear(err);
    const ex::Study& study = study_of(s);
    if (!study.attribution) {
      put(present, 0);
      return 0;
    }
    const ex::Attribution& a = *study.attribution;
    // One operator and two quantities cannot describe operation bindings.
    need(!a.operations,
         "the study is a prediction from a model contract; its attribution names the bindings of "
         "its operations, not one operator, input and output");
    text_fits(a.op, op, op_size, "the operator");
    text_fits(a.model_id, model_id, model_id_size, "the model's file_id");
    text_fits(a.query_id, query_id, query_id_size, "the query's file_id");
    text_fits(a.input, input, input_size, "the input");
    text_fits(a.output, output, output_size, "the output");
    text_out(a.op, op, op_size, "the operator");
    text_out(a.model_id, model_id, model_id_size, "the model's file_id");
    put(model_revision, a.model_revision);
    text_out(a.query_id, query_id, query_id_size, "the query's file_id");
    put(query_revision, a.query_revision);
    text_out(a.input, input, input_size, "the input");
    text_out(a.output, output, output_size, "the output");
    put(present, 1);
    return 0;
  } catch (...) {
    return fail(err);
  }
}

}  // extern "C"
