# Abu XR Studio — Antigravity Agent Handoff & Continuation Guide

> **Current Unified Desktop/Studio Version:** `v0.1.1.5` (`Build #108`, tag `v0.1.1.5`)  
> **Repository:** `https://github.com/saemranian/abu-xr` (`main` branch)  
> **Companion Master Spec:** [`docs/ABU_XR_STUDIO_MASTER_PLAN.md`](ABU_XR_STUDIO_MASTER_PLAN.md)

Read this document first when starting a new Antigravity agent session on a **Studio Workstation**. It summarizes what Abu XR is, your exact studio hardware topology, everything built and verified in Phases 0–2, how to build and smoke-test on the studio machines, and the exact blueprint for Phases 3–6.

---

## 1. What Is Abu XR? & Strict Scope Rule

**Abu XR** is a multi-platform Virtual Production, camera tracking, timecode synchronization, and 3DGS/photogrammetry ecosystem:

| Directory | Component | Version | Purpose | Touch Policy for Studio AI Pipeline |
| :--- | :--- | :---: | :--- | :--- |
| **`AbuXRStudio/`** | **Abu XR Studio (Native C++20/Vulkan/CUDA)** | **`v0.1.1.5` (`#108`)** | New GPU-native 4K24 AI Virtual Production compositor, 3D OpenUSD/Vulkan MRT viewer, DeckLink 8K Pro I/O, tracking & cluster orchestrator | **ACTIVE TARGET — Continue Phases 3–6 here** |
| **`BlenderBridge/abu_xr_live_usd/`** | **Blender Live USD Sync Add-on** | `0.1.1` | Streams Blender scenes/primitives, BG/FG tags & Semantic IDs live over TCP `8090` (`ABUXR_SCENE_V1`) or exports `.usda` | **ACTIVE TARGET — Extend as needed** |
| **`scripts/`** | Build & Shader Automation | — | `build_studio.ps1` (MSVC 2022 + CUDA + Ninja + CTest) & `embed_spv.py` (DXC SPIR-V compiler) | **ACTIVE TARGET** |
| **`DesktopSync/`** | Legacy Python Workstation Tools | `v0.1.1.5` (`#108`) | Existing 3DGS Photo Sync (`sync_photos.py`), Lens Lab (`.atlp`), Spatial Map, and Tkinter GUI (`camtrack_desktop_gui.py`) | **DO NOT MODIFY** (`camtrack_desktop_gui.py`, `sync_photos.py`) |
| **`Sources/`** | iOS / iPadOS App (`Abu XR`) | `v0.0.8.5` (`#109`) | Native RealityKit AR viewer, 60Hz ARKit VIO + LiDAR + 4K RTP streaming (`AbuClockKit`, `UDPStreamingManager`) | **DO NOT MODIFY** |
| **`UnrealPlugin/AbuXR/`** | Unreal Engine 5.9+ Plugin | `v0.0.0.6` (`#6`) | `FAbuXRLiveLinkSource` (`0xD1`/`0xD2`/JSON/`OTrk`), `UAbuClockTimecodeProvider`, `UAbuClockCustomTimeStep` | **DO NOT MODIFY** |

> **Sibling Ecosystem Tools (on workstation if installed):**
> - **Abu Clock** (`abuclock.dll` / `abu-clock.exe`): Rust sub-microsecond master clock, SMPTE ST 2059-2 / ST 12-1 BCD timecode, UDP `50320` discovery/SNTP. `AbuXRStudio` dynamically loads `abuclock.dll` via `AbuClockClient` with automatic QPC fallback.
> - **Abu Color** (`C++20 / Vulkan 1.3 / ACEScg`): Reference architecture for Vulkan compute + ACEScg color science.

---

## 2. Locked Studio Hardware & Network Topology

### Workstations (4 PCs / 6 GPUs / 272 GB Total VRAM on 10GbE LAN)
All 4 PCs run **Windows 11** (`WSL2` or Linux fallback may be used on headless AI worker nodes if a model/runtime requires Linux kernels such as `Nunchaku NVFP4`, `SageAttention`, or `Cosmos-Transfer 2.5`).

