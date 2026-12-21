// ============================================================================
// portable_launcher.cpp - Self-contained single-file portable executable host
//                         for Dynamic Wallpapers.
//
// Embeds DynamicWallpapers.exe, DynamicWallpapersUI.exe, shell icon, and
// bundled themes as RCDATA (manifest ID 2000). On first run (or version update)
// it extracts runtime files into `%LOCALAPPDATA%\Dynamic Wallpapers\portable\`
// (so the portable EXE works even from read-only folders and shares `%APPDATA%`
// config & themes with the installed app) and forwards execution to
// `DynamicWallpapers.exe` with 0 MB launcher residency. If `DW_PORTABLE_DIR` is
// explicitly set, it extracts into `<DW_PORTABLE_DIR>\bin\` with `portable.mode`.
// ============================================================================
#include "daemon_win32.h"
#include "resource.h"
#include "version.h"

namespace {

using namespace dwd;

constexpr int kResManifest = 2000;
constexpr wchar_t kDataFolderName[] = L"DynamicWallpapers-data";
constexpr wchar_t kBinFolderName[] = L"bin";
constexpr wchar_t kDaemonExeName[] = L"DynamicWallpapers.exe";
constexpr wchar_t kUiExeName[] = L"DynamicWallpapersUI.exe";
constexpr wchar_t kPortableModeFile[] = L"portable.mode";
constexpr wchar_t kStampFile[] = L".bundle_stamp";

struct BundleItem {
    int id = 0;
    DwStr kind;
    DwStr rel;

    void clear() {
        id = 0;
        kind.clear();
        rel.clear();
    }
    void moveFrom(BundleItem& o) noexcept {
        clear();
        id = o.id;
        kind.moveFrom(o.kind);
        rel.moveFrom(o.rel);
        o.id = 0;
    }
};

bool WriteUtf8File(const wchar_t* path, const char* data, DWORD len) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = (len == 0) ? true : WriteAllBytes(h, data, len);
    CloseHandle(h);
    return ok;
}

