// ============================================================================
// ipc.cpp - Dual-process single-instance mutexes and WM_COPYDATA IPC protocol.
// ============================================================================
#include "ipc.h"
#include <cstring>

namespace dw {
namespace {

void AppendU32Le(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

bool ReadU32Le(const uint8_t* bytes, size_t size, size_t& offset, uint32_t& out) {
    if (offset > size || size - offset < sizeof(uint32_t)) return false;
    out = static_cast<uint32_t>(bytes[offset]) |
          (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
          (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
          (static_cast<uint32_t>(bytes[offset + 3]) << 24);
    offset += sizeof(uint32_t);
    return true;
}

bool IsValidIpcCmd(uint16_t raw) {
    return raw >= static_cast<uint16_t>(IpcCmd::ShowUi) &&
           raw <= static_cast<uint16_t>(IpcCmd::QuitUi);
}

ProcessMutex g_daemonMutex;
ProcessMutex g_uiMutex;

} // namespace

ULONG_PTR PackIpcCopyDataTag(IpcCmd cmd) {
    return static_cast<ULONG_PTR>(kIpcMagicPrefix | static_cast<uint16_t>(cmd));
}

bool UnpackIpcCopyDataTag(ULONG_PTR dwData, IpcCmd& outCmd) {
    if ((dwData & ~static_cast<ULONG_PTR>(0xFFFFFFFFu)) != 0) return false;
    const uint32_t tag = static_cast<uint32_t>(dwData);
    if ((tag & kIpcMagicMask) != kIpcMagicPrefix) return false;
    const uint16_t raw = static_cast<uint16_t>(tag & 0xFFFFu);
    if (!IsValidIpcCmd(raw)) return false;
    outCmd = static_cast<IpcCmd>(raw);
    return true;
}

std::vector<uint8_t> EncodeIpcPayload(std::wstring_view text) {
    uint32_t charCount = text.size() > kIpcMaxPayloadChars
                             ? kIpcMaxPayloadChars
                             : static_cast<uint32_t>(text.size());
    const size_t byteLen = static_cast<size_t>(charCount) * sizeof(wchar_t);
    std::vector<uint8_t> payload;
    payload.reserve(sizeof(uint32_t) * 2u + byteLen);
    AppendU32Le(payload, kIpcProtocolVersion);
    AppendU32Le(payload, charCount);
    if (byteLen > 0) {
        const auto* raw = reinterpret_cast<const uint8_t*>(text.data());
        payload.insert(payload.end(), raw, raw + byteLen);
    }
    return payload;
}

bool DecodeIpcPayload(const void* data, size_t size, std::wstring& outText) {
    if (!data || size < sizeof(uint32_t) * 2u) return false;

    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t offset = 0;
    uint32_t version = 0;
    uint32_t charCount = 0;
    if (!ReadU32Le(bytes, size, offset, version) || !ReadU32Le(bytes, size, offset, charCount)) {
        return false;
    }
    if (version != kIpcProtocolVersion || charCount > kIpcMaxPayloadChars) {
        return false;
    }

    const size_t remaining = size - offset;
    if (remaining % sizeof(wchar_t) != 0 || remaining / sizeof(wchar_t) != charCount) {
        return false;
    }

    std::wstring parsed(charCount, L'\0');
    if (remaining > 0) {
        std::memcpy(parsed.data(), bytes + offset, remaining);
    }
    outText = std::move(parsed);
    return true;
}

bool ParseIpcCopyData(const COPYDATASTRUCT* cds, IpcMessage& outMsg) {
    if (!cds) return false;
    IpcCmd cmd = IpcCmd::ShowUi;
    if (!UnpackIpcCopyDataTag(cds->dwData, cmd)) return false;

    std::wstring payload;
    if (!DecodeIpcPayload(cds->lpData, cds->cbData, payload)) return false;

    outMsg.cmd = cmd;
    outMsg.payload = std::move(payload);
    return true;
}

ProcessMutex::~ProcessMutex() {
    Release();
}

ProcessMutex::ProcessMutex(ProcessMutex&& other) noexcept
    : mutex_(other.mutex_), owned_(other.owned_) {
    other.mutex_ = nullptr;
    other.owned_ = false;
}

ProcessMutex& ProcessMutex::operator=(ProcessMutex&& other) noexcept {
    if (this != &other) {
        Release();
        mutex_ = other.mutex_;
        owned_ = other.owned_;
        other.mutex_ = nullptr;
        other.owned_ = false;
    }
    return *this;
}

bool ProcessMutex::Acquire(const wchar_t* mutexName) {
    Release();
    if (!mutexName || mutexName[0] == L'\0') return false;

    HANDLE handle = CreateMutexW(nullptr, FALSE, mutexName);
    if (!handle) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(handle);
        return false;
    }
    mutex_ = handle;
    owned_ = true;
    return true;
}

void ProcessMutex::Release() {
    if (mutex_) {
        CloseHandle(mutex_);
        mutex_ = nullptr;
    }
    owned_ = false;
}

bool SingleInstanceAcquireDaemon(const wchar_t* mutexName) {
    return g_daemonMutex.Acquire(mutexName);
}

void SingleInstanceReleaseDaemon() {
    g_daemonMutex.Release();
}

bool SingleInstanceAcquireUi(const wchar_t* mutexName) {
    return g_uiMutex.Acquire(mutexName);
}

void SingleInstanceReleaseUi() {
    g_uiMutex.Release();
}

HWND FindIpcWindow(const wchar_t* windowClass, bool excludeSelfProcess) {
    if (!windowClass || windowClass[0] == L'\0') return nullptr;

    const DWORD selfPid = GetCurrentProcessId();
    HWND parents[2] = {nullptr, HWND_MESSAGE};
    for (HWND parent : parents) {
        HWND prev = nullptr;
        for (;;) {
            HWND hwnd = FindWindowExW(parent, prev, windowClass, nullptr);
            if (!hwnd) break;
            if (!excludeSelfProcess) return hwnd;

            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != 0 && pid != selfPid) return hwnd;
            prev = hwnd;
        }
    }
    return nullptr;
}

bool SendIpcToWindow(HWND target, IpcCmd cmd, std::wstring_view payload,
                     DWORD timeoutMs, bool allowForeground) {
    if (!target || !IsWindow(target)) return false;

    if (allowForeground || cmd == IpcCmd::ShowUi) {
        DWORD targetPid = 0;
        GetWindowThreadProcessId(target, &targetPid);
        if (targetPid != 0 && targetPid != GetCurrentProcessId()) {
            AllowSetForegroundWindow(targetPid);
        }
    }

    std::vector<uint8_t> bytes = EncodeIpcPayload(payload);
    COPYDATASTRUCT cds{};
    cds.dwData = PackIpcCopyDataTag(cmd);
    cds.cbData = static_cast<DWORD>(bytes.size());
    cds.lpData = bytes.data();

    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(
        target,
        WM_COPYDATA,
        0,
        reinterpret_cast<LPARAM>(&cds),
        SMTO_ABORTIFHUNG | SMTO_BLOCK,
        timeoutMs,
        &result);
    return sent != 0 && static_cast<LRESULT>(result) == kIpcAck;
}

bool SendIpcToDaemon(IpcCmd cmd, std::wstring_view payload, DWORD timeoutMs) {
    HWND target = FindIpcWindow(kDaemonWindowClass, true);
    if (!target) return false;
    return SendIpcToWindow(target, cmd, payload, timeoutMs, false);
}

bool SendIpcToUi(IpcCmd cmd, std::wstring_view payload, DWORD timeoutMs) {
    HWND target = FindIpcWindow(kUiWindowClass, true);
    if (!target) return false;
    return SendIpcToWindow(target, cmd, payload, timeoutMs, cmd == IpcCmd::ShowUi);
}

} // namespace dw
