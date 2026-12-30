#!/usr/bin/env python3
"""Mock chipcae-import. Test-only input contents select a mode (success by default).

The first input line selects protocol outcomes; this fixture does not parse ECAD.
"""
import argparse
import json
import pathlib
import sys
import time

STACK = json.loads(r'''
{
  "id": "mock_import_result",
  "unit": "m",
  "outline": {
    "box": [
      0,
      0,
      0.02,
      0.02
    ]
  },
  "symmetry": "none",
  "package_type": "FCBGA",
  "layers": [
    {
      "name": "substrate",
      "thickness": 0.001,
      "kind": "Homogenized",
      "material": "organic_eq",
      "n_elem_min": 2,
      "grading": 1
    },
    {
      "name": "bump_eq",
      "thickness": 0.0001,
      "kind": "Homogenized",
      "material": "sac305_ball_eq",
      "n_elem_min": 2,
      "grading": 1
    },
    {
      "name": "die_layer",
      "thickness": 0.0005,
      "kind": "Explicit",
      "material": "underfill",
      "n_elem_min": 2,
      "grading": 1,
      "regions": [
        {
          "name": "die",
          "material": "silicon",
          "footprint": {
            "box": [
              0.005,
              0.005,
              0.015,
              0.015
            ]
          }
        }
      ]
    }
  ],
  "activation_groups": [
    {
      "name": "assembly",
      "members": [
        "layer:substrate",
        "body:die"
      ]
    }
  ]
}
''')

ORIENTATION_MARK = ("ORIENTATION_UNVERIFIED: code=NO_SIDE_MARKS board=mock "
                    "layers=TOP_CU:MISSING,BOT_CU:MISSING; source order kept, "
                    "not valid for formal (RB1) acceptance")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("input")
    parser.add_argument("-o", required=True)
    parser.add_argument("--polyset")
    parser.add_argument("--report")
    parser.add_argument("--material-map")
    parser.add_argument("--accept-b-tier", action="store_true")
    args = parser.parse_args()
    mode = (pathlib.Path(args.input).read_text().strip().splitlines() or ["success"])[0]
    print("mock import: " + mode, file=sys.stderr, flush=True)
    print("staged-output: " + args.o, file=sys.stderr, flush=True)
    pathlib.Path(args.o).write_text(json.dumps({} if mode == "invalid" else STACK))
    if args.polyset:
        pathlib.Path(args.polyset).write_text("mock polyset fixture\n")
    # Single-board orientation sidecar (import_layers.json next to -o); the default
    # success mode writes none, which the desktop reports as unverifiable.
    layers_path = pathlib.Path(args.o).parent / "import_layers.json"
    if mode == "orient-unverified":
        layers_path.write_text(json.dumps({"warnings": [ORIENTATION_MARK]}))
    elif mode == "orient-verified":
        layers_path.write_text(json.dumps({"warnings": []}))
    elif mode == "layers-corrupt":
        layers_path.write_text("{")
    elif mode == "layers-nonstring":
        layers_path.write_text(json.dumps({"warnings": [1, {"code": "x"}]}))
    elif mode == "layers-nolist":
        layers_path.write_text(json.dumps({"layers": []}))
    if mode == "hang":
        while True:
            time.sleep(1)
    code, exit_code = {
        "confirm": ("IMPORT_CONFIRMATION_REQUIRED", 6),
        "b": ("IMPORT_CONFIRMATION_REQUIRED", 6),
        "reject": ("IMPORT_REJECTED", 7),
        "c": ("IMPORT_REJECTED", 7),
        "map-missing": ("MATERIAL_MAPPING_MISSING", 9),
        "code-mismatch": ("IMPORT_REJECTED", 0),
        "invalid": ("IMPORT_REJECTED", 7),
        "missing": ("OK", 1),
        "corrupt": ("OK", 1),
    }.get(mode, ("OK", 0))
    if mode in ("confirm", "b") and args.accept_b_tier:
        code, exit_code = "OK", 0
    report = {"schema_version": "import-report/1.0", "code": code,
              "message": "Mock import: " + mode, "defects": []}
    defects = []
    if code in ("IMPORT_CONFIRMATION_REQUIRED", "IMPORT_REJECTED"):
        defects = [{"defect_id": "mock/gap/1", "tier": "B" if exit_code == 6 else "C",
                    "kind": "MOCK_GAP", "reason": 8, "dimension": "edge", "size": 1,
                    "size_unit": "1", "suggestion": "Review fixture gap", "action": "review",
                    "rejection_reason": "" if exit_code == 6 else "Fixture rejected",
                    "material_ambiguous": False}]
    sidecar = {"schema_version": "import-report/1.0", "L": 0, "t_min": 0,
               "eps_weld": 0, "tau_A": 0, "tau_B": 0, "delta_f": 0,
               "tier_counts": {tier: sum(d["tier"] == tier for d in defects)
                               for tier in ("Weld", "A", "B", "C")},
               "b_tier_accepted": "all" if args.accept_b_tier else None,
               "defects": defects}
    if mode != "missing":
        (pathlib.Path(args.o).parent / "import_report.json").write_text(json.dumps(sidecar))
    report_path = (pathlib.Path(args.report) if args.report
                   else pathlib.Path(args.o).parent / "defects.json")
    if mode != "missing":
        report_path.write_text("{" if mode == "corrupt" else json.dumps(report))
    return exit_code



if __name__ == "__main__":
    sys.exit(main())