1. **PC-2 — Master Host ("Abu XR Director"):**
   - **GPU:** `1× NVIDIA RTX A6000` (Ampere, **48 GB ECC VRAM**)
   - **Capture Card:** **Blackmagic DeckLink 8K Pro** (4× bidirectional 12G-SDI + Tri-Level Genlock Ref-In)
   - **Why A6000 is Master:** RTX A6000 officially supports **NVIDIA GPUDirect for Video (DVP)** & **GPUDirect RDMA**, allowing DeckLink 8K Pro DMA transfers straight into GPU VRAM.
   - **Real-Time Role:** DeckLink 4K24 SDI Ingest/Out, OpenUSD/Vulkan 3D MRT Viewport + AOV Export, `MatAnyone-E` 4K Alpha Matting (~3.5 GB VRAM), Bidirectional Shadows/Reflections, Final ACEScg Compositor, Ultimatte (`9998`) + HyperDeck (`9993`) + DMX control.
2. **PC-1 — Blackwell Inference Node:**
   - **GPU:** `1× NVIDIA GeForce RTX 5090` (Blackwell, **32 GB GDDR7**, hardware **NVFP4** Tensor Cores)
   - **Driver Note:** GeForce RTX 5090 does **not** expose GPUDirect for Video DVP hooks, so keep SDI on PC-2 and dedicate PC-1 to ultra-fast diffusion compute!
   - **Real-Time Role:** Single-Pass Unified AI Regeneration (`Nunchaku NVFP4` / `FLUX.2 Klein` / `LTX-2.3` / `StreamDiffusionV2`) OR low-latency Primary AI BG.
   - **Post-Production Role:** Fast NVFP4 previz / `SeedVR2` 4K upscale.
3. **PC-3 — Dual-A6000 Generation Node:**
   - **GPU:** `2× NVIDIA RTX A6000` (**96 GB ECC VRAM** total)
   - **Real-Time Role:** GPU 0 = AI BG Gen + `FlashVSR+` 4K Upscale; GPU 1 = AI FG Gen + FG Edge Alpha + `FlashVSR+` 4K.
   - **Post-Production Role:** Distributed `NVIDIA Cosmos-Transfer 2.5` or `Wan 2.2 14B VACE`.
4. **PC-4 — Dual-A6000 Relighting & Post Node:**
   - **GPU:** `2× NVIDIA RTX A6000` (**96 GB ECC VRAM** total)
   - **Real-Time Role:** GPU 0 = Live Camera AI Relighting (`LiveLight` / `IC-Light`) + IBL; GPU 1 = Shadow/Reflection Synthesis / Backup Matting.
   - **Post-Production Role:** `Relit-LiVE` / `NVIDIA DiffusionRenderer` + `VideoMaMa` 4K Matting.

### Studio Broadcast & Stage Gear
- **Sync & Clock:** Yellobrik Sync (Tri-Level Genlock) + Deity Clock + Abu Clock.
- **Keying & Studios:** `4×` Blackmagic Ultimatte 12 4K (Ethernet TCP **`9998`**) + White & Green CYC studios.
- **Recording:** `4×` Blackmagic HyperDeck 4K (Ethernet TCP **`9993`**).
- **Cameras & Lights:** Cinema cameras (focus on **1 active camera first**, `24 FPS` / `23.976` = `41.67 ms/frame` budget, `150–300 ms` target latency) + studio lighting gear.

---

## 3. What Has Been Implemented & Verified So Far (Phases 0, 1, 2)

### Phase 0 & Phase 1 — Native Core, Zero-Copy Interop, Clock, Tracking, SDI
- **Build & Tooling:**
  - `AbuXRStudio/CMakeLists.txt`: C++20 + CUDA 17 (`sm_86;sm_89;sm_120` covering A6000, 4090, 5090), `FetchContent` pinned deps (`Vulkan-Headers v1.3.296`, `volk`, `glfw 3.4`, `imgui docking`, `glm 1.0.1`, `nlohmann_json v3.11.3`). **Zero LunarG Vulkan SDK install required.**
  - `scripts/build_studio.ps1`: Auto-loads VS 2022 `VsDevCmd.bat`, builds with Ninja `Release`, runs `ctest` and `--headless-selftest`.
