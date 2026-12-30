"""Supports whose positions are fields (formats/gamut2/SPEC.md 2.9.2): shapes
that a model computes or takes, with their uncertainty."""

import shutil

import h5py
import numpy as np
import pytest

from calls import add_position_mesh, for_3_0, reference, shape
import gamut
from gamut import exchange
from gamut.exchange import Answer, ExchangeError, Operation

I64 = np.int64
SITES = np.array([10, 20, 30], I64)
FLAT = np.array([[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]])
ROWS = np.array([5, 3], I64)


def refused(f, *a, **k):
    with pytest.raises(gamut.GamutError) as e:
        f(*a, **k)
    return e.value.rule


def triangle(s, name="wing"):
    s.set_cells(name, np.array([7], I64), np.array([5], np.uint8), np.array([0, 3], I64), SITES)


def wing(s, n, dtype=float, x=None, y=None, reference=FLAT, vector="position"):
    """The support and its two position fields for n rows."""
    add_position_mesh(s, "wing", "m", SITES, vector,
                                 **({"dimensions": 2} if reference is None else {"reference": reference}))
    triangle(s)
    for axis, given in (("x", x), ("y", y)):
        values = np.empty((n, 3), dtype) if given is None else np.asarray(given, dtype)
        s.add_typed_quantity(axis + "_wing", "m", values, support="wing")
        s.set_component(axis + "_wing", vector, axis)


def shape_model(path, reference=FLAT):
    """Takes a load and gives the shape, one operation per direction, with a
    standard deviation along y."""
    s = exchange.new_study()
    s.add_typed_quantity("load", "N", np.empty(0))
    s.declare_input("load", "condition", (0.0, 10.0))
    wing(s, 0, reference=reference)
    s.add_typed_quantity("y_std", "m", np.empty((0, 3)), support="wing")
    s.set_relation("y_std", "y_wing", statistic="std")
    s.add_typed_quantity("y_high", "m", np.empty((0, 3)), support="wing")
    s.set_relation("y_high", "y_wing", statistic="quantile", q=0.95)
    s.create_contract("shape", 1, [
        Operation("along_x", "mine", ["load"], {"x_wing": "mean"}, {}),
        Operation("along_y", "mine", ["load"], {"y_wing": "mean", "y_std": "std", "y_high": "high"}, {}),
    ], path)
    return exchange.open_contract(path)


def loads():
    q = exchange.new_study()
    q.set_text("file_id", "loads")
    q.set_revision(1)
    q.set_rows(np.array([3, 4, 5], I64))
    q.add_quantity("load", "N", np.array([1.0, 2.0, 3.0]))
    return q


def on_wing(name, values, dtype=float):
    values = np.asarray(values, dtype)
    return Answer(name, "m", [("row", "row", 2), ("sites", "wing", 3)], SITES, values)


def predicted(folder):
    model = shape_model(folder / "shape.gamut")
    request = model.prepare_request(loads(), ROWS, "shapes", 1)
    assert request.inputs().names(exchange.SUPPORTS) == []
    y = np.array([[0.0, 0.3, 1.0], [0.0, 0.1, 1.0]])
    request.publish(ROWS, [on_wing("x_wing", [FLAT[:, 0]] * 2), on_wing("y_wing", y),
                           on_wing("y_std", y / 10), on_wing("y_high", y * 1.2)],
                    folder / "shapes.gamut")
    return exchange.open_study(folder / "shapes.gamut"), y


