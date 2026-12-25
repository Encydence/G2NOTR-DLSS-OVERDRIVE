#include "host64/osd_overlay.h"
#include "shared/config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

// GDI+ headers on Windows SDK require objidl.h (under WIN32_LEAN_AND_MEAN)
// and min/max in scope (under NOMINMAX).
using std::min;
using std::max;
#include <objidl.h>
#include <gdiplus.h>

namespace g2dlss::host64 {

namespace {

constexpr wchar_t kOsdWndClass[]  = L"G2NOTR_DLSS_OVERDRIVE_OSD";
constexpr int kBaseCardWidth      = 456;
constexpr int kBaseCardHeight     = 192;
constexpr int kBaseShadowPad      = 10;
constexpr int kBaseScreenMargin   = 20;

int ScalePx(float basePx, float scale) {
    return static_cast<int>(std::lround(basePx * scale));
}

float ScaleF(float basePx, float scale) {
    return basePx * scale;
}

std::wstring Utf8ToWide(const char* s) {
    if (!s || !*s) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), needed);
    return out;
}

void AddRoundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    const float d = std::min(r * 2.0f, std::min(w, h));
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void DrawMonochromeBadge(
    Gdiplus::Graphics& g,
    const Gdiplus::Font& font,
    const std::wstring& text,
    float rightEdgeX,
    float centerY,
    float scale,
    bool active) {
    Gdiplus::RectF textBounds{};
    g.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0.0f, 0.0f), &textBounds);

    const float padH    = ScaleF(9.0f, scale);
    const float dotSize = ScaleF(5.5f, scale);
    const float dotGap  = ScaleF(6.0f, scale);
    const float badgeH  = ScaleF(22.0f, scale);
    const float badgeW  = std::max(ScaleF(54.0f, scale), textBounds.Width + padH * 2.0f + dotSize + dotGap);
    const float badgeX  = rightEdgeX - badgeW;
    const float badgeY  = centerY - badgeH * 0.5f;

    Gdiplus::GraphicsPath path;
    AddRoundedRect(path, badgeX, badgeY, badgeW, badgeH, ScaleF(6.0f, scale));

    const Gdiplus::Color bgColor     = active ? Gdiplus::Color(28, 255, 255, 255) : Gdiplus::Color(12, 255, 255, 255);
    const Gdiplus::Color borderColor = active ? Gdiplus::Color(70, 255, 255, 255) : Gdiplus::Color(28, 255, 255, 255);
    const Gdiplus::Color textColor   = active ? Gdiplus::Color(248, 250, 250, 252) : Gdiplus::Color(150, 180, 180, 188);

    Gdiplus::SolidBrush fillBrush(bgColor);
    g.FillPath(&fillBrush, &path);

    Gdiplus::Pen borderPen(borderColor, std::max(1.0f, ScaleF(1.0f, scale)));
    g.DrawPath(&borderPen, &path);

    const float dotX = badgeX + padH;
    const float dotY = centerY - dotSize * 0.5f;
    if (active) {
        Gdiplus::SolidBrush dotBrush(Gdiplus::Color(250, 255, 255, 255));
        g.FillEllipse(&dotBrush, dotX, dotY, dotSize, dotSize);
    } else {
        Gdiplus::Pen dotPen(Gdiplus::Color(125, 180, 180, 188), std::max(1.0f, ScaleF(1.1f, scale)));
        g.DrawEllipse(&dotPen, dotX, dotY, dotSize, dotSize);
    }

    Gdiplus::SolidBrush txtBrush(textColor);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::RectF txtRect(dotX + dotSize + dotGap - ScaleF(1.0f, scale), badgeY, badgeW - padH - dotSize - dotGap, badgeH);
    g.DrawString(text.c_str(), -1, &font, txtRect, &fmt, &txtBrush);
}

LRESULT CALLBACK OsdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

OsdOverlay::~OsdOverlay() {
    Shutdown();
}

