#!/usr/bin/env python3
"""
Automated Source Patcher for SaiyansKing/GD3D11 -> G2NOTR-DLSS-OVERDRIVE.

Copies G2DLSSIntegration files into D3D11Engine/, registers them in
D3D11Engine.vcxproj (with PrecompiledHeader=NotUsing), and wires the
engine lifecycle, Reflex BeginFrame, Halton projection jitter, and
pre-tonemap FP16 HDR Present hooks directly into SaiyansKing/GD3D11.
"""

from __future__ import annotations

import argparse
import re
import shutil
import sys
from pathlib import Path


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def write_text(path: Path, content: str) -> None:
    path.write_text(content, encoding="utf-8", newline="\r\n")


def copy_integration_files(overdrive_root: Path, gd3d11_root: Path) -> None:
    engine_dir = gd3d11_root / "D3D11Engine"
    shaders_dir = engine_dir / "Shaders"

    copies = [
        (overdrive_root / "include" / "g2_dlss_api.h", engine_dir / "g2_dlss_api.h"),
        (overdrive_root / "gd3d11_integration" / "D3D11Engine" / "G2DLSSIntegration.h", engine_dir / "G2DLSSIntegration.h"),
        (overdrive_root / "gd3d11_integration" / "D3D11Engine" / "G2DLSSIntegration.cpp", engine_dir / "G2DLSSIntegration.cpp"),
        (overdrive_root / "gd3d11_integration" / "D3D11Engine" / "G2DLSSMenu.h", engine_dir / "G2DLSSMenu.h"),
        (overdrive_root / "gd3d11_integration" / "D3D11Engine" / "G2DLSSMenu.cpp", engine_dir / "G2DLSSMenu.cpp"),
    ]
    if shaders_dir.exists():
        copies.append((
            overdrive_root / "gd3d11_integration" / "D3D11Engine" / "Shaders" / "VS_VelocityOverlay.hlsl",
            shaders_dir / "VS_VelocityOverlay.hlsl",
        ))

    for src, dst in copies:
        if not src.exists():
            raise FileNotFoundError(f"Missing integration source file: {src}")
        shutil.copy2(src, dst)
        print(f"  Copied {src.name} -> {dst.relative_to(gd3d11_root)}")


def patch_vcxproj(gd3d11_root: Path) -> None:
    vcxproj = gd3d11_root / "D3D11Engine" / "D3D11Engine.vcxproj"
    if not vcxproj.exists():
        raise FileNotFoundError(f"Could not find {vcxproj}")

    text = read_text(vcxproj)
    if "G2DLSSIntegration.cpp" in text:
        print("  D3D11Engine.vcxproj already references G2DLSSIntegration.cpp")
        return

    compile_entry = (
        '    <ClCompile Include="G2DLSSIntegration.cpp">\r\n'
        '      <PrecompiledHeader>NotUsing</PrecompiledHeader>\r\n'
        '    </ClCompile>\r\n'
        '    <ClCompile Include="G2DLSSMenu.cpp">\r\n'
        '      <PrecompiledHeader>NotUsing</PrecompiledHeader>\r\n'
        '    </ClCompile>\r\n'
    )
    include_entry = (
        '    <ClInclude Include="G2DLSSIntegration.h" />\r\n'
        '    <ClInclude Include="G2DLSSMenu.h" />\r\n'
        '    <ClInclude Include="g2_dlss_api.h" />\r\n'
    )

    m_compile = re.search(r'(\s*<ClCompile Include="D3D11GraphicsEngine\.cpp"[^>]*/>)', text)
    if not m_compile:
        m_compile = re.search(r'(\s*<ClCompile Include="[^"]+\.cpp"[^>]*/>)', text)
    if not m_compile:
        raise RuntimeError("Could not find <ClCompile> anchor in D3D11Engine.vcxproj")

    text = text[: m_compile.end()] + "\r\n" + compile_entry + text[m_compile.end() :]

    m_include = re.search(r'(\s*<ClInclude Include="D3D11GraphicsEngine\.h"[^>]*/>)', text)
    if not m_include:
        m_include = re.search(r'(\s*<ClInclude Include="[^"]+\.h"[^>]*/>)', text)
    if not m_include:
        raise RuntimeError("Could not find <ClInclude> anchor in D3D11Engine.vcxproj")

    text = text[: m_include.end()] + "\r\n" + include_entry + text[m_include.end() :]
    write_text(vcxproj, text)
    print("  Patched D3D11Engine.vcxproj successfully.")


def ensure_include(text: str, header_line: str) -> str:
    if header_line in text:
        return text
    m = re.search(r'(#include\s+"pch\.h"[^\n]*\n)', text)
    if m:
        return text[: m.end()] + header_line + "\n" + text[m.end() :]
    return header_line + "\n" + text