bool ReadTextFileAscii(const wchar_t* path, char* outBuf, size_t cap, size_t& outLen) {
    outLen = 0;
    if (!outBuf || cap == 0) return false;
    outBuf[0] = '\0';
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD rd = 0;
    BOOL ok = ReadFile(h, outBuf, static_cast<DWORD>(cap - 1), &rd, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    outBuf[rd] = '\0';
    outLen = rd;
    return true;
}

void BuildSelfStamp(const wchar_t* selfExe, char* buf, size_t cap) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    ULONGLONG fileSize = 0;
    ULONGLONG writeTime = 0;
    if (GetFileAttributesExW(selfExe, GetFileExInfoStandard, &fad)) {
        fileSize = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        writeTime = (static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                    fad.ftLastWriteTime.dwLowDateTime;
    }
    AsciiBuf b(buf, cap);
    b.str("v=");
    b.str(DW_VERSION_TEXT);
    b.str("|sz=");
    b.u64(fileSize);
    b.str("|wt=");
    b.u64(writeTime);
}

bool ParseEmbeddedManifest(DwArray<BundleItem>& outItems) {
    outItems.clear();
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(kResManifest), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(nullptr, res);
    if (!loaded) return false;
    const BYTE* data = static_cast<const BYTE*>(LockResource(loaded));
    const DWORD size = SizeofResource(nullptr, res);
    if (!data || size == 0) return false;

    const char* txt = reinterpret_cast<const char*>(data);
    size_t len = size;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        txt += 3;
        len -= 3;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, txt, static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return false;
    DwStr wide;
    if (!wide.resize(static_cast<size_t>(wlen))) return false;
    MultiByteToWideChar(CP_UTF8, 0, txt, static_cast<int>(len), wide.data(), wlen);

    size_t pos = 0;
    const size_t n = wide.size();
    while (pos < n) {
        size_t eol = pos;
        while (eol < n && wide[eol] != L'\r' && wide[eol] != L'\n') ++eol;
        if (eol > pos) {
            // Format: id|kind|rel|theme|size
            size_t p0 = pos;
            size_t bar1 = wide.findChar(L'|', p0);
            size_t bar2 = (bar1 != static_cast<size_t>(-1) && bar1 < eol) ? wide.findChar(L'|', bar1 + 1) : static_cast<size_t>(-1);
            size_t bar3 = (bar2 != static_cast<size_t>(-1) && bar2 < eol) ? wide.findChar(L'|', bar2 + 1) : static_cast<size_t>(-1);
            if (bar1 != static_cast<size_t>(-1) && bar1 < eol &&
                bar2 != static_cast<size_t>(-1) && bar2 < eol &&
                bar3 != static_cast<size_t>(-1) && bar3 <= eol) {
                DwStr idStr = wide.substr(p0, bar1 - p0);
                int id = ParseIntW(idStr.c_str(), 0);
                if (id > 0) {
                    BundleItem item;
                    item.id = id;
                    item.kind = wide.substr(bar1 + 1, bar2 - bar1 - 1);
                    item.rel = wide.substr(bar2 + 1, bar3 - bar2 - 1);
                    if (!item.rel.empty()) {
                        outItems.pushBackMove(item);
                    }
                }
            }
        }
        pos = eol;
        if (pos < n && wide[pos] == L'\r') ++pos;
        if (pos < n && wide[pos] == L'\n') ++pos;
    }
    return !outItems.empty();
}

bool ExtractResourceToFile(int id, const wchar_t* destPath) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(nullptr, res);
    if (!loaded) return false;
    const void* data = LockResource(loaded);
    const DWORD size = SizeofResource(nullptr, res);
    if (!data) return false;

    DwStr dest(destPath);
    size_t sl = dest.findLastOf(L"\\/");
    if (sl != static_cast<size_t>(-1) && sl > 0) {
        EnsureDir(dest.substr(0, sl).c_str());
    }

    HANDLE h = CreateFileW(destPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = (size == 0) ? true : WriteAllBytes(h, data, size);
    CloseHandle(h);
    return ok;
}

void StopRunningPortableInstances() {
    for (int round = 0; round < 3; ++round) {
        HWND ui = FindIpcWindow(kUiWindowClass, true);
        HWND dm = FindIpcWindow(kDaemonWindowClass, true);
        if (!ui && !dm) break;
        if (ui) SendIpcToWindow(ui, IpcCmd::QuitUi, L"", 1200, false);
        if (dm) SendIpcToWindow(dm, IpcCmd::QuitDaemon, L"", 1200, false);
        Sleep(200);
    }
}

// Extract raw argument tail after argv[0] so quoting is preserved verbatim.
const wchar_t* FindRawArgTail(const wchar_t* cmdLine) {
    if (!cmdLine) return L"";
    const wchar_t* p = cmdLine;
    while (*p == L' ' || *p == L'\t') ++p;
    bool inQuotes = false;
    while (*p) {
        if (*p == L'"') {
            inQuotes = !inQuotes;
            ++p;
        } else if (!inQuotes && (*p == L' ' || *p == L'\t')) {
            break;
        } else {
            ++p;
        }
    }
    while (*p == L' ' || *p == L'\t') ++p;
    return p;
}

bool WantsSyncForward(const DwArray<DwStr>& args) {
    for (size_t i = 1; i < args.size(); ++i) {
        const DwStr& a = args[i];
        if (a.equals(L"--apply") ||
            a.equals(L"--boot-bench") ||
            a.equals(L"--install-autostart") ||
            a.equals(L"--remove-autostart") ||
            a.equals(L"--migrate-autostart") ||
            a.equals(L"--uninstall") ||
            a.startsWith(L"--add-theme=") ||
            a.startsWith(L"--delete-theme=")) {
            return true;
        }
    }
    return false;
}

bool HasArg(const DwArray<DwStr>& args, const wchar_t* flag) {
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i].equals(flag)) return true;
    }
    return false;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    DisableImeForProcess();

    const wchar_t* rawCmd = GetCommandLineW();
    DwArray<DwStr> args;
    ParseCommandLine(rawCmd, args);
    const bool extractOnly = HasArg(args, L"--extract-only");
    const bool syncForward = WantsSyncForward(args);

    DwStr selfExe = ExePath();
    DwStr selfDir = ExeDir();

    // Respect explicit DW_PORTABLE_DIR override (isolated portable directory for tests/power users);
    // otherwise unpack runtime binaries into `%LOCALAPPDATA%\Dynamic Wallpapers\portable`
    // and share `%APPDATA%\Dynamic Wallpapers` config/themes with the installed app.
    DwStr dataDir;
    DwStr binDir;
    bool isolatedPortable = false;
    {
        wchar_t envBuf[MAX_PATH * 2] = {};
        DWORD n = GetEnvironmentVariableW(L"DW_PORTABLE_DIR", envBuf, MAX_PATH * 2);
        if (n > 0 && n < MAX_PATH * 2) {
            isolatedPortable = true;
            dataDir = NormalizeDirPath(DwStr(envBuf, n));
            binDir = JoinPath(dataDir.c_str(), kBinFolderName);
        } else {
            DwStr baseRoot;
            DWORD ln = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf, MAX_PATH * 2);
            if (ln > 0 && ln < MAX_PATH * 2) {
                baseRoot = NormalizeDirPath(DwStr(envBuf, ln));
                dataDir = NormalizeDirPath(JoinPath(JoinPath(baseRoot.c_str(), L"Dynamic Wallpapers").c_str(), L"portable"));
            } else {
                DWORD tn = GetTempPathW(MAX_PATH * 2, envBuf);
                if (tn > 0 && tn < MAX_PATH * 2) {
                    baseRoot = NormalizeDirPath(DwStr(envBuf, tn));
                    dataDir = NormalizeDirPath(JoinPath(baseRoot.c_str(), L"DynamicWallpapers-portable"));
                } else {
                    dataDir = NormalizeDirPath(JoinPath(selfDir.c_str(), kDataFolderName));
                }
            }
            binDir = dataDir;
        }
    }

    DwStr daemonExe = JoinPath(binDir.c_str(), kDaemonExeName);
    DwStr uiExe = JoinPath(binDir.c_str(), kUiExeName);
    DwStr portableMarker = JoinPath(binDir.c_str(), kPortableModeFile);
    DwStr stampPath = JoinPath(binDir.c_str(), kStampFile);

    char expectedStamp[128] = {};
    BuildSelfStamp(selfExe.c_str(), expectedStamp, sizeof(expectedStamp));
    const size_t expectedLen = ALen(expectedStamp);

    bool needsExtract = true;
    const bool markerOk = isolatedPortable ? FileExists(portableMarker.c_str()) : !FileExists(portableMarker.c_str());
    if (FileExists(daemonExe.c_str()) && FileExists(uiExe.c_str()) &&
        markerOk && FileExists(stampPath.c_str())) {
        char curStamp[128] = {};
        size_t curLen = 0;
        if (ReadTextFileAscii(stampPath.c_str(), curStamp, sizeof(curStamp), curLen) &&
            curLen == expectedLen) {
            bool match = true;
            for (size_t i = 0; i < curLen; ++i) {
                if (curStamp[i] != expectedStamp[i]) {
                    match = false;
                    break;
                }
            }
            if (match) needsExtract = false;
        }
    }

    if (needsExtract) {
        EnsureDir(dataDir.c_str());
        EnsureDir(binDir.c_str());
        EnsureDir(JoinPath(dataDir.c_str(), L"themes").c_str());

        if (isolatedPortable) {
            if (!WriteUtf8File(portableMarker.c_str(), "..\r\n", 4)) {
                const bool zh = WindowsPrefersChinese();
                MessageBoxW(
                    nullptr,
                    zh ? L"\u65E0\u6CD5\u5728\u6307\u5B9A\u76EE\u5F55\u521B\u5EFA\u4FBF\u643A\u6570\u636E\u6587\u4EF6\u5939\u3002\u8BF7\u68C0\u67E5\u76EE\u5F55\u5199\u5165\u6743\u9650\u540E\u91CD\u8BD5\u3002"
                       : L"Cannot create the portable data folder in the target directory. Please check write permissions and try again.",
                    L"Dynamic Wallpapers (Portable)",
                    MB_OK | MB_ICONERROR);
                return 2;
            }
        } else if (FileExists(portableMarker.c_str())) {
            DeleteFileW(portableMarker.c_str());
        }

        DwArray<BundleItem> items;
        if (!ParseEmbeddedManifest(items)) {
            MessageBoxW(nullptr, L"Embedded portable payload manifest is missing or invalid.",
                        L"Dynamic Wallpapers (Portable)", MB_OK | MB_ICONERROR);
            return 3;
        }

        if (FileExists(daemonExe.c_str()) || FileExists(uiExe.c_str())) {
            StopRunningPortableInstances();
        }

        bool extractOk = true;
        for (size_t i = 0; i < items.size(); ++i) {
            const BundleItem& it = items[i];
            if (it.kind.equalsI(L"app")) {
                DwStr dst = JoinPath(binDir.c_str(), it.rel.c_str());
                if (!ExtractResourceToFile(it.id, dst.c_str())) {
                    extractOk = false;
                    break;
                }
            } else if (it.kind.equalsI(L"theme")) {
                DwStr dst = JoinPath(dataDir.c_str(), it.rel.c_str());
                // Preserve existing theme files if user customized them.
                if (!FileExists(dst.c_str())) {
                    if (!ExtractResourceToFile(it.id, dst.c_str())) {
                        extractOk = false;
                        break;
                    }
                }
            }
        }

        if (!extractOk) {
            const bool zh = WindowsPrefersChinese();
            MessageBoxW(
                nullptr,
                zh ? L"\u89E3\u538B\u4FBF\u643A\u7248\u6587\u4EF6\u5931\u8D25\uFF0C\u8BF7\u5148\u9000\u51FA\u6B63\u5728\u8FD0\u884C\u7684\u5B9E\u4F8B\u540E\u91CD\u8BD5\u3002"
                   : L"Failed to extract portable runtime files. Close any running instance and try again.",
                L"Dynamic Wallpapers (Portable)",
                MB_OK | MB_ICONERROR);
            return 4;
        }

        WriteUtf8File(stampPath.c_str(), expectedStamp, static_cast<DWORD>(expectedLen));
    }

    if (extractOnly) {
        return 0;
    }

    if (isolatedPortable) {
        SetEnvironmentVariableW(L"DW_PORTABLE_DIR", dataDir.c_str());
    }
    SetEnvironmentVariableW(L"DW_PORTABLE_LAUNCHER", selfExe.c_str());

    DwStr childCmd(L"\"");
    childCmd.append(daemonExe);
    childCmd.appendChar(L'"');
    const wchar_t* tail = FindRawArgTail(rawCmd);
    if (tail && tail[0]) {
        childCmd.appendChar(L' ');
        childCmd.append(tail);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(daemonExe.c_str(), childCmd.data(), nullptr, nullptr,
                        syncForward ? TRUE : FALSE, 0, nullptr, binDir.c_str(), &si, &pi)) {
        return 5;
    }

    AllowSetForegroundWindow(pi.dwProcessId);
    DWORD exitCode = 0;
    if (syncForward) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exitCode);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
}
