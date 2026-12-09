# Abu XR Studio — Master Architecture & Phase-by-Phase Plan

> **Native C++20 + Vulkan 1.3 + CUDA 12.8+ + OpenUSD Distributed AI Virtual Production Suite**  
> Preserves existing `Sources/` (iOS Abu XR), `UnrealPlugin/AbuXR/`, and `DesktopSync/` (Photo Sync, Lens Lab, Spatial Map) untouched.

---

## 1. Studio Hardware & Network Topology

| Node | GPU Hardware | VRAM | Network | Role (Real-Time 24 FPS Mode) | Role (Post-Production Offline Mode) |
| :--- | :--- | :---: | :---: | :--- | :--- |
| **PC-2 (Master Host)** | 1× RTX A6000 + **Blackmagic DeckLink 8K Pro** | 48 GB ECC | 10GbE | GPUDirect SDI 4K24 Ingest/Out, OpenUSD/Vulkan 3D MRT Viewport, `MatAnyone-E` 4K Matting, Bidirectional Shadows/Reflections, Final ACEScg Compositor, Ultimatte (`9998`) + HyperDeck (`9993`) + DMX | Take Manager, OpenUSD 16-bit EXR multi-pass renderer, HyperDeck plate ingest & master assembly |
| **PC-1 (RTX 5090 Node)** | 1× RTX 5090 (Blackwell, **NVFP4**) | 32 GB GDDR7 | 10GbE | Single-Pass Unified AI Regeneration (`Nunchaku` NVFP4 `FLUX.2 Klein` / `LTX-2.3` / `StreamDiffusionV2`) OR low-latency primary AI BG | Fast NVFP4 Previz / `SeedVR2` 4K Upscale |
| **PC-3 (2× A6000 Node)** | 2× RTX A6000 (Ampere) | 96 GB ECC | 10GbE | GPU 0: AI BG Gen + `FlashVSR+` 4K Upscale<br>GPU 1: AI FG Gen + Edge Alpha + `FlashVSR+` 4K | Distributed `NVIDIA Cosmos-Transfer 2.5` or `Wan 2.2 14B VACE` |
| **PC-4 (2× A6000 Node)** | 2× RTX A6000 (Ampere) | 96 GB ECC | 10GbE | GPU 0: Live Camera AI Relighting (`LiveLight` / `IC-Light`) + IBL<br>GPU 1: Shadow/Reflection Synthesis / Backup Matting | `Relit-LiVE` / `NVIDIA DiffusionRenderer` + `VideoMaMa` 4K Matting |

- **Timing & Genlock:** Yellobrik Sync (Tri-Level Genlock) + Deity Clock + `Abu Clock` (`abuclock.dll`, SMPTE ST 2059-2).
- **Target Real-Time Budget:** 24 FPS (`24.000` / `23.976` fps = `41.67 ms` per frame), end-to-end latency target `150–300 ms` (4–7 frames).
- **10GbE Inter-PC Transport Spec:**
  - **Lossless Conditioning Tensors (`Depth FP16`, `Object ID Uint16`, `Alpha`, `Normals`):** Compressed on GPU via NVIDIA `nvCOMP` (LZ4/Bitcomp) over UDP/TCP — never lossy-encoded.
  - **4K Video / Return Layers (`RGB`/`RGBA`):** Hardware `NVENC`/`NVDEC` HEVC 4:4:4 10-bit Ultra-Low-Latency (`tuning=ULL`, zero B-frames) over UDP+FEC (~2–4 ms hardware latency, 0% CUDA/Tensor load).

---

## 2. Open-Source AI Model Matrix

| Stage | Real-Time Mode (24 FPS) | Post-Production Mode (Cinema Quality) |
| :--- | :--- | :--- |
| **4K Alpha Matting** | Hardware Ultimatte 12 4K (Green CYC) or `MatAnyone-E` (White CYC / Raw, ~28–34 FPS native 4K in ~3.5 GB VRAM) + SAM 2.1 TensorRT | `VideoMaMa` (CVPR 2026) / `MatAnyone 2` (CVPR 2026 Highlight) |
| **Multi-Pass AI Gen** *(RGB + Depth + Object ID + Text + Ref)* | `Daydream Scope` / `StreamDiffusionV2` / `LongLive 2.0` (CausVid + Self-Forcing++ KV-cache) + `VACE` / `LTX-2.3` / `Nunchaku` NVFP4 | `NVIDIA Cosmos-Transfer 2.5` (Depth + Seg/ID + Edge + RGB) & `Wan 2.2 14B + VACE / Fun Control` |
| **4K Upscaling** | `FlashVSR+` (1-step streaming untiled 4K) | `SeedVR2` (DiT restoration + 4K detail) |
| **AI Relighting** | Physics-Guided Vulkan ACEScg IBL/SH9 + `LiveLight` / `JoyAI-Video-Edit` / TensorRT `IC-Light` | `Relit-LiVE` (SIGGRAPH 2026) / `NVIDIA DiffusionRenderer` / `Light-X` |

