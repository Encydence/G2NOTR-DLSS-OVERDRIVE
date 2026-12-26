#include "G2DLSSIntegration.h"
#include "g2_dlss_api.h"

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::wstring GetDirFromModule(HMODULE hMod) {
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(hMod, path, MAX_PATH) == 0) {
        return L"";
    }
    std::wstring full(path);
    const size_t slash = full.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? full.substr(0, slash) : L"";
}

} // namespace

G2DLSSIntegration& G2DLSSIntegration::Instance() {
    static G2DLSSIntegration instance;
    return instance;
}

G2DLSSIntegration::~G2DLSSIntegration() {
    OnShutdown();
}

bool G2DLSSIntegration::LoadBridgeDll() {
    if (bridgeDll_) {
        return true;
    }

    // Steam Workshop + Mod Launcher compatible DLL search:
    //   1) Directory hosting ddraw.dll (e.g. steamapps\workshop\content\39510\<id>\System\)
    //   2) Gothic2.exe System\ directory
    //   3) GD3D11\ subfolders of both locations
    HMODULE selfMod = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&G2DLSSIntegration::Instance),
        &selfMod);

    const std::wstring ddrawDir = GetDirFromModule(selfMod);
    const std::wstring exeDir   = GetDirFromModule(nullptr);

    std::vector<std::wstring> candidates;
    if (!ddrawDir.empty()) {
        candidates.push_back(ddrawDir + L"\\G2_DLSS_Bridge32.dll");
        candidates.push_back(ddrawDir + L"\\GD3D11\\G2_DLSS_Bridge32.dll");
    }
    if (!exeDir.empty() && exeDir != ddrawDir) {
        candidates.push_back(exeDir + L"\\G2_DLSS_Bridge32.dll");
        candidates.push_back(exeDir + L"\\GD3D11\\G2_DLSS_Bridge32.dll");
    }

    for (const auto& path : candidates) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            bridgeDll_ = LoadLibraryExW(
                path.c_str(),
                nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (bridgeDll_) {
                break;
            }
        }
    }

    if (!bridgeDll_) {
        bridgeDll_ = LoadLibraryW(L"G2_DLSS_Bridge32.dll");
    }
    if (!bridgeDll_) {
        return false;
    }

    fnInit_   = reinterpret_cast<PFN_Init>(GetProcAddress(bridgeDll_, "G2DLSS_Initialize"));
    fnShut_   = reinterpret_cast<PFN_Shut>(GetProcAddress(bridgeDll_, "G2DLSS_Shutdown"));
    fnResize_ = reinterpret_cast<PFN_Resize>(GetProcAddress(bridgeDll_, "G2DLSS_Resize"));
    fnBegin_  = reinterpret_cast<PFN_Begin>(GetProcAddress(bridgeDll_, "G2DLSS_BeginFrame"));
    fnJitter_ = reinterpret_cast<PFN_Jitter>(GetProcAddress(bridgeDll_, "G2DLSS_ApplyProjectionJitter"));
    fnSubmit_    = reinterpret_cast<PFN_Submit>(GetProcAddress(bridgeDll_, "G2DLSS_SubmitFrame"));
    fnTelem_     = reinterpret_cast<PFN_Telem>(GetProcAddress(bridgeDll_, "G2DLSS_GetTelemetry"));
    fnGetMenu_   = reinterpret_cast<PFN_GetMenu>(GetProcAddress(bridgeDll_, "G2DLSS_GetMenuSettings"));
    fnApplyMenu_ = reinterpret_cast<PFN_ApplyMenu>(GetProcAddress(bridgeDll_, "G2DLSS_ApplyMenuSettings"));
    fnActive_    = reinterpret_cast<PFN_Active>(GetProcAddress(bridgeDll_, "G2DLSS_IsActive"));

    if (!fnInit_ || !fnShut_ || !fnResize_ || !fnBegin_ || !fnSubmit_ || !fnActive_) {
        UnloadBridgeDll();
        return false;
    }
    return true;
}

void G2DLSSIntegration::UnloadBridgeDll() {
    if (bridgeDll_) {
        FreeLibrary(bridgeDll_);
        bridgeDll_ = nullptr;
    }
    fnInit_ = nullptr;
    fnShut_ = nullptr;
    fnResize_ = nullptr;
    fnBegin_ = nullptr;
    fnJitter_ = nullptr;
    fnSubmit_ = nullptr;
    fnTelem_ = nullptr;
    fnGetMenu_ = nullptr;
    fnApplyMenu_ = nullptr;
    fnActive_ = nullptr;
}

