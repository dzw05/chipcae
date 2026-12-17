"""Check uniform element heights in exported synthetic IPC-2581 stacks."""
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile


def check_stack(binary, thickness_mm, expected):
    layers = "".join(
        f'<Layer name="L{i}" layerFunction="DIELECTRIC" side="INTERNAL" polarity="POSITIVE"/>'
        for i in range(len(thickness_mm))
    )
    stack = "".join(
        f'<StackupLayer layerOrGroupRef="L{i}" thickness="{value}" sequence="{i}" matDes="FR4"/>'
        for i, value in enumerate(thickness_mm)
    )
    with tempfile.TemporaryDirectory() as tmp:
        board = Path(tmp) / "board.xml"
        board.write_text(f"""<IPC-2581 revision="C"><Ecad><CadData>{layers}
<Stackup><StackupGroup name="S">{stack}</StackupGroup></Stackup>
<Step name="board"><Profile><Polygon><PolyBegin x="0" y="0"/>
<PolyStepSegment x="10" y="0"/><PolyStepSegment x="10" y="5"/>
<PolyStepSegment x="0" y="5"/></Polygon></Profile></Step></CadData></Ecad></IPC-2581>""")
        output = Path(tmp) / "stack.json"
        subprocess.run([binary, board, "-o", output, "--material-map",
                        Path(__file__).resolve().with_name("material_map.json")],
                       cwd=tmp, check=True)
        exported = json.loads(output.read_text())["layers"]

    heights = []
    counts = []
    for i, layer in enumerate(exported):
        count = layer["n_elem_min"]
        if type(count) is not int or count < 1 or layer["grading"] != 1:
            raise AssertionError(layer)
        if not math.isclose(layer["thickness"], thickness_mm[i] * 1e-3, rel_tol=1e-12):
            raise AssertionError(layer)
        heights.append(layer["thickness"] / count)
        counts.append(count)
    for i, (left, right) in enumerate(zip(heights, heights[1:])):
        if max(left, right) / min(left, right) > 2:
            raise AssertionError(f"{thickness_mm} interface {i}: {left} vs {right}")
    if counts != expected:
        raise AssertionError(f"{thickness_mm}: got {counts}, expected {expected}")


if __name__ == "__main__":
    for thicknesses, counts in [
        ([1], [1]),
        ([1, 1.5, 1], [1, 1, 1]),
        ([1, 2, 1], [1, 1, 1]),
        ([9, 1, 7, 1, 5], [5, 1, 4, 1, 3]),
        ([8, 8, 1], [2, 4, 1]),  # Splitting the middle layer forces a rescan.
    ]:
        check_stack(sys.argv[1], thicknesses, counts)
