#pragma once

#include <cstdint>
#include <Windows.h>
#include <dxgi.h>

// ============================================================================
// NVIDIA Streamline SDK 2.7+ ABI Layer (64-bit Host)
//
// Enable -DUSE_OFFICIAL_STREAMLINE_SDK=ON in CMake (default in CI & build.ps1)
// to compile directly against NVIDIA-RTX/Streamline official headers.
// Built-in fallback declarations mirror Streamline 2.7+ binary layouts for
// offline standalone builds.
// ============================================================================

#if defined(G2_USE_OFFICIAL_SL_HEADERS) && G2_USE_OFFICIAL_SL_HEADERS

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_reflex.h>
#include <sl_pcl.h>

#else // Fallback ABI-compatible declarations (Streamline 2.7+)

namespace sl {

using Feature = uint32_t;
constexpr Feature kFeatureDLSS     = 0;
constexpr Feature kFeatureNRD      = 1;
constexpr Feature kFeatureNIS      = 2;
constexpr Feature kFeatureReflex   = 3;
constexpr Feature kFeaturePCL      = 4;
constexpr Feature kFeatureDeepDVC  = 5;
constexpr Feature kFeatureLatewarp = 6;
constexpr Feature kFeatureDLSS_G   = 1000;
constexpr Feature kFeatureCommon   = 0xffffffffu;

constexpr uint64_t kSDKVersion = 0x0002000700000000ull;

enum class Result : int32_t {
    eOk = 0,
    eErrorIO,
    eErrorDriverOutOfDate,
    eErrorOSOutOfDate,
    eErrorOSDisabledHWS,
    eErrorDeviceNotCreated,
    eErrorNoSupportedAdapterFound,
    eErrorAdapterNotSupported,
    eErrorNoPlugins,
    eErrorVulkanAPI,
    eErrorDXGIAPI,
    eErrorD3DAPI,
    eErrorNRDAPI,
    eErrorNVAPI,
    eErrorReflexAPI,
    eErrorNGXFailed,
    eErrorJSONParsing,
    eErrorMissingProxy,
    eErrorMissingResourceState,
    eErrorInvalidIntegration,
    eErrorMissingInputParameter,
    eErrorNotInitialized,
    eErrorComputeFailed,
    eErrorInitNotCalled,
    eErrorExceptionHandler,
    eErrorInvalidParameter,
    eErrorMissingConstants,
    eErrorDuplicatedConstants,
    eErrorMissingOrInvalidAPI,
    eErrorCommonConstantsMissing,
    eErrorUnsupportedInterface,
    eErrorFeatureMissing,
    eErrorFeatureNotSupported,
    eErrorFeatureMissingHooks,
    eErrorFeatureFailedToLoad,
    eErrorFeatureWrongPriority,
    eErrorFeatureMissingDependency,
    eErrorFeatureManagerInvalidState,
    eErrorInvalidState,
    eWarnOutOfVRAM,
};

struct StructType {
    unsigned long data1;
    unsigned short data2;
    unsigned short data3;
    unsigned char data4[8];
};

struct BaseStructure {
    BaseStructure* next = nullptr;
    StructType structType{};
    size_t structVersion = 0;

