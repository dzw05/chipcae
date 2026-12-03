# Parameterized synthetic boards

These standard-library Python tools generate synthetic IPC-2581 XML and provide
an independent parameter-only area/volume oracle. They are internal INT test
tools, not product interfaces. No real board data or generated artifacts are
checked in. Run commands from the repository root.

```sh
python3 tools/samples/synth_board/gen_synth_board.py --params tests/integration/synth_board_regression/boards.json --list
python3 tools/samples/synth_board/gen_synth_board.py --params tests/integration/synth_board_regression/boards.json --board SB3 --out generated
python3 tools/vv/synth_board_oracle.py --params tests/integration/synth_board_regression/boards.json --board SB3 --json
```

Generation writes `generated/SB3.xml` and `generated/SB3.truth.json`. `--list`
prints one case-sensitive ID per line, preserving table order. `--board` requires
`--out`. Invalid parameters exit 2 with a deterministic
`gen_synth_board: <reason>` diagnostic on stderr, before output creation. The
whole table is validated, including duplicate IDs, before selecting a board.
Existing output files are overwritten only after successful validation and
serialization. This is not a transactional guarantee against filesystem errors.

## Parameter schema and units

`tests/integration/synth_board_regression/boards.json` contains an object with
`units: "mm"` and a nonempty **ordered array** `boards`. It must remain an array:
turning it into a dictionary would hide duplicate IDs. Each board has:

- `id`, positive `length_mm` and `width_mm`, positive `grid_mm`, boolean
  `symmetric`, and an ordered `layers` array from front/top to back/bottom.
- Each layer has a unique `name`, `kind` (`copper`, `dielectric`, `mask`),
  `material`, positive `thickness_mm`, and `pattern`.
- Copper layers also have `target_coverage`, a fraction in [0,1]. Copper counts
  are 2, 4 or 8; exactly N−1 dielectric layers interleave them.
- Material names are `COPPER`, `FR4` and `SOLDERMASK` respectively. The mask name
  is an internal geometry designation; it adds no material-library entry and
  makes no claim about product material mapping.
- A mask is `F.Mask` or `B.Mask`, lies outside its copper face, is 0.02 mm thick,
  and has an ordered `openings` array. Each opening has `x_mm`, `y_mm`,
  `width_mm`, `height_mm`. The fixture uses strictly interior, nonoverlapping
  1×1 mm windows.

Patterns have a `kind` and the following fields:

| Kind | Parameters | Meaning |
| --- | --- | --- |
| `full` | none | Whole board rectangle |
| `strips` | `axis`, `ranges_mm` | Each ordered [low, high] interval spans the other board dimension |
| `checkerboard` | `parity` (0 or 1) | Occupy unit cells whose integer x+y has that parity |
| `perforated` | `hole_x_mm`, `hole_y_mm`, `hole_size_mm` | Remove squares at the Cartesian product of the coordinate lists |

A checkerboard can also carry `pads`, each with `x_mm`, `y_mm`, `size_mm`.
Pads must lie inside white cells and must not overlap. All pattern coordinates
and dimensions must fit the declared grid. This fixture uses a 1 mm grid except
SB3's 0.1 mm grid. Perforations support the prescribed disjoint bottom-edge
notches and strictly interior holes; left/right/top boundary cuts are rejected.

Lengths/thicknesses are mm, areas mm² and volumes mm³. XML explicitly declares
`CadHeader units="MILLIMETER"`. The profile is the four counterclockwise corners
(0,0), (L,0), (L,W), (0,W). Copper uses `SIGNAL`, dielectric `DIELECTRIC`, and
mask `SOLDERMASK` layer functions. Stack entries retain material, thickness and
explicit sequence. Dielectric geometry is the board profile through its stack
entry, as in the existing fixtures; it has no copper feature polygons.

## Fixed board table

Copper areas below are in front-to-back order, excluding masks and dielectric.
Window counts are front/back. Thickness totals deliberately distinguish the
copper/core stack from the stack including masks.