bool G2DLSSIntegration::EnsureUIOverlayTarget(ID3D11Device* device, uint32_t width, uint32_t height) {
    if (!device || width == 0 || height == 0) {
        return false;
    }
    if (uiOverlayTex_) {
        D3D11_TEXTURE2D_DESC desc{};
        uiOverlayTex_->GetDesc(&desc);
        if (desc.Width == width && desc.Height == height) {
            return true;
        }
    }
    uiOverlayRtv_.Reset();
    uiOverlayTex_.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device->CreateTexture2D(&desc, nullptr, &uiOverlayTex_))) {
        return false;
    }
    if (FAILED(device->CreateRenderTargetView(uiOverlayTex_.Get(), nullptr, &uiOverlayRtv_))) {
        uiOverlayTex_.Reset();
        return false;
    }
    return true;
}

bool G2DLSSIntegration::OnInitialize(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    HWND gameHwnd,
    uint32_t outputWidth,
    uint32_t outputHeight) {
    if (initAttempted_) {
        return IsActive();
    }
    initAttempted_ = true;

    device_ = device;
    outputWidth_ = outputWidth;
    outputHeight_ = outputHeight;
    renderWidth_ = outputWidth;
    renderHeight_ = outputHeight;

    if (!LoadBridgeDll()) {
        return false;
    }

    if (!fnInit_(device, context, gameHwnd, outputWidth, outputHeight)) {
        return false;
    }

    G2DLSS_Telemetry t{};
    if (QueryTelemetry(t) && t.renderWidth >= 64 && t.renderHeight >= 64) {
        renderWidth_ = t.renderWidth;
        renderHeight_ = t.renderHeight;
    }

    EnsureUIOverlayTarget(device, outputWidth, outputHeight);
    return true;
}

void G2DLSSIntegration::OnShutdown() {
    initAttempted_ = false;
    if (fnShut_) {
        fnShut_();
    }
    savedRtv_.Reset();
    savedDsv_.Reset();
    uiOverlayRtv_.Reset();
    uiOverlayTex_.Reset();
    device_ = nullptr;
    UnloadBridgeDll();
}

void G2DLSSIntegration::OnResize(uint32_t outputWidth, uint32_t outputHeight) {
    outputWidth_ = outputWidth;
    outputHeight_ = outputHeight;
    if (device_) {
        EnsureUIOverlayTarget(device_, outputWidth, outputHeight);
    }
    if (fnResize_) {
        fnResize_(outputWidth, outputHeight);
        G2DLSS_Telemetry t{};
        if (QueryTelemetry(t) && t.renderWidth >= 64 && t.renderHeight >= 64) {
            renderWidth_ = t.renderWidth;
            renderHeight_ = t.renderHeight;
        }
    }
}

void G2DLSSIntegration::OnBeginFrame() {
    ++frameIndex_;
    uiOverlayWrittenThisFrame_ = false;
    if (!fnBegin_ || !IsActive()) {
        renderWidth_ = outputWidth_;
        renderHeight_ = outputHeight_;
        jitterX_ = 0.0f;
        jitterY_ = 0.0f;
        return;
    }
    fnBegin_(frameIndex_, &renderWidth_, &renderHeight_, &jitterX_, &jitterY_);
}

bool G2DLSSIntegration::IsActive() const {
    return fnActive_ && (fnActive_() != FALSE);
}

DirectX::XMFLOAT4X4 G2DLSSIntegration::GetJitteredProjection(const DirectX::XMFLOAT4X4& unjitteredProj) const {
    // Fast inline path: called thousands of times per frame in SetupVS_ExConstantBuffer / UpdateTransformsCB.
    // Avoids cross-DLL mutex locks and WaitForSingleObject kernel syscalls inside GD3D11's hot draw loop!
    if ((jitterX_ == 0.0f && jitterY_ == 0.0f) || renderWidth_ == 0 || renderHeight_ == 0) {
        return unjitteredProj;
    }
    DirectX::XMFLOAT4X4 result = unjitteredProj;
    const float jx = (2.0f * jitterX_) / static_cast<float>(renderWidth_);
    const float jy = (-2.0f * jitterY_) / static_cast<float>(renderHeight_);
    const bool isColumnMajor =
        (std::fabs(result._44) < 1e-4f) &&
        (std::fabs(std::fabs(result._43) - 1.0f) < 1e-3f) &&
        (std::fabs(result._34) > 1e-4f);
    if (isColumnMajor) {
        result._13 += jx;
        result._23 += jy;
    } else {
        result._31 += jx;
        result._32 += jy;
    }
    return result;
}

