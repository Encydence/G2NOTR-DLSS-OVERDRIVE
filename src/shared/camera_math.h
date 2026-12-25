#pragma once

#include "shared/ipc_protocol.h"

#include <cmath>
#include <cstdint>
#include <algorithm>

namespace g2dlss::math {

// Halton sequence in [0, 1) for base 2 and base 3 (NVIDIA DLSS Programming Guide Section 3.5)
inline float Halton(uint32_t index, uint32_t base) {
    float f = 1.0f;
    float r = 0.0f;
    while (index > 0) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(index % base);
        index /= base;
    }
    return r;
}

// Compute recommended DLSS Halton phase count: ceil(8 * (outputWidth / renderWidth)^2)
inline uint32_t ComputeJitterPhaseCount(uint32_t renderWidth, uint32_t outputWidth) {
    if (renderWidth == 0 || outputWidth == 0) {
        return 8;
    }
    const float scale = static_cast<float>(outputWidth) / static_cast<float>(renderWidth);
    const uint32_t phases = static_cast<uint32_t>(std::ceil(8.0f * scale * scale));
    return std::clamp(phases, 8u, 64u);
}

// Returns subpixel jitter in render-pixel coordinates [-0.5, +0.5]
inline void ComputeHaltonJitter(
    uint64_t frameIndex,
    uint32_t renderWidth,
    uint32_t outputWidth,
    float& outJitterX,
    float& outJitterY) {
    const uint32_t phaseCount = ComputeJitterPhaseCount(renderWidth, outputWidth);
    const uint32_t sampleIdx = static_cast<uint32_t>(frameIndex % phaseCount) + 1u;
    outJitterX = Halton(sampleIdx, 2) - 0.5f;
    outJitterY = Halton(sampleIdx, 3) - 0.5f;
}

// Apply pixel-space jitter to either a row-major DirectXMath projection matrix
// OR a transposed column-major projection matrix (as stored in SaiyansKing GD3D11).
inline ipc::Float4x4 ApplyProjectionJitterAuto(
    const ipc::Float4x4& proj,
    float jitterPixelX,
    float jitterPixelY,
    uint32_t renderWidth,
    uint32_t renderHeight) {
    ipc::Float4x4 out = proj;
    if (renderWidth == 0 || renderHeight == 0) {
        return out;
    }
    const float jx = (2.0f * jitterPixelX) / static_cast<float>(renderWidth);
    const float jy = (-2.0f * jitterPixelY) / static_cast<float>(renderHeight);

    const bool isColumnMajor =
        (std::fabs(proj.m[15]) < 1e-4f) &&
        (std::fabs(std::fabs(proj.m[14]) - 1.0f) < 1e-3f) &&
        (std::fabs(proj.m[11]) > 1e-4f);

    if (isColumnMajor) {
        // Transposed layout: clip.x = x * m[0] + z * m[2], clip.y = y * m[5] + z * m[6]
        out.m[2] += jx;
        out.m[6] += jy;
    } else {
        // Row-major layout: clip.x = x * m[0] + z * m[8], clip.y = y * m[5] + z * m[9]
        out.m[8] += jx;
        out.m[9] += jy;
    }
    return out;
}

// Row-major 4x4 transpose
inline ipc::Float4x4 TransposeMatrix4x4(const ipc::Float4x4& src) {
    ipc::Float4x4 dst{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            dst.m[r * 4 + c] = src.m[c * 4 + r];
        }
    }
    return dst;
}

// Auto-detects if a DirectX view matrix is column-major (translation in column 3)
// and transposes it to standard row-major DirectXMath layout (translation in row 3).
inline bool NormalizeViewToRowMajor(ipc::Float4x4& view) {
    const float col3Mag = std::fabs(view.m[3]) + std::fabs(view.m[7]) + std::fabs(view.m[11]);
    const float row3Mag = std::fabs(view.m[12]) + std::fabs(view.m[13]) + std::fabs(view.m[14]);
    if (col3Mag > 1e-3f && row3Mag < 1e-4f) {
        view = TransposeMatrix4x4(view);
        return true;
    }
    return false;
}

