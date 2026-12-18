#include "host64/osd_overlay.h"
#include "shared/config.h"

#include <algorithm>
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

constexpr wchar_t kOsdWndClass[] = L"G2DLSSOsdOverlayClass";

LRESULT CALLBACK OsdWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::wstring ToWide(const char* s) {
    if (!s) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (len <= 1) return L"";
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), len);
    return out;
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

    osdHwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOsdWndClass,
        L"G2NOTR_DLSS_OVERDRIVE_OSD",
        WS_POPUP,
        0, 0, 420, 175,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);

    if (!osdHwnd_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
        return false;
    }

    lastTriggerTime_ = std::chrono::steady_clock::now();
    lastDrawTime_ = lastTriggerTime_ - std::chrono::seconds(1);
    initialized_ = true;
    return true;
}

void OsdOverlay::AttachOwner(HWND presentHwnd) {
    if (osdHwnd_ && presentHwnd) {
        // Both windows belong to G2_DLSS_Host64.exe (same thread), so owning osdHwnd_
        // by presentHwnd guarantees Windows always keeps OSD strictly above presentHwnd_ with zero flicker.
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
    initialized_ = false;
}

void OsdOverlay::NotifySettingsChanged() {
    lastTriggerTime_ = std::chrono::steady_clock::now();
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

    if (!settings.osdEnabled || !gameFocused || !anchorHwnd || IsIconic(anchorHwnd)) {
        if (IsWindowVisible(osdHwnd_)) {
            ShowWindow(osdHwnd_, SW_HIDE);
        }
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const double sinceTrigger = std::chrono::duration<double>(now - lastTriggerTime_).count();

    float opacity = 1.0f;
    if (!settings.osdPinned) {
        if (sinceTrigger > 5.5) {
            if (IsWindowVisible(osdHwnd_)) {
                ShowWindow(osdHwnd_, SW_HIDE);
            }
            return;
        }
        if (sinceTrigger > 4.5) {
            opacity = static_cast<float>(5.5 - sinceTrigger);
        }
    }

    // Throttle GDI+ redraw to ~10 Hz
    if (std::chrono::duration<double>(now - lastDrawTime_).count() < 0.1) {
        return;
    }
    lastDrawTime_ = now;

    RECT client{};
    if (!GetClientRect(anchorHwnd, &client)) {
        return;
    }
    POINT tr{ client.right, client.top };
    ClientToScreen(anchorHwnd, &tr);

    const float scale = std::clamp(static_cast<float>(outputH) / 1440.0f, 0.85f, 1.65f);
    const int panelW = static_cast<int>(400.0f * scale);
    const int panelH = static_cast<int>(166.0f * scale);
    const int margin = static_cast<int>(18.0f * scale);

    SetWindowPos(osdHwnd_, HWND_TOPMOST, tr.x - panelW - margin, tr.y + margin, panelW, panelH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    RenderToLayeredWindow(
        settings, telemetry, renderW, renderH, outputW, outputH,
        static_cast<BYTE>(std::clamp(opacity * 255.0f, 0.0f, 255.0f)));
}

void OsdOverlay::RenderToLayeredWindow(
    const ipc::ModSettingsBlock& settings,
    const ipc::TelemetryBlock& telemetry,
    uint32_t renderW,
    uint32_t renderH,
    uint32_t outputW,
    uint32_t outputH,
    BYTE alphaByte) {
    RECT rc{};
    GetWindowRect(osdHwnd_, &rc);
    const int w = std::max(1, static_cast<int>(rc.right - rc.left));
    const int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
    const float scale = static_cast<float>(w) / 400.0f;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        // Translucent dark obsidian card with subtle NVIDIA green accent bar
        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(215, 14, 18, 22));
        Gdiplus::Pen borderPen(Gdiplus::Color(180, 118, 185, 0), 1.5f * scale);
        g.FillRectangle(&bgBrush, 1.0f, 1.0f, static_cast<float>(w - 2), static_cast<float>(h - 2));
        g.DrawRectangle(&borderPen, 1.0f, 1.0f, static_cast<float>(w - 2), static_cast<float>(h - 2));

        Gdiplus::SolidBrush accentBrush(Gdiplus::Color(255, 118, 185, 0));
        g.FillRectangle(&accentBrush, 1.0f, 1.0f, 4.0f * scale, static_cast<float>(h - 2));

        Gdiplus::Font titleFont(L"Segoe UI", 13.5f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font bodyFont(L"Consolas", 12.0f * scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush titleBrush(Gdiplus::Color(255, 140, 220, 40));
        Gdiplus::SolidBrush textBrush(Gdiplus::Color(255, 235, 240, 245));
        Gdiplus::SolidBrush dimBrush(Gdiplus::Color(220, 170, 185, 198));

        const float x = 14.0f * scale;
        float y = 10.0f * scale;
        const float lh = 21.0f * scale;

        g.DrawString(L"G2NOTR  |  DLSS OVERDRIVE  (FG + REFLEX + HDR)", -1, &titleFont, Gdiplus::PointF(x, y), &titleBrush);
        y += lh + 4.0f * scale;

        wchar_t line[256]{};
        std::swprintf(line, 256, L"DLSS SR : %ls  (%ux%u -> %ux%u)",
            ToWide(ConfigManager::DlssModeToString(static_cast<ipc::DlssMode>(settings.dlssMode))).c_str(),
            renderW, renderH, outputW, outputH);
        g.DrawString(line, -1, &bodyFont, Gdiplus::PointF(x, y), &textBrush);
        y += lh;

        std::swprintf(line, 256, L"DLSS FG : %ls  (%ux)   FPS: %.0f -> %.0f",
            telemetry.dlssgActive ? L"ACTIVE" : ToWide(ConfigManager::FrameGenModeToString(static_cast<ipc::FrameGenMode>(settings.frameGenMode))).c_str(),
            std::max(1u, telemetry.dlssgActiveMultiplier),
            telemetry.nativeFps,
            telemetry.presentedFps);
        g.DrawString(line, -1, &bodyFont, Gdiplus::PointF(x, y), &textBrush);
        y += lh;

        std::swprintf(line, 256, L"Reflex  : %ls   PC Latency: %.1f ms",
            ToWide(ConfigManager::ReflexModeToString(static_cast<ipc::ReflexMode>(settings.reflexMode))).c_str(),
            telemetry.pcLatencyMs);
        g.DrawString(line, -1, &bodyFont, Gdiplus::PointF(x, y), &textBrush);
        y += lh;

        std::swprintf(line, 256, L"HDR Out : %ls  [%ls]",
            ToWide(ConfigManager::HdrOutputModeToString(static_cast<ipc::HdrOutputMode>(telemetry.activeHdrMode))).c_str(),
            ToWide(ConfigManager::HdrToneMapperToString(static_cast<ipc::HdrToneMapper>(settings.hdr.toneMapper))).c_str());
        g.DrawString(line, -1, &bodyFont, Gdiplus::PointF(x, y), &textBrush);
        y += lh;

        std::swprintf(line, 256, L"Nits    : Peak %.0f | Paper %.0f | UI %.0f",
            settings.hdr.peakLuminanceNits,
            settings.hdr.paperWhiteNits,
            settings.hdr.uiBrightnessNits);
        g.DrawString(line, -1, &bodyFont, Gdiplus::PointF(x, y), &dimBrush);
    }

    POINT ptSrc{ 0, 0 };
    SIZE szWnd{ w, h };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = alphaByte;
    blend.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(osdHwnd_, screenDc, nullptr, &szWnd, memDc, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

} // namespace g2dlss::host64