    BaseStructure(StructType t, size_t v) : structType(t), structVersion(v) {}
};

enum class Boolean : uint8_t {
    eFalse   = 0,
    eTrue    = 1,
    eInvalid = 2,
};

enum class LogType : uint32_t {
    eWarn  = 0,
    eError = 1,
    eCount
};

enum class LogLevel : uint32_t {
    eOff     = 0,
    eDefault = 1,
    eVerbose = 2,
    eCount
};

enum class RenderAPI : uint32_t {
    eD3D11  = 0,
    eD3D12  = 1,
    eVulkan = 2,
    eCount
};

enum class EngineType : uint32_t {
    eCustom = 0,
    eUnreal = 1,
    eUnity  = 2,
    eCount
};

enum class PreferenceFlags : uint64_t {
    eDisableCLStateTracking       = 1ull << 0,
    eDisableDebugText             = 1ull << 1,
    eUseManualHooking             = 1ull << 2,
    eAllowOTA                     = 1ull << 3,
    eBypassFenceSync              = 1ull << 4,
    eLoadDownloadedPlugins        = 1ull << 5,
    eUseFrameBasedResourceTagging = 1ull << 6,
};

using PFun_LogMessageCallback = void (*)(LogType type, const char* msg);

struct Preferences {
    bool showConsole = false;
    LogLevel logLevel = LogLevel::eDefault;
    const wchar_t** pathsToPlugins = nullptr;
    uint32_t numPathsToPlugins = 0;
    const wchar_t* pathToLogsAndData = nullptr;
    void* (*allocateCallback)(const void*, void*) = nullptr;
    void (*releaseCallback)(void*, void*) = nullptr;
    PFun_LogMessageCallback logMessageCallback = nullptr;
    PreferenceFlags flags = static_cast<PreferenceFlags>(0);
    const Feature* featuresToLoad = nullptr;
    uint32_t numFeaturesToLoad = 0;
    uint32_t applicationId = 0;
    EngineType engine = EngineType::eCustom;
    const char* engineVersion = nullptr;
    const char* projectId = nullptr;
    RenderAPI renderAPI = RenderAPI::eD3D12;
};

struct AdapterInfo {
    uint8_t* deviceLUID = nullptr;
    uint32_t deviceLUIDSizeInBytes = 0;
    void* vkPhysicalDevice = nullptr;
};

struct FrameToken {
    virtual operator uint32_t() const = 0;
};

struct ViewportHandle : public BaseStructure {
    static constexpr StructType s_structType = {0x171b6435, 0x9b3c, 0x4fc8, {0x99, 0x94, 0xfb, 0xe5, 0x25, 0x69, 0xaa, 0xa4}};
    ViewportHandle(uint32_t v = 0) : BaseStructure(s_structType, 1), value(v) {}
    uint32_t value = 0;
};

struct float2 { float x = 0.0f, y = 0.0f; };
struct float3 { float x = 0.0f, y = 0.0f, z = 0.0f; };
struct float4 { float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f; };
struct float4x4 { float4 row[4]{}; };

struct Extent {
    uint32_t top = 0;
    uint32_t left = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct Constants : public BaseStructure {
    static constexpr StructType s_structType = {0xdcd35ad7, 0x4bde, 0x4432, {0xac, 0x93, 0x27, 0x3b, 0x87, 0x16, 0x47, 0x06}};
    Constants() : BaseStructure(s_structType, 2) {}

    float4x4 cameraViewToClip{};
    float4x4 clipToCameraView{};
    float4x4 clipToLensClip{};
    float4x4 clipToPrevClip{};
    float4x4 prevClipToClip{};

    float2 jitterOffset{};
    float2 mvecScale{1.0f, 1.0f};
    float2 cameraPinholeOffset{};
    float3 cameraPos{};
    float3 cameraUp{0.0f, 1.0f, 0.0f};
    float3 cameraRight{1.0f, 0.0f, 0.0f};
    float3 cameraFwd{0.0f, 0.0f, 1.0f};

    float cameraNear = 0.25f;
    float cameraFar = 100000.0f;
    float cameraFOV = 1.134f;
    float cameraAspectRatio = 16.0f / 9.0f;
    float motionVectorsInvalidValue = 0.0f;

    Boolean depthInverted = Boolean::eFalse;
    Boolean cameraMotionIncluded = Boolean::eTrue;
    Boolean motionVectors3D = Boolean::eFalse;
    Boolean reset = Boolean::eFalse;
    Boolean orthographicProjection = Boolean::eFalse;
    Boolean motionVectorsDilated = Boolean::eFalse;
    Boolean motionVectorsJittered = Boolean::eFalse;
    float minRelativeLinearDepthObjectSeparation = 40.0f;
};

using BufferType = uint32_t;
constexpr BufferType kBufferTypeDepth                  = 0;
constexpr BufferType kBufferTypeMotionVectors          = 1;
constexpr BufferType kBufferTypeHUDLessColor           = 2;
constexpr BufferType kBufferTypeScalingInputColor      = 3;
constexpr BufferType kBufferTypeScalingOutputColor     = 4;
constexpr BufferType kBufferTypeExposure               = 6;
constexpr BufferType kBufferTypeUIColorAndAlpha        = 8;
constexpr BufferType kBufferTypeBackbuffer             = 12;

enum class ResourceType : uint8_t {
    eTex2d = 0,
    eBuffer = 1,
    eCommandQueue = 2,
    eCommandBuffer = 3,
    eCommandPool = 4,
    eFence = 5,
    eSwapchain = 6,
    eHostFence = 7,
    eCount
};

enum class ResourceLifecycle : uint32_t {
    eOnlyValidNow       = 0,
    eValidUntilPresent  = 1,
    eValidUntilEvaluate = 2,
};

struct Resource : public BaseStructure {
    static constexpr StructType s_structType = {0x3a9d70cf, 0x2418, 0x4b72, {0x83, 0x91, 0x13, 0xf8, 0x72, 0x1c, 0x72, 0x61}};
    Resource(ResourceType t = ResourceType::eTex2d, void* n = nullptr, uint32_t st = 0)
        : BaseStructure(s_structType, 1), type(t), native(n), state(st) {}