// Auto-detects if a DirectX perspective projection matrix is column-major (transposed for HLSL)
// and transposes it to standard row-major DirectXMath layout (_34 == +-1, _44 == 0).
inline bool NormalizeProjToRowMajor(ipc::Float4x4& proj) {
    const bool looksColumnMajor =
        (std::fabs(proj.m[15]) < 1e-4f) &&
        (std::fabs(std::fabs(proj.m[14]) - 1.0f) < 1e-3f) &&
        (std::fabs(proj.m[11]) > 1e-4f);
    if (looksColumnMajor) {
        proj = TransposeMatrix4x4(proj);
        return true;
    }
    return false;
}

// Row-major 4x4 matrix multiply: C = A * B
inline ipc::Float4x4 MultiplyRowMajor(const ipc::Float4x4& a, const ipc::Float4x4& b) {
    ipc::Float4x4 c{};
    for (int r = 0; r < 4; ++r) {
        for (int col = 0; col < 4; ++col) {
            c.m[r * 4 + col] =
                a.m[r * 4 + 0] * b.m[0 * 4 + col] +
                a.m[r * 4 + 1] * b.m[1 * 4 + col] +
                a.m[r * 4 + 2] * b.m[2 * 4 + col] +
                a.m[r * 4 + 3] * b.m[3 * 4 + col];
        }
    }
    return c;
}

// High-precision 64-bit double 4x4 matrix inversion (avoids catastrophic cancellation
// at Gothic 2's large world coordinates ~30,000 cm with Reversed-Z near=1, far=64000!)
inline bool InvertMatrix4x4Double(const double m[16], double invOut[16]) {
    double inv[16]{};

    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];

    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];

    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];

    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];

    const double det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (std::fabs(det) < 1e-18) {
        return false;
    }
    const double invDet = 1.0 / det;
    for (int i = 0; i < 16; ++i) {
        invOut[i] = inv[i] * invDet;
    }
    return true;
}

inline void MultiplyRowMajorDouble(const double a[16], const double b[16], double out[16]) {
    for (int r = 0; r < 4; ++r) {
        for (int col = 0; col < 4; ++col) {
            out[r * 4 + col] =
                a[r * 4 + 0] * b[0 * 4 + col] +
                a[r * 4 + 1] * b[1 * 4 + col] +
                a[r * 4 + 2] * b[2 * 4 + col] +
                a[r * 4 + 3] * b[3 * 4 + col];
        }
    }
}

// Robust 4x4 general matrix inversion computed internally in 64-bit double precision
inline bool InvertMatrix4x4(const ipc::Float4x4& src, ipc::Float4x4& invOut) {
    double m[16]{};
    double inv[16]{};
    for (int i = 0; i < 16; ++i) {
        m[i] = static_cast<double>(src.m[i]);
    }
    if (!InvertMatrix4x4Double(m, inv)) {
        return false;
    }
    for (int i = 0; i < 16; ++i) {
        invOut.m[i] = static_cast<float>(inv[i]);
    }
    return true;
}

