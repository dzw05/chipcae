# Screen audit RED acceptance

This leaf contains tests only. `tests/bridge_stub.cpp` is the minimum compiling
transport seam: every nonempty request reports NOT_IMPLEMENTED. It implements
no solver, validation, recovery, persistence, comparator or capability behavior.
The GREEN pass must bind the bridge operations to versioned production objects;
passing a separate reimplementation in the bridge is not acceptance.

`aggregate.py` executes every registered case, retains failures and costs in the
binary directory, and exits nonzero on any failure. The independent rational
oracle has a damaged-side self-test. Synthetic comparator tests do not certify
physical thresholds. Missing locks remain ineligible. References: I25@3.2,
audit-data sections 2–5.2, checker-lock and the 09:14 ruling.

The JSON bridge carries tiny synthetic test requests only. Production arrays
must use continuous versioned objects and streamed HDF5, never this transport.
No upstream source, frozen specification or real board data is vendored here.
