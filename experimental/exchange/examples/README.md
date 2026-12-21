# Draft examples

Runnable examples of the `gamut-draft/2` interfaces. The
[draft guide](../README.md) shows how to build the library and run each one.

| File | Shows |
|---|---|
| [quickstart.py](quickstart.py) | scalar rows without a support, written and read back |
| [identify.c](identify.c) | choose a reader from the file's declarations before opening it |
| [notes.py](notes.py) | distinguish a file's distribution statement from a marking on a probe |
| [precision.py](precision.py) | read a solver’s precision declaration separately from the storage type |
| [runs.py](runs.py) | the last observation in a held-out run, using the split, group and time declarations |
| [limits.py](limits.py) | a quantile selected by its target, compared with a constant in the same units |
| [vibration.py](vibration.py) | fixed frequency and direction axes, a withheld value, and a block read by row ID, coordinate and label |
| [probes.py](probes.py) | a line of pressure taps and a set of 3D temperature probes in one row |
| [cells.py](cells.py) | look up pressure at each corner of two cells that share an edge |
| [face_flux.py](face_flux.py) | distinguish a site reading from a face reading with the same ID |
| [regions.py](regions.py) | find inlet edges and their vertex IDs before the first run |
| [components.py](components.py) | find the same vector component under two different field names |
| [coupled.py](coupled.py) | two supports, a revision and a model contract for the C application |
| [receiver.py](receiver.py) | request the same rows and check the prediction through `gamut.exchange` |
| [receiver.cpp](receiver.cpp) | create a study and a model contract, compute heat flux in C++ and check the saved prediction |
| [moving_grid.py](moving_grid.py) | find temperatures at a beam tip across cases that share two shapes |
| [remeshing.py](remeshing.py) | find the outlet cell on two pipe grids and read its pressure in three cases |
| [moving.py](moving.py) | two changing supports, the samples of chosen rows by row ID, and a revision that adds an instance |
| [model_inputs.c](model_inputs.c) | read the length, units and bounds of a model input without running it |
| [boundary_model.c](boundary_model.c) | distinguish two boundary fields from a wall profile of the same length |
| [evaluate_model.c](evaluate_model.c) | the application that interprets `example.affine/1` and supplies predictions |
| [exchange_ctypes.py](exchange_ctypes.py) | load the Python layer from this source tree |
| [glue_test.py](glue_test.py) | checks that the glue refuses arrays it cannot pass faithfully, dense and packed |

Start with [the Python receiver](../README.md#use-the-same-contract-from-python)
to use the package. The other Python examples load the same layer directly
from this checkout and take the path to the library as an argument.