---

## 3. Bidirectional Shadows, Reflections & Dual Compositing

- **Actor → AI FG/BG:** Live 2.5D Actor Proxy placed at metric `(X,Y,Z)` inside the OpenUSD Vulkan scene casts 3D geometry-conforming shadows onto USD Shadow Catcher geometry (stairs, floors, walls) + roughness-aware planar/screen-space reflections on tagged reflective surfaces.
- **AI FG/BG → Actor:** Virtual USD occluders (pillars, gobos, archways) cast screen-space occlusion masks onto the actor; live SH9 + LatLong IBL probe extracted from AI BG/FG drives Vulkan ACEScg relighting + optional Art-Net/sACN DMX sync to physical studio RGBWW lights.
- **Mode 1 (3-Layer):** `AI FG` (refined guided alpha) `OVER` `Relit Camera` `OVER` `AI BG`.
- **Mode 2 (Single-Pass):** Unified `Low-Poly BG + Masked Camera + Low-Poly FG` pre-composite + feathered `Actor_Protection_Mask` sent to a single AI pass, with optional 4K Laplacian skin/eye detail re-injection.

---

## 4. Phase-by-Phase Roadmap

- **Phase 0:** Master spec, `.gitignore`, `build_version_tracker.py --target studio`, `scripts/build_studio.ps1`.
- **Phase 1:** Native C++20 + Vulkan 1.3 (`volk`) + Dear ImGui Docking UI shell + Zero-Copy Vulkan↔CUDA Win32 external memory & semaphore interop + `AbuClockClient` (`abuclock.dll` FFI + QPC fallback) + Multi-protocol 6DoF UDP receiver (`29B/37B FreeD 0xD1`, `41B FreeD-TC 0xD2`, LiveLink JSON, OpenTrackIO) with Quaternion SLERP `PoseRingBuffer` + `ISdiCaptureDevice` (`DeckLinkBackend` for DeckLink 8K Pro + `SyntheticSdiDevice` 4K24 CUDA kernel).
- **Phase 2:** OpenUSD Hydra 2.0 / Vulkan MRT 3D Viewport (RGB, Depth, Object ID, Normals, Shadow Catcher) + Live 3D Masked Camera Proxy Card + Blender Live USD Delta Add-on.
- **Phase 3:** `abu-xr-node` headless cluster worker, 10GbE `nvCOMP` + NVENC 4:4:4 10-bit transport, Ultimatte 12 4K TCP `9998` bridge, and real-time 4K `MatAnyone-E` worker.
- **Phase 4:** Real-time AI generation workers (3-Layer & Single-Pass), Prompt/Image-Reference/Semantic-ID UI Hub, FG alpha refinement, `FlashVSR+` 4K streaming upscaler.
- **Phase 5:** Live SH9/IBL relighting, bidirectional shadow/reflection compositing, and Art-Net/sACN DMX studio lighting sync.
- **Phase 6:** HyperDeck 4K TCP `9993` record-sync, `.abuxr` take bundle recorder, and 6-GPU Post-Production offline render queue (`VideoMaMa`, `Cosmos-Transfer 2.5` / `Wan 2.2 VACE`, `Relit-LiVE`, `SeedVR2`).

---

## 5. Studio Workstation Build Instructions (Windows 11)

1. Install **Visual Studio 2022** (Desktop development with C++) and **NVIDIA CUDA Toolkit 12.8+** (or 13.0).
2. *(Optional for real SDI hardware)* Set environment variable `ABUXR_DECKLINK_SDK_DIR` pointing to the Blackmagic DeckLink SDK `Win/include` folder.
3. Run from repository root:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\build_studio.ps1 -RunTests
   ```
4. Launch `AbuXRStudio\build\abu-xr-studio.exe` (or run `--headless-selftest` for automated GPU pipeline verification).