| Board | Size mm | Copper areas mm² | Windows F/B | Copper/core mm | With masks mm | Symmetric |
| --- | --- | --- | --- | --- | --- | --- |
| SB1 | 10×5 | 10, 10 | 0/0 | .870 | .870 | yes |
| SB2 | 10×5 | 50, 50 | 0/0 | .888 | .888 | no |
| SB3 | 20×10 | 100.32, 100, 100, 100 | 4/0 | .706 | .726 | no |
| SB4 | 20×10 | 175, 175, 175, 175 | 4/4 | .706 | .746 | yes |
| SB5 | 20×10 | 100, 200, 40, 200, 200, 40, 200, 100 | 4/0 | .878 | .898 | yes |
| SB6 | 40×20 | 120, 400, 700, 800, 400, 700, 800, 120 | 16/16 | .878 | .918 | no |

SB2 has 0.070/0.018 mm copper. SB3 has two additional 0.4 mm pads on F.Cu at
(1.3,0.3) and (18.3,9.3). SB4 has five boundary notches and twenty interior
holes per copper layer. Each perforated SB6 layer has ten boundary notches and
ninety interior holes. The parameter table is the authoritative location and
layer-order specification; do not change it to accommodate importer behavior.

## Algorithms and independence

The generator emits rectangles for full sheets, strips, checkerboard cells and
pads. A perforated sheet has one connected counterclockwise exterior; the bottom
walk explicitly detours around each boundary notch. Only strictly interior holes
become clockwise `Cutout` rings. Masks are full outer rectangles with actual
clockwise missing-window rings. No metadata-only window approximation is used.
Ring starts, layer and polygon enumeration, decimal formatting, two-space XML
indentation, newlines and sorted JSON keys are deterministic. No timestamp or
output-directory path is serialized.

The generator reads decimals exactly and computes truth **areas from primitive
dimensions**, without summing XML rings: checkerboard parity counts, strip width
sums, and sheet area minus hole/window counts and sizes, plus pad areas. It
multiplies these areas by thickness for volumes. It derives copper/core symmetry
from mirrored geometry and thickness, excluding masks, and validates the declared
symmetry flag.

The oracle reads only the parameter file with rational arithmetic. It separately
expands each pattern into signed rectangular components and integrates each
component with the signed shoelace formula. Boundary notches are negative
rectangles in this integration, independently of the generator's exterior walk.
For symmetry it compares occupied scanline intervals and thickness across the
mirrored copper/core stack. Neither tool imports the other or the checker.
The shared boundary consists only of JSON loading and parameter field names.

The checker independently parses XML, calculates shoelace areas, performs ray
crossings, counts occupied 1 mm cells (also 0.1 mm for SB3), and checks exact pad
vertices and opening locations. Orthogonal scanline intersections detect
positive-area overlap independently of cell centres. Mutation probes reject
translation, duplicate polygons, reversed holes, moved pads/windows and thickness
changes. Binary import readback alone reuses `ecad_diff._read_polyset`, as required.

