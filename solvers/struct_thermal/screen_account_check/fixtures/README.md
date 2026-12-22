The fixtures are synthetic SI data. `generate.py --output-dir DIR` preserves the historical
scalar `/1` probes. `generate_arrays.py --output-dir DIR` writes the complete private `/2`
array vectors and a manifest. Neither generator imports a solver or checker. Fraction
arithmetic supplies the independent dyadic coordinates and load moments.

`/2` is a leaf-private object, not a change to I25 or a production adapter. Its checked
continuous arrays follow audit-data 5.2's `((j*nx+i)*nz+k)` indexing. It validates geometry,
block coverage and references, recomputes three-direction series conductances, boundary
elimination, source intersections and separate geometry/load moments, then replays the
recorded six-direction order. Each internal side is recovered independently. Complete
fixtures require exact local balance and original-equation residual; historical `/1`
scalar probes isolate individual subsystems and are not coherent solved systems.

The exact checks apply only to these integer/dyadic synthetic constructions. They do not
supply engineering tolerances or a native zero-RHS/underflow rule. Both the historical
`/1` checks and complete `/2` accounting require `native_exit` to equal zero when supplied;
a nonzero recorded exit is rejected as `validation.native_exit`, not retained as an
UNVERIFIED result. Other raw native diagnostics do not establish engineering acceptance.
The native solver is never launched. Real integration, method dual signatures, engineering limits, native
floating point reduction details and production resource stages remain UNVERIFIED with
owner Zhiwei. `eligible=false` and `retain_baseline=true` always remain in the report.

Only the authorized wrong-peak mutation and global/cell gate probe corrections alter the
historical manifest. Original failures remain in git and `tests/implementation-round1.log`.