    ResourceType type = ResourceType::eTex2d;
    void* native = nullptr;
    void* memory = nullptr;
    void* view = nullptr;
    uint32_t state = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t nativeFormat = 0;
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    uint64_t virtualAddress = 0;
    uint64_t sizeInBytes = 0;
    uint32_t flags = 0;
    uint32_t usage = 0;
    uint32_t reserved = 0;
};

struct ResourceTag : public BaseStructure {
    static constexpr StructType s_structType = {0x4c6a5aad, 0xb445, 0x496c, {0x87, 0xff, 0x1a, 0xf3, 0x84, 0x5b, 0xe6, 0xc3}};
    ResourceTag(Resource* r, BufferType t, ResourceLifecycle l, const Extent* e = nullptr)
        : BaseStructure(s_structType, 1), resource(r), type(t), lifecycle(l) {
        if (e) extent = *e;
    }
    Resource* resource = nullptr;
    BufferType type = 0;
    ResourceLifecycle lifecycle = ResourceLifecycle::eOnlyValidNow;
    Extent extent{};
};

// --- DLSS Super Resolution (sl.dlss) ---

enum class DLSSMode : uint32_t {
    eOff              = 0,
    eMaxPerformance   = 1,
    eBalanced         = 2,
    eMaxQuality       = 3,
    eUltraPerformance = 4,
    eUltraQuality     = 5,
    eDLAA             = 6,
    eCount
};

enum class DLSSPreset : uint32_t {
    eDefault = 0,
    ePresetA = 1,
    ePresetB = 2,
    ePresetC = 3,
    ePresetD = 4,
    ePresetE = 5,
    ePresetF = 6,
    ePresetG = 7,
    ePresetH = 8,
    ePresetI = 9,
    ePresetJ = 10,
    ePresetK = 11,
    ePresetL = 12,
    ePresetM = 13,
};

struct DLSSOptions : public BaseStructure {
    static constexpr StructType s_structType = {0x6ac826e4, 0x4c61, 0x4101, {0xa9, 0x2d, 0x63, 0x8d, 0x42, 0x10, 0x57, 0xb8}};
    DLSSOptions() : BaseStructure(s_structType, 3) {}

    DLSSMode mode = DLSSMode::eOff;
    uint32_t outputWidth = 0;
    uint32_t outputHeight = 0;
    float sharpness = 0.0f;
    float preExposure = 1.0f;
    float exposureScale = 1.0f;
    Boolean colorBuffersHDR = Boolean::eTrue;
    Boolean indicatorInvertAxisX = Boolean::eFalse;
    Boolean indicatorInvertAxisY = Boolean::eFalse;

    DLSSPreset dlaaPreset             = DLSSPreset::eDefault;
    DLSSPreset qualityPreset          = DLSSPreset::eDefault;
    DLSSPreset balancedPreset         = DLSSPreset::eDefault;
    DLSSPreset performancePreset      = DLSSPreset::eDefault;
    DLSSPreset ultraPerformancePreset = DLSSPreset::eDefault;
    DLSSPreset ultraQualityPreset     = DLSSPreset::eDefault;

    Boolean useAutoExposure = Boolean::eTrue;
    Boolean alphaUpscalingEnabled = Boolean::eFalse;
};

struct DLSSOptimalSettings : public BaseStructure {
    static constexpr StructType s_structType = {0xef1d0957, 0xfd58, 0x4df7, {0xb5, 0x04, 0x8b, 0x69, 0xd8, 0xaa, 0x6b, 0x76}};
    DLSSOptimalSettings() : BaseStructure(s_structType, 1) {}

    uint32_t optimalRenderWidth = 0;
    uint32_t optimalRenderHeight = 0;
    float optimalSharpness = 0.0f;
    uint32_t renderWidthMin = 0;
    uint32_t renderHeightMin = 0;
    uint32_t renderWidthMax = 0;
    uint32_t renderHeightMax = 0;
};

// --- DLSS-G (Frame Generation / Multi-Frame Generation) ---

enum class DLSSGMode : uint32_t {
    eOff     = 0,
    eOn      = 1,
    eAuto    = 2,
    eDynamic = 3,
    eCount
};

enum class DLSSGFlags : uint32_t {
    eShowOnlyInterpolatedFrame     = 1 << 0,
    eDynamicResolutionEnabled      = 1 << 1,
    eRequestVRAMEstimate           = 1 << 2,
    eRetainResourcesWhenOff        = 1 << 3,
    eEnableFullscreenMenuDetection = 1 << 4,
};

enum class DLSSGStatus : uint32_t {
    eOk                             = 0,
    eFailCommonConstantsInvalid     = 1 << 0,
    eFailReflexNotDetectedAtRuntime = 1 << 1,
    eFailHDRFormatNotSupported      = 1 << 2,
    eFailCommonConstantsMissing     = 1 << 3,
    eFailFeatureInvalid             = 1 << 4,
};

struct DLSSGOptions : public BaseStructure {
    static constexpr StructType s_structType = {0xfac5f1cb, 0x2dfd, 0x4f36, {0xa1, 0xe6, 0x3a, 0x9e, 0xa8, 0xbc, 0x92, 0x45}};
    DLSSGOptions() : BaseStructure(s_structType, 1) {}