- **Clock & 6DoF Tracking:**
  - `src/clock/abu_clock_client.cpp`: Dynamically loads `abuclock.dll` (`abu_clock_create`, `abu_clock_now_tai_ns`, `abu_clock_synthesize_now`, `abu_clock_wait_next_timestep`) with QPC + SMPTE ST 12-1 24fps fallback.
  - `src/tracking/tracking_protocol.cpp` & `src/tracking/pose_ring_buffer.cpp`: WinSock2 UDP listener (default `8080`) decoding **29B FreeD (`0xD1`)**, **37B Extended FreeD**, **41B FreeD-TC (`0xD2`)**, **Enriched LiveLink JSON**, and **OpenTrackIO (`OTrk`)**, plus `PoseRingBuffer` with **Quaternion SLERP** + tracking delay trim.
- **Zero-Copy Vulkan ↔ CUDA Interop & SDI:**
  - `src/gpu/vulkan_context.cpp`: Matches `VkPhysicalDeviceIDProperties::deviceUUID` to `cudaDeviceProp::uuid` so Vulkan and CUDA bind the exact same physical GPU.
  - `src/gpu/vulkan_cuda_interop.cu`: `SharedGpuFrame` exports Win32 external memory & semaphores (`VK_KHR_external_memory_win32` ↔ `cudaImportExternalMemory` / `cudaImportExternalSemaphore`) at `3840×2160` RGBA8. Includes `launchSyntheticCinemaPlate4K` and `launchV210ToRgba16F` (10-bit SDI `v210` → `RGBA16F` GPU unpack kernel ready for DeckLink!).
  - `src/sdi/synthetic_sdi_device.cpp` & `src/sdi/decklink_backend.cpp`: `ISdiCaptureDevice` abstraction. `DeckLinkBackend` conditionally compiles real DeckLink SDK headers when `ABUXR_DECKLINK_SDK_DIR` is set (currently a stub/probe when SDK headers are absent; **completing live DeckLink 8K Pro capture + DVP on PC-2 is the first studio hardware step in Phase 3**).

### Phase 2 — Core 3D Vulkan 1.3 MRT Engine, OpenUSD, 3D Camera Card & Blender Sync
- **HLSL 6.0 → SPIR-V Pipeline (`scripts/embed_spv.py` + `AbuXRStudio/shaders/`):**
  - `embed_spv.py` auto-downloads official SPIR-V-enabled Microsoft DXC (`v1.10.2611`) into `AbuXRStudio/build/_tools/dxc` (gitignored) and compiles all 8 shaders (`scene_mrt`, `camera_card`, `grid_gizmo`, `aov_vis`) into `AbuXRStudio/build/generated/spv_shaders.h`.
- **Vulkan 1.3 4-Attachment MRT + Zero-Copy CUDA AOVs (`src/render/scene_renderer.cpp`):**
  - Renders **BG**, **FG**, and **Viewport** passes in a single command buffer submission:
    - `SV_Target0`: `RGBA8_UNORM` Beauty (empty pixels have `alpha = 0` for clean FG holdout)
    - `SV_Target1`: `R32_SFLOAT` Positive Linear Depth (meters)
    - `SV_Target2`: `R32_UINT` Packed `(semantic_id << 16) | object_id` (`blendEnable = VK_FALSE`)
    - `SV_Target3`: `RGBA16_SFLOAT` `(world_normal.xyz, roughness)`
  - GPU-only `vkCmdCopyImageToBuffer` exports `BG_Beauty`, `BG_Depth`, `BG_ID`, `FG_Beauty`, `FG_Depth`, `FG_ID` directly into zero-copy CUDA device pointers (`SceneRenderer::cudaAovs()`).
  - Renders **3D Masked Camera Video Card** (`camera_card` sampling `SharedGpuFrame` with Opaque / Green CYC Chroma / Dark-BG Matte preview keyer), studio metric grid, and tracked 3D camera frustum.
