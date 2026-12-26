#include "host64/d3d12_renderer.h"
#include "shared/ipc_names.h"
#include "shared/logger.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

namespace g2dlss::host64 {

namespace {

constexpr wchar_t kPresentWndClass[] = L"G2DLSSPresentWindowClass";

std::atomic<HWND> g_targetGameHwnd{nullptr};
std::atomic<bool> g_targetGameFocused{false};

LRESULT CALLBACK PresentWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const HWND gameHwnd = g_targetGameHwnd.load(std::memory_order_relaxed);
    const bool focused  = g_targetGameFocused.load(std::memory_order_relaxed);

    switch (msg) {
        case WM_NCHITTEST:
            return HTCLIENT;

        case WM_MOUSEACTIVATE:
            if (gameHwnd && IsWindow(gameHwnd) && !focused) {
                if (IsIconic(gameHwnd)) {
                    ShowWindow(gameHwnd, SW_RESTORE);
                }
                SetForegroundWindow(gameHwnd);
                return MA_NOACTIVATEANDEAT;
            }
            return MA_NOACTIVATE;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && focused) {
                // Hide default Windows arrow over the HDR presentation surface while Gothic 2 is focused
                SetCursor(nullptr);
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            if (gameHwnd && IsWindow(gameHwnd)) {
                if (!focused) {
                    if (IsIconic(gameHwnd)) {
                        ShowWindow(gameHwnd, SW_RESTORE);
                    }
                    SetForegroundWindow(gameHwnd);
                    return 0;
                }
                // Asynchronously forward clicks so non-RawInput UI (e.g. GD3D11 Ctrl+F11 menu) remains clickable
                PostMessageW(gameHwnd, msg, wParam, lParam);
                return 0;
            }
            break;

        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_MOUSEWHEEL:
            // Note: Do NOT forward WM_MOUSEMOVE via PostMessageW — GRawInput / DirectInput
            // already reads raw mouse hardware directly, and flooding Gothic2's message queue
            // with 1000 Hz WM_MOUSEMOVE causes choppy camera panning!
            if (gameHwnd && IsWindow(gameHwnd) && focused) {
                PostMessageW(gameHwnd, msg, wParam, lParam);
                return 0;
            }
            break;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

D3D12_RESOURCE_BARRIER TransitionBarrier(
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* res) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = res;
    return b;
}

} // namespace

D3D12Renderer::~D3D12Renderer() {
    Shutdown();
}

bool D3D12Renderer::Initialize(const std::wstring& hostDir, const std::wstring& streamlineSubdir) {
    // Initialize NVIDIA Streamline BEFORE DXGI / D3D12 creation
    streamline_.LoadAndInit(hostDir, streamlineSubdir);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PresentWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kPresentWndClass;
    RegisterClassExW(&wc);

    lastFpsTime_ = std::chrono::steady_clock::now();
    return true;
}

void D3D12Renderer::Shutdown() {
    WaitForGpuIdle();

    streamline_.FreeAllResources();
    hdrPipeline_.Shutdown();

    for (auto& slot : importedSlots_) {
        slot.colorTex.Reset();
        slot.depthTex.Reset();
        slot.mvecTex.Reset();
        slot.uiTex.Reset();
    }
    sharedFence_.Reset();

    for (auto& tex : dlssOutputColor_) {
        tex.Reset();
    }
    hudlessHdrTex_.Reset();
    finalCompositeTex_.Reset();
    timestampReadback_.Reset();
    timestampHeap_.Reset();
    timestampSlotValid_.fill(false);
    swapChain_.Reset();
    srvUavHeap_.Reset();
    cmdList_.Reset();
    for (auto& alloc : cmdAllocators_) {
        alloc.Reset();
    }
    internalFence_.Reset();
    if (internalFenceEvent_) {
        CloseHandle(internalFenceEvent_);
        internalFenceEvent_ = nullptr;
    }
    commandQueue_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory_.Reset();

    if (presentHwnd_) {
        DestroyWindow(presentHwnd_);
        presentHwnd_ = nullptr;
    }

    streamline_.Shutdown();
}

void D3D12Renderer::WaitForGpuIdle() {
    if (!commandQueue_ || !internalFence_ || !internalFenceEvent_) {
        return;
    }
    ++internalFenceValue_;
    if (SUCCEEDED(commandQueue_->Signal(internalFence_.Get(), internalFenceValue_))) {
        if (internalFence_->GetCompletedValue() < internalFenceValue_) {
            internalFence_->SetEventOnCompletion(internalFenceValue_, internalFenceEvent_);
            WaitForSingleObject(internalFenceEvent_, 3000);
        }
    }
}

bool D3D12Renderer::CreateDeviceForLuid(LUID targetLuid) {
    if (device_) {
        return true;
    }

    HRESULT hr = streamline_.CreateProxiedDXGIFactory(IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateProxiedDXGIFactory failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    // Check variable refresh rate / tearing support
    BOOL allowTearing = FALSE;
    if (SUCCEEDED(factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing)))) {
        tearingSupported_ = (allowTearing == TRUE);
    }

