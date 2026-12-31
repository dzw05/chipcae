# native v2 srcgeom/1 compatibility interface

Implements architecture proposal r2, SHA256
8c22bbfaf7b8e7b59330cd4641af354cea522c7c29b59861b7e8d1337acaad56.

Default solve retains the original bc6/1 writer and bytes. Enable explicitly with
`--native-compat=srcgeom/1`; v1 and v2 legacy reject this option. The run log records
`native_compat=off` or `native_compat=srcgeom/1`. No public solver Options contract changes.

Compatible explicit6 inputs may append, after the die table:

```
srcgeom/1
report_points M
die_id x_m y_m z_m receipt_id
end
```

The tail is optional, with no inferred points when absent. Default mode rejects
all trailing input with `trailing data`. Duplicate tails and trailing tokens reject.
Coordinates must be finite, strictly inside the declared die/report_cell, off every
grid face. IDs must exist; records must be unique and sorted. Receipt identifiers
use the existing ID token alphabet and are preserved, not signature verified.

Output retains the entire original bc6/1 prefix, including its end marker. The
compatible writer appends:

```
srcgeom/1
source_id lo_x lo_y lo_z hi_x hi_y hi_z
report_points M
die_id x_m y_m z_m receipt_id
end
```

Source records have the same number, order and ID as bc6/1: volumes then surfaces.
No count is repeated. All coordinates use metres and 17 significant digits; input
binary64 values are preserved without snapping. The reader reuses native source
validation: positive volume, or an exact host face plane with positive tangential
bounds inside the host. Unknown segments, missing/mismatched records, nonfinite
values, invalid geometry, repeated segments and trailing data reject. Old readers
reject the appended segment at their original `finish()` with `trailing data`.

Classification order follows r2 §4.1: legacy insufficiency; boundary change;
source ID/host/face change; old/old original classification; mixed geometry
insufficiency; source movement; power-only revision or unchanged. SOURCE_MOVED
means differing lo/hi with identical identity, even when W also changes.
SOURCE_GEOMETRY_INSUFFICIENT means exactly one side lacks the new segment after
identity/boundary checks. Old/old retains POWER_REVISION or UNCHANGED and emits
one separate stderr line after comparison:

```
HINT GEOMETRY_UNVERIFIED: both fields lack srcgeom/1; source movement cannot be excluded
```

CSV columns and the comparison codec stay unchanged. When A has srcgeom/1, report
sampling uses A's physical point in both grids. B's point never replaces it.
Absent signoff, grid faces, outside-domain or outside-die points produce
POINT_MISSING and missing deltas; neighbor status remains UNKNOWN, focus 0.
A without srcgeom/1 retains original report sampling; old hotspot sampling stays
at the old peak cell center.

Only synthetic fixtures are committed. The parent-bc6-1 fixtures were produced
by the 1b486018 binary using synthetic D/S IDs, a unit cube, zmin fixed 300 K,
zmax convective 300 K / 2 W/(m² K), uniform conductivity 1, volume source 30 or
31 W. The power CSV is also parent output. Real C01 signoff and runtime validation
remain external and require original signed inputs on the formal machine.
