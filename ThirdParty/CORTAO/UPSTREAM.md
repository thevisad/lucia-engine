# CORTAO

Copyright (c) 2026 Daniel Isheden. MIT License (LICENSE.txt).

Public source: https://github.com/theagentd/CORTAO
Version 1.0.3, commit `420b168d88dd6f9276077ba62f3711cac9d7b46c` (2026-11-15). Retrieved 2026-12-01.

| File | SHA-256 |
|---|---|
| `CORTAOBase.h` | `bcfafa412c97849ce35f5a7eed97541f10145f9914608ce1860a148e314aa6f6` |
| `CORTAOPrepass.h` | `25e613ea616df345210e6053c235d3d03ef7743a7dbb7f0bb5dae354f9ade067` |
| `CORTAOMainPass.h` | `cb7e597412e9905d68895215085367ed0b4361488636e43445591619c16cee4b` |
| `CORTAOFilterPass.h` | `845855450be6d1ea8cb9b30e2dce6d8f1d5907f14b4198d6f913ac57397488d0` |

The four shader headers (upstream `src/shaders`) are retained unmodified. The passes that include
them are engine code in `Engine/Modules/Rendering/Shaders/AmbientOcclusion/cortao_*`.
`Engine/Source/Engine/Rendering/AmbientOcclusion/CortaoTables.cpp` is a port of upstream's
`OccluderLookupTableGenerator.py`; its two tables equal upstream's
`24x24x16x16_R16_UINT.bin` and `CORTAOBentNormalLookupTable16Rays.h` byte for byte (`CortaoTests`).

Two upstream limits that the engine's passes work around, both in the orthographic path:
the prepass tests the sky against the wrong end of the depth range, and the main pass leaves the
radius out of its mip selection.
