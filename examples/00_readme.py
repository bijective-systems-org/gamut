"""Write three runs to first.gamut, print what the file holds, and read one result."""
import gamut

with gamut.create("first.gamut", source="example sweep",
                  inputs={"alpha": {"units": "degree", "role": "condition"}},
                  results={"cl": "1"}) as study:
    for alpha, cl in ((0.0, 0.0), (2.0, 0.22), (4.0, 0.44)):
        study.add_run({"alpha": alpha, "cl": cl})

with gamut.open("first.gamut") as study:
    print(study)
    lift = study.values("cl")

print("cl:", " ".join(f"{value:.2f}" for value in lift))