def test_a_model_computes_a_shape_with_its_uncertainty(tmp_path):
    p, y = predicted(tmp_path)
    p.validate()
    assert p.support_info("wing") == ("position_fields", "m", 0, 3, 0)
    for r, row in enumerate(ROWS):
        got = shape(p, "wing", row=int(row))
        assert got.instance is None and got.site_ids.tolist() == SITES.tolist()
        assert got.points.tolist() == np.column_stack([FLAT[:, 0], y[r]]).tolist()
        assert got.cells.node_ids.tolist() == SITES.tolist()
    assert p.relation("y_std") == {"of": "y_wing", "statistic": "std"}
    assert p.relation("y_high")["q"] == 0.95
    assert p.block("y_std", ROWS)[0].tolist() == (y / 10).tolist()
    d = gamut.OpenStudy(p).describe("wing")
    assert (d.units, d.dimensions, d.positions, d.varies) == ("m", 2, "position", "points")
    assert reference(p, "wing").tolist() == FLAT.tolist()


def test_no_call_takes_the_reference_shape_for_a_row(tmp_path):
    p, _ = predicted(tmp_path)
    assert refused(p.support, "wing") == ""
    assert refused(p.catalog, "wing") == ""
    for wrong in ({}, {"instance": 0}, {"row": 5, "instance": 0}):
        with pytest.raises(gamut.GamutError):
            shape(p, "wing", **wrong)
    with pytest.raises(ValueError):
        p.moving_support("wing")
    with pytest.raises(gamut.GamutError, match="no row has the ID 99"):
        shape(p, "wing", row=99)
    q = loads()
    q.add_support("wing", "m", SITES, FLAT)
    with pytest.raises(gamut.GamutError, match="no reference shape"):
        gamut.OpenStudy(q).mesh("wing", reference=True)


def flow_model(path, reference=FLAT):
    s = exchange.new_study()
    wing(s, 0, reference=reference)
    s.add_cell_quantity("pressure", "Pa", np.empty((0, 1)), "wing")
    s.create_contract("flow", 1, [Operation("flow", "mine", ["x_wing", "y_wing"],
                                            {"pressure": "p"}, {})], path)
    return exchange.open_contract(path)


def test_a_predicted_shape_is_the_input_of_the_next_model(tmp_path):
    shapes, y = predicted(tmp_path)
    request = flow_model(tmp_path / "flow.gamut").prepare_request(shapes, ROWS[:1], "flow-1", 1)
    assert request.remarks() == [
        'the query says more of the inputs than the model takes, how certain they are or their derivatives: "y_std", "y_high"',
        'the query has inputs or constants that the model does not know: "load"']
    given = request.inputs()
    assert shape(given, "wing", row=5).points[:, 1].tolist() == y[0].tolist()
    request.publish(ROWS[:1], [Answer("pressure", "Pa", [("row", "row", 1), ("cells", "wing", 1)],
                                      np.array([7], I64), np.array([[4.0]]))],
                    tmp_path / "flow-1.gamut")
    out = exchange.open_study(tmp_path / "flow-1.gamut")
    assert shape(out, "wing", row=5).points[:, 1].tolist() == y[0].tolist()
    # The operation takes both coordinates without assigning a role or bounds.
    with gamut.open(tmp_path / "flow-1.gamut") as view:
        assert set(view.names("inputs")) == {"x_wing", "y_wing"}
        assert view.names("other") == []
        assert view.names("results") == ["pressure"]
        assert view.describe("x_wing").role is None and view.describe("x_wing").bounds is None
        assert "input or result not stated" not in str(view)
        assert not any(line.rstrip().endswith(",") for line in str(view).splitlines())
    # Another reference shape changes no position. It is told.
    for k, other in enumerate((FLAT + 1, None)):
        model = flow_model(tmp_path / f"other{k}.gamut", other)
        request = model.prepare_request(shapes, ROWS, "flow-2", 1)
        assert "reference shape" in request.remarks()[0]
        assert shape(request.inputs(), "wing", row=5).points[:, 1].tolist() == y[0].tolist()
        assert refused(model.prepare_request, shapes, ROWS, "flow-2", 1, strict=True) == "P2"
        path = tmp_path / f"out{k}.gamut"
        request.publish(ROWS, [Answer("pressure", "Pa", [("row", "row", 2), ("cells", "wing", 1)],
                                      np.array([7], I64), np.array([[4.0], [5.0]]))], path)
        kept = reference(exchange.open_study(path), "wing")
        assert (kept is None) if other is None else kept.tolist() == other.tolist()


