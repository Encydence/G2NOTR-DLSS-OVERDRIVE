#include "host64/d3d12_renderer.h"
#include "host64/osd_overlay.h"
#include "shared/config.h"
#include "shared/ipc_names.h"
#include "shared/ipc_protocol.h"
#include "shared/logger.h"

#include <Windows.h>
#include <shellapi.h>
#include <string>

namespace {

std::wstring GetExeDirectory() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring full(path);
    const size_t slash = full.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? full.substr(0, slash) : L".";
}

bool ParseCommandLine(std::wstring& outSession, DWORD& outParentPid) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return false;
    }

    for (int i = 1; i + 1 < argc; ++i) {
        if (wcscmp(argv[i], L"--session") == 0) {
            outSession = argv[++i];
        } else if (wcscmp(argv[i], L"--parent") == 0) {
            outParentPid = static_cast<DWORD>(_wtoi(argv[++i]));
        }
    }
    LocalFree(argv);
    return !outSession.empty();
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const std::wstring hostDir = GetExeDirectory();
    g2dlss::Logger::Instance().Initialize(hostDir + L"\\G2NOTR_DLSS_Host64.log", "Overdrive64", g2dlss::LogLevel::Info);
    g2dlss::ConfigManager::Instance().Load(hostDir + L"\\G2NOTR_DLSS_OVERDRIVE.ini");

    std::wstring sessionPrefix;
    DWORD parentPid = 0;
    if (!ParseCommandLine(sessionPrefix, parentPid)) {
        G2_LOG_ERROR("G2_DLSS_Host64.exe must be launched by G2_DLSS_Bridge32.dll with --session <prefix> --parent <pid>");
        return 1;
    }

    G2_LOG_INFO("Starting 64-bit Streamline & HDR Host (session=%ls, parentPid=%lu)",
        sessionPrefix.c_str(), parentPid);

    HANDLE parentHandle = parentPid ? OpenProcess(SYNCHRONIZE, FALSE, parentPid) : nullptr;

    const std::wstring shmName = g2dlss::ipc::MakeSharedMemoryName(sessionPrefix);
    const std::wstring clientEvtName = g2dlss::ipc::MakeClientReadyEventName(sessionPrefix);
    const std::wstring hostEvtName = g2dlss::ipc::MakeHostAckEventName(sessionPrefix);

    HANDLE shmHandle = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, shmName.c_str());
    if (!shmHandle) {
        G2_LOG_ERROR("OpenFileMappingW(%ls) failed: err=%lu", shmName.c_str(), GetLastError());
        return 2;
    }

    auto* shm = static_cast<g2dlss::ipc::SharedMemoryBlock*>(
        MapViewOfFile(shmHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(g2dlss::ipc::SharedMemoryBlock)));
    if (!shm || shm->magic != g2dlss::ipc::kProtocolMagic || shm->version != g2dlss::ipc::kProtocolVersion) {
        G2_LOG_ERROR("Invalid SharedMemoryBlock header");
        CloseHandle(shmHandle);
        return 3;
    }

    HANDLE clientEvt = OpenEventW(SYNCHRONIZE, FALSE, clientEvtName.c_str());
    HANDLE hostEvt = OpenEventW(EVENT_MODIFY_STATE, FALSE, hostEvtName.c_str());
    if (!clientEvt || !hostEvt) {
        G2_LOG_ERROR("Failed to open IPC events");
        UnmapViewOfFile(shm);
        CloseHandle(shmHandle);
        return 4;
    }

    g2dlss::host64::D3D12Renderer renderer;
    g2dlss::host64::OsdOverlay osd;

    const auto& cfg = g2dlss::ConfigManager::Instance().Get();
    renderer.Initialize(hostDir, cfg.streamlineDir);
    osd.Initialize();

    shm->telemetry.hostStatus = static_cast<uint32_t>(g2dlss::ipc::HostStatus::Ready);
    SetEvent(hostEvt);

    uint32_t lastConfigRev = shm->configRevision;
    bool running = true;

    while (running) {
        HANDLE waitHandles[2] = { clientEvt, parentHandle };
        const DWORD waitCount = parentHandle ? 2u : 1u;
        const DWORD waitRes = WaitForMultipleObjects(waitCount, waitHandles, FALSE, 50);

        if (waitRes == WAIT_OBJECT_0 + 1) {
            G2_LOG_INFO("Parent Gothic2.exe exited; shutting down host cleanly.");
            break;
        }

        if (waitRes == WAIT_TIMEOUT) {
            renderer.PumpWindowMessages();
            continue;
        }

        if (waitRes != WAIT_OBJECT_0) {
            break;
        }

        if (shm->configRevision != lastConfigRev) {
            lastConfigRev = shm->configRevision;
            osd.NotifySettingsChanged(shm->toastMessage);
        }

        const auto cmd = static_cast<g2dlss::ipc::HostCommand>(shm->command);
        bool ackSentEarly = false;
        switch (cmd) {
            case g2dlss::ipc::HostCommand::Configure:
                renderer.Configure(sessionPrefix, shm->surface, shm->settings, shm->telemetry);
                osd.AttachOwner(renderer.GetPresentHwnd());
                osd.NotifySettingsChanged();
                break;

            case g2dlss::ipc::HostCommand::BeginFrame:
                renderer.BeginFrame(shm->frameIndex, shm->settings, shm->gameFocused != 0, shm->telemetry);
                break;

            case g2dlss::ipc::HostCommand::SubmitFrame: {
                // Pipelined Zero-Stall SubmitFrame:
                // Snapshot the small frame packet and immediately release Gothic2.exe's UI/input thread
                // BEFORE executing D3D12 Present + DLSS-G Flip Metering! Our triple-buffered WDDM ring
                // keeps slot N completely safe while Gothic2.exe pumps mouse/raw input smoothly.
                const uint32_t ringSlot        = shm->activeRingSlot;
                const uint64_t fenceValue      = shm->fenceValue;
                const auto     cameraSnap      = shm->camera;
                const auto     settingsSnap    = shm->settings;
                const bool     focusedSnap     = (shm->gameFocused != 0);
                const HWND     gameHwndSnap    = reinterpret_cast<HWND>(static_cast<uintptr_t>(shm->surface.gameHwnd));
                const uint32_t renderWSnap     = shm->surface.renderWidth;
                const uint32_t renderHSnap     = shm->surface.renderHeight;
                const uint32_t outputWSnap     = shm->surface.outputWidth;
                const uint32_t outputHSnap     = shm->surface.outputHeight;

                shm->ackSeq = shm->commandSeq;
                SetEvent(hostEvt);
                ackSentEarly = true;

                renderer.RenderAndPresent(
                    ringSlot,
                    fenceValue,
                    cameraSnap,
                    settingsSnap,
                    focusedSnap,
                    shm->telemetry);
                osd.Update(
                    gameHwndSnap,
                    settingsSnap,
                    shm->telemetry,
                    renderWSnap,
                    renderHSnap,
                    outputWSnap,
                    outputHSnap,
                    focusedSnap);
                break;
            }

            case g2dlss::ipc::HostCommand::Shutdown:
                G2_LOG_INFO("Received Shutdown command from Bridge32.");
                running = false;
                break;

            default:
                break;
        }

        if (!ackSentEarly) {
            shm->ackSeq = shm->commandSeq;
            SetEvent(hostEvt);
        }
    }

    osd.Shutdown();
    renderer.Shutdown();

    CloseHandle(clientEvt);
    CloseHandle(hostEvt);
    if (parentHandle) {
        CloseHandle(parentHandle);
    }
    UnmapViewOfFile(shm);
    CloseHandle(shmHandle);
    g2dlss::Logger::Instance().Shutdown();
    return 0;
}
