# ONNX Runtime C interface

- Source: https://onnxruntime.ai, the NuGet package Microsoft.ML.OnnxRuntime 1.28.0 (`build/native/include`), fetched
  2026-12-01.
- License: MIT (see `LICENSE.txt`).
- The C header alone: `Engine/Modules/Speech` compiles against it and loads the library at run time. The library comes
  from the `onnxruntime-upstream` vcpkg port, the same version.
- Local modifications: none.
