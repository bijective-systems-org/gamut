# Draft examples

Runnable examples of the `gamut-draft/2` C interface. The
[draft guide](../README.md) shows how to build the library and run each one.

| File | Shows |
|---|---|
| [quickstart.py](quickstart.py) | scalar rows without a support, written and read back |
| [vibration.py](vibration.py) | fixed frequency and direction axes, a withheld value, and a block read by row ID, coordinate and label |
| [coupled.py](coupled.py) | two supports, an affine model, a revision and an evaluation |
| [moving.py](moving.py) | two changing supports, the samples of chosen rows by row ID, and a revision that adds an instance |
| [evaluate_model.c](evaluate_model.c) | a C program that evaluates a model file for rows of a query file |
| [exchange_ctypes.py](exchange_ctypes.py) | the ctypes glue the Python examples share |
| [glue_test.py](glue_test.py) | checks that the glue refuses arrays it cannot pass faithfully, dense and packed |

The glue converts types and nothing more. Every rule belongs to the core.
It is written for these examples and is not a Python package.
