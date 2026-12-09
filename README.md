# Abu XR — Native RealityKit AR Viewer, 60Hz Camera Tracking, LiDAR & Virtual Production Suite

> **Formerly Abu Track & Scan** · Unified under **Abu XR** (`com.saemranian.abuxr`).

- **Repository:** `https://github.com/saemranian/abu-xr`
- **Product Page:** `https://ahmademranian.dev/products/abu-xr`
- **Documentation:** `https://ahmademranian.dev/doc/abu-xr`

| Component | Latest Version | Build | Core Target |
| :--- | :--- | :--- | :--- |
| **Abu XR Studio (`C++20 / Vulkan / CUDA`)** | **`v0.1.1.5`** | `#108` | `AbuXRStudio/` (`abu-xr-studio.exe` — 4K24 SDI, OpenUSD/Vulkan MRT, Blender Live Sync, AI VP) |
| **Windows Workstation (`Legacy Tools`)** | **`v0.1.1.5`** | `#108` | `DesktopSync/camtrack_desktop_gui.py` & `dist/abu_xr_desktop.exe` |
| **iOS / iPadOS App (`Abu XR`)** | **`v0.0.8.5`** | `#109` | `Sources/` (`AbuXR` · iPhone 13–17 Pro / Pro Max & LiDAR iPad Pro) |
| **Unreal Engine 5 Plugin (`AbuXR`)** | **`v0.0.0.6`** | `#6` | `UnrealPlugin/AbuXR/AbuXR.uplugin` (`AbuXR` · UE 5.9+ `LiveLink` + `AbuClock` Timing Engine) |

---

## Overview

**Abu XR** is a Swiss-minimalist spatial companion, native iOS RealityKit AR viewer, and Virtual Production / 3DGS synchronization suite built for the **Abu Ecosystem** alongside **Abu View** (`ahmademranian.dev`), **Abu Clock**, and **Abu Align & Train**:

### 1. Native RealityKit AR Viewer & Abu Pages Handoff (`AR` Tab)
- **Web-to-Native Universal Links & Custom Scheme:** Launches directly from Safari Abu Pages via scoped Apple Associated Domains (`/ar-open/*`, `/abuview/ar/*` for `com.saemranian.abuxr`) or `abuxr://ar?...` (with legacy `abutrack://` alias), fetching `/api/ar-app-clip/<pageId>` (`abu-xr-manifest-v2`).
- **LiDAR Mesh Occlusion & RealityKit Controls:** Real-world `.mesh` depth occlusion, `.personSegmentationWithDepth`, horizontal/vertical plane raycast placement, unobstructed pinch/rotate/pan gestures, `Fit` vs `1:1` real-world metric lock, `ARWorldMap` persistence, and per-layer USD prim toggling/animation (`abu_layer_*`).
- **Transparent Abu Page Overlay Bridge:** Embeds a transparent bottom `WKWebView` strip (`?appClipOverlay=1&abuXr=1`) wired to `WKScriptMessageHandler` (`abuXR` / `abuAppClip`) and `window.__abuXrReceiveNativeState`.
- **Exclusive Single-`ARSession` Coordinator (`AbuXRSessionCoordinator`):** Cleanly arbitrates camera hardware ownership between the `AR` tab (`AbuXRSceneController`) and the `Track` tab (`MotionAndTrackingManager`).

### 2. Real-Time 6DoF Virtual Production & Composite Monitoring (`Track` & `Live` Tabs)
- **60Hz ARKit VIO + LiDAR + 4K RTP Video:** Streams 6DoF camera poses, lens intrinsics ($f_{35\text{mm}}, k_1, k_2$), LiDAR depth point clouds, and H.264/HEVC RTP video with **RFC 5285 (`0xBEDE`)** 12-byte Abu Clock TAI/BCD header extensions.
- **Timecode-Stamped Telemetry Protocols:**
  - **Enriched LiveLink JSON** (`taiNs`, `smpteTimecode`, `bcdTimecode`, `subframePhase`, `clockLockState`)
  - **41-Byte SMPTE FreeD-TC (`0xD2`)** & **29B/37B FreeD (`0xD1`)**
  - **OpenTrackIO (`OTrk`)** with SMPTE ST 2059-2 timing block
- **UE5 & NVIDIA Omniverse Composite Monitor:** 1-click presets on Windows (`02 Composite Monitor`) and iOS (`Live` tab) for **UE5 Pixel Streaming** (`:80`), **NVIDIA Omniverse WebRTC** (`:8011/streaming/webrtc-client`), and RTSP/SRT return feeds with 1-click LAN iOS URL copy.
- **Unified UE5 Plugin (`AbuXR.uplugin`):** Combines `FAbuXRLiveLinkSource` (`FQualifiedFrameTime` sub-frame `SceneTime` stamping, UE 5.9+ ready), `UAbuClockTimecodeProvider`, and `UAbuClockCustomTimeStep`.

### 3. Multi-Sensor LiDAR & DSLR 3DGS Dataset Sync (`Photo Sync` & `Spatial Map`)
- **Dual-Device (DSLR Hot-Shoe Rig) & Single-Device (48MP ProRAW):** Captures synced poses using optical exposure-midpoint timestamping $T_{\text{mid}} = T_{\text{SOF}} + \frac{1}{2}T_{\text{exposure}}$ in 64-bit TAI nanoseconds (`tai_ns`).
- **Digital Clapper Slate & Frame-00 Optical Flash Calibration:** Automated Frame-00 luminance solver and Quaternion SLERP interpolator, lever-arm `(dx, dy, dz)` + boresight compensation, OpenCV Brown-Conrady `.atlp` Lens Lab, Statistical Outlier Removal (SOR), and 1-click exports for **Jawset Postshot**, **Agisoft Metashape**, **Epic RealityScan**, **COLMAP**, and `.abuscan.json`.

