# Synthetic real-case E2E board fixtures

`board_2layer_oriented.xml` is generated, not a real board: it is the frozen
`tests/integration/ecad/data/board_2layer.xml` (left unchanged) with exactly two
attribute edits, `F.Cu` `side="BOTTOM"` and `B.Cu` `side="TOP"`; `Core` stays
`INTERNAL`.

Design source: the synthetic assembly E2E (`test_real_case_assembly.py`, since
V-INT-12 #206) imports this board and attaches the generated lid and ring to the
top face of the last (topmost) imported layer. With the frozen board's INTERNAL
sides the importer keeps source order, so that layer is `B.Cu`. The marks here
state that same orientation explicitly (B.Cu is the top outer layer, F.Cu the
bottom one), so the importer still keeps source order and the stack, polyset and
import report are byte-identical to the frozen board's; only the
ORIENTATION_UNVERIFIED warning, which the formal A1 gate rejects, disappears.
The test derives board.xml from the frozen board, checks it equals this file and compares the import
outputs on every run. Layer names are labels of a synthetic fixture and carry
no front/back meaning here.
