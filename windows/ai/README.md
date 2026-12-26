# On-device models

Koma for macOS uses Apple Vision for the subject mask and for burst similarity, and Core ML for the sky mask. On Windows all
three run in the machine learning runtime that is part of Windows (`Windows.AI.MachineLearning`), on the CPU. Pictures never
leave the computer.

| File | Purpose | Source | Licence |
|---|---|---|---|
| `sky.onnx` | sky mask | the author's own weights, `vendor/skyseg/SkySegmentation.mlpackage`, converted by `sky_onnx.py` | MIT |
| `subject.onnx` | subject mask (replaces Apple Vision) | BiRefNet_lite, `onnx-community/BiRefNet_lite-ONNX`, `onnx/model.onnx` | MIT |
| `similar.onnx` | burst similarity (replaces Apple Vision) | DINOv2-small, `onnx-community/dinov2-small`, `onnx/model.onnx` | Apache-2.0 |

`windows/app/build.sh` makes the files. The two downloads are not in the repository because of their size. Put them here:

    $OUT/models/birefnet/model.onnx   SHA-256 5600024376f572a557870a5eb0afb1e5961636bef4e1e22132025467d0f03333
    $OUT/models/dinov2/model.onnx     SHA-256 f22797eabf810a75e41de68d378541ebea372122b25c4ce3ef25ff618250c20a

`onnx_edit.py` stores the weights in half precision and writes BiRefNet's deformable convolutions with `GridSample`, which
brings the memory needed from about 10 GB to about 3.6 GB. Part of BiRefNet's training pictures are for research only; check
this before using the subject model commercially.
