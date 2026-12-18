#pragma once

#include "shared/ipc_protocol.h"

#include <Windows.h>
#include <cstdint>
#include <string>

namespace g2dlss::bridge32 {

// Creates the shared memory + synchronization events, spawns G2_DLSS_Host64.exe
// inside a Win32 Job Object (KILL_ON_JOB_CLOSE so it can never orphan), and
// handles lock-step low-latency IPC commands.
class HostLauncher {
public:
    ~HostLauncher();

    bool Start(const std::wstring& moduleDir, const std::wstring& hostExeName);
    void Stop();

    bool SendCommandAndWait(ipc::HostCommand cmd, DWORD timeoutMs = 2000);
    bool IsHostAlive() const;

    ipc::SharedMemoryBlock* SharedMem() { return sharedMem_; }
    const ipc::SharedMemoryBlock* SharedMem() const { return sharedMem_; }
    const std::wstring& SessionPrefix() const { return sessionPrefix_; }

private:
    std::wstring sessionPrefix_;
    HANDLE shmHandle_ = nullptr;
    ipc::SharedMemoryBlock* sharedMem_ = nullptr;
    HANDLE clientReadyEvent_ = nullptr;
    HANDLE hostAckEvent_ = nullptr;
    HANDLE jobObject_ = nullptr;
    HANDLE hostProcess_ = nullptr;
    DWORD hostPid_ = 0;
};

} // namespace g2dlss::bridge32