    DLSSGMode mode = DLSSGMode::eOff;
    uint32_t numFramesToGenerate = 1;
    DLSSGFlags flags = static_cast<DLSSGFlags>(0);
    uint32_t dynamicResWidth = 0;
    uint32_t dynamicResHeight = 0;
    uint32_t numBackBuffers = 0;
    uint32_t mvecDepthWidth = 0;
    uint32_t mvecDepthHeight = 0;
    uint32_t colorWidth = 0;
    uint32_t colorHeight = 0;
    uint32_t colorBufferFormat = 0;
    uint32_t mvecBufferFormat = 0;
    uint32_t depthBufferFormat = 0;
    uint32_t hudLessBufferFormat = 0;
    uint32_t uiBufferFormat = 0;
    Boolean (*onErrorCallback)(const void*) = nullptr;
};

struct DLSSGState : public BaseStructure {
    static constexpr StructType s_structType = {0xcc8ac8e1, 0xa179, 0x44f5, {0x97, 0xfa, 0xe7, 0x41, 0x12, 0xf9, 0xbc, 0x61}};
    DLSSGState() : BaseStructure(s_structType, 1) {}

    uint64_t estimatedVRAMUsageInBytes = 0;
    DLSSGStatus status = DLSSGStatus::eOk;
    uint32_t minWidthOrHeight = 0;
    uint32_t numFramesActuallyPresented = 1;
    uint32_t numFramesToGenerateMax = 1;
    Boolean bIsVsyncSupportAvailable = Boolean::eFalse;
    void* inputsProcessingPace = nullptr;
};

// --- Reflex ---

enum class ReflexMode : uint32_t {
    eOff                 = 0,
    eLowLatency          = 1,
    eLowLatencyWithBoost = 2,
};

struct ReflexOptions : public BaseStructure {
    static constexpr StructType s_structType = {0xf03af81a, 0x6d0b, 0x4902, {0xa6, 0x51, 0xc4, 0x96, 0x5e, 0x21, 0x54, 0x34}};
    ReflexOptions() : BaseStructure(s_structType, 1) {}

    ReflexMode mode = ReflexMode::eOff;
    uint32_t frameLimitUs = 0;
    bool useMarkersToOptimize = false;
    uint16_t virtualKey = 0;
    uint32_t idThread = 0;
};

struct ReflexReport {
    uint64_t frameID = 0;
    uint64_t inputSampleTime = 0;
    uint64_t simStartTime = 0;
    uint64_t simEndTime = 0;
    uint64_t renderSubmitStartTime = 0;
    uint64_t renderSubmitEndTime = 0;
    uint64_t presentStartTime = 0;
    uint64_t presentEndTime = 0;
    uint64_t driverStartTime = 0;
    uint64_t driverEndTime = 0;
    uint64_t osRenderQueueStartTime = 0;
    uint64_t osRenderQueueEndTime = 0;
    uint64_t gpuRenderStartTime = 0;
    uint64_t gpuRenderEndTime = 0;
    uint32_t gpuActiveRenderTimeUs = 0;
    uint32_t gpuFrameTimeUs = 0;
};

struct ReflexState : public BaseStructure {
    static constexpr StructType s_structType = {0xf0bb5985, 0xdaf9, 0x4728, {0xb2, 0xfd, 0xae, 0x80, 0xa2, 0xbd, 0x79, 0x89}};
    ReflexState() : BaseStructure(s_structType, 1) {}

    bool lowLatencyAvailable = false;
    bool latencyReportAvailable = false;
    bool flashIndicatorDriverControlled = false;
    ReflexReport frameReport[64]{};
};

// --- PCL ---

enum class PCLMarker : uint32_t {
    eSimulationStart            = 0,
    eSimulationEnd              = 1,
    eRenderSubmitStart          = 2,
    eRenderSubmitEnd            = 3,
    ePresentStart               = 4,
    ePresentEnd                 = 5,
    eInputSample                = 6,
    eTriggerFlash               = 7,
    ePCLatencyPing              = 8,
    eOutOfBandRenderSubmitStart = 9,
    eOutOfBandRenderSubmitEnd   = 10,
    eOutOfBandPresentStart      = 11,
    eOutOfBandPresentEnd        = 12,
    eControllerInputSample      = 13,
    eDeltaTCalculation          = 14,
    eLateWarpPresentStart       = 15,
    eLateWarpPresentEnd         = 16,
};

} // namespace sl

#endif // G2_USE_OFFICIAL_SL_HEADERS