def extract_function_span(text: str, signature_regex: str) -> tuple[int, int] | None:
    """Returns (open_brace_index, close_brace_index) for the first matching C++ function."""
    m = re.search(signature_regex, text, re.MULTILINE)
    if not m:
        return None
    brace_start = text.find("{", m.end() - 1)
    if brace_start == -1:
        return None

    depth = 0
    in_str = False
    in_line_comment = False
    in_block_comment = False
    i = brace_start
    n = len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_line_comment:
            if c == "\n":
                in_line_comment = False
        elif in_block_comment:
            if c == "*" and nxt == "/":
                in_block_comment = False
                i += 1
        elif in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        else:
            if c == "/" and nxt == "/":
                in_line_comment = True
                i += 1
            elif c == "/" and nxt == "*":
                in_block_comment = True
                i += 1
            elif c == '"':
                in_str = True
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    return (brace_start, i)
        i += 1
    return None


def patch_graphics_engine_base(gd3d11_root: Path) -> list[str]:
    errors: list[str] = []
    base_cpp = gd3d11_root / "D3D11Engine" / "D3D11GraphicsEngineBase.cpp"
    if not base_cpp.exists():
        return [f"Missing {base_cpp}"]

    text = read_text(base_cpp)
    if "G2DLSSIntegration::Instance()" in text:
        print("  D3D11GraphicsEngineBase.cpp already patched.")
        return errors

    text = ensure_include(text, '#include "G2DLSSIntegration.h"')

    # Hook 1a: Destructor -> OnShutdown()
    dtor_span = extract_function_span(text, r"D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase\s*\([^)]*\)")
    if dtor_span:
        open_b, _ = dtor_span
        inject = "\n    G2DLSSIntegration::Instance().OnShutdown();\n"
        text = text[: open_b + 1] + inject + text[open_b + 1 :]
        print("  [Hook 1a/5] Patched D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase -> OnShutdown()")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase")

    # Hook 1b: Apply Halton(2,3) subpixel jitter to 3D projection matrix uploads
    # Engine::GAPI->GetProjectionMatrix() itself remains unjittered for motion vectors & Streamline!
    proj_pattern = r"const\s+XMFLOAT4X4&\s+proj\s*=\s*Engine::GAPI->GetProjectionMatrix\s*\(\s*\)\s*;"
    proj_replacement = (
        "const XMFLOAT4X4 proj = G2DLSSIntegration::Instance().GetJitteredProjection( "
        "Engine::GAPI->GetProjectionMatrix() );"
    )
    text, jitter_count = re.subn(proj_pattern, proj_replacement, text)
    if jitter_count > 0:
        print(f"  [Hook 1b/5] Patched {jitter_count} 3D projection uploads -> Halton(2,3) DLSS Jitter")
    else:
        print("  [Hook 1b/5] Note: No 'const XMFLOAT4X4& proj = Engine::GAPI->GetProjectionMatrix();' anchors found.")

    write_text(base_cpp, text)
    return errors


