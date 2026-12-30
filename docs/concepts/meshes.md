# Meshes and fields

A result has one value per run, or it is a field, with one value per node
or per cell of a mesh in every run. A `gamut/1` file has one of three types,
read from what it holds:

| Type | The file has | What it allows |
|---|---|---|
| table | no mesh | the run table |
| shared mesh | one mesh that every run uses; without cells, a point cloud | everything a table allows, plus reads of one node or region across every run, a whole field as one array, comparisons node by node |
| changing mesh | a mesh per run, or per group of runs | one run's fields and the run table |

## The shared mesh

When every run uses the same mesh, node k is the same point in every run.
The mesh is stored once, and each field is one array of runs × nodes (or
runs × cells). Reading one run is a row of it, one region of every run a
set of columns, and one node across every run a single column; each is
one read, and a read decompresses only the stored chunks that hold what
it asks for.

```console
$ gamut info cylinder.gamut
Study 'cylinder.gamut' (gamut/2, version 3.1)
  rows         9, IDs 0, 1, 2, 3, ...
  inputs       gamma    m2 s-1  one per row, condition
  results      cp       1       at the nodes of mesh
  meshes       mesh     m       the same in every row, 576 points, 528 cells
  mesh labels  surface          at the nodes of mesh: field and wall
  identity     ... revision 2, parent revision 1, grew from 1 earlier version
  source       example sweep
  made         ... with Gamut ...
  marking      none declared
  checked      what the file declares; gamut validate checks every value
```

The cells and the mesh labels never change in a shared mesh. The points may
move. A mesh is declared with the way it varies:

| `varies` | Each run has | For |
|---|---|---|
| left out | the same points and cells | a sweep of conditions on one mesh |
| `"points"` | the same cells, its own points | a family of shapes meshed with one topology, or a mesh that deforms |
| `"mesh"` | a mesh of its own | shapes meshed separately, a refinement study |

Several runs can have the same shape or mesh, as when each shape of a family runs at
several conditions. `"group"` then names the label that says which shape a run has,
and the file stores each [once](../guide/03-geometry-families.md). In `gamut/2`, runs
can also name a shape by a number, `shape_id`.

In a `gamut/1` file the attribute `per` of the mesh records this: `fixed`,
`group:<label>` or `run`.

The producer establishes that node *k* represents the same feature in
every run. Matching connectivity alone cannot establish this. A shared
mesh stores the connectivity once. In `gamut/1`, the `support_id` identifies
the mesh by a digest of its node count and connectivity, including the
coordinates for a fixed point cloud. For `gamut/2`, see the
[checks when joining studies](../guide/09-combining-files.md#parallel-jobs-in-gamut2).

## Mesh labels

A mesh label is an integer per node or per cell that describes the mesh:
a zone, a boundary patch, a material, a CAD face. Like a run label it can
name a table of names, `field` and `wall` for the cylinder above, and
`values` gives those names. A boundary condition is a cell label on boundary
faces, with its values as inputs or as fields on those faces.

In `gamut/2`, use one membership label per region when regions overlap.
Boundary curves can be line cells in the surface mesh. Give a floating-point
surface result the reason `"not applicable"` on those lines. For an oriented
surface, state the convention in the mesh description, for example
“Corners run counterclockwise when viewed from outside.”

A mesh label stays with the stored mesh. If a CAD face ID changes from
run to run on the same nodes, a complete `int64` field with units `1`
can hold it. Describe what the IDs mean. A reader sees a numerical
field without category names or missing reasons. Gamut 3.1 has no
categorical field that varies by run.

## Fields

A field lives at the nodes or at the cells, as it was declared. A vector is
stored as one field per component: `velocity_x`, `velocity_y`, `velocity_z`.
Declared with `"vector": ["x", "y", "z"]`, it is given and read as one array
with a column per direction. Where x points is said in the description of the mesh or
the vector (`gamut/2`) or in a note. For one force per run, `gamut/2` has
[axes with labels](../guide/11-several-meshes.md#say-where-the-axes-point). A field can hold float32 or float64 values. A
`gamut/2` field can also hold int64 values.

## The changing mesh

When the mesh differs from run to run, each run, or each member of a
group, has its own mesh, an *instance* with its own nodes, cells and mesh
labels. Instances and fields are stored end to end, with offsets saying
where each begins, as VTKHDF stores meshes that change from step to
step. Nothing claims that node k of one instance relates to node k of
another, so operations that need it are refused on a changing mesh, with
a message that says so. Turning such a study into a shared-mesh one needs
a correspondence between the meshes, which a mapping or morphing tool
produces.

## Time

A transient run is several rows, one per saved time. Time is an input
with the role `time`, and a group label names the run each row belongs
to, so a viewer can animate one run and a trainer can hold out whole
runs. Runs may differ in length and in when they save.

## Uncertainty and derivatives

A result may describe another result, named in its `of`: a standard
deviation, a quantile at a stated probability, or a derivative with
respect to an input or, in `gamut/1`, to node position (an adjoint sensitivity).
Tools find these by the declaration rather than by name: a viewer draws
error bars from a standard deviation, and a surrogate takes derivatives
as extra training data.

[Example 2](../guide/02-one-mesh.md) writes the cylinder above;
examples [3](../guide/03-geometry-families.md) to
[6](../guide/06-uncertainty-and-gradients.md) cover families, changing
meshes, time and uncertainty.

## Meshes in gamut/2

A `gamut/2` study can have several meshes in one run, each with its name.
The points and cells can have numbers of their own, `point_ids` and
`cell_ids`. A mesh without cells is a set of points, such as probes. The
points themselves can be a result, with an uncertainty, when a model computes
them. Its specification and `gamut.exchange` say *support* for a mesh and
*site* for a node.