    // Match the EXACT GPU LUID used by 32-bit Gothic2.exe D3D11 so WDDM shared handles succeed
    hr = factory_->EnumAdapterByLuid(targetLuid, IID_PPV_ARGS(&adapter_));
    if (FAILED(hr) || !adapter_) {
        G2_LOG_WARN("EnumAdapterByLuid failed; falling back to high-performance adapter");
        hr = factory_->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter_));
        if (FAILED(hr) || !adapter_) {
            G2_LOG_ERROR("No D3D12 adapter found");
            return false;
        }
    }

    DXGI_ADAPTER_DESC1 adesc{};
    if (SUCCEEDED(adapter_->GetDesc1(&adesc))) {
        G2_LOG_INFO("Selected D3D12 Adapter: %ls (Vendor=0x%04X, Device=0x%04X)",
            adesc.Description, adesc.VendorId, adesc.DeviceId);
    }

    hr = streamline_.CreateProxiedD3D12Device(adapter_.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("D3D12CreateDevice failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    streamline_.BindD3D12Device(device_.Get(), adapter_.Get());

    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    hr = device_->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&commandQueue_));
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateCommandQueue failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    for (uint32_t i = 0; i < kSwapBufferCount; ++i) {
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&cmdAllocators_[i]));
        if (FAILED(hr)) {
            return false;
        }
    }

    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, cmdAllocators_[0].Get(), nullptr, IID_PPV_ARGS(&cmdList_));
    if (FAILED(hr)) {
        return false;
    }
    cmdList_->Close();

    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&internalFence_));
    if (FAILED(hr)) {
        return false;
    }
    internalFenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = 32;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device_->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&srvUavHeap_));
    if (FAILED(hr)) {
        return false;
    }
    srvUavDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // Lightweight D3D12 GPU timestamp query heap for [Perf] diagnostics
    commandQueue_->GetTimestampFrequency(&gpuTimestampFreq_);
    D3D12_QUERY_HEAP_DESC qhDesc{};
    qhDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhDesc.Count = kSwapBufferCount * kTimestampsPerFrame;
    if (SUCCEEDED(device_->CreateQueryHeap(&qhDesc, IID_PPV_ARGS(&timestampHeap_)))) {
        D3D12_HEAP_PROPERTIES rbHeap{};
        rbHeap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rbDesc{};
        rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rbDesc.Width = static_cast<UINT64>(kSwapBufferCount * kTimestampsPerFrame) * sizeof(uint64_t);
        rbDesc.Height = 1;
        rbDesc.DepthOrArraySize = 1;
        rbDesc.MipLevels = 1;
        rbDesc.SampleDesc.Count = 1;
        rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(
                &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&timestampReadback_)))) {
            timestampHeap_.Reset();
        }
    }
    timestampSlotValid_.fill(false);

    if (!hdrPipeline_.Initialize(device_.Get())) {
        return false;
    }

    return true;
}

