"""Synthetic inputs for the gap acceptance test. All coordinates start at zero in DBU."""

import json
import sys
from pathlib import Path


def rectangle(left, right, bottom=120):
    return [[left, bottom], [right, bottom], [right, 240], [left, 240]]


def specimens(after):
    # The intact control changes width on a grid line, preserving parallel paths.
    yield "intact", [[rectangle(0, 840, 0 if after else 120)]]
    # A tile spans two coarse cells. The face at 360 is internal to a tile.
    for name, center in (("inside", 420), ("face", 360), ("tile", 480), ("narrow", 420)):
        half = (4 if after else 2) if name == "narrow" else (24 if after else 12)
        yield name, [[rectangle(0, center - half), rectangle(center + half, 840)]]

    # Two layers share y = 3x/7. Move the upper edge down 24 DBU, clipped at y=0.
    lower = [[0, 0], [840, 0], [840, 360]]
    upper = [[0, 0], [840, 360], [0, 360]]
    if after:
        upper = [[0, 0], [56, 0], [840, 336], [840, 360], [0, 360]]
    yield "shared", [[lower], [upper]]
    yield "shared_reversed", [[lower[::-1]], [upper[::-1]]]


def analytic_copper_dbu3(case):
    """Closed forms for the rectangular bands and the equal-thickness layer pair."""
    layers = case["layers"]
    if len(layers) == 1:
        return sum((right - left) * (top - bottom) * layers[0]["thickness_dbu"]
                   for (left, bottom), _, (right, top), _ in layers[0]["polygons_dbu"])
    length, width, _ = case["extent_dbu"]
    upper = layers[1]["polygons_dbu"][0]
    shift = width - min(y for x, y in upper if x == length)
    # Shifted strip minus the triangle clipped off along y=0.
    overlap = length * shift - 7 * shift**2 / 6
    return (length * width + overlap) * layers[0]["thickness_dbu"]


def generate_fixtures():
    for revision in ("before", "after"):
        for name, layers in specimens(revision == "after"):
            vertical = len(layers) == 2
            case = {
                "fixture": name,
                "revision": revision,
                "dbu_m": 1e-6,
                "extent_dbu": [840, 360, 120],
                "layers": [
                    {"thickness_dbu": 120 // len(layers), "polygons_dbu": polygons}
                    for polygons in layers
                ],
                "k_cu_W_mK": 400,
                "k_base_W_mK": 1,
                "coarse_pitch_dbu": [120, 120, 40],
                "extraction_pitch_dbu": [24, 24, 20],
                # Insert the two gap faces as well on every reference level.
                "reference_pitches_dbu": [[24, 24, 20], [12, 12, 10], [6, 6, 5]],
                "tile_origin_x_dbu": 0,
                "tile_width_dbu": 240,
                "normal": "z" if vertical else "x",
                "sections_dbu": [20, 100] if vertical else [300, 540],
                "branch_y_dbu": [120, 240],
                "bottom_K": 300,
                "ambient_K": 301,
                "h_W_m2K": 1e14,
                "sides": "insulated",
                "sources": [],
            }
            yield f"{name}_{revision}.json", case


def generate(directory):
    directory.mkdir(parents=True, exist_ok=True)
    for filename, case in generate_fixtures():
        (directory / filename).write_bytes((json.dumps(case, sort_keys=True, indent=2) + "\n").encode())


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