// Compute ClipToPrevClip = inv(ProjCur) * (inv(ViewCur) * ViewPrev) * ProjPrev in 64-bit double precision.
// Factoring inv(ViewCur) * ViewPrev cancels out Gothic 2's large world translation (~30,000 cm) cleanly!
inline bool ComputeReprojectionMatricesDouble(
    const ipc::Float4x4& viewCur,
    const ipc::Float4x4& projCur,
    const ipc::Float4x4& viewPrev,
    const ipc::Float4x4& projPrev,
    ipc::Float4x4& outClipToPrevClip,
    ipc::Float4x4& outPrevClipToClip) {
    double vCur[16]{}, pCur[16]{}, vPrev[16]{}, pPrev[16]{};
    for (int i = 0; i < 16; ++i) {
        vCur[i]  = static_cast<double>(viewCur.m[i]);
        pCur[i]  = static_cast<double>(projCur.m[i]);
        vPrev[i] = static_cast<double>(viewPrev.m[i]);
        pPrev[i] = static_cast<double>(projPrev.m[i]);
    }

    double invVCur[16]{}, invPCur[16]{}, invVPrev[16]{}, invPPrev[16]{};
    if (!InvertMatrix4x4Double(vCur, invVCur) || !InvertMatrix4x4Double(pCur, invPCur) ||
        !InvertMatrix4x4Double(vPrev, invVPrev) || !InvertMatrix4x4Double(pPrev, invPPrev)) {
        outClipToPrevClip = ipc::Float4x4{};
        outPrevClipToClip = ipc::Float4x4{};
        return false;
    }

    double curToPrevView[16]{}, tmp1[16]{}, c2p[16]{};
    MultiplyRowMajorDouble(invVCur, vPrev, curToPrevView);
    MultiplyRowMajorDouble(invPCur, curToPrevView, tmp1);
    MultiplyRowMajorDouble(tmp1, pPrev, c2p);

    double prevToCurView[16]{}, tmp2[16]{}, p2c[16]{};
    MultiplyRowMajorDouble(invVPrev, vCur, prevToCurView);
    MultiplyRowMajorDouble(invPPrev, prevToCurView, tmp2);
    MultiplyRowMajorDouble(tmp2, pCur, p2c);

    for (int i = 0; i < 16; ++i) {
        outClipToPrevClip.m[i] = static_cast<float>(c2p[i]);
        outPrevClipToClip.m[i] = static_cast<float>(p2c[i]);
    }
    return true;
}

// Detect Gothic 2 teleport / dialog camera cut / loading screen to trigger DLSS temporal reset
inline bool ShouldResetTemporalHistory(
    const ipc::Float3& prevPos,
    const ipc::Float3& curPos,
    const ipc::Float3& prevFwd,
    const ipc::Float3& curFwd) {
    // ZenGin world units are centimeters (100 units = 1 meter).
    // Jump > 15 meters (1500 cm) in a single frame or > 75 deg camera snap indicates a cut/teleport.
    const float dx = curPos.x - prevPos.x;
    const float dy = curPos.y - prevPos.y;
    const float dz = curPos.z - prevPos.z;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq > 1500.0f * 1500.0f) {
        return true;
    }
    const float dotFwd = prevFwd.x * curFwd.x + prevFwd.y * curFwd.y + prevFwd.z * curFwd.z;
    if (dotFwd < 0.25f) {
        return true;
    }
    return false;
}

// Fallback render-resolution scaling ratios matching NVIDIA DLSS specification
inline void ComputeDefaultDlssRenderSize(
    ipc::DlssMode mode,
    uint32_t outputW,
    uint32_t outputH,
    uint32_t& outRenderW,
    uint32_t& outRenderH) {
    float scale = 1.0f;
    switch (mode) {
        case ipc::DlssMode::Off:              scale = 1.0f;         break;
        case ipc::DlssMode::DLAA:             scale = 1.0f;         break;
        case ipc::DlssMode::Quality:          scale = 1.0f / 1.5f;  break; // 66.7%
        case ipc::DlssMode::Balanced:         scale = 1.0f / 1.72f; break; // 58.0%
        case ipc::DlssMode::Performance:      scale = 0.5f;         break; // 50.0%
        case ipc::DlssMode::UltraPerformance: scale = 1.0f / 3.0f;  break; // 33.3%
        default:                              scale = 1.0f;         break;
    }
    // Round to even pixel dimensions
    outRenderW = std::max(64u, (static_cast<uint32_t>(std::round(outputW * scale)) + 1u) & ~1u);
    outRenderH = std::max(64u, (static_cast<uint32_t>(std::round(outputH * scale)) + 1u) & ~1u);
}

} // namespace g2dlss::math