bool D3D12Renderer::CreateOrUpdatePresentWindow(HWND gameHwnd) {
    gameHwnd_ = gameHwnd;
    g_targetGameHwnd.store(gameHwnd, std::memory_order_relaxed);
    if (!presentHwnd_) {
        // CRITICAL: Never pass another process's HWND (gameHwnd_) as hWndParent!
        // Cross-process owner HWNDs attach input queues and deadlock CreateWindowExW.
        // Do NOT set WS_EX_NOREDIRECTIONBITMAP or WS_EX_TRANSPARENT:
        //   - PresentWndProc handles WM_MOUSEACTIVATE (click-to-focus Gothic 2 after Alt-Tab),
        //     WM_SETCURSOR (hides Windows arrow during gameplay), and async mouse forwarding
        //   - Preserves Fullscreen Independent Flip (iFlip=1) + G-Sync + Native HDR!
        presentHwnd_ = CreateWindowExW(
            WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            kPresentWndClass,
            L"G2NOTR_DLSS_OVERDRIVE_Present",
            WS_POPUP,
            0, 0, 1280, 720,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (!presentHwnd_) {
            G2_LOG_ERROR("Failed to create presentation HWND: err=%lu", GetLastError());
            return false;
        }
    }
    // Keep presentHwnd_ hidden until the first real frame is rendered so we never
    // cover Gothic 2 with a blank black window before SubmitFrame runs.
    return true;
}

void D3D12Renderer::SyncPresentWindowToGame(HWND gameHwnd, bool gameFocused) {
    g_targetGameFocused.store(gameFocused, std::memory_order_relaxed);
    if (!presentHwnd_ || !gameHwnd || !IsWindow(gameHwnd)) {
        return;
    }

    if (!hasPresentedFrame_ || IsIconic(gameHwnd) || !IsWindowVisible(gameHwnd)) {
        if (presentVisible_) {
            ShowWindow(presentHwnd_, SW_HIDE);
            presentVisible_ = false;
        }
        return;
    }

    RECT clientRect{};
    if (!GetClientRect(gameHwnd, &clientRect)) {
        return;
    }
    POINT tl{ clientRect.left, clientRect.top };
    POINT br{ clientRect.right, clientRect.bottom };
    ClientToScreen(gameHwnd, &tl);
    ClientToScreen(gameHwnd, &br);

    const int w = std::max(1, static_cast<int>(br.x - tl.x));
    const int h = std::max(1, static_cast<int>(br.y - tl.y));
    RECT targetRect{ tl.x, tl.y, tl.x + w, tl.y + h };

    const bool rectChanged = (targetRect.left != lastSyncedRect_.left ||
                              targetRect.top != lastSyncedRect_.top ||
                              targetRect.right != lastSyncedRect_.right ||
                              targetRect.bottom != lastSyncedRect_.bottom);
    const bool focusChanged = (gameFocused != lastSyncedFocused_);

    if (!presentVisible_ || rectChanged || focusChanged) {
        UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
        HWND insertAfter = gameFocused ? HWND_TOPMOST : HWND_NOTOPMOST;
        if (presentVisible_ && !focusChanged) {
            flags |= SWP_NOZORDER;
        }
        SetWindowPos(presentHwnd_, insertAfter, tl.x, tl.y, w, h, flags);
        lastSyncedRect_ = targetRect;
        lastSyncedFocused_ = gameFocused;
        presentVisible_ = true;
    }
}

bool D3D12Renderer::CreateOrRecreateSwapChain(
    uint32_t width,
    uint32_t height,
    ipc::HdrOutputMode requestedHdrMode,
    const ipc::HdrConfigBlock& hdrCfg) {
    WaitForGpuIdle();

    // Probe monitor HDR support from output hosting Gothic 2
    monitorSupportsHdr_ = false;
    displayMaxLuminanceNits_ = 1000.0f;
    if (adapter_) {
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        for (UINT idx = 0; adapter_->EnumOutputs(idx, &output) != DXGI_ERROR_NOT_FOUND; ++idx) {
            Microsoft::WRL::ComPtr<IDXGIOutput6> out6;
            if (SUCCEEDED(output.As(&out6))) {
                DXGI_OUTPUT_DESC1 desc1{};
                if (SUCCEEDED(out6->GetDesc1(&desc1))) {
                    if (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) {
                        monitorSupportsHdr_ = true;
                        if (desc1.MaxLuminance > 100.0f) {
                            displayMaxLuminanceNits_ = desc1.MaxLuminance;
                        }
                        break;
                    }
                }
            }
            output.Reset();
        }
    }

    ipc::HdrOutputMode resolvedMode = requestedHdrMode;
    if (resolvedMode != ipc::HdrOutputMode::Off_SDR && !monitorSupportsHdr_) {
        G2_LOG_WARN("HDR requested (%u) but Windows HDR is not enabled on display; falling back to SDR.",
            static_cast<unsigned>(resolvedMode));
        resolvedMode = ipc::HdrOutputMode::Off_SDR;
    }

    DXGI_FORMAT desiredFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    DXGI_COLOR_SPACE_TYPE desiredColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;

    if (resolvedMode == ipc::HdrOutputMode::scRGB_FP16) {
        desiredFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desiredColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    } else if (resolvedMode == ipc::HdrOutputMode::HDR10_PQ) {
        desiredFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        desiredColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    }

    // If SwapChain already matches dimensions & format, keep it alive
    if (swapChain_ && width == outputWidth_ && height == outputHeight_ && desiredFormat == swapFormat_ && resolvedMode == activeHdrMode_) {
        ApplyHdrMetadata(hdrCfg);
        return true;
    }

    streamline_.FreeAllResources();
    swapChain_.Reset();

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = width;
    scDesc.Height = height;
    scDesc.Format = desiredFormat;
    scDesc.Stereo = FALSE;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = kSwapBufferCount;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    scDesc.Flags = tearingSupported_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForHwnd(
        commandQueue_.Get(),
        presentHwnd_,
        &scDesc,
        nullptr,
        nullptr,
        &sc1);
    if (FAILED(hr)) {
        G2_LOG_ERROR("CreateSwapChainForHwnd (fmt=%u %ux%u) failed: hr=0x%08X",
            static_cast<unsigned>(desiredFormat), width, height, static_cast<unsigned>(hr));
        return false;
    }

    factory_->MakeWindowAssociation(presentHwnd_, DXGI_MWA_NO_ALT_ENTER);

    hr = sc1.As(&swapChain_);
    if (FAILED(hr)) {
        return false;
    }

    // Note: factory_ was created through sl.interposer.dll's CreateDXGIFactory2,
    // so swapChain_ is already proxied by Streamline (slHookCreateSwapChainForHwnd).

    UINT csSupport = 0;
    if (SUCCEEDED(swapChain_->CheckColorSpaceSupport(desiredColorSpace, &csSupport)) &&
        (csSupport & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
        swapChain_->SetColorSpace1(desiredColorSpace);
    } else if (resolvedMode != ipc::HdrOutputMode::Off_SDR) {
        G2_LOG_WARN("Display rejected color space %u; falling back to SDR", static_cast<unsigned>(desiredColorSpace));
        resolvedMode = ipc::HdrOutputMode::Off_SDR;
    }

    outputWidth_ = width;
    outputHeight_ = height;
    swapFormat_ = desiredFormat;
    activeHdrMode_ = resolvedMode;

    ApplyHdrMetadata(hdrCfg);

    if (!CreateInternalBuffers(width, height, swapFormat_)) {
        return false;
    }

    G2_LOG_INFO("SwapChain ready: %ux%u fmt=%u HDRMode=%u (MonitorHDR=%d, EDIDPeak=%.0f nits)",
        outputWidth_, outputHeight_, static_cast<unsigned>(swapFormat_),
        static_cast<unsigned>(activeHdrMode_), monitorSupportsHdr_ ? 1 : 0, displayMaxLuminanceNits_);
    return true;
}

ipc::HdrConfigBlock D3D12Renderer::ResolveEffectiveHdrConfig(const ipc::HdrConfigBlock& cfg) const {
    ipc::HdrConfigBlock eff = cfg;
    // Monotonic 0..2000 nit sliders with safe shader minimums so sliding to 0 never divides by zero
    eff.peakLuminanceNits = std::clamp(eff.peakLuminanceNits, 100.0f, 2000.0f);
    eff.paperWhiteNits    = std::clamp(eff.paperWhiteNits, 20.0f, 2000.0f);
    eff.uiBrightnessNits  = std::clamp(eff.uiBrightnessNits, 20.0f, 2000.0f);
    return eff;
}

void D3D12Renderer::ApplyHdrMetadata(const ipc::HdrConfigBlock& rawCfg) {
    if (!swapChain_ || activeHdrMode_ != ipc::HdrOutputMode::HDR10_PQ) {
        return;
    }

    const ipc::HdrConfigBlock hdrCfg = ResolveEffectiveHdrConfig(rawCfg);

    // SMPTE ST.2086 HDR10 metadata (Rec.2020 primaries + D65 white point)
    DXGI_HDR_METADATA_HDR10 meta{};
    meta.RedPrimary[0]   = static_cast<UINT16>(0.708f  * 50000.0f);
    meta.RedPrimary[1]   = static_cast<UINT16>(0.292f  * 50000.0f);
    meta.GreenPrimary[0] = static_cast<UINT16>(0.170f  * 50000.0f);
    meta.GreenPrimary[1] = static_cast<UINT16>(0.797f  * 50000.0f);
    meta.BluePrimary[0]  = static_cast<UINT16>(0.131f  * 50000.0f);
    meta.BluePrimary[1]  = static_cast<UINT16>(0.046f  * 50000.0f);
    meta.WhitePoint[0]   = static_cast<UINT16>(0.3127f * 50000.0f);
    meta.WhitePoint[1]   = static_cast<UINT16>(0.3290f * 50000.0f);
    meta.MaxMasteringLuminance = static_cast<UINT>(hdrCfg.peakLuminanceNits * 10000.0f);
    meta.MinMasteringLuminance = static_cast<UINT>(hdrCfg.minLuminanceNits * 10000.0f);
    meta.MaxContentLightLevel  = static_cast<UINT16>(std::clamp(hdrCfg.peakLuminanceNits, 100.0f, 10000.0f));
    meta.MaxFrameAverageLightLevel = static_cast<UINT16>(std::clamp(hdrCfg.paperWhiteNits * 1.5f, 80.0f, hdrCfg.peakLuminanceNits));

    swapChain_->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(meta), &meta);
}

bool D3D12Renderer::CreateInternalBuffers(uint32_t outputWidth, uint32_t outputHeight, DXGI_FORMAT swapFormat) {
    for (auto& tex : dlssOutputColor_) {
        tex.Reset();
    }
    hudlessHdrTex_.Reset();
    finalCompositeTex_.Reset();

    auto createTex = [&](DXGI_FORMAT fmt, Microsoft::WRL::ComPtr<ID3D12Resource>& outTex) -> bool {
        D3D12_HEAP_PROPERTIES heapProps{};
        heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = outputWidth;
        desc.Height = outputHeight;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = fmt;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        return SUCCEEDED(device_->CreateCommittedResource(
            &heapProps,
            D3D12_HEAP_FLAG_NONE,
            &desc,
            D3D12_RESOURCE_STATE_COMMON,
            nullptr,
            IID_PPV_ARGS(&outTex)));
    };

    for (uint32_t i = 0; i < kSwapBufferCount; ++i) {
        if (!createTex(DXGI_FORMAT_R16G16B16A16_FLOAT, dlssOutputColor_[i])) {
            G2_LOG_ERROR("Failed to create triple-buffered DLSS output texture (%ux%u)", outputWidth, outputHeight);
            return false;
        }
    }
    if (!createTex(swapFormat, hudlessHdrTex_) ||
        !createTex(swapFormat, finalCompositeTex_)) {
        G2_LOG_ERROR("Failed to create internal D3D12 HDR/DLSS buffers (%ux%u)", outputWidth, outputHeight);
        return false;
    }
    return true;
}

bool D3D12Renderer::OpenSharedResources(const std::wstring& sessionPrefix, const ipc::SharedSurfaceDesc& surfDesc) {
    if (importedGeneration_ == surfDesc.generationId && sharedFence_) {
        return true;
    }

    WaitForGpuIdle();

    for (auto& slot : importedSlots_) {
        slot.colorTex.Reset();
        slot.depthTex.Reset();
        slot.mvecTex.Reset();
        slot.uiTex.Reset();
    }
    sharedFence_.Reset();

    const std::wstring fenceName = ipc::MakeSharedFenceName(sessionPrefix, surfDesc.generationId);
    HANDLE hFence = nullptr;
    HRESULT hr = device_->OpenSharedHandleByName(fenceName.c_str(), GENERIC_ALL, &hFence);
    if (FAILED(hr) || !hFence) {
        G2_LOG_ERROR("OpenSharedHandleByName(%ls) failed: hr=0x%08X", fenceName.c_str(), static_cast<unsigned>(hr));
        return false;
    }
    hr = device_->OpenSharedHandle(hFence, IID_PPV_ARGS(&sharedFence_));
    CloseHandle(hFence);
    if (FAILED(hr)) {
        G2_LOG_ERROR("OpenSharedHandle(Fence) failed: hr=0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    auto openTex = [&](const wchar_t* tag, uint32_t slotIdx, Microsoft::WRL::ComPtr<ID3D12Resource>& outRes) -> bool {
        const std::wstring name = ipc::MakeSharedTextureName(sessionPrefix, tag, surfDesc.generationId, slotIdx);
        HANDLE hTex = nullptr;
        HRESULT res = device_->OpenSharedHandleByName(name.c_str(), GENERIC_ALL, &hTex);
        if (FAILED(res) || !hTex) {
            G2_LOG_ERROR("OpenSharedHandleByName(%ls) failed: hr=0x%08X", name.c_str(), static_cast<unsigned>(res));
            return false;
        }
        res = device_->OpenSharedHandle(hTex, IID_PPV_ARGS(&outRes));
        CloseHandle(hTex);
        if (FAILED(res)) {
            G2_LOG_ERROR("OpenSharedHandle(%ls) failed: hr=0x%08X", name.c_str(), static_cast<unsigned>(res));
            return false;
        }
        return true;
    };

    for (uint32_t i = 0; i < ipc::kRingBufferCount; ++i) {
        auto& slot = importedSlots_[i];
        if (!openTex(L"COLOR", i, slot.colorTex) ||
            !openTex(L"DEPTH", i, slot.depthTex) ||
            !openTex(L"MVEC",  i, slot.mvecTex) ||
            !openTex(L"UI",    i, slot.uiTex)) {
            return false;
        }
    }

    importedGeneration_ = surfDesc.generationId;
    renderWidth_ = surfDesc.renderWidth;
    renderHeight_ = surfDesc.renderHeight;
    G2_LOG_INFO("Imported cross-process WDDM shared ring gen=%u (render=%ux%u -> output=%ux%u)",
        importedGeneration_, renderWidth_, renderHeight_, surfDesc.outputWidth, surfDesc.outputHeight);
    return true;
}

void D3D12Renderer::RebuildDescriptorsForSlot(uint32_t bbIdx, uint32_t slotIdx, bool useDlssOutput) {
    auto& slot = importedSlots_[slotIdx % ipc::kRingBufferCount];
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = srvUavHeap_->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(bbIdx % kSwapBufferCount) * 4ull * srvUavDescriptorSize_;

    // Descriptor 0 (t0): Scene linear FP16 color (DLSS output or native shared color)
    ID3D12Resource* sceneSrc = useDlssOutput ? dlssOutputColor_[bbIdx % kSwapBufferCount].Get() : slot.colorTex.Get();
    D3D12_SHADER_RESOURCE_VIEW_DESC sceneSrv{};
    sceneSrv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    sceneSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sceneSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sceneSrv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(sceneSrc, &sceneSrv, cpu);

    // Descriptor 1 (t1): Gothic 2 UI overlay (RGBA8)
    cpu.ptr += srvUavDescriptorSize_;
    D3D12_SHADER_RESOURCE_VIEW_DESC uiSrv{};
    uiSrv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uiSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    uiSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    uiSrv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(slot.uiTex.Get(), &uiSrv, cpu);

    // Descriptor 2 (u0): HUD-less HDR output
    cpu.ptr += srvUavDescriptorSize_;
    D3D12_UNORDERED_ACCESS_VIEW_DESC outUav{};
    outUav.Format = swapFormat_;
    outUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(hudlessHdrTex_.Get(), nullptr, &outUav, cpu);

    // Descriptor 3 (u1): Final composited HDR output
    cpu.ptr += srvUavDescriptorSize_;
    device_->CreateUnorderedAccessView(finalCompositeTex_.Get(), nullptr, &outUav, cpu);
}

bool D3D12Renderer::Configure(
    const std::wstring& sessionPrefix,
    const ipc::SharedSurfaceDesc& surfDesc,
    const ipc::ModSettingsBlock& settings,
    ipc::TelemetryBlock& outTelemetry) {
    LUID luid{};
    luid.LowPart = static_cast<DWORD>(surfDesc.adapterLuidLow);
    luid.HighPart = static_cast<LONG>(surfDesc.adapterLuidHigh);

    if (!CreateDeviceForLuid(luid)) {
        outTelemetry.hostStatus = static_cast<uint32_t>(ipc::HostStatus::Error);
        return false;
    }

    HWND gameHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(surfDesc.gameHwnd));
    if (!CreateOrUpdatePresentWindow(gameHwnd)) {
        outTelemetry.hostStatus = static_cast<uint32_t>(ipc::HostStatus::Error);
        return false;
    }

    // NVIDIA Streamline DLSS Frame Generation (sl.dlss_g) does not generate frames on
    // scRGB FP16 SwapChains; automatically route HDR + FG to HDR10 PQ (10-bit Rec.2020)
    // so the user gets full 1200-nit Native HDR AND full 2x-6x Frame Generation!
    auto resolveSwapHdrMode = [&](const ipc::ModSettingsBlock& s) -> ipc::HdrOutputMode {
        auto m = static_cast<ipc::HdrOutputMode>(s.hdr.outputMode);
        const bool fgOn = (static_cast<ipc::FrameGenMode>(s.frameGenMode) != ipc::FrameGenMode::Off) &&
                          streamline_.Caps().dlssgSupported;
        if (m == ipc::HdrOutputMode::scRGB_FP16 && fgOn) {
            static bool s_loggedScrgbRedirect = false;
            if (!s_loggedScrgbRedirect) {
                s_loggedScrgbRedirect = true;
                G2_LOG_INFO("scRGB FP16 does not support DLSS Frame Generation; routing HDR output to HDR10 PQ (10-bit Rec.2020) while FG is enabled.");
            }
            return ipc::HdrOutputMode::HDR10_PQ;
        }
        return m;
    };

    if (!CreateOrRecreateSwapChain(
            surfDesc.outputWidth,
            surfDesc.outputHeight,
            resolveSwapHdrMode(settings),
            settings.hdr)) {
        outTelemetry.hostStatus = static_cast<uint32_t>(ipc::HostStatus::Error);
        return false;
    }

    if (!OpenSharedResources(sessionPrefix, surfDesc)) {
        outTelemetry.hostStatus = static_cast<uint32_t>(ipc::HostStatus::Error);
        return false;
    }

    uint32_t optW = surfDesc.outputWidth;
    uint32_t optH = surfDesc.outputHeight;
    streamline_.QueryOptimalDlssResolution(
        static_cast<ipc::DlssMode>(settings.dlssMode),
        surfDesc.outputWidth, surfDesc.outputHeight,
        optW, optH);

    const auto& caps = streamline_.Caps();
    outTelemetry.hostStatus = static_cast<uint32_t>(ipc::HostStatus::Running);
    outTelemetry.streamlineInitialized = caps.initialized ? 1u : 0u;
    outTelemetry.dlssSupported = caps.dlssSupported ? 1u : 0u;
    outTelemetry.dlssgSupported = caps.dlssgSupported ? 1u : 0u;
    outTelemetry.dlssgMaxGeneratedFrames = caps.dlssgMaxGeneratedFrames;
    outTelemetry.reflexSupported = caps.reflexSupported ? 1u : 0u;
    outTelemetry.pclSupported = caps.pclSupported ? 1u : 0u;
    outTelemetry.activeHdrMode = static_cast<uint32_t>(activeHdrMode_);
    outTelemetry.monitorSupportsHdr = monitorSupportsHdr_ ? 1u : 0u;
    outTelemetry.optimalRenderWidth = optW;
    outTelemetry.optimalRenderHeight = optH;
    outTelemetry.activeOutputWidth = outputWidth_;
    outTelemetry.activeOutputHeight = outputHeight_;
    outTelemetry.displayMaxLuminanceNits = displayMaxLuminanceNits_;
    return true;
}

void D3D12Renderer::BeginFrame(
    uint64_t frameIndex,
    const ipc::ModSettingsBlock& settings,
    bool gameFocused,
    ipc::TelemetryBlock& outTelemetry) {
    PumpWindowMessages();
    SyncPresentWindowToGame(gameHwnd_, gameFocused);
    if (outputWidth_ >= 64 && outputHeight_ >= 64) {
        uint32_t optW = outputWidth_;
        uint32_t optH = outputHeight_;
        streamline_.QueryOptimalDlssResolution(
            static_cast<ipc::DlssMode>(settings.dlssMode),
            outputWidth_, outputHeight_, optW, optH);
        outTelemetry.optimalRenderWidth = optW;
        outTelemetry.optimalRenderHeight = optH;
    }
    streamline_.BeginFrame(frameIndex, settings, gameFocused);
}

bool D3D12Renderer::RenderAndPresent(
    uint32_t ringSlot,
    uint64_t frameFenceValue,
    const ipc::FrameCameraData& camera,
    const ipc::ModSettingsBlock& settings,
    bool gameFocused,
    ipc::TelemetryBlock& outTelemetry) {
    if (!device_ || !swapChain_ || !sharedFence_) {
        return false;
    }

    // Handle live HDR output mode switch (F6) and automatic scRGB -> HDR10 PQ routing when FG is enabled
    ipc::HdrOutputMode requestedHdr = static_cast<ipc::HdrOutputMode>(settings.hdr.outputMode);
    const bool fgOn = (static_cast<ipc::FrameGenMode>(settings.frameGenMode) != ipc::FrameGenMode::Off) &&
                      streamline_.Caps().dlssgSupported;
    if (requestedHdr == ipc::HdrOutputMode::scRGB_FP16 && fgOn) {
        requestedHdr = ipc::HdrOutputMode::HDR10_PQ;
    }
    if ((requestedHdr == ipc::HdrOutputMode::Off_SDR && activeHdrMode_ != ipc::HdrOutputMode::Off_SDR) ||
        (requestedHdr != ipc::HdrOutputMode::Off_SDR && monitorSupportsHdr_ && requestedHdr != activeHdrMode_)) {
        CreateOrRecreateSwapChain(outputWidth_, outputHeight_, requestedHdr, settings.hdr);
    } else if (activeHdrMode_ == ipc::HdrOutputMode::HDR10_PQ) {
        ApplyHdrMetadata(settings.hdr);
    }

    // Query optimal render size in case user changed DLSS mode via F5
    uint32_t optW = outputWidth_;
    uint32_t optH = outputHeight_;
    streamline_.QueryOptimalDlssResolution(
        static_cast<ipc::DlssMode>(settings.dlssMode),
        outputWidth_, outputHeight_, optW, optH);
    outTelemetry.optimalRenderWidth = optW;
    outTelemetry.optimalRenderHeight = optH;

    streamline_.MarkSimulationEnd();
    streamline_.MarkRenderSubmitStart();

    // GPU-side wait on 32-bit GD3D11 shared fence (zero CPU stall!)
    if (frameFenceValue > 0) {
        commandQueue_->Wait(sharedFence_.Get(), frameFenceValue);
    }

    const auto hostCpuStart = std::chrono::steady_clock::now();
    const uint32_t bbIdx = swapChain_->GetCurrentBackBufferIndex();
    if (internalFence_->GetCompletedValue() < frameFenceValues_[bbIdx]) {
        internalFence_->SetEventOnCompletion(frameFenceValues_[bbIdx], internalFenceEvent_);
        WaitForSingleObject(internalFenceEvent_, 1000);
    }

    // Read back completed GPU timestamps for this backbuffer slot (zero stall: fence already completed!)
    if (timestampHeap_ && timestampReadback_ && gpuTimestampFreq_ > 0 && timestampSlotValid_[bbIdx]) {
        const size_t baseIdx = static_cast<size_t>(bbIdx) * kTimestampsPerFrame;
        D3D12_RANGE readRange{ baseIdx * sizeof(uint64_t), (baseIdx + kTimestampsPerFrame) * sizeof(uint64_t) };
        uint64_t* mapped = nullptr;
        if (SUCCEEDED(timestampReadback_->Map(0, &readRange, reinterpret_cast<void**>(&mapped))) && mapped) {
            const uint64_t t0 = mapped[baseIdx + 0];
            const uint64_t t1 = mapped[baseIdx + 1];
            const uint64_t t2 = mapped[baseIdx + 2];
            const uint64_t t3 = mapped[baseIdx + 3];
            D3D12_RANGE emptyWrite{ 0, 0 };
            timestampReadback_->Unmap(0, &emptyWrite);

            const double tickToMs = 1000.0 / static_cast<double>(gpuTimestampFreq_);
            if (t3 >= t0 && t1 >= t0 && t2 >= t1 && t3 >= t2) {
                const float dlssMs  = static_cast<float>((t1 - t0) * tickToMs);
                const float hdrMs   = static_cast<float>((t2 - t1) * tickToMs);
                const float totalMs = static_cast<float>((t3 - t0) * tickToMs);
                smoothedDlssGpuMs_  = (smoothedDlssGpuMs_  <= 0.0f) ? dlssMs  : (smoothedDlssGpuMs_  * 0.85f + dlssMs  * 0.15f);
                smoothedHdrGpuMs_   = (smoothedHdrGpuMs_   <= 0.0f) ? hdrMs   : (smoothedHdrGpuMs_   * 0.85f + hdrMs   * 0.15f);
                smoothedTotalGpuMs_ = (smoothedTotalGpuMs_ <= 0.0f) ? totalMs : (smoothedTotalGpuMs_ * 0.85f + totalMs * 0.15f);
            }
        }
    }

    cmdAllocators_[bbIdx]->Reset();
    cmdList_->Reset(cmdAllocators_[bbIdx].Get(), nullptr);

    const UINT tsBase = bbIdx * kTimestampsPerFrame;
    if (timestampHeap_) {
        cmdList_->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 0);
    }

    auto& slot = importedSlots_[ringSlot % ipc::kRingBufferCount];
    ID3D12Resource* curDlssOut = dlssOutputColor_[bbIdx % kSwapBufferCount].Get();
    Microsoft::WRL::ComPtr<ID3D12Resource> backbuffer;
    if (FAILED(swapChain_->GetBuffer(bbIdx, IID_PPV_ARGS(&backbuffer)))) {
        cmdList_->Close();
        return false;
    }

    // 1. Advance DLSS-G flush/reset state machine and upload common Streamline camera constants
    const bool fgForceReset = streamline_.AdvanceFrameGenState(settings, gameFocused);
    const bool dlssOrFgRequested =
        (static_cast<ipc::DlssMode>(settings.dlssMode) != ipc::DlssMode::Off) ||
        (static_cast<ipc::FrameGenMode>(settings.frameGenMode) != ipc::FrameGenMode::Off) ||
        fgForceReset;
    streamline_.SetFrameConstants(camera, dlssOrFgRequested, fgForceReset);

    // Transition imported textures to NON_PIXEL_SHADER_RESOURCE
    D3D12_RESOURCE_BARRIER preBarriers[4] = {
        TransitionBarrier(slot.colorTex.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        TransitionBarrier(slot.depthTex.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        TransitionBarrier(slot.mvecTex.Get(),  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        TransitionBarrier(slot.uiTex.Get(),    D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
    };
    cmdList_->ResourceBarrier(4, preBarriers);

    // 2. Evaluate DLSS Super Resolution (renderW x renderH -> outputW x outputH linear FP16)
    bool usedDlssOutput = false;
    if (static_cast<ipc::DlssMode>(settings.dlssMode) != ipc::DlssMode::Off && streamline_.Caps().dlssSupported) {
        auto bOutUav = TransitionBarrier(curDlssOut, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmdList_->ResourceBarrier(1, &bOutUav);

        usedDlssOutput = streamline_.EvaluateDlssSuperResolution(
            cmdList_.Get(),
            settings,
            slot.colorTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            curDlssOut,          D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            slot.depthTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            slot.mvecTex.Get(),  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            renderWidth_, renderHeight_,
            outputWidth_, outputHeight_);

        auto bOutSrv = TransitionBarrier(curDlssOut, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        cmdList_->ResourceBarrier(1, &bOutSrv);
    }
    if (timestampHeap_) {
        cmdList_->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 1);
    }

    // 3. Native HDR Mastering & UI Compositing Compute Shader (scRGB FP16 / HDR10 PQ / SDR)
    D3D12_RESOURCE_BARRIER hdrPre[2] = {
        TransitionBarrier(hudlessHdrTex_.Get(),     D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        TransitionBarrier(finalCompositeTex_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
    };
    cmdList_->ResourceBarrier(2, hdrPre);

    RebuildDescriptorsForSlot(bbIdx, ringSlot, usedDlssOutput);

    D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = srvUavHeap_->GetGPUDescriptorHandleForHeapStart();
    const uint64_t frameBaseOffset = static_cast<uint64_t>(bbIdx % kSwapBufferCount) * 4ull * srvUavDescriptorSize_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvHandle{ gpuBase.ptr + frameBaseOffset };
    D3D12_GPU_DESCRIPTOR_HANDLE uavHandle{ gpuBase.ptr + frameBaseOffset + 2ull * srvUavDescriptorSize_ };

    const ipc::HdrConfigBlock effectiveHdr = ResolveEffectiveHdrConfig(settings.hdr);

    hdrPipeline_.Dispatch(
        cmdList_.Get(),
        srvUavHeap_.Get(),
        srvHandle,
        uavHandle,
        outputWidth_,
        outputHeight_,
        effectiveHdr,
        activeHdrMode_,
        camera.hasUiTexture != 0);

    D3D12_RESOURCE_BARRIER uavBarriers[2] = {
        UavBarrier(hudlessHdrTex_.Get()),
        UavBarrier(finalCompositeTex_.Get()),
    };
    cmdList_->ResourceBarrier(2, uavBarriers);

    // 4. Copy Final Composited HDR Output -> SwapChain Backbuffer
    D3D12_RESOURCE_BARRIER copyPre[3] = {
        TransitionBarrier(hudlessHdrTex_.Get(),     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        TransitionBarrier(finalCompositeTex_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE),
        TransitionBarrier(backbuffer.Get(),         D3D12_RESOURCE_STATE_PRESENT,          D3D12_RESOURCE_STATE_COPY_DEST),
    };
    cmdList_->ResourceBarrier(3, copyPre);

    cmdList_->CopyResource(backbuffer.Get(), finalCompositeTex_.Get());

    auto bbPresent = TransitionBarrier(backbuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    cmdList_->ResourceBarrier(1, &bbPresent);
    if (timestampHeap_) {
        cmdList_->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 2);
    }

    // 5. Tag HUD-less HDR, UI, Depth, Motion Vectors for DLSS Frame Generation (sl.dlss_g)
    streamline_.PrepareFrameGeneration(
        cmdList_.Get(),
        settings,
        slot.depthTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        slot.mvecTex.Get(),  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        hudlessHdrTex_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        (camera.hasUiTexture != 0) ? slot.uiTex.Get() : nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        renderWidth_, renderHeight_,
        outputWidth_, outputHeight_,
        swapFormat_,
        kSwapBufferCount,
        gameFocused);

    // Return resources to COMMON for next frame's clean state tracking
    std::vector<D3D12_RESOURCE_BARRIER> postBarriers = {
        TransitionBarrier(slot.colorTex.Get(),      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        TransitionBarrier(slot.depthTex.Get(),      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        TransitionBarrier(slot.mvecTex.Get(),       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        TransitionBarrier(slot.uiTex.Get(),         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        TransitionBarrier(hudlessHdrTex_.Get(),     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
        TransitionBarrier(finalCompositeTex_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,               D3D12_RESOURCE_STATE_COMMON),
    };
    if (usedDlssOutput) {
        postBarriers.push_back(TransitionBarrier(curDlssOut, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON));
    }
    cmdList_->ResourceBarrier(static_cast<UINT>(postBarriers.size()), postBarriers.data());

    if (timestampHeap_ && timestampReadback_) {
        cmdList_->EndQuery(timestampHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, tsBase + 3);
        cmdList_->ResolveQueryData(
            timestampHeap_.Get(),
            D3D12_QUERY_TYPE_TIMESTAMP,
            tsBase,
            kTimestampsPerFrame,
            timestampReadback_.Get(),
            static_cast<UINT64>(tsBase) * sizeof(uint64_t));
        timestampSlotValid_[bbIdx] = true;
    }

    cmdList_->Close();

    ID3D12CommandList* lists[1] = { cmdList_.Get() };
    commandQueue_->ExecuteCommandLists(1, lists);
    streamline_.MarkRenderSubmitEnd();

    // 6. Present (Streamline intercepts Present and injects DLSS Frame Generation / MFG frames!)
    hasPresentedFrame_ = true;
    SyncPresentWindowToGame(gameHwnd_, gameFocused);
    streamline_.MarkPresentStart();
    const UINT syncInterval = settings.vsyncEnabled ? 1u : 0u;
    const UINT presentFlags = (!settings.vsyncEnabled && settings.allowTearing && tearingSupported_)
        ? DXGI_PRESENT_ALLOW_TEARING
        : 0u;
    swapChain_->Present(syncInterval, presentFlags);
    streamline_.MarkPresentEnd();

    ++internalFenceValue_;
    commandQueue_->Signal(internalFence_.Get(), internalFenceValue_);
    frameFenceValues_[bbIdx] = internalFenceValue_;

    // Update live FPS & Telemetry
    ++framesSinceFpsSample_;
    const auto now = std::chrono::steady_clock::now();
    const double elapsedSec = std::chrono::duration<double>(now - lastFpsTime_).count();
    if (elapsedSec >= 0.25) {
        const float instantFps = static_cast<float>(framesSinceFpsSample_ / elapsedSec);
        smoothedNativeFps_ = (smoothedNativeFps_ <= 0.0f) ? instantFps : (smoothedNativeFps_ * 0.7f + instantFps * 0.3f);
        framesSinceFpsSample_ = 0;
        lastFpsTime_ = now;
    }

    const auto& caps = streamline_.Caps();
    outTelemetry.dlssActive = caps.dlssActive ? 1u : 0u;
    outTelemetry.dlssgActive = caps.dlssgActive ? 1u : 0u;
    outTelemetry.dlssgActiveMultiplier = caps.dlssgActiveMultiplier;
    outTelemetry.dlssgMaxGeneratedFrames = caps.dlssgMaxGeneratedFrames;
    outTelemetry.activeHdrMode = static_cast<uint32_t>(activeHdrMode_);
    outTelemetry.nativeFps = smoothedNativeFps_;
    outTelemetry.presentedFps = smoothedNativeFps_ * static_cast<float>(std::max(1u, caps.dlssgActiveMultiplier));
    outTelemetry.pcLatencyMs = streamline_.QueryAveragePcLatencyMs();

    static bool s_loggedFirstPresent = false;
    if (!s_loggedFirstPresent) {
        s_loggedFirstPresent = true;
        G2_LOG_INFO("First frame presented! render=%ux%u -> output=%ux%u, DLSS=%u, DLSS-G=%u (%ux), HDR=%u",
            renderWidth_, renderHeight_, outputWidth_, outputHeight_,
            outTelemetry.dlssActive, outTelemetry.dlssgActive, outTelemetry.dlssgActiveMultiplier,
            outTelemetry.activeHdrMode);
    }

    const auto hostCpuEnd = std::chrono::steady_clock::now();
    const float hostCpuMs = static_cast<float>(std::chrono::duration<double, std::milli>(hostCpuEnd - hostCpuStart).count());
    smoothedHostCpuMs_ = (smoothedHostCpuMs_ <= 0.0f) ? hostCpuMs : (smoothedHostCpuMs_ * 0.85f + hostCpuMs * 0.15f);

    // Log settled FPS + exact GPU/CPU stage timing once after each DLSS/Model/FG mode change
    static uint32_t s_lastPerfKey = 0xFFFFFFFFu;
    static uint32_t s_perfCountdown = 0;
    const uint32_t perfKey = (settings.dlssMode & 0xFu) |
                             ((settings.dlssPreset & 0xFu) << 4) |
                             ((settings.frameGenMode & 0xFu) << 8) |
                             ((renderWidth_ & 0xFFFFu) << 12);
    if (perfKey != s_lastPerfKey) {
        s_lastPerfKey = perfKey;
        s_perfCountdown = 90;
    } else if (s_perfCountdown > 0 && --s_perfCountdown == 0) {
        const char modelChar = (settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetK)) ? 'K'
                             : (settings.dlssPreset == static_cast<uint32_t>(ipc::DlssPreset::PresetL)) ? 'L'
                             : 'M';
        G2_LOG_INFO("[Perf] DLSS=%u(%c) (%ux%u -> %ux%u) FG=%u(%ux) -> Native=%.1f FPS, Presented=%.1f FPS, PCL=%.1f ms | DLSS_GPU=%.2fms HDR_GPU=%.2fms HostGPU=%.2fms HostCPU=%.2fms",
            settings.dlssMode, modelChar, renderWidth_, renderHeight_, outputWidth_, outputHeight_,
            outTelemetry.dlssgActive, outTelemetry.dlssgActiveMultiplier,
            outTelemetry.nativeFps, outTelemetry.presentedFps, outTelemetry.pcLatencyMs,
            smoothedDlssGpuMs_, smoothedHdrGpuMs_, smoothedTotalGpuMs_, smoothedHostCpuMs_);
    }

    return true;
}

void D3D12Renderer::PumpWindowMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

} // namespace g2dlss::host64
