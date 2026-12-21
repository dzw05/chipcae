# JSON dependency migration status

The revised brief requires jsoncons and unchanged comparison bytes, hashes,
errors, and acceptance assertions. Migration is incomplete.

The current branch already contains the origin/main merge (55eec266).
`python3 cmake/check_license_policy.py` exits 1:
`io/screen_compare/CMakeLists.txt: dependency 'nlohmann_json' is not allowlisted`.

The implementation still uses nlohmann JSON in internal/types.hpp and the leaf
CMake file. A migration must cover initializer-list construction, object and
array iteration, typed access, null handling, scalar parsing and strict output.
The existing canonical vectors and all acceptance assertions must remain intact.
Same-tree jsoncons headers exist under desktop/third_party/jsoncons/include;
reuse them without copying dependency sources.

No implementation changes, builds, CTest runs, benchmarks or BF1 verification
were performed in this session. Linux and Apple clang arm64 compilation, both
CMake entry modes, immutable-output checks and formal BF1 acceptance remain
unverified for the required migration. This status is not acceptance evidence.