def test_a_reference_shape_that_differs_is_told_when_the_shape_is_computed(tmp_path):
    model = shape_model(tmp_path / "shape.gamut")
    q = loads()
    wing(q, 3, x=np.zeros((3, 3)), y=np.zeros((3, 3)))
    assert model.prepare_request(q, ROWS, "r", 1, strict=True).remarks() == []
    q = loads()
    wing(q, 3, x=np.zeros((3, 3)), y=np.zeros((3, 3)), reference=FLAT + 1)
    assert "reference shape" in model.prepare_request(q, ROWS, "r", 1).remarks()[0]
    assert refused(model.prepare_request, q, ROWS, "r", 1, strict=True) == "P2"


def test_an_unfinished_query_is_refused(tmp_path):
    q = loads()
    add_position_mesh(q, "tail", "m", SITES, "elsewhere", dimensions=2)
    assert refused(shape_model(tmp_path / "shape.gamut").prepare_request, q, ROWS, "r", 1) == "X3"


def test_a_prediction_with_a_shape_is_not_for_3_0(tmp_path):
    shapes, _ = predicted(tmp_path)
    model = flow_model(tmp_path / "flow.gamut")
    answer = [Answer("pressure", "Pa", [("row", "row", 1), ("cells", "wing", 1)],
                     np.array([7], I64), np.array([[4.0]]))]
    request = model.prepare_request(shapes, ROWS[:1], "flow-1", 1)
    request.publish(ROWS[:1], answer, tmp_path / "yes.gamut")
    with pytest.raises(ExchangeError, match="from version 3.1"):
        exchange.repack(tmp_path / "yes.gamut", tmp_path / "no.gamut", for_reader="3.0")
    exchange.open_study(tmp_path / "yes.gamut").validate()


def test_a_query_has_the_support_as_the_model_declares_it(tmp_path):
    model = flow_model(tmp_path / "flow.gamut")

    def query(build):
        q = exchange.new_study()
        q.set_text("file_id", "q")
        q.set_revision(1)
        q.set_rows(ROWS)
        build(q)
        return refused(model.prepare_request, q, ROWS, "r", 1)

    def fixed(q):
        q.add_support("wing", "m", SITES, FLAT)
        triangle(q)
        for axis in "xy":
            q.add_typed_quantity(axis + "_wing", "m", np.zeros((2, 3)), support="wing")
            q.set_component(axis + "_wing", "position", axis)

    def vector(q):
        wing(q, 2, x=np.zeros((2, 3)), y=np.zeros((2, 3)), vector="other")

    def missing(q):
        add_position_mesh(q, "wing", "m", SITES, "position", dimensions=2)
        triangle(q)
        for axis in "xy":
            q.add_typed_quantity(axis + "_wing", "m", np.array([[0, 0, np.nan]] * 2), support="wing",
                                 reasons=np.array([[0, 0, 2]] * 2, np.uint8))
            q.set_component(axis + "_wing", "position", axis)

    assert query(fixed) == query(vector) == "P2"
    assert query(missing) == "P8"


def test_the_positions_are_all_given_or_all_computed(tmp_path):
    def contract(inputs, results, extra=False):
        s = exchange.new_study()
        s.add_typed_quantity("load", "N", np.empty(0))
        s.declare_input("load", "condition", (0.0, 10.0))
        wing(s, 0)
        if extra:
            s.add_typed_quantity("thickness", "m", np.empty((0, 3)), support="wing")
        s.create_contract("m", 1, [Operation("o", "t", inputs, {r: r for r in results}, {})],
                          tmp_path / "m.gamut")
    assert refused(contract, ["load", "x_wing"], ["y_wing"]) == "M6"
    # A field on a shape that is not known yet.
    assert refused(contract, ["load", "thickness"], ["x_wing", "y_wing"], True) == "M6"
    contract(["load", "thickness", "x_wing", "y_wing"][:1], ["x_wing", "y_wing", "thickness"], True)