- **OpenUSD `.usda` Loader & Blender Live Sync:**
  - `src/scene/usd_scene_loader.cpp`: Native C++ `.usda` parser (`Xform`, `Mesh`, `Cube`, `Plane`, `Cylinder`, `Sphere`, `DistantLight`/`SphereLight`, `abu:layer`, `abu:semanticId`, `abu:semanticLabel`, `abu:roughness`), binary `.usdc`/`.usdz` auto-conversion via Python `pxr`, `UsdFileWatcher` hot-reload, plus default VP stage (`ShadowCatcher`, `Reflector`, BG blocks, FG pillars).
  - `src/scene/blender_sync_server.cpp` & `BlenderBridge/abu_xr_live_usd/`: Threaded TCP port `8090` (`ABUXR_SCENE_V1` binary protocol) + Blender 4.2+/5.2 Add-on (`Abu XR` sidebar tab with 60 ms live auto-sync, Z-up → Y-up conversion, `.usda` export, and per-object `abu_*` attributes).
- **Studio UI (`src/ui/studio_app.cpp`):**
  - Swiss Carbon Dark Dear ImGui Docking workstation with **Core 3D View** (Director 3D orbit/pan/zoom + Camera Comp + 9-mode Pass Inspector + Masked Camera toggle), **USD Scene & Blender Sync**, **Live 4K Monitor**, **SDI & Studio I/O**, **6DoF Camera Tracking**, and **10GbE GPU Cluster**.

### Verified Dev Benchmarks (`v0.1.1.5` Build `#108`, RTX 4090)
- `ctest --output-on-failure`: **`4/4` passed (`0.77s`)** (`test_clock_and_tracking`, `test_vulkan_cuda_interop`, `test_scene_and_usd`, `test_vulkan_mrt_renderer`).
- `abu-xr-studio.exe --headless-selftest`:
  - `24x 4K Frames Processed | Avg CUDA Kernel: 0.075 ms | Avg Vulkan Blit: 0.882 ms | Total GPU: 0.956 ms` (vs `41.67 ms` 24fps budget)
  - `SceneRenderer MRT (1280x720 BG+FG+VP + CUDA AOVs): 7.89 ms` (includes initial mesh upload on single frame)
- `Blender 5.2.0 LTS` headless smoke test: Add-on registration, `ABUXR_SCENE_V1` packet packing (`1285 bytes`), and `.usda` export (`4908 bytes`) passed.

---

## 4. Studio Workstation Setup & Verification Checklist

### Prerequisites on Studio Workstations
1. **Git**, **Visual Studio 2022** (`Desktop development with C++`), **NVIDIA CUDA Toolkit 12.8+** (or 13.0), **Python 3.10–3.13** (`numpy`, `usd-core` optional for binary `.usdc` import).
2. **On PC-2 only (DeckLink 8K Pro):** Install Blackmagic Desktop Video drivers + Blackmagic DeckLink SDK, and set:
   ```powershell
   [Environment]::SetEnvironmentVariable("ABUXR_DECKLINK_SDK_DIR", "C:\Path\To\Blackmagic DeckLink SDK\Win\include", "User")
   ```

### Clone, Build & Verify
```powershell
git clone https://github.com/saemranian/abu-xr.git
cd abu-xr
powershell -ExecutionPolicy Bypass -File .\scripts\build_studio.ps1 -RunTests
```
Expected result: `4/4` CTests pass + `abu-xr-studio.exe --headless-selftest` exits `0`.

