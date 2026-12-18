#include "bridge32/host_launcher.h"
#include "shared/ipc_names.h"
#include "shared/logger.h"

#include <cstring>
#include <cwchar>

namespace g2dlss::bridge32 {

namespace {

void SafeClose(HANDLE& h) {
    if (h && h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        h = nullptr;
    }
}

} // namespace

HostLauncher::~HostLauncher() {
    Stop();
}

bool HostLauncher::Start(const std::wstring& moduleDir, const std::wstring& hostExeName) {
    Stop();

    const DWORD clientPid = GetCurrentProcessId();
    sessionPrefix_ = ipc::MakeSessionPrefix(clientPid);

    const std::wstring shmName = ipc::MakeSharedMemoryName(sessionPrefix_);
    const std::wstring clientEvtName = ipc::MakeClientReadyEventName(sessionPrefix_);
    const std::wstring hostEvtName = ipc::MakeHostAckEventName(sessionPrefix_);

    shmHandle_ = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        nullptr,
        PAGE_READWRITE,
        0,
        static_cast<DWORD>(sizeof(ipc::SharedMemoryBlock)),
        shmName.c_str());
    if (!shmHandle_) {
        G2_LOG_ERROR("CreateFileMappingW(%ls) failed: err=%lu", shmName.c_str(), GetLastError());
        return false;
    }

    sharedMem_ = static_cast<ipc::SharedMemoryBlock*>(
        MapViewOfFile(shmHandle_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ipc::SharedMemoryBlock)));
    if (!sharedMem_) {
        G2_LOG_ERROR("MapViewOfFile failed: err=%lu", GetLastError());
        Stop();
        return false;
    }

    std::memset(sharedMem_, 0, sizeof(ipc::SharedMemoryBlock));
    sharedMem_->magic = ipc::kProtocolMagic;
    sharedMem_->version = ipc::kProtocolVersion;
    sharedMem_->clientPid = clientPid;
    wcsncpy_s(sharedMem_->sessionPrefix, sessionPrefix_.c_str(), _TRUNCATE);

    clientReadyEvent_ = CreateEventW(nullptr, FALSE, FALSE, clientEvtName.c_str());
    hostAckEvent_ = CreateEventW(nullptr, FALSE, FALSE, hostEvtName.c_str());
    if (!clientReadyEvent_ || !hostAckEvent_) {
        G2_LOG_ERROR("CreateEventW failed: err=%lu", GetLastError());
        Stop();
        return false;
    }

    // Create Job Object so G2_DLSS_Host64.exe is automatically terminated if Gothic2.exe crashes/exits
    jobObject_ = CreateJobObjectW(nullptr, nullptr);
    if (jobObject_) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(jobObject_, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    std::wstring hostPath = moduleDir;
    if (!hostPath.empty() && hostPath.back() != L'\\' && hostPath.back() != L'/') {
        hostPath += L'\\';
    }
    hostPath += hostExeName;

    if (GetFileAttributesW(hostPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        G2_LOG_ERROR("64-bit Streamline host not found at: %ls", hostPath.c_str());
        Stop();
        return false;
    }

    std::wstring cmdLine =
        L"\"" + hostPath + L"\" --session \"" + sessionPrefix_ +
        L"\" --parent " + std::to_wstring(clientPid);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    BOOL created = CreateProcessW(
        hostPath.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | HIGH_PRIORITY_CLASS,
        nullptr,
        moduleDir.c_str(),
        &si,
        &pi);

    if (!created) {
        G2_LOG_ERROR("CreateProcessW(%ls) failed: err=%lu", hostPath.c_str(), GetLastError());
        Stop();
        return false;
    }

    hostProcess_ = pi.hProcess;
    hostPid_ = pi.dwProcessId;
    CloseHandle(pi.hThread);

    if (jobObject_) {
        AssignProcessToJobObject(jobObject_, hostProcess_);
    }

    G2_LOG_INFO("Spawned 64-bit Streamline Host (PID=%lu), waiting for ready signal...", hostPid_);

    // Wait up to 8 seconds for Streamline + D3D12 init in the 64-bit host
    HANDLE waitHandles[2] = { hostAckEvent_, hostProcess_ };
    DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, 8000);
    if (waitRes != WAIT_OBJECT_0) {
        G2_LOG_ERROR("G2_DLSS_Host64.exe failed to report ready (waitRes=%lu)", waitRes);
        Stop();
        return false;
    }

    sharedMem_->hostPid = hostPid_;
    G2_LOG_INFO("G2_DLSS_Host64.exe is READY (status=%u)", sharedMem_->telemetry.hostStatus);
    return true;
}

void HostLauncher::Stop() {
    if (sharedMem_ && IsHostAlive()) {
        SendCommandAndWait(ipc::HostCommand::Shutdown, 1500);
    }

    if (hostProcess_) {
        if (WaitForSingleObject(hostProcess_, 1500) == WAIT_TIMEOUT) {
            TerminateProcess(hostProcess_, 0);
        }
        SafeClose(hostProcess_);
    }

    SafeClose(jobObject_);
    SafeClose(clientReadyEvent_);
    SafeClose(hostAckEvent_);

    if (sharedMem_) {
        UnmapViewOfFile(sharedMem_);
        sharedMem_ = nullptr;
    }
    SafeClose(shmHandle_);
    hostPid_ = 0;
}

bool HostLauncher::IsHostAlive() const {
    if (!hostProcess_) {
        return false;
    }
    return WaitForSingleObject(hostProcess_, 0) == WAIT_TIMEOUT;
}

bool HostLauncher::SendCommandAndWait(ipc::HostCommand cmd, DWORD timeoutMs) {
    if (!sharedMem_ || !clientReadyEvent_ || !hostAckEvent_ || !IsHostAlive()) {
        return false;
    }

    const uint32_t nextSeq = sharedMem_->commandSeq + 1u;
    sharedMem_->command = static_cast<uint32_t>(cmd);
    MemoryBarrier();
    sharedMem_->commandSeq = nextSeq;

    SetEvent(clientReadyEvent_);

    HANDLE waitHandles[2] = { hostAckEvent_, hostProcess_ };
    DWORD res = WaitForMultipleObjects(2, waitHandles, FALSE, timeoutMs);
    if (res != WAIT_OBJECT_0) {
        if (cmd != ipc::HostCommand::Shutdown) {
            G2_LOG_WARN("IPC command %u timed out or host exited (res=%lu)",
                static_cast<unsigned>(cmd), res);
        }
        return false;
    }
    return true;
}

} // namespace g2dlss::bridge32