def measured(rows, x, y, reasons=None, dtype=float, **more):
    s = exchange.new_study()
    s.set_rows(np.array(rows, I64))
    add_position_mesh(s, "wing", "m", SITES, "position", **(more or {"dimensions": 2}))
    triangle(s)
    for axis, values in (("x", x), ("y", y)):
        s.add_typed_quantity(axis + "_wing", "m", np.asarray(values, dtype), support="wing",
                             reasons=reasons if axis == "y" else None)
        s.set_component(axis + "_wing", "position", axis)
    return s


def results(base, *a, **k):
    s = measured(*a, **k)
    s.set_text("computed_from_version_id", base.text("version_id"))
    return s


X, Y = np.arange(6.0).reshape(2, 3), np.arange(6.0).reshape(2, 3) / 8


@pytest.mark.parametrize("check", ["as_read", "all"])
@pytest.mark.parametrize("dtype", [np.float32, np.float64])
def test_a_study_holds_measured_shapes(tmp_path, check, dtype):
    gone = np.array([[0, 0, 0], [0, 2, 0]], np.uint8)
    y = np.where(gone, np.nan, Y)
    s = measured((1, 2), X, y, gone, dtype)
    s.add_typed_quantity("pressure", "Pa", X * 2, support="wing")
    assert shape(s, "wing", row=1).points.tolist() == np.column_stack([X[0], Y[0]]).tolist()
    s.create(tmp_path / "a.gamut")
    with exchange.open_study(tmp_path / "a.gamut", check=check) as a:
        assert reference(a, "wing") is None
        assert a.support_info("wing")[:2] == ("position_fields", "m")
        assert shape(a, "wing", row=1).points.tolist() == np.column_stack([X[0], Y[0]]).tolist()
        # One missing position leaves the row without a shape, not without values.
        with pytest.raises(gamut.GamutError, match="no shape in row ID 2.*point ID 20"):
            shape(a, "wing", row=2)
        assert a.block("pressure", np.array([2], I64))[0].tolist() == [(X[1] * 2).tolist()]
        a.create(tmp_path / "copy.gamut")
        a.validate()
    with exchange.open_study(tmp_path / "copy.gamut") as b:
        assert shape(b, "wing", row=1).points.tolist() == np.column_stack([X[0], Y[0]]).tolist()


