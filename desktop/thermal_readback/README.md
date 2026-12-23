# Structured thermal desktop readback

This leaf builds the production `ResultSession` and `ResultView` with the desktop SDK.
It accepts the existing structured thermal audit written by `struct_thermal_mapped`.
The reader keeps SI axes, native cell ordering, cell temperatures and `elem_gid`;
`thermal_material_id` preserves the zero-based solver id, while the desktop's
`material_id` is one-based. Temperatures remain cell data without interpolation.
Invalid axes, units, dimensions, material ids, cell ids or hotspot evidence fail.
The input checksum is verified again when the view loads the field.

Configure with the pinned desktop SDK in `CMAKE_PREFIX_PATH`, build, and run CTest.
`chipcae-thermal-readback thermal.json expected_sha256 receipt.json [capture.png]`
opens the actual result through both production classes and writes a readback
receipt. With a capture path it also renders and verifies a nonblank PNG; use an
X11 display or Xvfb with the SDK's documented software rendering setup.
This command performs no solve. Keep real-case fields and captures on their
original host. A readback receipt alone does not establish power conservation or
close an upstream import, mapping or solve stage.
