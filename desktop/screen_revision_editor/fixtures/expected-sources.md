Synthetic acceptance vectors, I25@3.2 final freeze (09:16).

Inputs are reproducible with generate_inputs.py, which never opens expected files.
Expected files are independently prewritten; never regenerate from editor output.
The two-die input follows §1.2. §1.3 gives D1 background 0.05 W;
doubling gives background 0.1 W and spot 0.06 W. Clear removes spots;
uniform repower gives background 0.08 W; new spot 0.02 W leaves 0.06 W.
All values are binary64 round trips, checked recursively by bit_cast<uint64_t>.
No tolerance is inferred from display rounding. Zero rows remain present for D2.

§5 supplies accepted-new-version failure invariants; failed/cancelled/timeout
are separate cases. Preview rejection preserves published state. History is
explicitly requested by result id. §6.2 supplies peak 60.63768216846236 °C;
limits 60/61 yield independently prewritten −0.638 K/+0.362 K display strings.

RED phase links tests/missing_editor_stub.cpp explicitly. It only preserves
initial state. It is not a power implementation, service fake, production
fallback or accepted product component. Real N1, signed checker, bind and N4
are mandatory for subsequent integration and remain UNVERIFIED here.

Additional independent literals: half-transfer leaves D1 background 0.025 W,
spot 0.015 W and D2 uniform 0.04 W. Move (+1,-1) translates all four
rectangle coordinates, retaining identity and power. UTF-8 ordering places
A before é, and M2/M3 before a; L1/L2 physical layer order remains intact.
Raw duplicate-key input is intentionally a string so the fixture JSON parser
cannot erase the duplicate before the editor sees it. Nonfinite tokens are
likewise carried inside raw input strings. Unsorted/duplicate block ids reject.