### Interactive Studio Smoke Test (Phase 1–2)
1. Launch `AbuXRStudio\build\abu-xr-studio.exe`.
2. Verify **Core 3D View** shows the default VP stage + animated 3D Masked Camera Card + metric grid + tracked frustum; test `Director 3D` orbit/pan/zoom, `Camera Comp`, and the `Pass` dropdown (`BG Depth`, `BG Semantic ID`, `FG Semantic ID`, `FG Holdout Alpha`).
3. **Blender 4.2+ / 5.2 Test:** In Blender `Edit -> Preferences -> Add-ons -> Install from Disk`, select `BlenderBridge/abu_xr_live_usd/` (zip or folder), enable **Abu XR Live USD Sync**, open `3D Viewport -> N-panel -> Abu XR`, tag objects as `BG`/`FG`/`SHADOW_CATCHER` with `Semantic ID`s, and click **Push Full Scene to Abu XR** (or toggle **Live Auto-Sync**).
4. **Tracking Test:** Point Abu Track / FreeD (`0xD1`/`0xD2`) / OpenTrackIO to PC-2 UDP port `8080`, or click **Inject Test FreeD-TC (0xD2)**.

---

## 5. Roadmap to Continue Development (Phases 3–6)

### Phase 3 — Live DeckLink 8K Pro Capture, Ultimatte 4K, `MatAnyone-E` 4K Matting & 10GbE `AbuXRNode` Cluster
1. **Live DeckLink 8K Pro Input/Output on PC-2 (`src/sdi/decklink_backend.cpp`):**
   - Implement `IDeckLinkInputCallback::VideoInputFrameArrived` for `bmdMode4K2160p24` / `bmdMode4K2160p2398` (`bmdFormat10BitYUV` `v210`), read RP-188 SDI timecode + Tri-Level Genlock status, integrate NVIDIA GPUDirect for Video (`DVP`) on PC-2's RTX A6000, and run `launchV210ToRgba16F` directly on GPU. Add genlocked SDI Program Output (`IDeckLinkOutput`).
2. **Ultimatte 12 4K Hardware Bridge (`AbuXRStudio/src/hardware/ultimatte_client.cpp`):**
   - TCP port `9998` client for automated screen-sample, matte density, spill, and dual-SDI Fill + Key ingest mode (Green CYC hardware keyer).
3. **Headless GPU Worker Daemon (`AbuXRNode/`):**
   - Launch on PC-1 (`RTX 5090`), PC-3 (`2× A6000`), PC-4 (`2× A6000`). Auto-discovers Master via `Abu Clock` UDP `50320` + gRPC/TCP control plane.
   - **10GbE GPU Transport (`AbuXRStudio/src/net/`):**
     - **Lossless AOVs (`Depth FP16`, `Object ID Uint16`, `Alpha`, `Normals`):** Compress on GPU with **NVIDIA `nvCOMP` (LZ4/Bitcomp)** over UDP/TCP (**never** use lossy H.264/HEVC on Depth or ID!).
     - **4K Video / AI Layers:** Hardware **NVENC / NVDEC HEVC 4:4:4 10-bit** (`tuning=ULL`, zero B-frames) over UDP + FEC (~2–4 ms hardware latency, 0% CUDA/Tensor load), plus optional NDI 6 10-bit monitor output.
