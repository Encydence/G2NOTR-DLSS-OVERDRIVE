# G2NOTR-DLSS-OVERDRIVE

> **Next-generation NVIDIA DLSS 4 Super Resolution, DLSS Frame Generation / Multi-Frame Generation, NVIDIA Reflex, and Native HDR (scRGB FP16 & HDR10 PQ) for *Gothic II: Night of the Raven* (`SaiyansKing/GD3D11`).**

![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20(x86%20%2B%20x64)-0078D6?style=flat-square&logo=windows)
![API](https://img.shields.io/badge/Graphics-D3D11%20%E2%86%92%20D3D12%20%7C%20WDDM%20Zero--Copy-76B900?style=flat-square&logo=nvidia)
![Streamline](https://img.shields.io/badge/NVIDIA-Streamline%202.7%2B%20%7C%20DLSS%204%20%7C%20FG%20%7C%20Reflex-76B900?style=flat-square&logo=nvidia)
![HDR](https://img.shields.io/badge/HDR-scRGB%20FP16%20%26%20HDR10%20PQ%20Rec.2020-FF8C00?style=flat-square)
![Steam Workshop](https://img.shields.io/badge/Steam%20Workshop-Mod%20Launcher%20Compatible-1B2838?style=flat-square&logo=steam)

---

## Overview

**G2NOTR-DLSS-OVERDRIVE** brings modern RTX rendering technologies and true High Dynamic Range mastering to Piranha Bytes' classic RPG ***Gothic II: Night of the Raven*** through a deep, source-level integration with [**SaiyansKing/GD3D11**](https://github.com/SaiyansKing/GD3D11) and a native **64-bit DirectX 12 NVIDIA Streamline Host**.

### Key Features

- **NVIDIA DLSS Super Resolution & DLAA (`sl.dlss`)**
  - Upscaling directly in linear FP16 HDR space with Halton(2,3) subpixel camera jitter.
  - Supports **Off (Native)**, **DLAA**, **Quality**, **Balanced**, **Performance**, and **Ultra Performance**.
  - Supports **DLSS 4 Transformer models** (`Preset J` / `Preset K`) as well as CNN presets (`A–E`).
- **NVIDIA DLSS Frame Generation & Multi-Frame Generation (`sl.dlss_g`)**
  - **2× Frame Generation** on GeForce RTX 40 & 50 series GPUs.
  - **Multi-Frame Generation (3×–6×)** on GeForce RTX 50 series GPUs.
  - **Clean UI/HUD Separation**: 2D Gothic menus, dialogs, inventory, and fonts are rendered to a dedicated native-resolution overlay (`kBufferTypeUIColorAndAlpha`) while DLSS-FG interpolates the clean HDR world (`kBufferTypeHUDLessColor`) — eliminating UI warping and ghosting.
- **NVIDIA Reflex Low Latency (+ Boost) & PC Latency (`sl.reflex`, `sl.pcl`)**
  - Executes `slReflexSleep()` at frame start prior to ZenGin camera/world simulation.
  - Full PCL marker instrumentation (`SimulationStart/End`, `RenderSubmit`, `Present`) with live average **PC Latency (`ms`)** telemetry.
- **Native Windows HDR Mastering (`scRGB FP16` & `HDR10 PQ Rec.2020`)**
  - Captures GD3D11's **pre-tonemap linear FP16 `HDRBackBuffer`** before SDR clamping, unlocking true 1000+ nit specular highlights for torches, fire spells, runes, water reflections, and Khorinis sunsets.
  - Switch live between **scRGB FP16** (`R16G16B16A16_FLOAT` + `G10 P709`) and **HDR10 PQ** (`R10G10B10A2_UNORM` + `G2084 P2020` + SMPTE ST.2086 metadata), with automatic SDR fallback if Windows HDR is off.
  - 4 switchable HDR tone mappers: **ACES HDR**, **Neutral HDR** (hue-preserving), **Reinhard Peak**, and **Passthrough**, plus live calibration of **Peak Luminance (nits)**, **Paper White (nits)**, and **UI Brightness (nits)**.
- **Steam Workshop & Steam Mod Launcher Compatible**
  - Multi-path Workshop-aware asset probing (`ddraw.dll` Workshop directory + `Gothic II\System\` + `GD3D11\`), Win32 Job Object lifecycle management (clean exit back to Steam Mod Launcher), and zero hardcoded ZenGin memory offsets — compatible with Union, SystemPack, Ninja, L'Hiver, Nostalgic Edition, New Balance, and other Workshop mods.
- **In-Game Click-Through OSD & Persistent INI**
  - Top-right DPI-aware GDI+ overlay showing active DLSS mode & render resolution, FG multiplier, native → final FPS, PC Latency (`ms`), HDR mode, tone mapper, and nits calibration. Every hotkey change persists automatically to `G2NOTR_DLSS_OVERDRIVE.ini`.

---

## Architecture: How 32-Bit Gothic 2 Runs 64-Bit DLSS 4 & DX12 HDR

`Gothic2.exe` and `GD3D11` (`ddraw.dll`) are strictly **32-bit (x86) DirectX 11**, whereas **NVIDIA Streamline SDK, DLSS Super Resolution, and DLSS Frame Generation exist exclusively as 64-bit (x64) DirectX 12 binaries**.

**G2NOTR-DLSS-OVERDRIVE** solves this cleanly with a **Zero-Copy Cross-Bitness GPU Bridge** (inspired by NVIDIA RTX Remix Bridge):

```text
┌──────────────────────────────────────────────────────────┐
│  Gothic2.exe + Patched GD3D11 (32-bit x86, DirectX 11)   │
│  ├── G2DLSSIntegration (6 engine hooks in D3D11Engine)   │
│  └── G2_DLSS_Bridge32.dll                                │
│      ├── Halton(2,3) Subpixel Jitter + Hotkeys (F5–F12)  │
│      ├── CS_MotionVectors.hlsl (Depth + Dynamic ObjVel)  │
│      └── Triple-Buffered WDDM 2.0+ NT Shared Handles     │
│          (FP16 HDR + Depth + MVec + UI + ID3D11Fence)    │
└────────────────────────────┬─────────────────────────────┘
                             │ Zero-Copy WDDM GPU Sharing
                             │ (OpenSharedHandleByName + IPC)
┌────────────────────────────▼─────────────────────────────┐
│  G2_DLSS_Host64.exe (64-bit x64, DirectX 12)             │
│  ├── NVIDIA Streamline 2.7+ (sl.interposer.dll)          │
│  │   ├── sl.reflex + sl.pcl (Frame Pacing & Telemetry)   │
│  │   ├── sl.dlss   (Super Resolution / DLAA in FP16)     │
│  │   └── sl.dlss_g (Frame Gen 2x / MFG 3x–6x)            │
│  ├── CS_HDRMaster.hlsl (Peak-Aware HDR & UI Composite)   │
│  │   ├── u0: HUD-less HDR -> DLSS Frame Generation       │
│  │   └── u1: HDR World + Calibrated UI -> Backbuffer     │
│  ├── DXGI 1.6 Flip-Model SwapChain4                      │
│  │   ├── scRGB FP16 (G10_NONE_P709)                      │
│  │   └── HDR10 PQ   (G2084_NONE_P2020 + ST.2086)         │
│  └── Click-Through GDI+ OSD Overlay                      │
└──────────────────────────────────────────────────────────┘
```

- **Zero CPU texture readbacks**: 32-bit D3D11 copies/computes into WDDM named NT shared textures and signals a shared GPU fence; 64-bit D3D12 waits on the GPU command queue (`ID3D12CommandQueue::Wait`) and processes everything directly in VRAM.
- **Zero orphaned processes**: `G2_DLSS_Host64.exe` is bound to `Gothic2.exe` via a Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) and parent process handle monitor.

---

## Requirements

1. **Gothic II: Night of the Raven** (Steam `workshop` branch with Steam Mod Launcher, or standalone 2.6 fix + Union/SystemPack).
2. **Patched SaiyansKing GD3D11** (`ddraw.dll` compiled with the included `gd3d11_integration/` module).
3. **Windows 10/11 (64-bit)** with:
   - **Hardware-Accelerated GPU Scheduling (HAGS)** enabled (*Settings → System → Display → Graphics → Default graphics settings*) — required for DLSS Frame Generation.
   - **Windows HDR** enabled (`Win + Alt + B`) — required for scRGB FP16 / HDR10 PQ output.
4. **NVIDIA GeForce RTX GPU** with up-to-date Game Ready drivers:
   - **RTX 20 / 30 / 40 / 50**: DLSS Super Resolution, DLAA, NVIDIA Reflex, Native HDR.
   - **RTX 40 / 50**: DLSS Frame Generation (2×).
   - **RTX 50**: DLSS Multi-Frame Generation (3×–6×).
5. **Official NVIDIA Streamline SDK Runtime DLLs (`bin/x64/`)** — not redistributed in this repository due to NVIDIA's license. Download from [NVIDIA-RTX/Streamline Releases](https://github.com/NVIDIA-RTX/Streamline/releases) and place in `streamline\`:
   - `sl.interposer.dll`
   - `sl.common.dll`
   - `sl.dlss.dll` *(and `nvngx_dlss.dll` if not already supplied by driver)*
   - `sl.dlss_g.dll` *(and `nvngx_dlssg.dll` if not already supplied by driver)*
   - `sl.reflex.dll`
   - `sl.pcl.dll`

---

## Installation (Steam Workshop & Mod Launcher)

When playing *Gothic II: Night of the Raven* via **Steam's `workshop` beta + Steam Mod Launcher**:

1. **Avoid Stock GD3D11 Conflict**:
   - In the Steam Workshop Mod Launcher, **uncheck / unsubscribe** from the stock *D3D11 Renderer* Workshop package while using our patched `ddraw.dll` (otherwise Steam Workshop will load stock `ddraw.dll` ahead of or instead of the patched build).
   - Keep all your other Steam Workshop mods enabled as usual (**Union**, **zMiscUtils**, texture packs, gameplay overhauls, etc.).
2. **Deploy Mod Files** into `<Steam>\steamapps\common\Gothic II\System\` *(or inside your own local Workshop mod's `System\` folder — both locations are probed automatically)*:
   ```text
   Gothic II\System\
   ├── Gothic2.exe
   ├── ddraw.dll                      <-- Patched SaiyansKing GD3D11 (Win32)
   ├── G2_DLSS_Bridge32.dll           <-- 32-bit WDDM GPU Bridge
   ├── G2_DLSS_Host64.exe             <-- 64-bit D3D12 Streamline & HDR Host
   ├── G2NOTR_DLSS_OVERDRIVE.ini      <-- Configuration (auto-saved on hotkey changes)
   └── streamline\
       ├── sl.interposer.dll
       ├── sl.common.dll
       ├── sl.dlss.dll
       ├── sl.dlss_g.dll
       ├── sl.reflex.dll
       └── sl.pcl.dll
   ```
3. **Recommended GD3D11 & Display Settings**:
   - Launch Gothic 2 via **Steam Mod Launcher** in **Borderless Windowed** mode (recommended for Seamless Independent Flip HDR + Alt-Tab).
   - Press `Ctrl + F11` in-game and ensure GD3D11 **HDR** is enabled (so GD3D11 allocates its linear `R16G16B16A16_FLOAT` `HDRBackBuffer`).
   - For **G-Sync / VRR + Frame Generation**: keep `VSync=0` in `G2NOTR_DLSS_OVERDRIVE.ini` and enable **G-Sync + V-Sync ON** in NVIDIA App / NVIDIA Control Panel.

---

## In-Game Hotkeys

Every adjustment is applied live, shown on the OSD, and saved automatically to `G2NOTR_DLSS_OVERDRIVE.ini`:

| Key | Action |
| --- | --- |
| `F5` | Cycle DLSS Super Resolution (`Off` → `DLAA` → `Quality` → `Balanced` → `Performance` → `Ultra Perf`) |
| `F6` | Cycle Native HDR Output (`SDR` → `scRGB FP16` → `HDR10 PQ`) |
| `F7` | Cycle HDR Tone Mapper (`ACES HDR` → `Neutral HDR` → `Reinhard Peak` → `Passthrough`) |
| `F8` | Pin / auto-hide OSD |
| `F9` | Toggle DLSS Frame Generation (`Off` / `On`) |
| `F10` | Cycle Frame Generation multiplier (`2×` → `3×` → `4×` … up to GPU max) |
| `F11` | Cycle NVIDIA Reflex (`Off` → `On` → `On + Boost`) *(preserves `Ctrl + F11` for GD3D11 menu)* |
| `F12` | Reload `G2NOTR_DLSS_OVERDRIVE.ini` live without restarting |
| `Ctrl + PgUp / PgDn` | Calibrate HDR Peak Luminance (`± 50 nits`) |
| `Alt + PgUp / PgDn` | Calibrate HDR Paper White & UI Brightness (`± 10 nits`) |

---

## Building from Source

### Option A — Cloud Build via GitHub Actions (No Local Compiler Needed)
Push to `main` or manually run **Actions → Build G2NOTR-DLSS-OVERDRIVE → Run workflow**. The CI pipeline automatically:
1. Fetches official `NVIDIA-RTX/Streamline` headers.
2. Compiles **`G2_DLSS_Bridge32.dll`** (`Win32 / Release`).
3. Compiles **`G2_DLSS_Host64.exe`** (`x64 / Release`, `-DUSE_OFFICIAL_STREAMLINE_SDK=ON`).
4. Uploads **`G2NOTR-DLSS-OVERDRIVE-release.zip`** under Workflow Artifacts.

### Option B — Local Build (Windows, Visual Studio 2022/2026 + CMake 3.24+)
```powershell
.\scripts\fetch_dependencies.ps1
.\scripts\build.ps1 -Configuration Release -UseOfficialStreamlineSdk
```
Compiled binaries and config are staged in `dist\`.

### Patching SaiyansKing GD3D11
```powershell
.\scripts\apply_gd3d11_patch.ps1 -GD3D11RepoPath "C:\Path\To\GD3D11"
```
Follow the 6 integration hooks in [gd3d11_integration/GD3D11_PATCH_GUIDE.md](gd3d11_integration/GD3D11_PATCH_GUIDE.md) and compile `D3D11Engine` (`Win32 / Release`) to produce the patched `ddraw.dll`.

---

## Repository Layout

| Component | Path | Responsibility |
| --- | --- | --- |
| **Public C ABI** | `include/g2_dlss_api.h` | Stable C contract between `GD3D11` and `G2_DLSS_Bridge32.dll` |
| **Shared Protocol & Math** | `src/shared/*` | Cross-bitness IPC structs, NT handle naming, Halton(2,3) jitter, matrices, INI config, logger |
| **32-bit D3D11 Bridge** | `src/bridge32/*` | WDDM shared ring, `CS_MotionVectors.hlsl`, Job Object host launcher, hotkeys, Workshop path probing |
| **64-bit D3D12 Host** | `src/host64/*` | Streamline (`sl.dlss`, `sl.dlss_g`, `sl.reflex`, `sl.pcl`), `CS_HDRMaster.hlsl`, HDR10/scRGB SwapChain4, GDI+ OSD |
| **GD3D11 Integration** | `gd3d11_integration/*` | Drop-in `G2DLSSIntegration` module, optional `VS_VelocityOverlay.hlsl`, and patch guide |
| **HLSL Reference Shaders** | `shaders/*` | Standalone reference copies of `CS_MotionVectors.hlsl` and `CS_HDRMaster.hlsl` |
| **Build Scripts & CI** | `scripts/*`, `.github/workflows/build.yml` | Dual-arch (`Win32` + `x64`) local and GitHub Actions build pipelines |

---

## Diagnostics & Logs

- `G2NOTR_DLSS_Bridge32.log` — 32-bit bridge init, resolved Workshop/System paths, shared ring dimensions, and hotkey events.
- `G2NOTR_DLSS_Host64.log` — 64-bit Streamline init, GPU feature support (`DLSS`, `DLSS-G`, `Reflex`, `PCL`), EDID monitor HDR peak luminance, and SwapChain color space status.

---

## Roadmap

- [x] Zero-copy 32-bit D3D11 ↔ 64-bit D3D12 WDDM NT Shared Handle bridge
- [x] NVIDIA Streamline 2.7+ integration (`sl.dlss`, `sl.dlss_g`, `sl.reflex`, `sl.pcl`)
- [x] Native scRGB FP16 & HDR10 PQ Rec.2020 mastering pipeline with UI separation
- [x] Steam Workshop & Mod Launcher multi-path asset resolution
- [ ] Pre-patched `SaiyansKing/GD3D11` fork workflow & automated `ddraw.dll` CI build
- [ ] Per-object skeletal/VOB motion vector pass (`VS_ExSkeletal` + `VS_Ex` MRT velocity attachment)
- [ ] In-game GD3D11 `Ctrl+F11` ImGui panel tab for mouse-driven DLSS & HDR calibration
- [ ] Direct Steam Workshop companion package release
