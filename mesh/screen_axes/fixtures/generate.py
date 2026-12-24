"""Turn the two synthetic handoff vectors into typed C++ inputs, offline."""

import argparse
import hashlib
import json
from pathlib import Path


def record(*fields):
    return "{" + ", ".join(fields) + "}"


def literal(value):
    if isinstance(value, list):
        return record(*(literal(x) for x in value))
    return json.dumps(value, allow_nan=False)


def evidence():
    # These labels describe synthetic inputs only. Preserve ordered dependencies.
    result = {"layout": None, "applicability": "synthetic mesh test only",
              "risks": ["no layout mapping", "no engineering validation"]}
    deps = []
    for name in ("equivalent", "projection", "recovery"):
        source = "synthetic-" + name
        digest = hashlib.sha256(source.encode()).hexdigest()
        result[name] = dict(source=source, version="1", sha256=digest, depends_on=deps)
        deps = [digest, *deps]
    return literal(json.dumps(result, separators=(",", ":")))


def generate(directory):
    root = Path(__file__).parent
    case = json.loads((root / "case-v3-mesh.json").read_text(encoding="utf-8"))
    index = json.loads((root / "non-square-index.json").read_text(encoding="utf-8"))
    lines = [
        "#pragma once", "#include <chipcae/mesh/screen_axes/v1/mesh_plan.hpp>",
        "namespace fixture {", "using namespace chipcae::mesh::screen_axes::v1;",
        "inline MeshInput coverage_input() {", "MeshInput input;",
        "input.footprint_um = " + literal(case["footprint_um"]) + ";",
        "input.material_evidence = " + evidence() + ";",
    ]

    def append(collection, *fields):
        lines.append(f"input.{collection}.push_back({record(*fields)});")

    for layer in case["layers"]:
        append("layers", literal(layer["layer_id"]), literal(layer["thickness_um"]),
               literal(layer["material_id"]))
    for material in case["materials"]:
        append("materials", literal(material["material_id"]), '""',
               literal([material["k_W_mK"]]))
    for die in case["dies"]:
        spots = [record(literal(s["spot_id"]), literal(s["rect_um"]), literal(s["power_W"]))
                 for s in die["spots"]]
        append("dies", literal(die["die_id"]), literal(die["layer_id"]),
               literal(die["material_id"]), literal(die["rect_um"]), literal(die["power_W"]),
               record(*spots))
    for block in case["material_blocks"]:
        append("blocks", "std::int64_t" + record(literal(block["block_id"])),
               literal(block["layer_id"]), literal(block["rect_um"]), literal(block["material_id"]))
    lines.extend(["return input;", "}", "inline constexpr Shape index_shape = " +
                  literal([index["nx"], index["ny"], index["nz"]]) + ";",
                  "struct Row { Cell cell; std::int64_t id, prototype; };",
                  "inline constexpr Row rows[] = {"])
    for row in index["索引对照"]:
        lines.append(record(literal([row["i"], row["j"], row["k"]]),
                            literal(row["v3下标"]), literal(row["原型下标"])) + ",")
    lines.extend(["};", "} // namespace fixture", ""])
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "fixture.hpp").write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-dir", type=Path, required=True)
    generate(parser.parse_args().output_dir)