bool OsdOverlay::Initialize() {
    Gdiplus::GdiplusStartupInput input{};
    if (Gdiplus::GdiplusStartup(&gdiplusToken_, &input, nullptr) != Gdiplus::Ok) {
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OsdWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kOsdWndClass;
    RegisterClassExW(&wc);

    const int initW = kBaseCardWidth + kBaseShadowPad * 2;
    const int initH = kBaseCardHeight + kBaseShadowPad * 2;

    osdHwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOsdWndClass,
        L"G2NOTR_DLSS_OVERDRIVE_OSD",
        WS_POPUP,
        0, 0, initW, initH,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);

    if (!osdHwnd_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    lastTick_ = now;
    visibleUntil_ = now + std::chrono::milliseconds(4500);
    toastUntil_ = now;
    lastDrawTime_ = now - std::chrono::seconds(1);
    dirty_ = true;
    initialized_ = true;
    return true;
}

void OsdOverlay::AttachOwner(HWND presentHwnd) {
    if (osdHwnd_ && presentHwnd) {
        SetWindowLongPtrW(osdHwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(presentHwnd));
    }
}

void OsdOverlay::Shutdown() {
    if (osdHwnd_) {
        DestroyWindow(osdHwnd_);
        osdHwnd_ = nullptr;
    }
    if (gdiplusToken_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
    windowShown_ = false;
    initialized_ = false;
}

void OsdOverlay::NotifySettingsChanged(const char* toastUtf8) {
    const auto now = std::chrono::steady_clock::now();
    visibleUntil_ = now + std::chrono::milliseconds(4200);
    if (toastUtf8 && *toastUtf8) {
        toastText_ = toastUtf8;
        toastUntil_ = now + std::chrono::milliseconds(2400);
    }
    dirty_ = true;
}

void OsdOverlay::Update(
    HWND anchorHwnd,
    const ipc::ModSettingsBlock& settings,
    const ipc::TelemetryBlock& telemetry,
    uint32_t renderW,
    uint32_t renderH,
    uint32_t outputW,
    uint32_t outputH,
    bool gameFocused) {
    if (!initialized_ || !osdHwnd_) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const float dtSec = std::clamp(std::chrono::duration<float>(now - lastTick_).count(), 0.001f, 0.1f);
    lastTick_ = now;

    const bool wantVisible = settings.osdEnabled && gameFocused && anchorHwnd && !IsIconic(anchorHwnd) &&
                             (settings.osdPinned != 0 || now < visibleUntil_);

    const float prevAlpha = currentAlpha_;
    if (wantVisible) {
        currentAlpha_ = std::min(1.0f, currentAlpha_ + dtSec / 0.15f);
    } else {
        currentAlpha_ = std::max(0.0f, currentAlpha_ - dtSec / 0.24f);
    }
    const bool alphaAnimating = (std::fabs(currentAlpha_ - prevAlpha) > 0.001f);

    if (currentAlpha_ <= 0.01f) {
        if (windowShown_) {
            ShowWindow(osdHwnd_, SW_HIDE);
            windowShown_ = false;
        }
        return;
    }

    const bool periodicRefresh = std::chrono::duration<double>(now - lastDrawTime_).count() >= 0.20;
    if (!windowShown_ || alphaAnimating || dirty_ || periodicRefresh) {
        RECT client{};
        int rightEdge = GetSystemMetrics(SM_CXSCREEN);
        int topEdge = 0;
        int gameH = static_cast<int>(outputH > 0 ? outputH : 1080u);
        if (anchorHwnd && GetClientRect(anchorHwnd, &client)) {
            POINT tr{ client.right, client.top };
            ClientToScreen(anchorHwnd, &tr);
            rightEdge = tr.x;
            topEdge = tr.y;
            gameH = std::max(480, static_cast<int>(client.bottom - client.top));
        }

        const float scale = std::clamp(static_cast<float>(gameH) / 1080.0f, 1.0f, 2.25f);
        const int curW = ScalePx(static_cast<float>(kBaseCardWidth + kBaseShadowPad * 2), scale);
        const int curH = ScalePx(static_cast<float>(kBaseCardHeight + kBaseShadowPad * 2), scale);
        const int margin = ScalePx(static_cast<float>(kBaseScreenMargin), scale);
        const int shadowPad = ScalePx(static_cast<float>(kBaseShadowPad), scale);

        const int x = rightEdge - curW - margin + shadowPad;
        const int y = topEdge + margin - static_cast<int>(shadowPad * 0.6f);

        const BYTE alphaByte = static_cast<BYTE>(std::clamp(std::lround(currentAlpha_ * 255.0f), 0L, 255L));
        const bool showToast = !toastText_.empty() && now < toastUntil_;

        RenderMonochromeCard(
            x, y, curW, curH, scale,
            settings, telemetry,
            renderW, renderH, outputW, outputH,
            showToast, alphaByte);

        if (!windowShown_) {
            SetWindowPos(osdHwnd_, HWND_TOPMOST, x, y, curW, curH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            windowShown_ = true;
        }
        dirty_ = false;
        lastDrawTime_ = now;
    }
}

void OsdOverlay::RenderMonochromeCard(
    int x,
    int y,
    int width,
    int height,
    float s,
    const ipc::ModSettingsBlock& settings,
    const ipc::TelemetryBlock& telemetry,
    uint32_t renderW,
    uint32_t renderH,
    uint32_t outputW,
    uint32_t outputH,
    bool showToast,
    BYTE globalAlpha) {
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const float pad    = ScaleF(static_cast<float>(kBaseShadowPad), s);
        const float cardX  = pad;
        const float cardY  = pad * 0.6f;
        const float cardW  = static_cast<float>(width) - pad * 2.0f;
        const float cardH  = static_cast<float>(height) - pad * 2.0f;
        const float radius = ScaleF(10.0f, s);

        // Soft 2-layer shadow matching RDR2-DLSS-FG
        for (int i = 2; i >= 1; --i) {
            const float spread = ScaleF(static_cast<float>(i) * 2.2f, s);
            const float yOff   = ScaleF(static_cast<float>(i) * 1.5f, s);
            Gdiplus::GraphicsPath shadowPath;
            AddRoundedRect(shadowPath, cardX - spread * 0.5f, cardY + yOff, cardW + spread, cardH + spread * 0.25f, radius + spread * 0.3f);
            Gdiplus::SolidBrush sb(Gdiplus::Color(static_cast<BYTE>(28 - i * 8), 0, 0, 0));
            g.FillPath(&sb, &shadowPath);
        }

        // Matte charcoal card + crisp 1px monochrome hairline border
        Gdiplus::GraphicsPath cardPath;
        AddRoundedRect(cardPath, cardX, cardY, cardW, cardH, radius);
        Gdiplus::SolidBrush bodyBrush(Gdiplus::Color(218, 13, 13, 15));
        g.FillPath(&bodyBrush, &cardPath);
        Gdiplus::Pen borderPen(Gdiplus::Color(44, 255, 255, 255), std::max(1.0f, ScaleF(1.0f, s)));
        g.DrawPath(&borderPen, &cardPath);

        Gdiplus::FontFamily fontFamily(L"Segoe UI");
        Gdiplus::Font fontTitle(&fontFamily, ScaleF(14.5f, s), Gdiplus::FontStyleBold,    Gdiplus::UnitPixel);
        Gdiplus::Font fontToast(&fontFamily, ScaleF(12.2f, s), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fontLabel(&fontFamily, ScaleF(13.2f, s), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fontBadge(&fontFamily, ScaleF(11.8f, s), Gdiplus::FontStyleBold,    Gdiplus::UnitPixel);
        Gdiplus::Font fontFoot (&fontFamily, ScaleF(10.5f, s), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        const float padX   = ScaleF(15.0f, s);
        const float leftX  = cardX + padX;
        const float rightX = cardX + cardW - padX;

        Gdiplus::StringFormat fmtLeft;
        fmtLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        fmtLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmtLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmtLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

        Gdiplus::StringFormat fmtRight;
        fmtRight.SetAlignment(Gdiplus::StringAlignmentFar);
        fmtRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmtRight.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmtRight.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

        // Header left
        Gdiplus::SolidBrush titleBrush(Gdiplus::Color(242, 244, 244, 248));
        Gdiplus::RectF rcTitle(leftX, cardY + ScaleF(8.0f, s), cardW * 0.38f, ScaleF(22.0f, s));
        g.DrawString(L"G2NOTR  \u00B7  OVERDRIVE", -1, &fontTitle, rcTitle, &fmtLeft, &titleBrush);

        // Header right: PC Latency · Native/FG FPS · Toast/Pinned
        std::wstring rightHeader;
        auto appendSeg = [&](const std::wstring& seg) {
            if (seg.empty()) return;
            if (!rightHeader.empty()) rightHeader += L" \u00B7 ";
            rightHeader += seg;
        };

        if (telemetry.pcLatencyMs >= 0.05f) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%.1f ms", telemetry.pcLatencyMs);
            appendSeg(buf);
        }
        if (telemetry.nativeFps >= 0.5f) {
            wchar_t buf[48]{};
            const int nInt = static_cast<int>(std::lround(telemetry.nativeFps));
            const int fInt = static_cast<int>(std::lround(telemetry.presentedFps));
            swprintf_s(buf, L"%d/%d FPS", nInt, fInt);
            appendSeg(buf);
        }
        if (showToast) {
            appendSeg(Utf8ToWide(toastText_.c_str()));
        } else if (settings.osdPinned) {
            appendSeg(L"Pinned");
        }

        if (!rightHeader.empty()) {
            Gdiplus::SolidBrush hdrRightBrush(Gdiplus::Color(186, 192, 192, 200));
            Gdiplus::RectF rcHdrRight(cardX + cardW * 0.43f, cardY + ScaleF(8.0f, s), cardW * 0.57f - padX, ScaleF(22.0f, s));
            g.DrawString(rightHeader.c_str(), -1, &fontToast, rcHdrRight, &fmtRight, &hdrRightBrush);
        }

        // Minimal hairline divider
        const float divY = cardY + ScaleF(34.0f, s);
        Gdiplus::Pen divPen(Gdiplus::Color(24, 255, 255, 255), std::max(1.0f, ScaleF(1.0f, s)));
        g.DrawLine(&divPen, leftX, divY, rightX, divY);

        Gdiplus::SolidBrush labelBrush(Gdiplus::Color(185, 185, 185, 194));

        // Row 1: DLSS Upscaling
        const float row1Y = cardY + ScaleF(51.0f, s);
        Gdiplus::RectF rcLbl1(leftX, row1Y - ScaleF(11.0f, s), ScaleF(170.0f, s), ScaleF(22.0f, s));
        g.DrawString(L"DLSS Upscaling", -1, &fontLabel, rcLbl1, &fmtLeft, &labelBrush);
        {
            const auto dlssMode = static_cast<ipc::DlssMode>(settings.dlssMode);
            if (dlssMode == ipc::DlssMode::Off) {
                DrawMonochromeBadge(g, fontBadge, L"OFF", rightX, row1Y, s, false);
            } else {
                wchar_t badgeBuf[64]{};
                const bool native1to1 = (renderW == outputW && renderH == outputH);
                const wchar_t* modelTag = (settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetK) ||
                                           settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetJ))
                    ? L"TF" : L"CNN";
                if (native1to1) {
                    swprintf_s(badgeBuf, L"DLAA (%ls)  \u00B7  %up", modelTag, outputH);
                } else {
                    swprintf_s(badgeBuf, L"%ls (%ls)  \u00B7  %up\u2192%up",
                        Utf8ToWide(ConfigManager::DlssModeToString(dlssMode)).c_str(), modelTag, renderH, outputH);
                }
                DrawMonochromeBadge(g, fontBadge, badgeBuf, rightX, row1Y, s, telemetry.dlssActive != 0);
            }
        }

        // Row 2: Frame Generation
        const float row2Y = cardY + ScaleF(79.0f, s);
        Gdiplus::RectF rcLbl2(leftX, row2Y - ScaleF(11.0f, s), ScaleF(170.0f, s), ScaleF(22.0f, s));
        g.DrawString(L"Frame Generation", -1, &fontLabel, rcLbl2, &fmtLeft, &labelBrush);
        {
            const auto fgMode = static_cast<ipc::FrameGenMode>(settings.frameGenMode);
            if (fgMode == ipc::FrameGenMode::Off) {
                DrawMonochromeBadge(g, fontBadge, L"OFF", rightX, row2Y, s, false);
            } else if (!telemetry.dlssgSupported) {
                DrawMonochromeBadge(g, fontBadge, L"UNSUPPORTED", rightX, row2Y, s, false);
            } else {
                wchar_t badgeBuf[48]{};
                const uint32_t mult = std::max(2u, telemetry.dlssgActive ? telemetry.dlssgActiveMultiplier : settings.frameGenMultiplier);
                swprintf_s(badgeBuf, L"ON  %u\u00D7", mult);
                DrawMonochromeBadge(g, fontBadge, badgeBuf, rightX, row2Y, s, telemetry.dlssgActive != 0);
            }
        }

        // Row 3: NVIDIA Reflex
        const float row3Y = cardY + ScaleF(107.0f, s);
        Gdiplus::RectF rcLbl3(leftX, row3Y - ScaleF(11.0f, s), ScaleF(170.0f, s), ScaleF(22.0f, s));
        g.DrawString(L"NVIDIA Reflex", -1, &fontLabel, rcLbl3, &fmtLeft, &labelBrush);
        {
            const auto rMode = static_cast<ipc::ReflexMode>(settings.reflexMode);
            if (rMode == ipc::ReflexMode::Off && settings.frameGenMode == 0) {
                DrawMonochromeBadge(g, fontBadge, L"OFF", rightX, row3Y, s, false);
            } else if (rMode == ipc::ReflexMode::LowLatencyBoost) {
                DrawMonochromeBadge(g, fontBadge, L"ON + Boost", rightX, row3Y, s, true);
            } else {
                DrawMonochromeBadge(g, fontBadge, L"ON", rightX, row3Y, s, true);
            }
        }

        // Row 4: Native HDR
        const float row4Y = cardY + ScaleF(135.0f, s);
        Gdiplus::RectF rcLbl4(leftX, row4Y - ScaleF(11.0f, s), ScaleF(170.0f, s), ScaleF(22.0f, s));
        g.DrawString(L"Native HDR", -1, &fontLabel, rcLbl4, &fmtLeft, &labelBrush);
        {
            const auto hdrMode = static_cast<ipc::HdrOutputMode>(telemetry.activeHdrMode);
            if (hdrMode == ipc::HdrOutputMode::Off_SDR) {
                DrawMonochromeBadge(g, fontBadge, L"SDR", rightX, row4Y, s, false);
            } else {
                const float effPeak = (settings.hdr.peakLuminanceNits > 1.0f)
                    ? settings.hdr.peakLuminanceNits
                    : (telemetry.displayMaxLuminanceNits > 100.0f ? telemetry.displayMaxLuminanceNits : 1000.0f);
                const wchar_t* modeTag = (hdrMode == ipc::HdrOutputMode::HDR10_PQ) ? L"HDR10" : L"scRGB";
                wchar_t badgeBuf[80]{};
                swprintf_s(badgeBuf, L"%ls  \u00B7  %.0fn / %.0fn  (%ls)",
                    modeTag, effPeak, settings.hdr.paperWhiteNits,
                    Utf8ToWide(ConfigManager::HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(settings.hdr.toneMapper))).c_str());
                DrawMonochromeBadge(g, fontBadge, badgeBuf, rightX, row4Y, s, true);
            }
        }

        // Clean compact 2-line footer (Ins for Reflex so GD3D11's F11 menu is never triggered!)
        Gdiplus::SolidBrush footBrush(Gdiplus::Color(125, 165, 165, 174));
        const wchar_t* foot1 = settings.osdPinned
            ? L"F8 Hide  \u00B7  F9 FG  \u00B7  F10 2\u00D7\u20136\u00D7  \u00B7  Ins Reflex  \u00B7  F12 Reload"
            : L"F8 Pin  \u00B7  F9 FG  \u00B7  F10 2\u00D7\u20136\u00D7  \u00B7  Ins Reflex  \u00B7  F12 Reload";
        const wchar_t* foot2 = L"F5 DLSS  \u00B7  F6 HDR  \u00B7  F7 Tonemap  \u00B7  Ctrl/Alt+PgUp/Dn Nits";

        Gdiplus::RectF rcFoot1(leftX, cardY + ScaleF(154.0f, s), cardW - padX * 2.0f, ScaleF(15.0f, s));
        Gdiplus::RectF rcFoot2(leftX, cardY + ScaleF(169.0f, s), cardW - padX * 2.0f, ScaleF(15.0f, s));
        g.DrawString(foot1, -1, &fontFoot, rcFoot1, &fmtLeft, &footBrush);
        g.DrawString(foot2, -1, &fontFoot, rcFoot2, &fmtLeft, &footBrush);
    }

    POINT ptDst{ x, y };
    SIZE szWnd{ width, height };
    POINT ptSrc{ 0, 0 };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = globalAlpha;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(osdHwnd_, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

} // namespace g2dlss::host64
