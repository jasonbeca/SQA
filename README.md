# SQA

Native C++20 / Qt 6 SVAC3 bitstream analyzer and independent decoder.

## Screenshots

### Main Window (`examples/esao.bin`)

![Main Window](docs/screenshots/01_main_window_default.png)

### P-Frame Prediction & MV

![P-Frame Prediction & MV](docs/screenshots/14_main_p_frame_mv.png)

### Inter Prediction & MV Derivation Details

![Inter MV Details](docs/screenshots/15_main_inter_mv_details.png)

### B-Frame Forward/Backward MV (`examples/BasketballDrill_832x480_50_f10_allon.bin`, Frame 2 / POC 2)

![B-Frame Bi-Directional MV](docs/screenshots/16_main_b_frame_bi_mv.png)

### Right-Click B-Frame Ref Block Details (L0 / L1, CU 32,320)

![B-Frame L0/L1 Ref Details](docs/screenshots/17_main_b_frame_ref_details.png)

### Right-Click Intra Prediction Details

![Prediction Details](docs/screenshots/09_main_prediction_details.png)

### Right-Click Transform & Coefficients Details

![Transform Details](docs/screenshots/11_main_transform_details.png)

## Example Bitstreams

Two example SVAC3 bitstreams are included under `examples/`:

- `examples/esao.bin` — 128x128, 2 pictures (I + P with ESAO enabled)
- `examples/BasketballDrill_832x480_50_f10_allon.bin` — 832x480, 10 pictures (I/P/B sequence with bi-directional MV and advanced coding tools enabled)

```bash
./build/sqa examples/esao.bin
./build/sqa examples/BasketballDrill_832x480_50_f10_allon.bin
```

## Features

- **Dockable Desktop Layout**: Persistent panels for Stream View, Syntax Info, Selection Info, Unit Info (with Hex View and DPB Info), and Status.
- **Independent SVAC3 Decoding (I / P / B)**:
  - Full four-byte NAL indexing, emulation-prevention removal, and source-byte provenance.
  - Parsing and AEC/MAEC entropy decoding for SPS, PPS, Picture Header, Patch Header, CU/TU trees, and coefficients.
  - Intra prediction (DC, Planar, Angular, SAWP, IIP) and Inter prediction (AMVP, Merge, Skip, Affine, ETMVP, SBTMVP, MVAP, AWP, UMVE, RCM) across I, P, and B slices with DPB management.
  - Inverse quantization, DCT2/DST7/secondary transforms, and in-loop filters (Deblocking, SAO, ESAO, CCSAO, ALF).
- **Interactive Visualization & Block Details**:
  - Display modes: CodingFlow, Prediction, Ref (reference block samples with fractional interpolation taps and L0/L1/AWP separation), Transform, Reconstruction, Loop Filter, SAO Filter, Adaptive Filter, YUV, Info Overlays, and Simple Motion.
  - Right-click any block (or click **Details**) to inspect original-precision Y/Cb/Cr sample matrices, inter MV derivation, transform coefficient pipelines (`Levels` -> `Coeffs` -> `Residuals`), and deblocking boundary filter decisions.
  - Stream View supports Thumbnails, Bitrate Bars, YUV Diff Metrics, HRD Buffer visualization, Hierarchy view, and DPB reference arrows.
  - Supports YUV Diff comparison, CSV/HTML/TSV report export, and dynamic EN/ZH UI switching.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/sqa examples/esao.bin
```