The shoelace reference is Bart Braden, “The Surveyor's Area Formula,” *The College
Mathematics Journal* 17(4), 326–337 (1986), verified against the
[original article copy](https://www.appstate.edu/~marlandes/teaching/linear/S2018/Project3_s1.pdf).

Both fact documents expose `board_id`, `units`, ordered `layers`, `symmetric`,
`copper_core_thickness_mm`, and `total_thickness_mm`. Each layer contains `name`,
`kind`, `thickness_mm`, `area_mm2`, `coverage`, `volume_mm3`, and ordered
`opening_areas_mm2`. Dielectric and mask volumes are included. Coverage always
uses the full board area as denominator, even for masks.

Areas are compared within 1e−9 mm²; coverage and thickness within relative
1e−12. Targets are compared without quantizing or rounding occupied cell counts.
The existing SB3 target literal is `0.5015999999999999`; its representation
residue is within that specified relative tolerance of exact 0.5016. The .201
mutation of SB1 is rejected, never rounded to .20. Integer-grid counts match
exactly. Import vertices use a 1e−9 m Euclidean tolerance; import areas use
1e−9 m times the larger reference/actual perimeter.

## Verification and remaining work

Before every local numerical/test run, check available memory is at least 4 GiB
(`free -b`, available column, on Linux; `vm_stat` on macOS). This is executor
practice, not machine-specific code in the tests. Use the shared-slot wrappers
when provided; keep their PATH precedence and use plain build command names.

```sh
cmake -S . -B build-synth-off -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_ENABLE_ECAD=OFF
cmake -S . -B build-synth-on -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_ENABLE_ECAD=ON
cmake --build build-synth-on --target chipcae-import -j2
ctest --test-dir build-synth-off -N -R '^synth_board_gen_'
ctest --test-dir build-synth-on -N -R '^synth_board_gen_'
ctest --test-dir build-synth-off --output-on-failure -R '^synth_board_gen_'
ctest --test-dir build-synth-on --output-on-failure -R '^synth_board_gen_'
python3 -m py_compile tools/samples/synth_board/gen_synth_board.py tools/vv/synth_board_oracle.py tests/integration/synth_board_regression/test_synth_board_gen.py
```

These build directories use the Ninja generator selected in the test-first pass
(the environment lacked the underlying gmake). For fresh directories in the same
environment, add `-G Ninja` to each configure command.

Local Linux Release/Ninja evidence, 2026-12-03:

- Fetched base: `0930b8a179030dda38120d8c5a0cef32928e064d`.
- Test-first commit: `b98eac3020e144d83c3a429f774fcee45d730520`; fresh red run:
  geometry/errors Failed for missing generator, params_table Passed.
- ECAD=OFF: exactly geometry/params_table/errors registered; **3/3 Passed**,
  3.05 s wall time. ECAD=ON: adds import_readback; **4/4 Passed**, 3.51 s wall
  time. All have TIMEOUT 120 and integration/vv labels, with no skip property.
- Importer build and all three Python compilations exited 0. No C/C++ was
  changed; clang-format 23.1.5 has no changed C/C++ inputs.

Representative measurements from the successful ECAD=ON readback run (per-process
RSS, Linux KiB converted to bytes):

| Board | Generation wall s | XML bytes | Import wall s | Peak RSS bytes | Import exit |
| --- | --- | --- | --- | --- | --- |
| SB1 | .064687 | 1624 | .010956 | 24055808 | 0 |
| SB2 | .064162 | 1623 | .010442 | 24522752 | 0 |
| SB3 | .064248 | 107134 | .010428 | 24522752 | 7 |
| SB4 | .064268 | 28250 | .010376 | 24522752 | 7 |
| SB5 | .063804 | 58468 | .010699 | 24522752 | 7 |
| SB6 | .064259 | 271605 | .010704 | 24784896 | 7 |

SB1/SB2 returned 0 and passed metre-converted stack and canonical polyset readback.
SB3–SB6 each logged `IMPORT_REJECTED: unsupported board geometry`, exit **7**.
A separate 4×4 mm two-layer probe with one 1×1 mm interior copper hole per layer
and no masks also returned 7 with the same diagnostic. Correct XML hole geometry
is retained. No product code or acceptance flags were changed. Ordinary exits
for SB3–SB6 are diagnostic under this card's explicit boundary; 77, signals and
timeouts always fail. Their windowed import correctness remains unverified.

The measured gate is under four seconds, so TIMEOUT 120 remains suitable.
`v-int-synth-board-chain` must add windowed-board import, mask material mapping,
mask thickness and location/area readback assertions, then the remaining chain.
INFRA must designate a required ECAD=ON job: no existing required job is known to
exercise this gate. Hosted ECAD=OFF success provides no readback evidence; the
local ECAD=ON Passed run above supplies this card's required evidence.

The implementation preserved the committed parameter fixture, assertions and
CTest registrations unchanged. The only plan adjustments were reuse of the
already-created Release/Ninja directories, signed rectangular decomposition for
oracle notches, and recording actual diagnostic exit 7 rather than anticipating
exit 6. Full commands, output captures and implementation commit SHA are in the
executor handoff log.