void G2DLSSIntegration::SetScaledViewports(
    ID3D11DeviceContext* ctx,
    UINT numViewports,
    const D3D11_VIEWPORT* viewports) {
    if (!ctx) {
        return;
    }
    auto& self = Instance();
    if (!viewports || numViewports != 1 || !self.IsActive()) {
        ctx->RSSetViewports(numViewports, viewports);
        return;
    }

    const uint32_t rw = self.renderWidth_;
    const uint32_t rh = self.renderHeight_;
    const uint32_t ow = self.outputWidth_;
    const uint32_t oh = self.outputHeight_;
    if (rw < 64 || rh < 64 || ow < 64 || oh < 64 || (rw == ow && rh == oh)) {
        ctx->RSSetViewports(numViewports, viewports);
        return;
    }

    // Probe currently bound RTV / DSV texture dimensions so we ONLY scale viewports
    // targeting our scaled scene render targets (never shadowmaps or native SwapChain!).
    ID3D11RenderTargetView* curRtv = nullptr;
    ID3D11DepthStencilView* curDsv = nullptr;
    ctx->OMGetRenderTargets(1, &curRtv, &curDsv);

    uint32_t boundW = 0;
    uint32_t boundH = 0;
    ID3D11View* probe = curRtv ? static_cast<ID3D11View*>(curRtv) : static_cast<ID3D11View*>(curDsv);
    if (probe) {
        Microsoft::WRL::ComPtr<ID3D11Resource> res;
        probe->GetResource(&res);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        if (res && SUCCEEDED(res.As(&tex))) {
            D3D11_TEXTURE2D_DESC td{};
            tex->GetDesc(&td);
            boundW = td.Width;
            boundH = td.Height;
        }
    }
    if (curRtv) curRtv->Release();
    if (curDsv) curDsv->Release();

    // If a non-scene target (e.g. 4096x4096 shadowmap, native SwapChain backbuffer, half-res blur)
    // is bound, leave its viewport completely untouched!
    if (boundW > 0 && (boundW != rw || boundH != rh)) {
        ctx->RSSetViewports(numViewports, viewports);
        return;
    }

    D3D11_VIEWPORT vp = viewports[0];
    const uint32_t vpW = static_cast<uint32_t>(vp.Width + 0.5f);
    const uint32_t vpH = static_cast<uint32_t>(vp.Height + 0.5f);

    // Already exact full-frame render size (e.g. SetDefaultViewport using Resolution)
    if (vp.TopLeftX <= 0.5f && vp.TopLeftY <= 0.5f && vpW == rw && vpH == rh) {
        ctx->RSSetViewports(1, &vp);
        return;
    }

    // Guard against unbound shadowmap viewports (e.g. 4096x4096 set before OMSetRenderTargets)
    if (boundW == 0 && (vp.Width > static_cast<float>(ow) + 1.0f || vp.Height > static_cast<float>(oh) + 1.0f ||
                        (vpW == vpH && vpW >= 256u))) {
        ctx->RSSetViewports(1, &vp);
        return;
    }

    const bool isDisplaySized =
        (vpW == ow && vpH == oh) ||
        (vp.TopLeftX + vp.Width > static_cast<float>(rw) + 1.0f) ||
        (vp.TopLeftY + vp.Height > static_cast<float>(rh) + 1.0f) ||
        (boundW == rw && boundH == rh && (vpW != rw || vpH != rh));

    if (isDisplaySized) {
        const float sx = static_cast<float>(rw) / static_cast<float>(ow);
        const float sy = static_cast<float>(rh) / static_cast<float>(oh);
        vp.TopLeftX *= sx;
        vp.TopLeftY *= sy;
        vp.Width    *= sx;
        vp.Height   *= sy;
    }

    ctx->RSSetViewports(1, &vp);
}