def test_late_values_come_with_the_shape_that_they_are_on(tmp_path):
    gone = np.array([[0, 0, 0], [0, 2, 0]], np.uint8)
    y = np.where(gone, np.nan, Y)
    measured((1, 2), X, y, gone).create(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut")

    def late(name, y, reasons):
        s = results(a, (1, 2), X, y, reasons)
        s.add_typed_quantity("pressure", "Pa", X * 2, support="wing")
        return a.add_results(s, 2, tmp_path / name)

    # A position that both lack is no disagreement. One that the base has is given again.
    assert late("b.gamut", y, gone).values == 6
    less = np.array([[0, 0, 0], [0, 2, 2]], np.uint8)
    assert refused(late, "no.gamut", np.where(less, np.nan, Y), less) == "R5"
    # Nothing but missing values is no result.
    none = results(a, (2,), X[1:], y[1:], gone[1:])
    none.add_typed_quantity("cl", "1", np.array([np.nan]), reasons=np.array([2], np.uint8))
    a.add_results(none, 2, tmp_path / "c.gamut", missing="not observed")   # a new quantity, failed so far
    c = exchange.open_study(tmp_path / "c.gamut")
    more = exchange.new_study()
    more.set_rows(np.array([2], I64))
    more.add_typed_quantity("cl", "1", np.array([np.nan]), reasons=np.array([2], np.uint8))
    more.set_text("computed_from_version_id", c.text("version_id"))
    assert refused(c.add_results, more, 3, tmp_path / "no.gamut") == "R5"


def test_a_shape_larger_than_one_part_is_read_whole(tmp_path):
    n = 70000   # the core reads 65536 sites at a time
    rng = np.random.default_rng(3)
    given = rng.random((2, 2, n))
    given[1, 0, 69999] = np.nan
    s = exchange.new_study()
    s.set_rows(np.array([1, 2], I64))
    add_position_mesh(s, "wing", "m", np.arange(n, dtype=I64), "position", dimensions=2)
    for k, dtype in enumerate((np.float32, np.float64)):
        values = given[:, k].astype(dtype)
        s.add_typed_quantity("xy"[k], "m", values, support="wing",
                             reasons=np.isnan(values).astype(np.uint8) if k == 0 else None)
        s.set_component("xy"[k], "position", "xy"[k])
    s.create(tmp_path / "a.gamut")
    with exchange.open_study(tmp_path / "a.gamut") as a:
        points = shape(a, "wing", row=1).points
        assert np.array_equal(points[:, 0], given[0, 0].astype(np.float32))
        assert np.array_equal(points[:, 1], given[0, 1])
        with pytest.raises(gamut.GamutError, match="row ID 2.*point ID 69999"):
            shape(a, "wing", row=2)


def damaged_chunk(source, target, name):
    """A copy in which the first chunk of `name` has a wrong byte."""
    shutil.copy(source, target)
    with h5py.File(source) as f:
        chunk = f[name].id.get_chunk_info(0)
    with open(target, "r+b") as f:
        f.seek(chunk.byte_offset + chunk.size // 2)
        byte = f.read(1)
        f.seek(-1, 1)
        f.write(bytes([byte[0] ^ 0xFF]))


def test_a_damaged_reference_shape_is_no_damage_of_a_row(tmp_path):
    measured((1, 2), X, Y, reference=FLAT).create(tmp_path / "a.gamut")
    damaged_chunk(tmp_path / "a.gamut", tmp_path / "b.gamut", "gamut_reference_wing")
    with exchange.open_study(tmp_path / "b.gamut") as b:
        assert shape(b, "wing", row=1).points.tolist() == np.column_stack([X[0], Y[0]]).tolist()
        assert refused(reference, b, "wing") == "V3"
    damaged_chunk(tmp_path / "a.gamut", tmp_path / "c.gamut", "y_wing")
    with exchange.open_study(tmp_path / "c.gamut") as c:
        assert refused(shape, c, "wing", row=1) == "V3"


def test_what_validation_refuses_is_not_returned_afterwards(tmp_path):
    gone = np.array([[0, 0, 0], [0, 2, 0]], np.uint8)
    measured((1, 2), X, np.where(gone, np.nan, Y), gone).create(tmp_path / "a.gamut")
    # Every value present, beside a plane of zeros that should not be there.
    with h5py.File(tmp_path / "a.gamut", "r+") as f:
        f["y_wing"][...] = Y
        f["gamut_reason_y_wing"][...] = 0
    with exchange.open_study(tmp_path / "a.gamut") as a:
        shape(a, "wing", row=2)   # nothing read so far shows it
        assert refused(a.validate) == "X12"
        assert refused(shape, a, "wing", row=2) == "X12"
        assert refused(a.block, "y_wing", a.rows()) == "X12"
        a.block("x_wing", a.rows())


def test_damage_that_validation_finds_is_not_returned_afterwards(tmp_path):
    n = 300_000   # several chunks per row
    s = exchange.new_study()
    s.set_rows(np.array([1, 2], I64))
    add_position_mesh(s, "wing", "m", np.arange(n, dtype=I64), "position", dimensions=1)
    s.add_quantity("x", "m", np.random.default_rng(1).random((2, n)), support="wing")
    s.set_component("x", "position", "x")
    s.create(tmp_path / "a.gamut")
    damaged_chunk(tmp_path / "a.gamut", tmp_path / "b.gamut", "x")
    with exchange.open_study(tmp_path / "b.gamut") as b:
        shape(b, "wing", row=2)
        assert refused(b.validate) == "V3"
        assert refused(shape, b, "wing", row=2) == "V3"


def test_what_the_position_fields_need(tmp_path):
    def save(change):
        s = measured((1, 2), X, Y)
        change(s)
        return refused(s.create, tmp_path / "no.gamut")

    def only(axis):
        s = exchange.new_study()
        s.set_rows(np.array([1, 2], I64))
        add_position_mesh(s, "wing", "m", SITES, "position", dimensions=2)
        if axis:
            s.add_quantity("a", "m", X, support="wing")
            s.set_component("a", "position", axis)
        return refused(s.create, tmp_path / "no.gamut")

    assert only(None) == only("x") == only("y") == "X3"
    assert save(lambda s: s.set_component("x_wing", None, None)) == "X3"
    assert save(lambda s: (s.add_quantity("z", "m", X, support="wing"), s.set_relation("x_wing", "z", statistic="std"))) == "X2"
    for units, dtype, rule in (("mm", float, "X9"), ("m", I64, "X4")):
        s = exchange.new_study()
        s.set_rows(np.array([1], I64))
        add_position_mesh(s, "wing", "m", SITES, "position", dimensions=1)
        s.add_typed_quantity("a", units, np.zeros((1, 3), dtype), support="wing")
        s.set_component("a", "position", "x")
        assert refused(s.create, tmp_path / "no.gamut") == rule
    assert not (tmp_path / "no.gamut").exists()


def test_gamut_3_0_has_no_such_support(tmp_path):
    s = measured((1, 2), X, Y)
    with pytest.raises(ExchangeError, match="from version 3.1"):
        for_3_0(s.create, tmp_path / "old.gamut")
    # A file of version 3.0 whose support says that its positions are fields.
    s = exchange.new_study()
    s.set_rows(np.array([1, 2], I64))
    s.add_support("wing", "m", SITES, FLAT)
    for axis in "xy":
        s.add_quantity(axis + "_wing", "m", X, support="wing")
        s.set_component(axis + "_wing", "position", axis)
    for_3_0(s.create, tmp_path / "old.gamut")
    exchange.open_study(tmp_path / "old.gamut").release()
    with h5py.File(tmp_path / "old.gamut", "r+") as f:
        f["wing"].attrs.create("gamut_kind", np.bytes_("position_fields"))
        f["wing"].attrs.create("gamut_position_vector", np.bytes_("position"))
        f["wing"].attrs.create("gamut_coordinates", np.bytes_("x/y"))
    with pytest.raises(ExchangeError, match="an unmarked gamut/2 file does not"):
        exchange.open_study(tmp_path / "old.gamut")


def test_a_batch_and_added_results_keep_the_shapes(tmp_path):
    a = measured((1, 2), X, Y)
    a.create(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut")
    # Sites in another order, matched by ID.
    order = [2, 0, 1]
    b = exchange.new_study()
    b.set_rows(np.array([3], I64))
    add_position_mesh(b, "wing", "m", SITES[order], "position", dimensions=2)
    triangle(b)
    for axis, v in (("x", X[:1] + 9), ("y", Y[:1] + 9)):
        b.add_quantity(axis + "_wing", "m", v[:, order], support="wing")
        b.set_component(axis + "_wing", "position", axis)
    a.create_revision(b, 2, tmp_path / "b.gamut")
    got = shape(exchange.open_study(tmp_path / "b.gamut"), "wing", row=3)
    assert got.points.tolist() == np.column_stack([X[0] + 9, Y[0] + 9]).tolist()

    # Pressure that arrives later comes with the shape it was computed on.
    r = results(a, (1, 2), X, Y)
    r.add_quantity("pressure", "Pa", X, support="wing")
    a.add_results(r, 2, tmp_path / "r.gamut")
    assert exchange.open_study(tmp_path / "r.gamut").block("pressure", np.array([2], I64))[0].tolist() == [X[1].tolist()]
    # Another shape, another vector or a reference shape is not the base's.
    assert refused(a.add_results, results(a, (1, 2), X + 1, Y), 2, tmp_path / "no.gamut")
    assert refused(a.add_results, results(a, (1, 2), X, Y, reference=FLAT), 2, tmp_path / "no.gamut") == "R3"


def test_results_cannot_move_a_fixed_support(tmp_path):
    a = exchange.new_study()
    a.set_rows(np.array([1, 2], I64))
    a.add_support("wing", "m", SITES, FLAT)
    triangle(a)
    a.add_quantity("pressure", "Pa", X, support="wing")
    a.create(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut")
    assert refused(a.add_results, results(a, (1, 2), X, Y), 2, tmp_path / "no.gamut") == "R3"


def test_shapes_can_arrive_for_some_rows(tmp_path):
    a = exchange.new_study()
    a.set_rows(np.array([1, 2], I64))
    a.add_quantity("load", "N", np.array([1.0, 2.0]))
    a.create(tmp_path / "a.gamut")
    a = exchange.open_study(tmp_path / "a.gamut")
    a.add_results(results(a, (2,), X[:1], Y[:1]), 2, tmp_path / "b.gamut", missing="failed")
    b = exchange.open_study(tmp_path / "b.gamut")
    assert shape(b, "wing", row=2).points.tolist() == np.column_stack([X[0], Y[0]]).tolist()
    with pytest.raises(gamut.GamutError, match="no shape in row ID 1"):
        shape(b, "wing", row=1)
    b.add_results(results(b, (1,), X[1:], Y[1:]), 3, tmp_path / "c.gamut")
    c = exchange.open_study(tmp_path / "c.gamut")
    assert shape(c, "wing", row=1).points.tolist() == np.column_stack([X[1], Y[1]]).tolist()
    assert b.text("version_id") in c.text("ancestor_version_ids").split("/")


def attribute(name, key, value):
    return lambda f: f[name].attrs.create(key, np.bytes_(value))


@pytest.mark.parametrize("reference, damage, rule", [
    (False, lambda f: f["wing"].attrs.__delitem__("gamut_position_vector"), "X2"),
    (False, lambda f: f["wing"].attrs.__delitem__("gamut_coordinates"), "X2"),
    (False, attribute("wing", "gamut_coordinates", "x"), "X3"),
    (False, attribute("wing", "gamut_coordinates", "y/x"), "X2"),
    (False, attribute("wing", "gamut_coordinates", "x/y/z"), "X3"),
    (True, attribute("wing", "gamut_coordinates", "x/y/z"), "X5"),
    (False, attribute("wing", "gamut_position_vector", "elsewhere"), "X3"),
    (False, attribute("wing", "gamut_position_vector", "a/b"), "X3"),
    (True, attribute("wing", "gamut_kind", "support"), "X2"),
    (True, attribute("wing", "gamut_kind", "moving"), "X2"),
    (False, lambda f: [f["y_wing"].attrs.__delitem__(k) for k in ("gamut_component", "gamut_vector")], "X3"),
    (False, attribute("y_wing", "units", "mm"), "X9"),
    (True, attribute("gamut_reference_wing", "units", "mm"), "X9"),
    (True, lambda f: f.move("gamut_reference_wing", "gamut_points_wing"), "X6"),
])
def test_a_file_that_breaks_a_rule_is_refused(tmp_path, reference, damage, rule):
    measured((1, 2), X, Y, **({"reference": FLAT} if reference else {})).create(tmp_path / "a.gamut")
    exchange.open_study(tmp_path / "a.gamut").release()
    shutil.copy(tmp_path / "a.gamut", tmp_path / "b.gamut")
    with h5py.File(tmp_path / "b.gamut", "r+") as f:
        damage(f)
    assert refused(exchange.open_study, tmp_path / "b.gamut") == rule
