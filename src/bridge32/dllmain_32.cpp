#include "g2_dlss_api.h"
#include "bridge32/bridge_core.h"

#include <Windows.h>

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g2dlss::bridge32::BridgeCore::Instance().SetModuleHandle(hModule);
    } else if (reason == DLL_PROCESS_DETACH) {
        g2dlss::bridge32::BridgeCore::Instance().Shutdown();
    }
    return TRUE;
}

extern "C" {

G2DLSS_API BOOL __cdecl G2DLSS_Initialize(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    HWND gameHwnd,
    uint32_t outputWidth,
    uint32_t outputHeight) {
    return g2dlss::bridge32::BridgeCore::Instance().Initialize(
        device, context, gameHwnd, outputWidth, outputHeight) ? TRUE : FALSE;
}

G2DLSS_API void __cdecl G2DLSS_Shutdown(void) {
    g2dlss::bridge32::BridgeCore::Instance().Shutdown();
}

G2DLSS_API BOOL __cdecl G2DLSS_Resize(uint32_t outputWidth, uint32_t outputHeight) {
    return g2dlss::bridge32::BridgeCore::Instance().Resize(outputWidth, outputHeight) ? TRUE : FALSE;
}

G2DLSS_API BOOL __cdecl G2DLSS_BeginFrame(
    uint64_t frameIndex,
    uint32_t* outRenderWidth,
    uint32_t* outRenderHeight,
    float* outJitterX,
    float* outJitterY) {
    return g2dlss::bridge32::BridgeCore::Instance().BeginFrame(
        frameIndex, outRenderWidth, outRenderHeight, outJitterX, outJitterY) ? TRUE : FALSE;
}

G2DLSS_API void __cdecl G2DLSS_ApplyProjectionJitter(
    float* projMatrixRowMajor16,
    uint32_t renderWidth,
    uint32_t renderHeight) {
    g2dlss::bridge32::BridgeCore::Instance().ApplyProjectionJitter(
        projMatrixRowMajor16, renderWidth, renderHeight);
}

G2DLSS_API BOOL __cdecl G2DLSS_SubmitFrame(const G2DLSS_FrameSubmitInfo* info) {
    return g2dlss::bridge32::BridgeCore::Instance().SubmitFrame(info) ? TRUE : FALSE;
}

G2DLSS_API BOOL __cdecl G2DLSS_GetTelemetry(G2DLSS_Telemetry* outTelemetry) {
    return g2dlss::bridge32::BridgeCore::Instance().GetTelemetry(outTelemetry) ? TRUE : FALSE;
}

G2DLSS_API BOOL __cdecl G2DLSS_GetMenuSettings(G2DLSS_MenuSettings* outSettings) {
    return g2dlss::bridge32::BridgeCore::Instance().GetMenuSettings(outSettings) ? TRUE : FALSE;
}

G2DLSS_API BOOL __cdecl G2DLSS_ApplyMenuSettings(const G2DLSS_MenuSettings* inSettings) {
    return g2dlss::bridge32::BridgeCore::Instance().ApplyMenuSettings(inSettings) ? TRUE : FALSE;
}

G2DLSS_API BOOL __cdecl G2DLSS_IsActive(void) {
    return g2dlss::bridge32::BridgeCore::Instance().IsActive() ? TRUE : FALSE;
}

} // extern "C"
