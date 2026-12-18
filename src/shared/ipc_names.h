#pragma once

#include <cstdint>
#include <cwchar>
#include <string>

namespace g2dlss::ipc {

inline std::wstring MakeSessionPrefix(uint32_t clientPid) {
    return L"Local\\G2DLSS_" + std::to_wstring(clientPid);
}

inline std::wstring MakeSharedMemoryName(const std::wstring& prefix) {
    return prefix + L"_SHM";
}

inline std::wstring MakeClientReadyEventName(const std::wstring& prefix) {
    return prefix + L"_EVT_CLIENT";
}

inline std::wstring MakeHostAckEventName(const std::wstring& prefix) {
    return prefix + L"_EVT_HOST";
}

inline std::wstring MakeSharedFenceName(const std::wstring& prefix, uint32_t generationId) {
    return prefix + L"_FENCE_G" + std::to_wstring(generationId);
}

inline std::wstring MakeSharedTextureName(
    const std::wstring& prefix,
    const wchar_t* tag,
    uint32_t generationId,
    uint32_t slot) {
    return prefix + L"_TEX_" + tag + L"_G" + std::to_wstring(generationId) + L"_S" + std::to_wstring(slot);
}

} // namespace g2dlss::ipc
