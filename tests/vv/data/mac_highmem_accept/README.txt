All fixtures are synthetic; no real board data.
历史夹具：由裁定文字重建的合成数据，不是 Mac 原始产物。
The historical status selection follows the supplied brief, run 47726912013.
run_ok contains Passed records; the default mapping still has two permanent SKIP rows.
Exit 0 is tested with a reduced synthetic mapping and complete evidence.

Implementation conventions:
- The seven TSV columns are preserved verbatim in detail records. Semicolons in
  gate_source separate verified source locations for a requirement spanning files.
  Expanded prefixes retain their original test_or_prefix; judge stores each actual
  test name as actual_name, in lexicographic order. Only JUnit-present names expand;
  matching CTest names missing from JUnit are not independently enumerated.
- (C13, Q2 厚度三档（4/8/16）合格证据) and (真实板, 真实板端到端) are reserved
  evidence identities, always SKIP regardless of the JUnit records or other TSV
  fields. They use exact/rest/informational to fit the seven-column schema. Their
  gate_source/reference cells describe missing evidence rather than numeric gates.
- All statuses and duplicate normalization come from the unchanged read_junit.
  Because it exposes time only for Skipped, a separate time-only XML traversal
  supplements elapsed_seconds for every final testcase occurrence. Invalid or
  missing time is displayed as 未提供; it does not create a numerical acceptance gate.
- Optional run metadata is printed on the 运行 line. Reading/judging wall time is
  printed on 生成时间, preserving the fixed evidence-key order. Shanghai timestamps
  use UTC+08:00 from the standard library without a system timezone database.
- --ctest-n may be omitted to report an evidence gap (exit 3 unless a test fails).
  Explicitly supplied malformed/missing inputs are errors (exit 2).
- --report writes exactly the stdout UTF-8 bytes to the caller-selected path,
  including paths outside the checkout. There is no default report file.
- Historical ruling/review documents were not present for independent verification;
  the historical fixtures and the Q2 evidence reason follow the supplied brief.
  Mac 未验证.