def patch_graphics_engine(gd3d11_root: Path) -> list[str]:
    errors: list[str] = []
    eng_cpp = gd3d11_root / "D3D11Engine" / "D3D11GraphicsEngine.cpp"
    if not eng_cpp.exists():
        return [f"Missing {eng_cpp}"]

    text = read_text(eng_cpp)
    if "G2DLSSIntegration::Instance()" in text:
        print("  D3D11GraphicsEngine.cpp already patched.")
        return errors

    text = ensure_include(text, '#include <type_traits>')
    text = ensure_include(text, '#include <cmath>')
    text = ensure_include(
        text,
        '#include "G2DLSSIntegration.h"\n'
        'static bool g2OverdriveWorldRenderedThisFrame = false;\n'
        'static int g2OverdriveDisplayW = 0;\n'
        'static int g2OverdriveDisplayH = 0;\n'
        'static uint32_t g2OverdriveLastAppliedRenderW = 0;\n'
        'static uint32_t g2OverdriveLastAppliedRenderH = 0;\n'
        'static bool g2OverdriveApplyingDlssScale = false;\n'
        'static bool g2OverdriveInOnResize = false;\n'
        'struct G2OverdriveScopeFlag {\n'
        '    bool& flag;\n'
        '    explicit G2OverdriveScopeFlag( bool& f ) : flag( f ) { flag = true; }\n'
        '    ~G2OverdriveScopeFlag() { flag = false; }\n'
        '};',
    )

    # Hook 2: D3D11GraphicsEngine::OnResize -> Capture true display output size, initialize Bridge,
    # and scale GD3D11 internal 3D Resolution (DepthStencilBuffer + HDRBackBuffer) for true DLSS SR!
    m_resize_sig = re.search(r"D3D11GraphicsEngine::OnResize\s*\(\s*(?:const\s+)?INT2\s*&?\s*(\w+)\s*\)", text)
    resize_span = extract_function_span(text, r"D3D11GraphicsEngine::OnResize\s*\([^)]*\)")
    if resize_span:
        open_b, close_b = resize_span
        body = text[open_b + 1 : close_b]
        param_name = m_resize_sig.group(1) if m_resize_sig else None

        capture_snippet = (
            "\n    if ( g2OverdriveInOnResize ) {\n"
            "        return XR_SUCCESS;\n"
            "    }\n"
            "    G2OverdriveScopeFlag g2ResizeGuard( g2OverdriveInOnResize );\n"
        )
        if param_name:
            capture_snippet += (
                f"    if ( !g2OverdriveApplyingDlssScale && {param_name}.x >= 64 && {param_name}.y >= 64 ) {{\n"
                f"        g2OverdriveDisplayW = {param_name}.x;\n"
                f"        g2OverdriveDisplayH = {param_name}.y;\n"
                f"    }}\n"
            )

        scale_snippet = (
            "\n    // --- G2NOTR-DLSS-OVERDRIVE: Keep bbres at True Display Size (4K) & Scale Resolution for DLSS SR ---\n"
            "    // zCView::SetWindowMode stays at bbres (native 4K) so Gothic2 never triggers a re-entrant Vid_SetMode\n"
            "    // or rejects non-standard DLSS resolutions (e.g. 2227x1253), while zCView::SetVirtualMode + GBuffer +\n"
            "    // Depth + HBAO+ + HDR + SMAA all render natively at the exact DLSS internal resolution without cropping!\n"
            "    {\n"
            "        uint32_t g2OutW = static_cast<uint32_t>(g2OverdriveDisplayW >= 64 ? g2OverdriveDisplayW : bbres.x);\n"
            "        uint32_t g2OutH = static_cast<uint32_t>(g2OverdriveDisplayH >= 64 ? g2OverdriveDisplayH : bbres.y);\n"
            "        if ( SwapChain ) {\n"
            "            DXGI_SWAP_CHAIN_DESC g2ScDesc{};\n"
            "            if ( SUCCEEDED( SwapChain->GetDesc( &g2ScDesc ) ) && g2ScDesc.BufferDesc.Width >= 64 && g2ScDesc.BufferDesc.Height >= 64 ) {\n"
            "                g2OutW = g2ScDesc.BufferDesc.Width;\n"
            "                g2OutH = g2ScDesc.BufferDesc.Height;\n"
            "                g2OverdriveDisplayW = static_cast<int>(g2OutW);\n"
            "                g2OverdriveDisplayH = static_cast<int>(g2OutH);\n"
            "            }\n"
            "        }\n"
            "        if ( g2OutW >= 64 && g2OutH >= 64 ) {\n"
            "            bbres.x = static_cast<int>(g2OutW);\n"
            "            bbres.y = static_cast<int>(g2OutH);\n"
            "        }\n"
            "        if ( GetDevice().Get() && GetContext().Get() && OutputWindow && g2OutW >= 64 && g2OutH >= 64 ) {\n"
            "            auto& g2dlss = G2DLSSIntegration::Instance();\n"
            "            if ( !g2dlss.IsActive() ) {\n"
            "                g2dlss.OnInitialize( GetDevice().Get(), GetContext().Get(), OutputWindow, g2OutW, g2OutH );\n"
            "            } else if ( g2dlss.GetOutputWidth() != g2OutW || g2dlss.GetOutputHeight() != g2OutH ) {\n"
            "                g2dlss.OnResize( g2OutW, g2OutH );\n"
            "            }\n"
            "            if ( g2dlss.IsActive() && g2dlss.GetRenderWidth() >= 64 && g2dlss.GetRenderHeight() >= 64 ) {\n"
            "                Resolution.x = static_cast<int>(g2dlss.GetRenderWidth());\n"
            "                Resolution.y = static_cast<int>(g2dlss.GetRenderHeight());\n"
            "                g2OverdriveLastAppliedRenderW = g2dlss.GetRenderWidth();\n"
            "                g2OverdriveLastAppliedRenderH = g2dlss.GetRenderHeight();\n"
            "            }\n"
            "        }\n"
            "    }\n"
        )

        # CRITICAL: Keep zCView::SetWindowMode AND zCView::SetVirtualMode at native bbres (3840x2160)!
        #   - SetWindowMode(bbres): prevents ZenGin Vid_SetMode re-entry crashes & Balanced (2227x1253) rejection.
        #   - SetVirtualMode(bbres/UIScale): keeps Gothic 2 HUD/fonts/inventory at identical native 4K proportions
        #     across ALL DLSS presets (Quality/Balanced/Performance/Ultra Perf no longer blow up the UI!).
        #     BindViewportInformation + SetViewport map 4K virtual UI coordinates cleanly into Resolution.
        body_winmode_fixed, winmode_count = re.subn(
            r"zCView::SetWindowMode\s*\(\s*Resolution\.x\s*,\s*Resolution\.y\s*,",
            "zCView::SetWindowMode(\n        bbres.x,\n        bbres.y,",
            body,
            count=1,
        )
        if winmode_count > 0:
            body = body_winmode_fixed
            print("  [Hook 2a/8] Patched zCView::SetWindowMode -> native bbres (prevents startup Vid_SetMode crash)")
        else:
            errors.append("Anchor not found: zCView::SetWindowMode(Resolution.x, Resolution.y, ...)")

        body_virt_fixed, virt_count = re.subn(
            r"zCView::SetVirtualMode\s*\(\s*static_cast<int>\s*\(\s*Resolution\.x\s*/([^,\n]+)\)\s*,\s*static_cast<int>\s*\(\s*Resolution\.y\s*/([^,\n]+)\)\s*,",
            r"zCView::SetVirtualMode(\n        static_cast<int>(bbres.x /\1),\n        static_cast<int>(bbres.y /\2),",
            body,
            count=1,
        )
        if virt_count > 0:
            body = body_virt_fixed
            print("  [Hook 2b/8] Patched OnResize zCView::SetVirtualMode -> native bbres (constant HUD size across DLSS presets)")
        else:
            errors.append("Anchor not found: OnResize zCView::SetVirtualMode(Resolution.x / ..., Resolution.y / ...)")

        # Inject right AFTER `INT2 bbres = GetBackbufferResolution();` and BEFORE `zCView::SetWindowMode(`!
        bbres_anchor = re.search(r"([ \t]*INT2\s+bbres\s*=\s*GetBackbufferResolution\s*\(\s*\)\s*;)", body)
        if bbres_anchor:
            new_body = capture_snippet + body[: bbres_anchor.end()] + scale_snippet + body[bbres_anchor.end() :]
            text = text[: open_b + 1] + new_body + text[close_b:]
            print("  [Hook 2c/8] Patched D3D11GraphicsEngine::OnResize -> True DLSS Internal Resolution Scaling")
        else:
            dsb_anchor = re.search(r"([ \t]*//[ \t]*Recreate DepthStencilBuffer)", body)
            if dsb_anchor:
                new_body = capture_snippet + body[: dsb_anchor.start()] + scale_snippet + body[dsb_anchor.start() :]
                text = text[: open_b + 1] + new_body + text[close_b:]
                print("  [Hook 2c/8] Patched D3D11GraphicsEngine::OnResize (DepthStencilBuffer fallback)")
            else:
                errors.append("Anchor not found inside D3D11GraphicsEngine::OnResize")
    else:
        print("  [Hook 2/8] Note: D3D11GraphicsEngine::OnResize not found; lazy init in Present() will handle initialization.")

    # Hook 2d: D3D11GraphicsEngine::OnBeginFrame -> Re-entrancy guard + keep SetVirtualMode at native display res + HDR viewport
    begin_span = extract_function_span(text, r"D3D11GraphicsEngine::OnBeginFrame\s*\([^)]*\)")
    if begin_span:
        open_b, close_b = begin_span
        b_body = text[open_b + 1 : close_b]
        # Keep OnBeginFrame's SetVirtualMode at native display size too so HUD never blows up on Frame 1
        b_body, _ = re.subn(
            r"zCView::SetVirtualMode\s*\(\s*static_cast<int>\s*\(\s*Resolution\.x\s*/([^,\n]+)\)\s*,\s*static_cast<int>\s*\(\s*Resolution\.y\s*/([^,\n]+)\)\s*,",
            r"zCView::SetVirtualMode(\n            static_cast<int>((g2OverdriveDisplayW >= 64 ? g2OverdriveDisplayW : Resolution.x) /\1),\n            static_cast<int>((g2OverdriveDisplayH >= 64 ? g2OverdriveDisplayH : Resolution.y) /\2),",
            b_body,
            count=1,
        )
        guard_snippet = (
            "\n    // --- G2NOTR-DLSS-OVERDRIVE: Guard against re-entrant BeginScene() during OnResize/Vid_SetMode ---\n"
            "    if ( g2OverdriveInOnResize || !SwapChain.Get() || !WorldShadowmap1 || !HDRBackBuffer || !DepthStencilBuffer ) {\n"
            "        return XR_SUCCESS;\n"
            "    }\n"
        )
        # Ensure HDRBackBuffer viewport matches scaled Resolution on Main Menu / Loading Screen frames
        hdr_rtv_match = re.search(
            r"([ \t]*GetContext\s*\(\s*\)\s*->\s*OMSetRenderTargets\s*\(\s*1\s*,\s*HDRBackBuffer->GetRenderTargetView\s*\(\s*\)\.GetAddressOf\s*\(\s*\)\s*,\s*nullptr\s*\)\s*;)",
            b_body,
        )
        if hdr_rtv_match:
            vp_snippet = (
                "\n    {\n"
                "        D3D11_VIEWPORT g2HdrVp{};\n"
                "        g2HdrVp.TopLeftX = 0.0f;\n"
                "        g2HdrVp.TopLeftY = 0.0f;\n"
                "        g2HdrVp.Width = static_cast<float>(Resolution.x);\n"
                "        g2HdrVp.Height = static_cast<float>(Resolution.y);\n"
                "        g2HdrVp.MinDepth = 0.0f;\n"
                "        g2HdrVp.MaxDepth = 1.0f;\n"
                "        GetContext()->RSSetViewports( 1, &g2HdrVp );\n"
                "    }\n"
            )
            b_body = guard_snippet + b_body[: hdr_rtv_match.end()] + vp_snippet + b_body[hdr_rtv_match.end() :]
        else:
            b_body = guard_snippet + b_body
        text = text[: open_b + 1] + b_body + text[close_b:]
        print("  [Hook 2d/8] Patched D3D11GraphicsEngine::OnBeginFrame -> guard + native SetVirtualMode + HDRBackBuffer viewport")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::OnBeginFrame")

    # Hook 2e: D3D11GraphicsEngine::SetViewport -> Scale all D3D7 viewports (native display space -> DLSS Resolution)
    # (Shadowmaps call Context->RSSetViewports directly and NEVER enter SetViewport, so shadows stay untouched!)
    setvp_span = extract_function_span(text, r"D3D11GraphicsEngine::SetViewport\s*\([^)]*\)")
    if setvp_span:
        open_b, close_b = setvp_span
        vp_body = text[open_b + 1 : close_b]
        rsset_match = re.search(r"([ \t]*GetContext\s*\(\s*\)\s*->\s*RSSetViewports\s*\(\s*1\s*,\s*&viewport\s*\)\s*;)", vp_body)
        if rsset_match:
            vp_scale_snippet = (
                "\n    // --- G2NOTR-DLSS-OVERDRIVE: Scale native-display D3D7 viewports into DLSS render Resolution ---\n"
                "    // Since SetVirtualMode stays at native display resolution (4K), all D3D7 viewports (including\n"
                "    // inventory 3D preview sub-viewports) arrive in native display space and scale cleanly here.\n"
                "    if ( g2OverdriveDisplayW >= 64 && g2OverdriveDisplayH >= 64 &&\n"
                "         Resolution.x >= 64 && Resolution.y >= 64 &&\n"
                "         (Resolution.x != g2OverdriveDisplayW || Resolution.y != g2OverdriveDisplayH) ) {\n"
                "        const float g2Sx = static_cast<float>(Resolution.x) / static_cast<float>(g2OverdriveDisplayW);\n"
                "        const float g2Sy = static_cast<float>(Resolution.y) / static_cast<float>(g2OverdriveDisplayH);\n"
                "        viewport.TopLeftX *= g2Sx;\n"
                "        viewport.TopLeftY *= g2Sy;\n"
                "        viewport.Width    *= g2Sx;\n"
                "        viewport.Height   *= g2Sy;\n"
                "    }\n"
            )
            vp_body = vp_body[: rsset_match.start()] + vp_scale_snippet + vp_body[rsset_match.start() :]
            text = text[: open_b + 1] + vp_body + text[close_b:]
            print("  [Hook 2e/8] Patched D3D11GraphicsEngine::SetViewport -> D3D7 display->DLSS viewport scaling")
        else:
            errors.append("Anchor not found inside D3D11GraphicsEngine::SetViewport")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::SetViewport")

    # Hook 2f: D3D11GraphicsEngine::BindViewportInformation -> Map 4K virtual UI vertices onto DLSS Resolution viewport!
    # Ensures health bar, dialogue text, inventory, and menus keep exact native 4K proportions in EVERY DLSS preset.
    bindvp_span = extract_function_span(text, r"D3D11GraphicsEngine::BindViewportInformation\s*\([^)]*\)")
    if bindvp_span:
        open_b, close_b = bindvp_span
        bvp_body = text[open_b + 1 : close_b]
        bvp_pattern = (
            r"Temp2Float2\[0\]\.x\s*=\s*vp\.TopLeftX\s*/\s*scale\s*;\s*"
            r"Temp2Float2\[0\]\.y\s*=\s*vp\.TopLeftY\s*/\s*scale\s*;\s*"
            r"Temp2Float2\[1\]\.x\s*=\s*vp\.Width\s*/\s*scale\s*;\s*"
            r"Temp2Float2\[1\]\.y\s*=\s*vp\.Height\s*/\s*scale\s*;"
        )
        bvp_replacement = (
            "float g2UiScaleX = scale;\n"
            "    float g2UiScaleY = scale;\n"
            "    if ( g2OverdriveDisplayW >= 64 && g2OverdriveDisplayH >= 64 &&\n"
            "         Resolution.x >= 64 && Resolution.y >= 64 &&\n"
            "         (Resolution.x != g2OverdriveDisplayW || Resolution.y != g2OverdriveDisplayH) ) {\n"
            "        g2UiScaleX *= static_cast<float>(Resolution.x) / static_cast<float>(g2OverdriveDisplayW);\n"
            "        g2UiScaleY *= static_cast<float>(Resolution.y) / static_cast<float>(g2OverdriveDisplayH);\n"
            "    }\n"
            "    Temp2Float2[0].x = vp.TopLeftX / g2UiScaleX;\n"
            "    Temp2Float2[0].y = vp.TopLeftY / g2UiScaleY;\n"
            "    Temp2Float2[1].x = vp.Width / g2UiScaleX;\n"
            "    Temp2Float2[1].y = vp.Height / g2UiScaleY;"
        )
        bvp_body_new, bvp_cnt = re.subn(bvp_pattern, bvp_replacement, bvp_body, count=1)
        if bvp_cnt > 0:
            text = text[: open_b + 1] + bvp_body_new + text[close_b:]
            print("  [Hook 2f/8] Patched D3D11GraphicsEngine::BindViewportInformation -> constant native-4K HUD scaling!")
        else:
            errors.append("Anchor not found inside D3D11GraphicsEngine::BindViewportInformation")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::BindViewportInformation")

    # Hook 3: D3D11GraphicsEngine::OnStartWorldRendering -> OnBeginFrame + preserve real 3D Depth before UI clear!
    start_span = extract_function_span(text, r"D3D11GraphicsEngine::OnStartWorldRendering\s*\([^)]*\)")
    if start_span:
        open_b, close_b = start_span
        start_body = text[open_b + 1 : close_b]
        inject_top = (
            "\n    g2OverdriveWorldRenderedThisFrame = true;\n"
            "    G2DLSSIntegration::Instance().OnBeginFrame();\n"
        )
        # CRITICAL: Right before GD3D11 clears DepthStencilBuffer to 0.0 for UI rendering (line ~2673),
        # snapshot the pristine 3D scene depth into DepthStencilBufferCopy so DLSS/DLAA/FG get REAL 3D depth
        # instead of an all-zero cleared buffer!
        clear_depth_match = re.search(
            r"([ \t]*GetContext\s*\(\s*\)\s*->\s*ClearDepthStencilView\s*\(\s*DepthStencilBuffer->GetDepthStencilView\s*\(\s*\)\.Get\s*\(\s*\)\s*,)",
            start_body,
        )
        if clear_depth_match:
            snap_snippet = (
                "\n    // --- G2NOTR-DLSS-OVERDRIVE: Snapshot pristine 3D scene depth BEFORE UI depth clear! ---\n"
                "    CopyDepthStencil();\n"
            )
            start_body = (
                inject_top
                + start_body[: clear_depth_match.start()]
                + snap_snippet
                + start_body[clear_depth_match.start() :]
            )
            print("  [Hook 3/5] Patched OnStartWorldRendering -> OnBeginFrame() + Pre-UI CopyDepthStencil() snapshot!")
        else:
            start_body = inject_top + start_body
            print("  [Hook 3/5] Patched OnStartWorldRendering -> OnBeginFrame() (ClearDepthStencilView anchor not found)")
        text = text[: open_b + 1] + start_body + text[close_b:]
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::OnStartWorldRendering")

    # Hook 4: D3D11GraphicsEngine::Present -> Top-level hook right BEFORE SwapChain->Present!
    # We replace SwapChain->Present(...) with (g2OverdrivePresented ? S_OK : SwapChain->Present(...))
    # so ALL post-Present cleanup and HDRBackBuffer clearing inside GD3D11 still executes every frame!
    m_present_sig = re.search(r"XRESULT\s+D3D11GraphicsEngine::Present\s*\([^)]*\)", text)
    if m_present_sig and "G2OverdriveSafeReadCamera" not in text:
        helper_fn = (
            "static bool G2OverdriveSafeReadCamera(\n"
            "    DirectX::XMFLOAT4X4& outView,\n"
            "    DirectX::XMFLOAT4X4& outProj,\n"
            "    DirectX::XMFLOAT3& outPos ) {\n"
            "    __try {\n"
            "        if ( !Engine::GAPI ) { return false; }\n"
            "        DirectX::XMStoreFloat4x4( &outView, Engine::GAPI->GetViewMatrixXM() );\n"
            "        outProj = Engine::GAPI->GetProjectionMatrix();\n"
            "        outPos  = Engine::GAPI->GetCameraPosition();\n"
            "        return true;\n"
            "    } __except ( EXCEPTION_EXECUTE_HANDLER ) {\n"
            "        return false;\n"
            "    }\n"
            "}\n\n"
        )
        line_start = text.rfind("\n", 0, m_present_sig.start()) + 1
        text = text[:line_start] + helper_fn + text[line_start:]

    present_span = extract_function_span(text, r"D3D11GraphicsEngine::Present\s*\([^)]*\)")
    if present_span:
        open_b, close_b = present_span
        body = text[open_b + 1 : close_b]

        sc_match = re.search(
            r"([ \t]*if\s*\([^\n]*\)\s*\{?\s*\r?\n[ \t]*hr\s*=\s*SwapChain->Present\s*\()",
            body,
        )
        if not sc_match:
            sc_match = re.search(r"([ \t]*(?:hr\s*=\s*)?SwapChain->Present\s*\()", body)

        if sc_match:
            submit_snippet = (
                "\n    // --- G2NOTR-DLSS-OVERDRIVE: Submit Frame to 64-bit Streamline & Native HDR Host ---\n"
                "    bool g2OverdrivePresented = false;\n"
                "    {\n"
                "        const bool worldRendered = g2OverdriveWorldRenderedThisFrame;\n"
                "        g2OverdriveWorldRenderedThisFrame = false;\n"
                "        auto g2ExtractTex2D = []( ID3D11View* view ) -> Microsoft::WRL::ComPtr<ID3D11Texture2D> {\n"
                "            Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;\n"
                "            if ( view ) {\n"
                "                Microsoft::WRL::ComPtr<ID3D11Resource> res;\n"
                "                view->GetResource( &res );\n"
                "                if ( res ) { res.As( &tex ); }\n"
                "            }\n"
                "            return tex;\n"
                "        };\n"
                "        auto& g2dlss = G2DLSSIntegration::Instance();\n"
                "        uint32_t g2OutW = static_cast<uint32_t>(g2OverdriveDisplayW >= 64 ? g2OverdriveDisplayW : Resolution.x);\n"
                "        uint32_t g2OutH = static_cast<uint32_t>(g2OverdriveDisplayH >= 64 ? g2OverdriveDisplayH : Resolution.y);\n"
                "        if ( SwapChain ) {\n"
                "            DXGI_SWAP_CHAIN_DESC g2ScDesc{};\n"
                "            if ( SUCCEEDED( SwapChain->GetDesc( &g2ScDesc ) ) && g2ScDesc.BufferDesc.Width >= 64 && g2ScDesc.BufferDesc.Height >= 64 ) {\n"
                "                g2OutW = g2ScDesc.BufferDesc.Width;\n"
                "                g2OutH = g2ScDesc.BufferDesc.Height;\n"
                "                g2OverdriveDisplayW = static_cast<int>(g2OutW);\n"
                "                g2OverdriveDisplayH = static_cast<int>(g2OutH);\n"
                "            }\n"
                "        }\n"
                "        if ( GetDevice().Get() && GetContext().Get() && OutputWindow && g2OutW >= 64 && g2OutH >= 64 ) {\n"
                "            if ( !g2dlss.IsActive() ) {\n"
                "                g2dlss.OnInitialize( GetDevice().Get(), GetContext().Get(), OutputWindow, g2OutW, g2OutH );\n"
                "            } else if ( g2dlss.GetOutputWidth() != g2OutW || g2dlss.GetOutputHeight() != g2OutH ) {\n"
                "                g2dlss.OnResize( g2OutW, g2OutH );\n"
                "            }\n"
                "        }\n"
                "        if ( g2dlss.IsActive() && SwapChain && DepthStencilBuffer ) {\n"
                "            Microsoft::WRL::ComPtr<ID3D11Texture2D> colorTex;\n"
                "            // At SwapChain->Present time, GD3D11 has already applied PS_PFX_HDR/Tonemap\n"
                "            // (sRGB gamma curve) to Backbuffer/HDRBackBuffer. Converting extended sRGB->Linear\n"
                "            // in CS_MotionVectors preserves dark dungeon shadows AND >1.0 HDR highlights.\n"
                "            if ( HDRBackBuffer ) {\n"
                "                colorTex = g2ExtractTex2D( HDRBackBuffer->GetRenderTargetView().Get() );\n"
                "            }\n"
                "            if ( !colorTex ) {\n"
                "                SwapChain->GetBuffer( 0, IID_PPV_ARGS( &colorTex ) );\n"
                "            }\n"
                "            // Use DepthStencilBufferCopy (captured right before GD3D11 clears DepthStencilBuffer for UI)\n"
                "            // so DLSS, DLAA, and DLSS-FG receive the pristine 3D scene depth buffer instead of zeros!\n"
                "            Microsoft::WRL::ComPtr<ID3D11Texture2D> depthTex;\n"
                "            if ( worldRendered && DepthStencilBufferCopy ) {\n"
                "                depthTex = g2ExtractTex2D( DepthStencilBufferCopy->GetShaderResView().Get() );\n"
                "            }\n"
                "            if ( !depthTex ) {\n"
                "                depthTex = g2ExtractTex2D( DepthStencilBuffer->GetDepthStencilView().Get() );\n"
                "            }\n"
                "            if ( colorTex && depthTex ) {\n"
                "                if ( !worldRendered ) {\n"
                "                    g2dlss.OnBeginFrame();\n"
                "                }\n"
                "                DirectX::XMFLOAT4X4 viewMat{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };\n"
                "                DirectX::XMFLOAT4X4 projMat{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };\n"
                "                DirectX::XMFLOAT3 camPos{ 0.0f, 0.0f, 0.0f };\n"
                "                bool hasCamera = false;\n"
                "                if ( worldRendered ) {\n"
                "                    hasCamera = G2OverdriveSafeReadCamera( viewMat, projMat, camPos );\n"
                "                }\n"
                "                const DirectX::XMFLOAT3 camRight{ viewMat._11, viewMat._21, viewMat._31 };\n"
                "                const DirectX::XMFLOAT3 camUp   { viewMat._12, viewMat._22, viewMat._32 };\n"
                "                const DirectX::XMFLOAT3 camFwd  { viewMat._13, viewMat._23, viewMat._33 };\n"
                "                const float vfov = (hasCamera && std::fabs( projMat._22 ) > 1e-4f)\n"
                "                    ? (2.0f * std::atan( 1.0f / std::fabs( projMat._22 ) ))\n"
                "                    : 1.134464f;\n"
                "                float nearP = 25.0f;\n"
                "                float farP  = 100000.0f;\n"
                "                if ( hasCamera && std::fabs( projMat._33 ) > 1e-5f && std::fabs( projMat._33 - 1.0f ) > 1e-6f ) {\n"
                "                    const float estNear = -projMat._43 / projMat._33;\n"
                "                    const float estFar  = -projMat._43 / (projMat._33 - 1.0f);\n"
                "                    if ( estNear > 0.01f && estFar > estNear ) {\n"
                "                        nearP = estNear;\n"
                "                        farP  = estFar;\n"
                "                    }\n"
                "                }\n"
                "                g2OverdrivePresented = g2dlss.SubmitAndPresent(\n"
                "                    colorTex.Get(),\n"
                "                    depthTex.Get(),\n"
                "                    nullptr,\n"
                "                    viewMat,\n"
                "                    projMat,\n"
                "                    camPos,\n"
                "                    camUp,\n"
                "                    camRight,\n"
                "                    camFwd,\n"
                "                    nearP,\n"
                "                    farP,\n"
                "                    vfov,\n"
                "                    false,\n"
                "                    false,\n"
                "                    !hasCamera );\n"
                "            }\n"
                "        }\n"
                "    }\n"
            )
            # Wrap SwapChain->Present(...) calls inside Present() so GD3D11 skips ONLY the
            # legacy DXGI Present while still executing all post-Present buffer clears & cleanup!
            body_before = body[: sc_match.start()]
            body_after = re.sub(
                r"(SwapChain->Present\s*\([^;]*?\))",
                r"(g2OverdrivePresented ? S_OK : \1)",
                body[sc_match.start() :],
            )

            # Hook 5: Live DLSS Resolution Scale Sync right before final return XR_SUCCESS in Present()
            # When the user presses F5 (Off / DLAA / Quality / Balanced / Performance / Ultra Perf),
            # safely re-invoke OnResize(displayRes) at frame end to resize internal 3D buffers!
            live_scale_snippet = (
                "\n    // --- G2NOTR-DLSS-OVERDRIVE: Apply live F5 DLSS internal resolution changes at frame end ---\n"
                "    if ( !g2OverdriveApplyingDlssScale && G2DLSSIntegration::Instance().IsActive() &&\n"
                "         g2OverdriveDisplayW >= 64 && g2OverdriveDisplayH >= 64 ) {\n"
                "        const uint32_t g2WantW = G2DLSSIntegration::Instance().GetRenderWidth();\n"
                "        const uint32_t g2WantH = G2DLSSIntegration::Instance().GetRenderHeight();\n"
                "        if ( g2WantW >= 64 && g2WantH >= 64 &&\n"
                "             (g2WantW != g2OverdriveLastAppliedRenderW || g2WantH != g2OverdriveLastAppliedRenderH) &&\n"
                "             (static_cast<uint32_t>(Resolution.x) != g2WantW || static_cast<uint32_t>(Resolution.y) != g2WantH) ) {\n"
                "            g2OverdriveLastAppliedRenderW = g2WantW;\n"
                "            g2OverdriveLastAppliedRenderH = g2WantH;\n"
                "            g2OverdriveApplyingDlssScale = true;\n"
                "            // Clear Resolution first so GD3D11's `if (Resolution == newSize) return` guard never skips\n"
                "            // scaling down when switching from Off/DLAA (native) to Quality/Balanced/Performance/UltraPerf!\n"
                "            Resolution = INT2( 0, 0 );\n"
                "            OnResize( INT2( g2OverdriveDisplayW, g2OverdriveDisplayH ) );\n"
                "            g2OverdriveApplyingDlssScale = false;\n"
                "        }\n"
                "    }\n"
            )
            ret_matches = list(re.finditer(r"return\s+XR_SUCCESS\s*;", body_after))
            if ret_matches:
                rpos = ret_matches[-1].start()
                body_after = body_after[:rpos] + live_scale_snippet + "    " + body_after[rpos:]
            else:
                body_after = body_after + live_scale_snippet

            new_body = body_before + submit_snippet + body_after
            text = text[: open_b + 1] + new_body + text[close_b:]
            print("  [Hook 4-5/5] Patched D3D11GraphicsEngine::Present() with SwapChain bypass + live F5 DLSS resolution sync")
        else:
            errors.append("Anchor not found inside D3D11GraphicsEngine::Present()")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::Present")

    write_text(eng_cpp, text)
    return errors