---

## Part 1: Abu Clock & Abu XR Architecture

```text
+-----------------------------------------------------------------------------------+
|                WINDOWS WORKSTATION MASTER (Abu XR v0.1.1.3 / Build #106)          |
|  - AbuClockBridge (abuclock.dll FFI / QPC + 2-State Kalman PLL / abu-clock.exe)   |
|  - UDP 50320: ABU_ECO_V1 Discovery & Stratum-1 SNTP | UDP 50319: Capture Barrier  |
|  - 01 Live Stage (Spout2 GPU + Forwarder) | 02 Composite Monitor (UE5 / Omniverse)|
+-------------------+-------------------------------------------+-------------------+
                    | UDP 50320 / 50319 / 53530                 | Local / LAN IPC
                    | UDP 8080 / 5004 (Track & RTP Video)       v
                    v                                      +------------------------+
+---------------------------------------+                  | UE 5.9 / OMNIVERSE     |
| iOS / iPadOS APP (Abu XR v0.0.8.5)    |----------------->| AbuXR.uplugin /        |
| - Tab 1 AR: RealityKit + LiDAR Mesh   |  0xD2 / OTrk /   | Omniverse WebRTC       |
| - Tab 2 Track: 60Hz VIO + Pro Camera  |  LiveLink JSON   | - SceneTime Stamped    |
| - Tab 3 Live: UE5 / Omniverse Monitor |                  | - UAbuClockTimecode    |
| - Tab 4 Setup: AbuClockKit & Rig      |                  +------------------------+
+---------------------------------------+
```

---

## Part 2: Deploying & Running the Suite

### 1. iOS / iPadOS App (`Sources/`)
1. Open the repository in Xcode or **Swift Playgrounds** (`Package.swift` — target `Abu XR`, bundle ID `com.saemranian.abuxr`), or install the compiled `AbuXR.ipa` artifact from GitHub Actions.
2. Grant **Camera**, **Location**, **Motion**, **Photo Library**, and **Local Network** permissions.
3. Open any Abu Page AR link (`/ar-open/<pageId>` or `abuxr://ar?...`) directly in the **AR** tab, or switch to **Track** / **Live** / **Setup** for 60Hz Virtual Production workflows.

### 2. Abu XR Studio — Native C++20 / Vulkan 1.3 / CUDA (`AbuXRStudio/`)
Next-generation multi-PC 4K24 Virtual Production compositor & 3D OpenUSD MRT engine:
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build_studio.ps1 -RunTests
```
- **Studio Workstation Handoff & Architecture:** See [docs/STUDIO_AGENT_HANDOFF.md](docs/STUDIO_AGENT_HANDOFF.md) and [docs/ABU_XR_STUDIO_MASTER_PLAN.md](docs/ABU_XR_STUDIO_MASTER_PLAN.md).
- **Blender Live USD Sync:** Install [BlenderBridge/abu_xr_live_usd](BlenderBridge/abu_xr_live_usd/__init__.py) in Blender 4.2+ / 5.2 to stream scenes, primitives, `BG`/`FG` layers, and Semantic IDs live over TCP `8090`.

### 3. Windows Workstation Tools (`DesktopSync/`)
Run `dist/abu_xr_desktop.exe` or launch directly via Python:
```powershell
python DesktopSync/camtrack_desktop_gui.py
```
- **Top Studio Bar:** Monitor live SMPTE ST 2059 timecode, copy the workstation LAN IP chip, open the **Clapper Slate**, or fire **Trigger Capture (+50ms)** barriers across discovered iOS rigs.
- **01 Live Stage & 02 Composite Monitor:** Receive 60Hz UDP telemetry (`8080`) + RTP H.264/HEVC (`5004`) via Spout2 GPU textures, forward to UE5/Omniverse (`8081`), and connect UE5 Pixel Streaming or NVIDIA Omniverse WebRTC return streams.
- **03 Photo Sync · 04 Spatial Map · 05 Lens Lab:** Auto-solve Frame-00 slate flash offsets, interpolate DSLR poses via SLERP, clean LiDAR clouds (SOR), calibrate `.atlp` lens profiles, and export to Postshot, Metashape, RealityScan, or COLMAP.

### 4. Unreal Engine 5.9+ Plugin (`UnrealPlugin/AbuXR/AbuXR.uplugin`)
1. Copy `UnrealPlugin/AbuXR` into your UE 5.9 project's `Plugins/` directory (containing `AbuXR.uplugin`).
2. Enable **Abu XR — Live Link & SMPTE ST 2059 Timing** under `Edit -> Plugins`.
3. In `Window -> Virtual Production -> Live Link`, click `+ Source -> Abu XR Live Link` (`Desktop Forwarder (8081)` or `Direct iOS (8080)`), and click **Configure UE5 TimecodeProvider & Genlock (1-Click)** to bind `AbuClockTimecodeProvider` and `AbuClockCustomTimeStep`.

---

## Part 3: Automated Versioning & Audit Trail

Every component edit is tracked via `build_version_tracker.py` using the 4-part decimal rollover scheme (`vA.B.C.D`, e.g., `v0.1.0.9` $\rightarrow$ `v0.1.1.0`):

```powershell
python -B build_version_tracker.py --target <win|ios|ue|all> --task "Description of change"
```

See [VERSION_CHANGELOG.md](VERSION_CHANGELOG.md) and [app_versions.json](app_versions.json) for the complete chronological audit trail.
