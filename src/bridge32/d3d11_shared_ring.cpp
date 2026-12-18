#include "bridge32/d3d11_shared_ring.h"
#include "shared/ipc_names.h"
#include "shared/logger.h"

namespace g2dlss::bridge32 {

namespace {

void SafeCloseHandle(HANDLE& h) {
    if (h && h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        h = nullptr;
    }
}

} // namespace

D3D11SharedRing::~D3D11SharedRing() {
    Shutdown();
}

bool D3D11SharedRing::CreateSharedTexture(
    ID3D11Device* device,
    uint32_t width,
    uint32_t height,
    DXGI_FORMAT format,
    UINT bindFlags,
    const std::wstring& handleName,
    Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex,
    HANDLE& outHandle) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = bindFlags;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;

    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &outTex);
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateTexture2D (shared %ux%u fmt=%u) failed: hr=0x%08X",
            width, height, static_cast<unsigned>(format), static_cast<unsigned>(hr));
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIResource1> dxgiRes;
    hr = outTex.As(&dxgiRes);
    if (FAILED(hr)) {
        G2_LOG_ERROR("QueryInterface(IDXGIResource1) failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    hr = dxgiRes->CreateSharedHandle(
        nullptr,
        DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
        handleName.c_str(),
        &outHandle);
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateSharedHandle failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

bool D3D11SharedRing::Initialize(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const std::wstring& sessionPrefix,
    uint32_t renderWidth,
    uint32_t renderHeight,
    uint32_t outputWidth,
    uint32_t outputHeight) {
    Shutdown();

    if (!device || !context || renderWidth == 0 || renderHeight == 0 || outputWidth == 0 || outputHeight == 0) {
        return false;
    }

    // Query adapter LUID so 64-bit host selects the exact same GPU
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                adapterLuid_ = desc.AdapterLuid;
            }
        }
    }

    Microsoft::WRL::ComPtr<ID3D11Device5> device5;
    HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&device5));
    if (FAILED(hr)) {
        G2_LOG_ERROR("ID3D11Device5 not available (Windows 10 1703+ / WDDM 2.0 required): hr=0x%08X",
            static_cast<unsigned>(hr));
        return false;
    }

    ++generationId_;
    fenceValue_ = 0;

    hr = device5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&sharedFence_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("ID3D11Device5::CreateFence(SHARED) failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    const std::wstring fenceName = ipc::MakeSharedFenceName(sessionPrefix, generationId_);
    hr = sharedFence_->CreateSharedHandle(nullptr, GENERIC_ALL, fenceName.c_str(), &fenceHandle_);
    if (FAILED(hr)) {
        G2_LOG_ERROR("ID3D11Fence::CreateSharedHandle failed: hr=0x%08X", static_cast<unsigned>(hr));
        Shutdown();
        return false;
    }

    for (uint32_t i = 0; i < ipc::kRingBufferCount; ++i) {
        auto& slot = slots_[i];
        const UINT rwBind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;

        if (!CreateSharedTexture(
                device, renderWidth, renderHeight, DXGI_FORMAT_R16G16B16A16_FLOAT, rwBind,
                ipc::MakeSharedTextureName(sessionPrefix, L"COLOR", generationId_, i),
                slot.colorTex, slot.colorHandle) ||
            !CreateSharedTexture(
                device, renderWidth, renderHeight, DXGI_FORMAT_R32_FLOAT, rwBind,
                ipc::MakeSharedTextureName(sessionPrefix, L"DEPTH", generationId_, i),
                slot.depthTex, slot.depthHandle) ||
            !CreateSharedTexture(
                device, renderWidth, renderHeight, DXGI_FORMAT_R16G16_FLOAT, rwBind,
                ipc::MakeSharedTextureName(sessionPrefix, L"MVEC", generationId_, i),
                slot.mvecTex, slot.mvecHandle) ||
            !CreateSharedTexture(
                device, outputWidth, outputHeight, DXGI_FORMAT_R8G8B8A8_UNORM, rwBind,
                ipc::MakeSharedTextureName(sessionPrefix, L"UI", generationId_, i),
                slot.uiTex, slot.uiHandle)) {
            Shutdown();
            return false;
        }
    }

    renderWidth_ = renderWidth;
    renderHeight_ = renderHeight;
    outputWidth_ = outputWidth;
    outputHeight_ = outputHeight;

    G2_LOG_INFO("D3D11SharedRing created gen=%u (render=%ux%u, output=%ux%u, slots=%u)",
        generationId_, renderWidth_, renderHeight_, outputWidth_, outputHeight_, ipc::kRingBufferCount);
    return true;
}

bool D3D11SharedRing::EnsureDimensions(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const std::wstring& sessionPrefix,
    uint32_t renderWidth,
    uint32_t renderHeight,
    uint32_t outputWidth,
    uint32_t outputHeight) {
    if (sharedFence_ &&
        renderWidth == renderWidth_ &&
        renderHeight == renderHeight_ &&
        outputWidth == outputWidth_ &&
        outputHeight == outputHeight_) {
        return true;
    }
    return Initialize(device, context, sessionPrefix, renderWidth, renderHeight, outputWidth, outputHeight);
}

uint64_t D3D11SharedRing::SignalGpuFence(ID3D11DeviceContext* context) {
    if (!context || !sharedFence_) {
        return 0;
    }
    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> ctx4;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&ctx4)))) {
        return 0;
    }
    ++fenceValue_;
    ctx4->Signal(sharedFence_.Get(), fenceValue_);
    context->Flush();
    return fenceValue_;
}

void D3D11SharedRing::Shutdown() {
    for (auto& slot : slots_) {
        SafeCloseHandle(slot.colorHandle);
        SafeCloseHandle(slot.depthHandle);
        SafeCloseHandle(slot.mvecHandle);
        SafeCloseHandle(slot.uiHandle);
        slot.colorTex.Reset();
        slot.depthTex.Reset();
        slot.mvecTex.Reset();
        slot.uiTex.Reset();
    }
    SafeCloseHandle(fenceHandle_);
    sharedFence_.Reset();
    renderWidth_ = 0;
    renderHeight_ = 0;
    outputWidth_ = 0;
    outputHeight_ = 0;
}

} // namespace g2dlss::bridge32
