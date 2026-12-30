"""Report what a gamut/2 file declares without running a model.

    python received.py FILE

Use the installed gamut package and small, trusted local files.
Gamut checks the whole file first. The report omits observations and operator
data. The script exits 0 after the report and 1 for a file it cannot
inspect, including gamut/1.
"""

import sys

from gamut import exchange
from gamut.exchange import safe

if len(sys.argv) != 2:
    sys.exit("usage: python received.py FILE")
path = sys.argv[1]
try:
    reader = exchange.identify(path)  # the root declarations alone
    if reader in (exchange.V1_DATA, exchange.V1_MODEL):
        sys.exit("A gamut/1 file. Open it with gamut.open.")
    if reader not in (exchange.STUDY, exchange.CONTRACT):
        sys.exit(f"This package has no reader for code {reader}.")
    if reader == exchange.STUDY:
        opened = exchange.open_study(path, check="all")   # every value, before the report
    else:
        opened = exchange.open_contract(path)
except exchange.ExchangeError as e:
    sys.exit(f"Stopped. {e}")

with opened:
    model = reader == exchange.CONTRACT
    layout = opened.layout() if model else opened
    marking = layout.text("marking")
    print(f"Marking: {safe(marking)}" if marking is not None else "No marking declared")
    if model:
        file_id, revision = opened.identity()
        print(f"{exchange.FORMAT} model contract {safe(file_id)} revision {revision}")
        for op in opened.operations():
            print(f"  {safe(op.name)} of type {safe(op.type)} takes {safe(', '.join(op.inputs))}")
            for result, key in op.results.items():
                print(f"    supplies {safe(result)} as output {safe(key)}")
    else:
        claim = opened.attribution()
        file_id = safe(opened.text("file_id") or "(no file_id)")
        revision, _ = opened.revision()
        version = f"revision {revision}" if revision is not None else "(no revision)"
        print(f"{exchange.FORMAT} study {file_id} {version}")
        print("  no prediction claimed" if claim is None else
              f"  prediction claimed from model {safe(claim.model[0])} revision {claim.model[1]}, "
              f"query {safe(claim.query[0])} revision {claim.query[1]}")
    for name in layout.names(exchange.QUANTITIES):
        units, _, dims = layout.describe(name)
        shape = ", ".join(f"{role} {safe(dim)} {n}" if role != "row" else f"rows {n}"
                          for role, dim, n in dims) or "constant"
        print(f"  {safe(name)} in {safe(units)}, {layout.dtype(name)} [{shape}]")
        if declared := layout.input(name):
            role, bounds = declared
            limits = f" from {bounds[0]} to {bounds[1]}" if bounds else ""
            print(f"    input {safe(role)}{limits}")
        if relation := layout.relation(name):
            details = ", ".join(f"{key} {safe(str(value))}" for key, value in relation.items())
            print(f"    describes {details}")
        if component := layout.component(name):
            vector, axis = component
            print(f"    component {safe(axis)} of {safe(vector)}")
        bits = layout.round_bits(name)
        if bits is not None:
            print(f"    round_bits {bits}")
    for name in layout.names(exchange.MESH_LABELS):
        label = layout.mesh_label(name)
        kind = f"{len(label.categories)} categories" if label.categories else "signed identifiers"
        print(f"  label {safe(name)} on {safe(label.dimension)} of {safe(label.support)}, {kind}")
