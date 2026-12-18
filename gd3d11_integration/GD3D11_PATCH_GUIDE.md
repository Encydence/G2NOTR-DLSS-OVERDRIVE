# Source-Level Integration Guide for SaiyansKing/GD3D11

This guide walks through wiring the `G2DLSSIntegration` module into [`SaiyansKing/GD3D11`](https://github.com/SaiyansKing/GD3D11) (`D3D11Engine/`) at 6 clean hook points.

Because `G2DLSSIntegration` dynamically loads `G2_DLSS_Bridge32.dll` at runtime (probing both the `ddraw.dll` Steam Workshop directory and `Gothic II\System\`), a patched `ddraw.dll` remains **100% backward compatible** when the Overdrive DLLs are not present.

---

## Step 1: Copy Integration Files into GD3D11

Run the helper script from the `G2NOTR-DLSS-OVERDRIVE` root:
```powershell
.\scripts\apply_gd3d11_patch.ps1 -GD3D11RepoPath "C:\Path\To\GD3D11"
```

This copies:
- `include/g2_dlss_api.h` → `<GD3D11>/D3D11Engine/g2_dlss_api.h`
- `gd3d11_integration/D3D11Engine/G2DLSSIntegration.h` → `<GD3D11>/D3D11Engine/G2DLSSIntegration.h`
- `gd3d11_integration/D3D11Engine/G2DLSSIntegration.cpp` → `<GD3D11>/D3D11Engine/G2DLSSIntegration.cpp`
- `gd3d11_integration/D3D11Engine/Shaders/VS_VelocityOverlay.hlsl` → `<GD3D11>/D3D11Engine/Shaders/VS_VelocityOverlay.hlsl`

Add `G2DLSSIntegration.h` and `G2DLSSIntegration.cpp` to `D3D11Engine.vcxproj` (`Win32 / Release`).

---

## Step 2: Wire the 6 Engine Hooks in `D3D11Engine`

### 1. Initialization (`D3D11GraphicsEngineBase.cpp` — end of `Init()`)
```cpp
#include "G2DLSSIntegration.h"

// After D3D11 Device, Context, SwapChain, and Resolution are created:
G2DLSSIntegration::Instance().OnInitialize(
    Device.Get(),
    Context.Get(),
    OutputWindow,
    Resolution.x,
    Resolution.y);
```

### 2. Shutdown & Resize (`D3D11GraphicsEngineBase.cpp`)
```cpp
// In ~D3D11GraphicsEngineBase():
G2DLSSIntegration::Instance().OnShutdown();

// In OnResize(INT2 newSize):
G2DLSSIntegration::Instance().OnResize(newSize.x, newSize.y);
```

### 3. Frame Start + Reflex Sleep + Internal DLSS Resolution (`D3D11GraphicsEngine.cpp`)
```cpp
// At the very start of OnStartUpdate() / DrawFrame() BEFORE ZenGin updates camera/world:
auto& dlss = G2DLSSIntegration::Instance();
dlss.OnBeginFrame();

// Use dlss.GetRenderWidth() x dlss.GetRenderHeight() for 3D GBuffer / HDRBackBuffer / Depth viewport:
const uint32_t sceneW = dlss.IsActive() ? dlss.GetRenderWidth()  : Resolution.x;
const uint32_t sceneH = dlss.IsActive() ? dlss.GetRenderHeight() : Resolution.y;
```

### 4. Subpixel Projection Jitter (`GothicAPI.cpp` or `D3D11GraphicsEngine.cpp`)
```cpp
// Keep unjittered projection for motion vectors & Streamline constants:
XMFLOAT4X4 projUnjittered = Engine::GAPI->GetProjectionMatrix();
XMFLOAT4X4 projFor3D = G2DLSSIntegration::Instance().GetJitteredProjection(projUnjittered);
// Upload projFor3D to 3D geometry vertex shaders (VS_Ex, VS_ExSkeletal, VS_ExWater).
```

### 5. Separate 2D UI / HUD Pass (`D3D11GraphicsEngine.cpp` — around `Draw2D` / `zCView` / ImGui)
```cpp
// BEFORE 2D HUD, inventory, dialogs, and menus:
G2DLSSIntegration::Instance().BeginUIOverlayPass(Context.Get());

// ... existing GD3D11 2D UI rendering ...

// AFTER 2D UI rendering:
G2DLSSIntegration::Instance().EndUIOverlayPass(Context.Get());
```

### 6. Pre-Tonemap FP16 HDR Capture & Streamline Present (`D3D11GraphicsEngine.cpp` — `Present()`)
```cpp
// BEFORE GD3D11's SDR PS_HDR tonemap & legacy SwapChain->Present():
bool presentedByOverdrive = G2DLSSIntegration::Instance().SubmitAndPresent(
    HDRBackBuffer->GetTexture().Get(),      // Pre-tonemap linear FP16 HDR (R16G16B16A16_FLOAT)
    DepthStencilBuffer->GetTexture().Get(), // Hardware Depth (R32_TYPELESS / D32_FLOAT)
    nullptr,                                // Optional per-object velocity texture (R16G16_FLOAT)
    viewMatrixRowMajor,
    projUnjittered,
    cameraPos,
    cameraUp,
    cameraRight,
    cameraForward,
    nearPlane,
    farPlane,
    fovVerticalRad,
    /*depthInverted=*/false,
    /*inputIsLinearHdr=*/true,
    /*resetHistory=*/Engine::GAPI->IsLoadingScreenActive());

if (presentedByOverdrive) {
    // 64-bit D3D12 host executed DLSS SR -> HDR10/scRGB Mastering -> DLSS FG -> Present!
    return XR_SUCCESS;
}

// Graceful fallback when Overdrive host is disabled or absent:
SwapChain->Present(vsync, 0);
```

---

## HDR Best Practices for GD3D11

1. Keep GD3D11's built-in **HDR** enabled (`Ctrl+F11`) so `HDRBackBuffer` stays `DXGI_FORMAT_R16G16B16A16_FLOAT`.
2. Capturing `HDRBackBuffer` **before** `PS_HDR` preserves full linear dynamic range above `1.0` (torches, spells, sunlight, sky) so `CS_HDRMaster.hlsl` maps highlights cleanly up to your display's peak luminance (e.g., 1000+ nits on OLED/Mini-LED).
3. If testing with a post-tonemap SDR buffer, pass `inputIsLinearHdr = false` so `CS_HDRMaster.hlsl` engages smooth Auto-HDR highlight expansion automatically.