4. **Real-Time 4K Alpha Matting Worker (`MatAnyone-E` + SAM 2.1 TensorRT):**
   - Deploy [`Shuyun-Wang/MatAnyone-E`](https://github.com/Shuyun-Wang/MatAnyone-E) (~28–34 FPS native 4K in ~3.5 GB VRAM) on PC-2 (or PC-4 GPU 1) seeded by SAM 2.1 TensorRT on actor entry / keyframe, supporting White CYC / Raw Cinema Camera ultra-detailed alpha.

### Phase 4 — Real-Time AI Generation (3-Layer & Single-Pass) + Prompt/Ref Hub + `FlashVSR+`
1. **Prompt, Negative Prompt, Image Reference & Semantic ID Palette UI (`AbuXRStudio`):**
   - Global prompt + negative prompt + 1–3 style/environment reference image slots + per-Semantic-ID text prompt map (`ID 1 -> "wet volcanic basalt"`, `ID 10 -> "weathered concrete pillar"`).
2. **Real-Time Causal Video Diffusion Workers (24 FPS, 150–300 ms target):**
   - **Backbones:** [`daydreamlive/scope`](https://github.com/daydreamlive/scope) / [`chenfengxu714/StreamDiffusionV2`](https://github.com/chenfengxu714/StreamDiffusionV2) / [`NVlabs/LongLive`](https://github.com/NVlabs/LongLive) (rolling KV-cache + `CausVid`/`Self-Forcing++` + `VACE` Depth/ID/Ref conditioning) and **`Nunchaku` NVFP4** (`FLUX.2 Klein` / `LTX-2.3`) on PC-1 (`RTX 5090`).
   - **4K Upscaling:** [`OpenImagingLab/FlashVSR_Plus`](https://github.com/OpenImagingLab/FlashVSR_Plus) 1-step untiled streaming 4K VSR on PC-3 (`2× A6000`).
3. **Dual Generation Modes:**
   - **Mode 1 (3-Layer):** PC-3 GPU 0 generates `AI BG`, PC-3 GPU 1 generates `AI FG` (refined via 3D FG holdout mask + guided alpha edge matting so FG foliage/stone cleanly composites `OVER` the actor).
   - **Mode 2 (Single-Pass Unified):** Composite `Low-Poly 3D BG` + `Masked Camera` + `Low-Poly 3D FG` in Vulkan, send unified `PreComp_RGB + Depth + ID` + feathered `Actor_Protection_Mask` to PC-1 (`RTX 5090 NVFP4`), plus optional 4K Laplacian skin/eye high-frequency re-injection shader.

### Phase 5 — Real-Time Relighting, Bidirectional Shadows/Reflections & Studio DMX Sync
1. **Live Light Probe & Actor Relighting:**
   - Extract Order-2 Spherical Harmonics (`SH9`) + LatLong IBL + top 3 directional key lights from live AI BG/FG in `<0.5 ms` Vulkan compute.
   - Dual-stage relighter on PC-4 / PC-2: **Physics-Guided Vulkan ACEScg Normal+IBL** (preserves 100% 4K skin detail) blended with **Neural Video Relight** ([`LiveLight`](https://living-lighting.github.io) / `JoyAI-Video-Edit` / distilled `IC-Light`).
2. **Bidirectional Shadows & Reflections:**
   - **Actor → AI FG/BG:** Live 2.5D Actor Proxy in Vulkan casts 3D geometry-conforming PCF shadows onto USD `ShadowCatcher` geometry + roughness-aware reflections onto `Reflector` surfaces (optionally blended with Ultimatte floor shadow).
   - **AI FG/BG → Actor:** Virtual USD `Occluder` geometry casts screen-space gobo occlusion shadows onto the actor; SH9/IBL drives colored bounce/rim light.
3. **Art-Net / sACN DMX Output:** Drive physical studio RGBWW lights from live AI BG/FG edge colors for genuine optical eye/glass reflections.

### Phase 6 — HyperDeck 4K Sync & 6-GPU Post-Production Offline Mode
1. **HyperDeck 4K Ethernet Bridge (TCP `9993`):** Synchronized **REC/STOP** across all 4 HyperDecks + `.abuxr` take bundle recording (frame-locked 6DoF poses, `.atlp` lens data, USD snapshot/deltas, prompts, ref images, Ultimatte settings).
2. **Multi-GPU Offline Render Queue (Same Inputs, Maximum Cinema Quality):**
   - Pull exact HyperDeck timecode ranges, re-render 16-bit EXR USD passes, and process across all 6 GPUs using:
     - **Matting:** [`cvlab-kaist/VideoMaMa`](https://github.com/cvlab-kaist/VideoMaMa) / [`pq-yang/MatAnyone2`](https://github.com/pq-yang/MatAnyone2)
     - **World/Scene Gen:** [`NVIDIA Cosmos-Transfer 2.5`](https://github.com/nvidia-cosmos/cosmos-transfer2.5) (natively takes Depth + Seg/ID + Edge + RGB) & **Wan 2.2 14B + VACE / Fun Control** (across PC-3 `2× A6000` 96 GB)
     - **Relighting + Shadows/Reflections:** `Relit-LiVE` / `NVIDIA DiffusionRenderer` / [`TQTQliu/Light-X`](https://github.com/TQTQliu/Light-X)
     - **4K Restoration/Upscale:** [`ByteDance-Seed/SeedVR`](https://github.com/ByteDance-Seed/SeedVR) (`SeedVR2`)

---

## 6. Mandatory Rules, Versioning & Solved Gotchas

1. **Unified Versioning (Never Start From Zero):**
   Always bump from the latest `Abu XR` desktop version (`v0.1.1.5` `#108` -> `v0.1.1.6` `#109` -> ...):
   ```powershell
   python -B build_version_tracker.py --target studio --task "Phase X Step Y: description"
   ```
   Then rebuild (`scripts/build_studio.ps1 -RunTests`) so `AbuXRStudio/include/abuxr/version.h` is compiled into the binary, and create git tag `v0.1.1.x`.
2. **Git Cleanliness:**
   There may be pre-existing modified/untracked files in `build/camtrack_desktop_gui/`, `DesktopSync/__pycache__/`, and `dist/app_logs/`. **Never** run `git add -A` or `git add .`; always stage explicit paths (`AbuXRStudio/`, `BlenderBridge/`, `scripts/`, `docs/`, `app_versions.json`, `DesktopSync/app_versions.json`, `DesktopSync/version_info.py`, `VERSION_CHANGELOG.md`, `README.md`).
3. **Solved Build & Vulkan Gotchas:**
   - **DXC SPIR-V:** Windows SDK `dxc.exe` lacks SPIR-V codegen. Always use `scripts/embed_spv.py` (which caches official GitHub DXC) with `-Zpc` for `glm::mat4` column-major compatibility.
   - **ImGui Docking Vulkan:** Latest `docking` uses `init_info.PipelineInfoMain.RenderPass` and `init_info.PipelineInfoMain.MSAASamples` (not top-level fields).
   - **Vulkan MRT `R32_UINT`:** `blendEnable` MUST be `VK_FALSE` on integer attachments, and HLSL must read `Texture2D<uint>` via `.Load()` (never `.Sample()`).

---

## 7. Copy-Paste Kickoff Prompt for the Studio Antigravity Agent

```text
Read docs/STUDIO_AGENT_HANDOFF.md and docs/ABU_XR_STUDIO_MASTER_PLAN.md first.
We are continuing Abu XR Studio from v0.1.1.5 (Build #108) on our studio workstation cluster:
- PC-1: 1x RTX 5090 (32GB, NVFP4)
- PC-2: 1x RTX A6000 (48GB) + Blackmagic DeckLink 8K Pro (this/master workstation)
- PC-3: 2x RTX A6000 (96GB)
- PC-4: 2x RTX A6000 (96GB)
All connected via 10GbE LAN, synced with Yellobrik Sync + Deity Clock + Abu Clock, targeting 24 FPS single-camera virtual production first.

Strict rules:
- Do NOT modify Sources/ (iOS), UnrealPlugin/AbuXR/ (UE5), or DesktopSync/camtrack_desktop_gui.py.
- Bump unified versions from v0.1.1.5 using: python -B build_version_tracker.py --target studio --task "..."
- Never run `git add -A`; stage only our explicit files.

First: verify the existing Phase 1-2 build & tests (`powershell -ExecutionPolicy Bypass -File .\scripts\build_studio.ps1 -RunTests`) and confirm our DeckLink SDK path + 10GbE workstation IPs. Then let's execute Phase 3 step-by-step:
1) Live DeckLink 8K Pro 12G-SDI 4K24 capture + GPUDirect DMA + v210->RGBA16F on PC-2,
2) Ultimatte 12 4K TCP 9998 bridge,
3) 10GbE AbuXRNode worker daemon (nvCOMP lossless AOV transport + NVENC 4:4:4 10-bit video), and
4) Real-time 4K alpha matting via MatAnyone-E + SAM 2.1 TensorRT.
```