void G2DLSSIntegration::BeginUIOverlayPass(ID3D11DeviceContext* context) {
    if (!context || !IsActive() || !uiOverlayRtv_) {
        return;
    }
    context->OMGetRenderTargets(1, &savedRtv_, &savedDsv_);
    const float clearTransparent[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    context->ClearRenderTargetView(uiOverlayRtv_.Get(), clearTransparent);
    ID3D11RenderTargetView* rtv = uiOverlayRtv_.Get();
    context->OMSetRenderTargets(1, &rtv, nullptr);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(outputWidth_);
    vp.Height = static_cast<float>(outputHeight_);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);

    uiPassActive_ = true;
    uiOverlayWrittenThisFrame_ = true;
}

void G2DLSSIntegration::EndUIOverlayPass(ID3D11DeviceContext* context) {
    if (!context || !uiPassActive_) {
        return;
    }
    ID3D11RenderTargetView* rtv = savedRtv_.Get();
    context->OMSetRenderTargets(1, &rtv, savedDsv_.Get());
    savedRtv_.Reset();
    savedDsv_.Reset();
    uiPassActive_ = false;
}

bool G2DLSSIntegration::SubmitAndPresent(
    ID3D11Texture2D* hdrBackBufferLinear,
    ID3D11Texture2D* depthStencilTexture,
    ID3D11Texture2D* optionalObjectVelocity,
    const DirectX::XMFLOAT4X4& viewMatrix,
    const DirectX::XMFLOAT4X4& projMatrixUnjittered,
    const DirectX::XMFLOAT3& cameraPos,
    const DirectX::XMFLOAT3& cameraUp,
    const DirectX::XMFLOAT3& cameraRight,
    const DirectX::XMFLOAT3& cameraForward,
    float nearPlane,
    float farPlane,
    float fovVerticalRad,
    bool depthInverted,
    bool inputIsLinearHdr,
    bool resetHistory) {
    if (!fnSubmit_ || !IsActive()) {
        return false;
    }

    G2DLSS_FrameSubmitInfo info{};
    info.frameIndex = frameIndex_;
    info.sceneHdrColor = hdrBackBufferLinear;
    info.depthTexture = depthStencilTexture;
    info.optionalObjectVelocity = optionalObjectVelocity;
    info.uiOverlayTexture = uiOverlayWrittenThisFrame_ ? uiOverlayTex_.Get() : nullptr;

    std::memcpy(info.viewMatrix, &viewMatrix, sizeof(info.viewMatrix));
    std::memcpy(info.projMatrixUnjittered, &projMatrixUnjittered, sizeof(info.projMatrixUnjittered));

    info.cameraPos[0] = cameraPos.x;
    info.cameraPos[1] = cameraPos.y;
    info.cameraPos[2] = cameraPos.z;
    info.cameraUp[0] = cameraUp.x;
    info.cameraUp[1] = cameraUp.y;
    info.cameraUp[2] = cameraUp.z;
    info.cameraRight[0] = cameraRight.x;
    info.cameraRight[1] = cameraRight.y;
    info.cameraRight[2] = cameraRight.z;
    info.cameraForward[0] = cameraForward.x;
    info.cameraForward[1] = cameraForward.y;
    info.cameraForward[2] = cameraForward.z;

    info.nearPlane = nearPlane;
    info.farPlane = farPlane;
    info.fovVerticalRad = fovVerticalRad;
    info.depthInverted = depthInverted ? 1u : 0u;
    info.inputIsLinearHdr = inputIsLinearHdr ? 1u : 0u;
    info.resetHistory = resetHistory ? 1u : 0u;

    return fnSubmit_(&info) != FALSE;
}

bool G2DLSSIntegration::QueryTelemetry(G2DLSS_Telemetry& outTelemetry) const {
    if (!fnTelem_) {
        return false;
    }
    return fnTelem_(&outTelemetry) != FALSE;
}

bool G2DLSSIntegration::GetMenuSettings(G2DLSS_MenuSettings& outSettings) const {
    if (!fnGetMenu_) {
        return false;
    }
    return fnGetMenu_(&outSettings) != FALSE;
}

bool G2DLSSIntegration::ApplyMenuSettings(const G2DLSS_MenuSettings& inSettings) {
    if (!fnApplyMenu_) {
        return false;
    }
    const bool ok = fnApplyMenu_(&inSettings) != FALSE;
    if (ok) {
        G2DLSS_Telemetry t{};
        if (QueryTelemetry(t) && t.renderWidth >= 64 && t.renderHeight >= 64) {
            renderWidth_ = t.renderWidth;
            renderHeight_ = t.renderHeight;
        }
    }
    return ok;
}
