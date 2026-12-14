// ============================================================================
// ipc.h - Dual-process single-instance mutexes and WM_COPYDATA IPC protocol.
// ============================================================================
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dw {

inline constexpr wchar_t kDaemonMutex[] = L"Local\\DynamicWallpapers_Daemon_Mutex_v1";
inline constexpr wchar_t kUiMutex[] = L"Local\\DynamicWallpapers_UI_Mutex_v1";
inline constexpr wchar_t kDaemonWindowClass[] = L"DynamicWallpapersDaemonHiddenWindow";
inline constexpr wchar_t kUiWindowClass[] = L"DynamicWallpapersMainWindow";
inline constexpr wchar_t kLegacyUiWindowClass[] = L"TimeWallMainWindow";

inline constexpr uint32_t kIpcMagicMask = 0xFFFF0000u;
inline constexpr uint32_t kIpcMagicPrefix = 0x44570000u; // 'DW'
inline constexpr LRESULT kIpcAck = 0x44574F4Bu;           // 'DWOK'
inline constexpr uint32_t kIpcProtocolVersion = 1u;
inline constexpr uint32_t kIpcMaxPayloadChars = 65536u;
inline constexpr DWORD kIpcDefaultTimeoutMs = 3000u;

enum class IpcCmd : uint16_t {
    ShowUi = 1,
    SetTheme = 2,
    ReloadConfigAndApply = 3,
    ApplyNow = 4,
    DaemonStateSync = 5,
    QuitDaemon = 6,
    QuitUi = 7,
};

struct IpcMessage {
    IpcCmd cmd = IpcCmd::ShowUi;
    std::wstring payload;
};

ULONG_PTR PackIpcCopyDataTag(IpcCmd cmd);
bool UnpackIpcCopyDataTag(ULONG_PTR dwData, IpcCmd& outCmd);

std::vector<uint8_t> EncodeIpcPayload(std::wstring_view text);
bool DecodeIpcPayload(const void* data, size_t size, std::wstring& outText);
bool ParseIpcCopyData(const COPYDATASTRUCT* cds, IpcMessage& outMsg);

class ProcessMutex {
public:
    ProcessMutex() = default;
    ~ProcessMutex();
    ProcessMutex(const ProcessMutex&) = delete;
    ProcessMutex& operator=(const ProcessMutex&) = delete;
    ProcessMutex(ProcessMutex&& other) noexcept;
    ProcessMutex& operator=(ProcessMutex&& other) noexcept;

    bool Acquire(const wchar_t* mutexName);
    void Release();
    bool IsOwned() const { return owned_; }

private:
    HANDLE mutex_ = nullptr;
    bool owned_ = false;
};

bool SingleInstanceAcquireDaemon(const wchar_t* mutexName = kDaemonMutex);
void SingleInstanceReleaseDaemon();
bool SingleInstanceAcquireUi(const wchar_t* mutexName = kUiMutex);
void SingleInstanceReleaseUi();

HWND FindIpcWindow(const wchar_t* windowClass, bool excludeSelfProcess = true);
bool SendIpcToWindow(HWND target, IpcCmd cmd, std::wstring_view payload = {},
                     DWORD timeoutMs = kIpcDefaultTimeoutMs, bool allowForeground = false);
bool SendIpcToDaemon(IpcCmd cmd, std::wstring_view payload = {},
                     DWORD timeoutMs = kIpcDefaultTimeoutMs);
bool SendIpcToUi(IpcCmd cmd, std::wstring_view payload = {},
                 DWORD timeoutMs = kIpcDefaultTimeoutMs);

} // namespace dw
