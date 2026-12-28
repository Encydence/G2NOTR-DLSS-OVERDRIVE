<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/banner-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="./assets/banner-light.svg" />
  <img alt="G2NOTR-DLSS-OVERDRIVE — Gothic II: Night of the Raven" src="./assets/banner-dark.svg" width="100%" />
</picture>

<br />

> **Next-generation NVIDIA DLSS 4.5 Super Resolution (Models K / M / L), DLSS Frame Generation & Multi-Frame Generation (2×–6×), NVIDIA Reflex, Native Windows HDR (`HDR10 PQ` & `scRGB`), and a Native In-Game Options Menu for *Gothic II: Night of the Raven* (`SaiyansKing/GD3D11`).**

![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20(x86%20%2B%20x64)-0078D6?style=flat-square&logo=windows)
![Graphics](https://img.shields.io/badge/Graphics-D3D11%20%E2%86%92%20D3D12%20%7C%20WDDM%20Zero--Copy-76B900?style=flat-square&logo=nvidia)
![NVIDIA](https://img.shields.io/badge/NVIDIA-Streamline%202.7%2B%20%7C%20DLSS%204.5%20%7C%20MFG%202x--6x%20%7C%20Reflex-76B900?style=flat-square&logo=nvidia)
![HDR](https://img.shields.io/badge/HDR-HDR10%20PQ%20Rec.2020%20%26%20scRGB%20FP16-FF8C00?style=flat-square)
![UI](https://img.shields.io/badge/Menu-Native%20In--Game%20Options-6E7681?style=flat-square)
![Steam Workshop](https://img.shields.io/badge/Steam%20Workshop-Mod%20Launcher%20Compatible-1B2838?style=flat-square&logo=steam)

---

## Overview

**G2NOTR-DLSS-OVERDRIVE** brings modern RTX neural rendering and true High Dynamic Range mastering to Piranha Bytes' classic RPG ***Gothic II: Night of the Raven*** through a deep, source-level integration with [**SaiyansKing/GD3D11**](https://github.com/SaiyansKing/GD3D11) and a native **64-bit DirectX 12 NVIDIA Streamline Host**.

All settings are integrated directly into Gothic 2's authentic in-game **Options → DLSS Overdrive** menu (accessible from both the Main Menu and `ESC` Pause Menu) with instant live updates and automatic persistence to `G2NOTR_DLSS_OVERDRIVE.ini` — no external overlay clutter.

### Key Features

- **NVIDIA DLSS 4.5 Super Resolution & DLAA (`sl.dlss`)**
  - Upscaling directly in linear FP16 HDR space with Halton(2,3) subpixel camera jitter while keeping Gothic 2's 2D HUD and fonts crisp at native output resolution.
  - Presets: **DLAA**, **Quality**, **Balanced**, **Performance**, and **Ultra Performance**.
  - Selectable **DLSS Transformer Models**:
    - **Model `K`** — recommended for **GeForce RTX 2000 / 3000** series GPUs.
    - **Model `M`** *(default)* & **Model `L`** — 2nd-generation DLSS 4.5 Transformer models optimized for **GeForce RTX 4000 / 5000** series GPUs.
- **NVIDIA DLSS Frame Generation & Multi-Frame Generation (`sl.dlss_g`)**
  - **2× Frame Generation** on GeForce RTX 40 & 50 series GPUs.
  - **Multi-Frame Generation (3×–6×)** on GeForce RTX 50 series GPUs.
  - **Clean UI/HUD Separation**: 2D Gothic menus, dialogs, inventory, and fonts stay separated while DLSS-FG interpolates the clean HDR world (`kBufferTypeHUDLessColor`), eliminating UI ghosting and warping.
- **NVIDIA Reflex Low Latency (+ Boost) & PC Latency (`sl.reflex`, `sl.pcl`)**
  - Executes `slReflexSleep()` at frame start prior to ZenGin camera/world simulation, with full PCL latency marker instrumentation.
  - Automatically enforces **On / On+Boost** while Frame Generation is active, and unlocks **Off / On / On+Boost** when Frame Generation is disabled.
- **Native Windows HDR Mastering (`HDR10 PQ Rec.2020` & `scRGB FP16`)**
  - Captures GD3D11's **pre-tonemap linear FP16 `HDRBackBuffer`** before SDR clamping, unlocking true 1000+ nit specular highlights for torches, fire spells, runes, water reflections, and Khorinis sunsets.
  - Switch live between **HDR10 (PQ)** (`R10G10B10A2_UNORM` + ST.2084 Rec.2020 + SMPTE ST.2086 metadata — recommended for HDR + Frame Generation) and **scRGB** (`R16G16B16A16_FLOAT` linear Rec.709), with automatic SDR fallback when Windows HDR is off.
  - Two calibrated HDR tone mappers: **ACES HDR** (filmic AP1) and **Neutral HDR** (hue-preserving), plus live **0–2000 nits** sliders for **Peak Brightness** (default `1000 nits`) and **Game Brightness** (default `200 nits`).
- **Native In-Game Menu (`Options → DLSS Overdrive`)**
  - Built directly with Gothic 2's ZenGin `zCMenu` / `zCMenuItem` engine — authentic Gothic fonts, frames, sliders, sounds, and keyboard/mouse navigation in both the Main Menu and `ESC` Pause Menu.
- **Steam Workshop & Steam Mod Launcher Compatible**
  - Multi-path Workshop-aware asset probing (`ddraw.dll` directory + `Gothic II\System\` + `GD3D11\`), Win32 Job Object lifecycle management (clean exit back to Steam Mod Launcher), compatible with Union, SystemPack, Ninja, and Steam Workshop mods.

---

## Architecture: How 32-Bit Gothic 2 Runs 64-Bit DLSS 4.5 & DX12 HDR

`Gothic2.exe` and `GD3D11` (`ddraw.dll`) are strictly **32-bit (x86) DirectX 11**, whereas **NVIDIA Streamline SDK, DLSS Super Resolution, and DLSS Frame Generation exist exclusively as 64-bit (x64) DirectX 12 binaries**.

**G2NOTR-DLSS-OVERDRIVE** solves this cleanly with a **Zero-Copy Cross-Bitness GPU Bridge**:

```text
┌──────────────────────────────────────────────────────────┐
│  Gothic2.exe + Patched GD3D11 (32-bit x86, DirectX 11)   │
│  ├── G2DLSSMenu (Native Options -> DLSS Overdrive UI)    │
│  ├── G2DLSSIntegration (GD3D11 hooks + native HUD scale) │
│  └── G2_DLSS_Bridge32.dll                                │
│      ├── Halton(2,3) Subpixel Jitter + 64-bit Reproj     │
│      ├── CS_MotionVectors.hlsl (Reversed-Z Depth -> MV)  │
│      └── Triple-Buffered WDDM 2.0+ NT Shared Handles     │
│          (FP16 HDR + Depth + MVec + UI + ID3D11Fence)    │
└────────────────────────────┬─────────────────────────────┘
                             │ Zero-Copy WDDM GPU Sharing
                             │ (OpenSharedHandleByName + IPC)
┌────────────────────────────▼─────────────────────────────┐
│  G2_DLSS_Host64.exe (64-bit x64, DirectX 12)             │
│  ├── NVIDIA Streamline 2.7+ (sl.interposer.dll)          │
│  │   ├── sl.reflex + sl.pcl (Frame Pacing & Telemetry)   │
│  │   ├── sl.dlss   (DLSS 4.5 Models K / M / L in FP16)   │
│  │   └── sl.dlss_g (Frame Gen 2x / MFG 3x–6x)            │
│  ├── CS_HDRMaster.hlsl (Peak-Aware HDR & UI Composite)   │
│  │   ├── u0: HUD-less HDR -> DLSS Frame Generation       │
│  │   └── u1: HDR World + Calibrated UI -> Backbuffer     │
│  └── DXGI 1.6 Flip-Model SwapChain4                      │
│      ├── HDR10 PQ   (G2084_NONE_P2020 + ST.2086)         │
│      └── scRGB FP16 (G10_NONE_P709)                      │
└──────────────────────────────────────────────────────────┘
```

- **Zero CPU texture readbacks**: 32-bit D3D11 writes directly into WDDM named NT shared textures and signals a shared GPU fence; 64-bit D3D12 waits on the GPU command queue (`ID3D12CommandQueue::Wait`) and processes everything directly in VRAM.
- **Zero orphaned processes**: `G2_DLSS_Host64.exe` is bound to `Gothic2.exe` via a Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) and parent process handle monitor.

---

## In-Game Settings (`Options → DLSS Overdrive`)

Open **Main Menu** or press **`ESC`** in-game → **Options** → **DLSS Overdrive**. Every change takes effect live and saves automatically to `G2NOTR_DLSS_OVERDRIVE.ini`:

<p align="center">
  <img src="./assets/menu-screenshot.jpg" alt="G2NOTR-DLSS-OVERDRIVE Native In-Game Options Menu" width="760" />
</p>

| Setting | Options | Default | Notes |
| --- | --- | --- | --- |
| **DLSS Upscaling** | `Off` / `On` | `On` | Master toggle for DLSS Super Resolution & DLAA |
| **Upscaling Preset** | `DLAA` / `Quality` / `Balanced` / `Performance` / `Ultra Performance` | `Quality` | Scales 3D scene while keeping HUD at native resolution |
| **Upscaling Model** | `K` / `M` / `L` | `M` | `K` for RTX 2000/3000; `M` / `L` for RTX 4000/5000 |
| **DLSS Frame Generation** | `Off` / `On` | `On` | Requires RTX 40/50 GPU & Windows HAGS enabled |
| **Frame Generation Mode** | `2x` / `3x` / `4x` / `5x` / `6x` | `2x` | Automatically clamped to GPU maximum (`2x` RTX 40, up to `6x` RTX 50) |
| **NVIDIA Reflex** | `On` / `On+Boost` *(FG On)* or `Off` / `On` / `On+Boost` *(FG Off)* | `On+Boost` | Low Latency pacing; `Off` unlocks automatically when FG is `Off` |
| **HDR** | `Off` / `On` | `On` | Native Windows HDR output (requires Windows HDR enabled) |
| **Peak Brightness** | Slider `0 – 2000 nits` (25-nit steps) | `1000 nits` | Set to your HDR monitor/TV peak luminance |
| **Game Brightness** | Slider `0 – 2000 nits` (25-nit steps) | `200 nits` | Controls HDR Paper White & Gothic 2 UI brightness |
| **Color Space** | `HDR10 (PQ)` / `scRGB` | `HDR10 (PQ)` | `HDR10 (PQ)` recommended for simultaneous HDR + Frame Generation |
| **Tonemapping** | `ACES HDR` / `Neutral HDR` | `ACES HDR` | Filmic AP1 contrast (`ACES HDR`) or hue-preserving (`Neutral HDR`) |

---

## Requirements

1. **Gothic II: Night of the Raven** (v2.6 fix — Steam `workshop` branch with Steam Mod Launcher, or standalone + Union/SystemPack).
2. **Windows 10/11 (64-bit)** with:
   - **Hardware-Accelerated GPU Scheduling (HAGS)** enabled (*Settings → System → Display → Graphics → Default graphics settings*) — required for DLSS Frame Generation.
   - **Windows HDR** enabled (`Win + Alt + B`) — required for HDR10 PQ / scRGB output.
3. **NVIDIA GeForce RTX GPU** with up-to-date Game Ready drivers:
   - **RTX 20 / 30**: DLSS Super Resolution (Model `K`), DLAA, NVIDIA Reflex, Native HDR.
   - **RTX 40**: DLSS 4.5 Super Resolution (Models `K` / `M` / `L`), DLSS Frame Generation (2×), NVIDIA Reflex, Native HDR.
   - **RTX 50**: DLSS 4.5 Super Resolution (Models `K` / `M` / `L`), DLSS Multi-Frame Generation (2×–6×), NVIDIA Reflex, Native HDR.
4. **Official NVIDIA Streamline SDK Runtime DLLs (`bin/x64/`)** — not redistributed in this repository due to NVIDIA's license. Download from [NVIDIA-RTX/Streamline Releases](https://github.com/NVIDIA-RTX/Streamline/releases) and place in `streamline\`:
   - `sl.interposer.dll`
   - `sl.common.dll`
   - `sl.dlss.dll` *(+ `nvngx_dlss.dll`)*
   - `sl.dlss_g.dll` *(+ `nvngx_dlssg.dll`)*
   - `sl.reflex.dll`
   - `sl.pcl.dll`

---

## Installation (Steam Workshop & Mod Launcher)

1. **Disable Stock GD3D11 in Mod Launcher**:
   - In the Steam Workshop Mod Launcher, **uncheck** the stock *D3D11 Renderer* mod so it does not override our patched `ddraw.dll`.
   - Keep all your other Steam Workshop mods (**Union**, **zMiscUtils**, texture packs, overhauls) enabled as usual.
2. **Extract the Release Archive** into `<Steam>\steamapps\common\Gothic II\System\`:
   ```text
   Gothic II\System\
   ├── Gothic2.exe
   ├── GD3D11\                        <-- GD3D11 shaders & data folder (bundled)
   ├── ddraw.dll                      <-- Patched SaiyansKing GD3D11 (Win32)
   ├── G2_DLSS_Bridge32.dll           <-- 32-bit WDDM GPU Bridge
   ├── G2_DLSS_Host64.exe             <-- 64-bit D3D12 Streamline & HDR Host
   ├── G2NOTR_DLSS_OVERDRIVE.ini      <-- Configuration (auto-saved from in-game menu)
   ├── download_streamline.bat        <-- 1-click official NVIDIA Streamline downloader
   └── streamline\
       ├── sl.interposer.dll
       ├── sl.common.dll
       ├── sl.dlss.dll
       ├── sl.dlss_g.dll
       ├── sl.reflex.dll
       └── sl.pcl.dll
   ```
3. **Install Official NVIDIA Streamline Runtime DLLs**:
   - **Automatic (1-click, recommended):** double-click **`download_streamline.bat`** inside `Gothic II\System\` — it automatically fetches the latest official release from [NVIDIA-RTX/Streamline Releases](https://github.com/NVIDIA-RTX/Streamline/releases) and extracts all required DLLs directly into `Gothic II\System\streamline\`.
   - **Manual:** download the latest `streamline-sdk-v*.zip` from [NVIDIA-RTX/Streamline Releases](https://github.com/NVIDIA-RTX/Streamline/releases) and copy the `bin/x64/` DLLs listed above into `Gothic II\System\streamline\`.
4. **Recommended Settings**:
   - Launch Gothic 2 via **Steam Mod Launcher** in **Borderless Windowed** mode.
   - For **G-Sync / VRR + Frame Generation**: keep `VSync=0` in `G2NOTR_DLSS_OVERDRIVE.ini` and enable **G-Sync + V-Sync ON** in NVIDIA App / NVIDIA Control Panel.

---

## Building from Source

### Option A — Automated Cloud Build via GitHub Actions (Recommended)
Push to `main` or manually run **Actions → Build G2NOTR-DLSS-OVERDRIVE → Run workflow**. The CI pipeline automatically:
1. Fetches official `NVIDIA-RTX/Streamline` headers and compiles **`G2_DLSS_Bridge32.dll`** (`Win32 / Release`) + **`G2_DLSS_Host64.exe`** (`x64 / Release`).
2. Clones **`SaiyansKing/GD3D11`**, applies `scripts/patch_gd3d11_source.py` (installing `G2DLSSIntegration` and `G2DLSSMenu`), and compiles the patched **`ddraw.dll`** (`Win32 / Release`).
3. Packages everything into **`G2NOTR-DLSS-OVERDRIVE-complete.zip`** under Workflow Artifacts.

### Option B — Local Build (Windows, Visual Studio 2022/2026 + CMake 3.24+)
```powershell
.\scripts\fetch_dependencies.ps1
.\scripts\build.ps1 -Configuration Release -UseOfficialStreamlineSdk
```

---

## Repository Layout

| Component | Path | Responsibility |
| --- | --- | --- |
| **Public C ABI** | `include/g2_dlss_api.h` | Stable C contract between `GD3D11` and `G2_DLSS_Bridge32.dll` |
| **Shared Protocol & Math** | `src/shared/*` | Cross-bitness IPC structs, NT handle naming, Halton(2,3) jitter, 64-bit reprojection, INI config, logger |
| **32-bit D3D11 Bridge** | `src/bridge32/*` | WDDM shared ring, `CS_MotionVectors.hlsl`, Job Object host launcher, Workshop path probing |
| **64-bit D3D12 Host** | `src/host64/*` | Streamline (`sl.dlss`, `sl.dlss_g`, `sl.reflex`, `sl.pcl`), `CS_HDRMaster.hlsl`, HDR10/scRGB SwapChain4, GPU profiler |
| **GD3D11 Integration** | `gd3d11_integration/*` | `G2DLSSIntegration`, native `G2DLSSMenu` (`Options -> DLSS Overdrive`), optional `VS_VelocityOverlay.hlsl` |
| **Build Scripts & CI** | `scripts/*`, `.github/workflows/build.yml` | Automated `Win32` + `x64` + patched `SaiyansKing/GD3D11` CI build pipeline |

---

## Diagnostics & Logs

- `G2NOTR_DLSS_Bridge32.log` — 32-bit bridge init, camera matrix/Reversed-Z detection, shared ring dimensions, and live menu setting updates.
- `G2NOTR_DLSS_Host64.log` — 64-bit Streamline init, GPU capabilities (`DLSS`, `DLSS-G`, `Reflex`, `PCL`), EDID monitor HDR peak luminance, SwapChain status, and per-stage `[Perf]` GPU/CPU timings (`DLSS_GPU`, `HDR_GPU`, `HostGPU`, `HostCPU`).