def patch_hooked_functions(gd3d11_root: Path) -> list[str]:
    errors: list[str] = []
    hf_cpp = gd3d11_root / "D3D11Engine" / "HookedFunctions.cpp"
    if not hf_cpp.exists():
        return [f"Missing {hf_cpp}"]

    text = read_text(hf_cpp)
    if "G2DLSSMenu::InstallHooks()" in text:
        print("  HookedFunctions.cpp already patched.")
        return errors

    text = ensure_include(text, '#include "G2DLSSMenu.h"')
    new_text, cnt = re.subn(
        r"([ \t]*zCView::Hook\s*\(\s*\)\s*;)",
        r"\1\n    G2DLSSMenu::InstallHooks();",
        text,
        count=1,
    )
    if cnt > 0:
        write_text(hf_cpp, new_text)
        print("  [Hook 0/8] Patched HookedFunctions.cpp -> G2DLSSMenu::InstallHooks() (Native Options -> DLSS Overdrive)")
    else:
        errors.append("Anchor not found in HookedFunctions.cpp: zCView::Hook();")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--gd3d11-dir", required=True, type=Path)
    parser.add_argument("--overdrive-dir", required=True, type=Path)
    args = parser.parse_args()

    gd3d11_root = args.gd3d11_dir.resolve()
    overdrive_root = args.overdrive_dir.resolve()

    print("=== [Patching] Installing G2NOTR-DLSS-OVERDRIVE into SaiyansKing/GD3D11 ===")
    copy_integration_files(overdrive_root, gd3d11_root)
    patch_vcxproj(gd3d11_root)

    errs = []
    errs.extend(patch_hooked_functions(gd3d11_root))
    errs.extend(patch_graphics_engine_base(gd3d11_root))
    errs.extend(patch_graphics_engine(gd3d11_root))

    if errs:
        print("\n=== [Patcher Warnings/Errors] ===")
        for e in errs:
            print(f"  ERROR: {e}")
        return 1

    print("\n=== All SaiyansKing/GD3D11 source patches applied cleanly! ===")
    return 0


if __name__ == "__main__":
    sys.exit(main())
