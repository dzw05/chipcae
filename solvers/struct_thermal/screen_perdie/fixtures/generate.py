"""Make tiny C++ inputs from the two supplied, synthetic v3 vectors."""
import json
import sys
from pathlib import Path


def fixture(name):
    return json.loads(Path(__file__).with_name(name).read_text(encoding="utf-8"))


def values(items):
    return "{" + ", ".join(map(str, items)) + "}"


def generate(out):
    table = fixture("non-square-index.json")
    rows = table["索引对照"]
    if (table["nx"], table["ny"], table["nz"]) != (2, 3, 4) or len(rows) != 24:
        raise ValueError("incomplete index vector")
    for key in ("原型下标", "v3下标"):
        if sorted(r[key] for r in rows) != list(range(24)):
            raise ValueError(key)
    for axis in "xyz":
        print(f'const std::vector<double> {axis}_m{values(table[axis + "_m"])};', file=out)
    print("constexpr Index indices[] = {", file=out)
    for r in rows:
        print(values(r[k] for k in ("i", "j", "k", "原型下标", "v3下标")) + ",", file=out)
    print("};", file=out)

    case = fixture("case-v3.json")
    active, neighbor = case["dies"]
    spot, = active["spots"]
    print(f'constexpr double ambient = {case["boundary"]["ambient_C"]};', file=out)
    print(f'constexpr double input_W = {active["power_W"]};', file=out)
    print(f'constexpr double neighbor_W = {neighbor["power_W"]};', file=out)
    print(f'const Spot original{{"{spot["spot_id"]}", {values(spot["rect_um"])}, '
          f'{spot["power_W"]}}};', file=out)


if __name__ == "__main__":
    with Path(sys.argv[1]).open("w", encoding="utf-8") as output:
        generate(output)
