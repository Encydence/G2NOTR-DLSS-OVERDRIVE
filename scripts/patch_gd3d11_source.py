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
    )
    include_entry = (
        '    <ClInclude Include="G2DLSSIntegration.h" />\r\n'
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

    # Hook 1: Destructor -> OnShutdown()
    dtor_span = extract_function_span(text, r"D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase\s*\([^)]*\)")
    if dtor_span:
        open_b, _ = dtor_span
        inject = "\n    G2DLSSIntegration::Instance().OnShutdown();\n"
        text = text[: open_b + 1] + inject + text[open_b + 1 :]
        print("  [Hook 1/4] Patched D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase -> OnShutdown()")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngineBase::~D3D11GraphicsEngineBase")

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
    text = ensure_include(text, '#include "G2DLSSIntegration.h"')

    # Hook 2: D3D11GraphicsEngine::OnResize -> OnInitialize / OnResize
    resize_span = extract_function_span(text, r"D3D11GraphicsEngine::OnResize\s*\([^)]*\)")
    if resize_span:
        open_b, close_b = resize_span
        body = text[open_b + 1 : close_b]
        ret_matches = list(re.finditer(r"return\s+XR_SUCCESS\s*;", body))
        hook_code = (
            "\n    // --- G2NOTR-DLSS-OVERDRIVE: Initialize or Resize 64-bit Streamline & HDR Bridge ---\n"
            "    if ( GetDevice().Get() && GetContext().Get() && OutputWindow && Resolution.x > 0 && Resolution.y > 0 ) {\n"
            "        if ( !G2DLSSIntegration::Instance().IsActive() ) {\n"
            "            G2DLSSIntegration::Instance().OnInitialize(\n"
            "                GetDevice().Get(), GetContext().Get(), OutputWindow,\n"
            "                static_cast<uint32_t>(Resolution.x), static_cast<uint32_t>(Resolution.y) );\n"
            "        } else {\n"
            "            G2DLSSIntegration::Instance().OnResize(\n"
            "                static_cast<uint32_t>(Resolution.x), static_cast<uint32_t>(Resolution.y) );\n"
            "        }\n"
            "    }\n"
        )
        if ret_matches:
            pos = open_b + 1 + ret_matches[-1].start()
            text = text[:pos] + hook_code + "    " + text[pos:]
        else:
            text = text[:close_b] + hook_code + text[close_b:]
        print("  [Hook 2/4] Patched D3D11GraphicsEngine::OnResize -> OnInitialize / OnResize")
    else:
        print("  [Hook 2/4] Note: D3D11GraphicsEngine::OnResize not found; lazy init in Present() will handle initialization.")

    # Hook 3: D3D11GraphicsEngine::OnStartWorldRendering -> OnBeginFrame (Reflex Sleep + Halton Jitter)
    start_span = extract_function_span(text, r"D3D11GraphicsEngine::OnStartWorldRendering\s*\([^)]*\)")
    if start_span:
        open_b, _ = start_span
        inject = "\n    G2DLSSIntegration::Instance().OnBeginFrame();\n"
        text = text[: open_b + 1] + inject + text[open_b + 1 :]
        print("  [Hook 3/4] Patched D3D11GraphicsEngine::OnStartWorldRendering -> OnBeginFrame()")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::OnStartWorldRendering")

    # Hook 4: D3D11GraphicsEngine::Present -> Capture linear FP16 HDRBackBuffer + Depth + Camera
    present_span = extract_function_span(text, r"D3D11GraphicsEngine::Present\s*\([^)]*\)")
    if present_span:
        open_b, close_b = present_span
        body = text[open_b + 1 : close_b]

        # Print Present() body lines for diagnostics
        print("  [Diagnostics] D3D11GraphicsEngine::Present() body preview:")
        for idx, ln in enumerate(body.splitlines()[:60], start=1):
            print(f"    P{idx}: {ln[:120]}")

        # Insert right BEFORE PfxRenderer->CopyTextureToRTV( HDRBackBuffer->GetShaderResView(), ... )
        # so we capture pre-tonemap linear FP16 HDRBackBuffer at top-level scope inside Present()!
        anchor_match = re.search(r"([ \t]*PfxRenderer->CopyTextureToRTV\s*\(\s*HDRBackBuffer->)", body)
        if not anchor_match:
            # Fallback: right before first if/statement containing SwapChain->Present
            anchor_match = re.search(r"([ \t]*if\s*\([^\n]*\)\s*\{?\s*\r?\n[ \t]*hr\s*=\s*SwapChain->Present)", body)
        if not anchor_match:
            anchor_match = re.search(r"([ \t]*(?:hr\s*=\s*)?SwapChain->Present\s*\()", body)

        if anchor_match:
            submit_snippet = (
                "\n    // --- G2NOTR-DLSS-OVERDRIVE: Submit Pre-Tonemap FP16 HDR + Depth + Camera to 64-bit Streamline Host ---\n"
                "    {\n"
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
                "        if ( GetDevice().Get() && GetContext().Get() && OutputWindow && Resolution.x > 0 && Resolution.y > 0 ) {\n"
                "            const uint32_t curW = static_cast<uint32_t>(Resolution.x);\n"
                "            const uint32_t curH = static_cast<uint32_t>(Resolution.y);\n"
                "            if ( !g2dlss.IsActive() ) {\n"
                "                g2dlss.OnInitialize( GetDevice().Get(), GetContext().Get(), OutputWindow, curW, curH );\n"
                "            } else if ( g2dlss.GetOutputWidth() != curW || g2dlss.GetOutputHeight() != curH ) {\n"
                "                g2dlss.OnResize( curW, curH );\n"
                "            }\n"
                "        }\n"
                "        if ( g2dlss.IsActive() && HDRBackBuffer && DepthStencilBuffer && Engine::GAPI ) {\n"
                "            auto hdrTex   = g2ExtractTex2D( HDRBackBuffer->GetRenderTargetView().Get() );\n"
                "            auto depthTex = g2ExtractTex2D( DepthStencilBuffer->GetDepthStencilView().Get() );\n"
                "            if ( hdrTex && depthTex ) {\n"
                "                DirectX::XMFLOAT4X4 viewMat{};\n"
                "                DirectX::XMStoreFloat4x4( &viewMat, Engine::GAPI->GetViewMatrixXM() );\n"
                "                const DirectX::XMFLOAT4X4 projMat = Engine::GAPI->GetProjectionMatrix();\n"
                "                const DirectX::XMFLOAT3 camPos = Engine::GAPI->GetCameraPosition();\n"
                "                const DirectX::XMFLOAT3 camRight{ viewMat._11, viewMat._21, viewMat._31 };\n"
                "                const DirectX::XMFLOAT3 camUp   { viewMat._12, viewMat._22, viewMat._32 };\n"
                "                const DirectX::XMFLOAT3 camFwd  { viewMat._13, viewMat._23, viewMat._33 };\n"
                "                const float vfov = (std::fabs( projMat._22 ) > 1e-4f)\n"
                "                    ? (2.0f * std::atan( 1.0f / std::fabs( projMat._22 ) ))\n"
                "                    : 1.134464f;\n"
                "                float nearP = 25.0f;\n"
                "                float farP  = 100000.0f;\n"
                "                if ( std::fabs( projMat._33 ) > 1e-5f && std::fabs( projMat._33 - 1.0f ) > 1e-6f ) {\n"
                "                    const float estNear = -projMat._43 / projMat._33;\n"
                "                    const float estFar  = -projMat._43 / (projMat._33 - 1.0f);\n"
                "                    if ( estNear > 0.01f && estFar > estNear ) {\n"
                "                        nearP = estNear;\n"
                "                        farP  = estFar;\n"
                "                    }\n"
                "                }\n"
                "                const bool presentedByHost = g2dlss.SubmitAndPresent(\n"
                "                    hdrTex.Get(),\n"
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
                "                    true,\n"
                "                    false );\n"
                "                if ( presentedByHost ) {\n"
                "                    return XR_SUCCESS;\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "    }\n"
            )
            insert_pos = open_b + 1 + anchor_match.start()
            text = text[:insert_pos] + submit_snippet + text[insert_pos:]
            print("  [Hook 4/4] Patched D3D11GraphicsEngine::Present() -> G2DLSSIntegration::SubmitAndPresent()")
        else:
            errors.append("Anchor not found inside D3D11GraphicsEngine::Present()")
    else:
        errors.append("Anchor not found: D3D11GraphicsEngine::Present")

    write_text(eng_cpp, text)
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
