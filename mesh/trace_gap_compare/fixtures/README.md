# Synthetic specimens

Run `python3 fixtures/generate.py DIR` from the leaf to create 14 sorted-key JSON
inputs. The driver accepts exactly this generated set. Coordinates start at zero
and are integers in DBU, with 1 DBU = 1 µm. The box spans 840 × 360 × 120 DBU.
Copper conducts at 400 W/(m·K) and the remaining dielectric at 1 W/(m·K).

| Fixture | Normal | Before | After |
| --- | --- | --- | --- |
| intact | x | continuous band at y = 120…240 | continuous band at y = 0…240 |
| inside | x | 24-wide slit centered at x = 420 | width 48 |
| face | x | 24-wide slit centered at x = 360 | width 48 |
| tile | x | 24-wide slit centered at x = 480 | width 48 |
| narrow | x | 4-wide slit centered at x = 420 | width 8 |
| shared | z | complementary polygons meeting only at y = 3x/7 | upper edge shifted down 24 |
| shared_reversed | z | same as shared, reversed winding | same shift, reversed winding |

All slits cut the entire 120-wide band at y = 120…240 through the full
thickness. Their faces sit at the stated center ± half the width. Tiles start
at x = 0, span 240 DBU and end at the box boundary if truncated. Thus 360 is an
ordinary internal coarse face and 480 is a tile boundary. This is a placement
control. The tile adds no thermal resistance or solver boundary.

The z fixtures have two 60-thick layers. The lower polygon lies below the
diagonal, the upper one above its own edge, clipped at y = 0. The shifted edge
reaches y = 0 at x = 56. The exact overlap is 0 or 19,488 DBU². For a downward
shift s, the copper volume is 60 × (840 × 360 + 840s − 7s²/6) DBU³. Rectangular
volumes are summed directly. Tests independently use signed integer shoelace
areas with each ring's absolute area multiplied by layer thickness.

## Grids and sections

All grid origins are (0, 0, 0). Pitches are in physical (x, y, z) order.

| Grid | Pitch in DBU | Use |
| --- | --- | --- |
| Coarse | (120, 120, 40) | 7 × 3 × 3 temperature cells in every coarse solve |
| Extraction | (24, 24, 20) | 35 × 15 × 6 cells, nested 5 × 5 × 2 per coarse cell |
| Reference | (24, 24, 20), (12, 12, 10), (6, 6, 5) | three nested phase grids, plus both actual slit faces at each level |

The x sections are at 300 and 540 DBU, outside every slit in either revision.
The z sections are at 20 and 100 DBU, on opposite sides of the layer interface.
Each plane cuts a full cross section at a cell center or an exact grid face.
The fixed branch strip at y = 120…240 is measured on the cold terminal. Its
two y walls span the full length and thickness along the remaining axes.

## Loading

The low-coordinate terminal is fixed at 300 K. The opposite terminal sees a
301 K ambient through a Robin film with h = 10¹⁴ W/(m²·K). This finite film
matches the existing structured solver's interface. All lateral sides are
insulated. There are no internal sources. Each directional local solve uses
the same loading on its own pair of terminals and insulated lateral sides.
