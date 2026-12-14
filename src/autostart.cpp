// ============================================================================
// autostart.cpp - Task Scheduler 2.0 COM autostart with legacy Run cleanup
//                 and Registry fallback for restricted environments.
// ============================================================================
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#define WIN32_LEAN_AND_MEAN
#include "autostart.h"
#include <oleauto.h>
#include <taskschd.h>
#include <sddl.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace dw {

// MinGW's taskschd.h omits ITaskSettings2; declare it at namespace scope (never
// anonymous namespace, which breaks GCC -O2 devirtualization on pure-virtual COM
// interfaces) so DisallowStartOnRemoteAppSession works on both MinGW and MSVC.
struct DECLSPEC_NOVTABLE DwTaskSettings2 : public IDispatch {
    virtual HRESULT STDMETHODCALLTYPE get_DisallowStartOnRemoteAppSession(VARIANT_BOOL* pDisallowStart) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DisallowStartOnRemoteAppSession(VARIANT_BOOL disallowStart) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_UseUnifiedSchedulingEngine(VARIANT_BOOL* pUseUnifiedEngine) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UseUnifiedSchedulingEngine(VARIANT_BOOL useUnifiedEngine) = 0;
};

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupApprovedRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr wchar_t kDefaultTaskNamePrefix[] = L"DynamicWallpapers_";

constexpr IID kIidTaskSettings2 = {
    0x2c05c3f0, 0x6eed, 0x4c05, {0xa1, 0x5f, 0xed, 0x7d, 0x7a, 0x98, 0xa3, 0x69}
};

class ScopedComInit {
public:
    ScopedComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit_ = true;
            usable_ = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            // Caller already initialized COM in another apartment mode (e.g. MTA).
            usable_ = true;
        }
    }
    ~ScopedComInit() {
        if (shouldUninit_) CoUninitialize();
    }
    ScopedComInit(const ScopedComInit&) = delete;
    ScopedComInit& operator=(const ScopedComInit&) = delete;

    bool Usable() const { return usable_; }

private:
    bool shouldUninit_ = false;
    bool usable_ = false;
};

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    T* Get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    T** Put() {
        Reset();
        return &ptr_;
    }

    void** PutVoid() {
        return reinterpret_cast<void**>(Put());
    }

    void Reset(T* next = nullptr) {
        if (ptr_) ptr_->Release();
        ptr_ = next;
    }

private:
    T* ptr_ = nullptr;
};

class ScopedBstr {
public:
    ScopedBstr() = default;
    explicit ScopedBstr(const wchar_t* text) {
        if (text) bstr_ = SysAllocString(text);
    }
    explicit ScopedBstr(const std::wstring& text) {
        bstr_ = SysAllocStringLen(text.c_str(), static_cast<UINT>(text.size()));
    }
    ~ScopedBstr() { Reset(); }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;

    BSTR Get() const { return bstr_; }
    BSTR* Put() {
        Reset();
        return &bstr_;
    }
    std::wstring ToString() const {
        return bstr_ ? std::wstring(bstr_, SysStringLen(bstr_)) : std::wstring();
    }
    void Reset() {
        if (bstr_) {
            SysFreeString(bstr_);
            bstr_ = nullptr;
        }
    }

private:
    BSTR bstr_ = nullptr;
};

class ScopedVariant {
public:
    ScopedVariant() { VariantInit(&v_); }
    explicit ScopedVariant(const std::wstring& text) {
        VariantInit(&v_);
        v_.vt = VT_BSTR;
        v_.bstrVal = SysAllocStringLen(text.c_str(), static_cast<UINT>(text.size()));
    }
    ~ScopedVariant() { VariantClear(&v_); }
    ScopedVariant(const ScopedVariant&) = delete;
    ScopedVariant& operator=(const ScopedVariant&) = delete;

    const VARIANT& Get() const { return v_; }

private:
    VARIANT v_{};
};

std::wstring TrimWhitespace(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

bool ContainsBackgroundFlag(const std::wstring& args) {
    return args.find(L"--autostart") != std::wstring::npos ||
           args.find(L"--background") != std::wstring::npos ||
           args.find(L"--tray") != std::wstring::npos;
}

std::wstring ParentDir(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return {};
    if (pos == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, pos);
}

std::wstring NormalizeTaskFolder(std::wstring folder) {
    if (folder.empty()) return L"\\";
    std::replace(folder.begin(), folder.end(), L'/', L'\\');
    if (folder.front() != L'\\') folder.insert(folder.begin(), L'\\');
    while (folder.size() > 1 && folder.back() == L'\\') folder.pop_back();
    return folder;
}

std::wstring SanitizeForTaskName(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (std::iswalnum(ch) || ch == L'_' || ch == L'-' || ch == L'.') {
            out.push_back(ch);
        } else {
            out.push_back(L'_');
        }
    }
    if (out.empty()) out = L"User";
    return out;
}

bool QueryCurrentUserIdentity(std::wstring& samName,
                              std::wstring& sidString,
                              std::wstring& safeUserName) {
    samName.clear();
    sidString.clear();
    safeUserName.clear();

    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD needed = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<BYTE> buf(needed);
            if (GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
                const TOKEN_USER* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
                LPWSTR sidStr = nullptr;
                if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
                    sidString = sidStr;
                    LocalFree(sidStr);
                }

                wchar_t user[256] = {};
                wchar_t domain[256] = {};
                DWORD userLen = 256;
                DWORD domainLen = 256;
                SID_NAME_USE use = SidTypeUnknown;
                if (LookupAccountSidW(nullptr, tu->User.Sid, user, &userLen,
                                      domain, &domainLen, &use)) {
                    if (domain[0] != L'\0') {
                        samName = std::wstring(domain) + L"\\" + user;
                    } else {
                        samName = user;
                    }
                    safeUserName = SanitizeForTaskName(user);
                }
            }
        }
        CloseHandle(token);
    }

    if (safeUserName.empty()) {
        wchar_t buf[256] = {};
        DWORD len = 256;
        if (GetEnvironmentVariableW(L"USERNAME", buf, len) > 0) {
            safeUserName = SanitizeForTaskName(buf);
            if (samName.empty()) samName = buf;
        }
    }
    if (safeUserName.empty()) safeUserName = L"CurrentUser";
    return !sidString.empty() || !samName.empty();
}

std::wstring EffectiveTaskName(const AutoStartOptions& opt) {
    if (!opt.taskName.empty()) return opt.taskName;
    std::wstring sam, sid, safeUser;
    QueryCurrentUserIdentity(sam, sid, safeUser);
    return std::wstring(kDefaultTaskNamePrefix) + safeUser;
}

bool ConnectTaskService(ComPtr<ITaskService>& outService, ComPtr<ITaskFolder>& outRoot) {
    ComPtr<ITaskService> service;
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITaskService, service.PutVoid());
    if (FAILED(hr) || !service) return false;

    ScopedVariant empty;
    hr = service->Connect(empty.Get(), empty.Get(), empty.Get(), empty.Get());
    if (FAILED(hr)) return false;

    ComPtr<ITaskFolder> root;
    ScopedBstr rootPath(L"\\");
    hr = service->GetFolder(rootPath.Get(), root.Put());
    if (FAILED(hr) || !root) return false;

    outService.Reset(service.Get());
    outService->AddRef();
    outRoot.Reset(root.Get());
    outRoot->AddRef();
    return true;
}

bool OpenOrCreateTaskFolder(ITaskService* service,
                            ITaskFolder* root,
                            const std::wstring& folderPath,
                            bool createIfMissing,
                            ComPtr<ITaskFolder>& outFolder) {
    const std::wstring normalized = NormalizeTaskFolder(folderPath);
    if (normalized == L"\\") {
        outFolder.Reset(root);
        if (root) root->AddRef();
        return root != nullptr;
    }

    ScopedBstr bPath(normalized);
    HRESULT hr = service->GetFolder(bPath.Get(), outFolder.Put());
    if (SUCCEEDED(hr) && outFolder) return true;
    if (!createIfMissing) return false;

    ScopedVariant sddl;
    hr = root->CreateFolder(bPath.Get(), sddl.Get(), outFolder.Put());
    return SUCCEEDED(hr) && outFolder;
}

bool DeleteTaskInFolder(ITaskFolder* folder, const std::wstring& taskName) {
    if (!folder || taskName.empty()) return true;
    ScopedBstr bName(taskName);
    HRESULT hr = folder->DeleteTask(bName.Get(), 0);
    return SUCCEEDED(hr) ||
           hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
           hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

bool RegisterInTaskFolder(ITaskService* service,
                          ITaskFolder* targetFolder,
                          const std::wstring& taskName,
                          const std::wstring& exePath,
                          const std::wstring& args,
                          const std::wstring& samName,
                          const std::wstring& sidString) {
    if (!service || !targetFolder || taskName.empty() || exePath.empty()) return false;

    ComPtr<ITaskDefinition> taskDef;
    HRESULT hr = service->NewTask(0, taskDef.Put());
    if (FAILED(hr) || !taskDef) return false;

    // Registration metadata.
    {
        ComPtr<IRegistrationInfo> regInfo;
        if (SUCCEEDED(taskDef->get_RegistrationInfo(regInfo.Put())) && regInfo) {
            if (!samName.empty()) {
                ScopedBstr author(samName);
                regInfo->put_Author(author.Get());
            }
            ScopedBstr desc(L"Dynamic Wallpapers fast logon autostart");
            regInfo->put_Description(desc.Get());
        }
    }

    const std::wstring& userIdentity = !sidString.empty() ? sidString : samName;

    // LUA interactive principal bound to the current user (unified SID).
    {
        ComPtr<IPrincipal> principal;
        if (FAILED(taskDef->get_Principal(principal.Put())) || !principal) return false;
        ScopedBstr id(L"Principal1");
        principal->put_Id(id.Get());
        if (!userIdentity.empty()) {
            ScopedBstr userId(userIdentity);
            principal->put_UserId(userId.Get());
        }
        if (FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN))) return false;
        if (FAILED(principal->put_RunLevel(TASK_RUNLEVEL_LUA))) return false;
    }

    // Settings: allow on battery, allow demand start, never idle-gated, infinite execution limit (PT0S).
    {
        ComPtr<ITaskSettings> settings;
        if (FAILED(taskDef->get_Settings(settings.Put())) || !settings) return false;
        if (FAILED(settings->put_Enabled(VARIANT_TRUE))) return false;
        if (FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE))) return false;
        if (FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE))) return false;
        settings->put_AllowDemandStart(VARIANT_TRUE);
        settings->put_RunOnlyIfIdle(VARIANT_FALSE);
        {
            ComPtr<IIdleSettings> idle;
            if (SUCCEEDED(settings->get_IdleSettings(idle.Put())) && idle) {
                idle->put_StopOnIdleEnd(VARIANT_FALSE);
            }
        }
        {
            ComPtr<DwTaskSettings2> settings2;
            if (SUCCEEDED(settings->QueryInterface(kIidTaskSettings2, settings2.PutVoid())) && settings2) {
                settings2->put_DisallowStartOnRemoteAppSession(VARIANT_FALSE);
            }
        }
        ScopedBstr noLimit(L"PT0S");
        if (FAILED(settings->put_ExecutionTimeLimit(noLimit.Get()))) return false;
        if (FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW))) return false;
        settings->put_StartWhenAvailable(VARIANT_FALSE);
        settings->put_Priority(4);
    }

    // Logon trigger with 0s delay and unified SID identity.
    {
        ComPtr<ITriggerCollection> triggers;
        if (FAILED(taskDef->get_Triggers(triggers.Put())) || !triggers) return false;
        ComPtr<ITrigger> trigger;
        if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, trigger.Put())) || !trigger) return false;
        ComPtr<ILogonTrigger> logon;
        if (FAILED(trigger->QueryInterface(IID_ILogonTrigger, logon.PutVoid())) || !logon)
            return false;

        ScopedBstr trigId(L"LogonTrigger");
        logon->put_Id(trigId.Get());
        if (FAILED(logon->put_Enabled(VARIANT_TRUE))) return false;
        ScopedBstr zeroDelay(L"PT0S");
        if (FAILED(logon->put_Delay(zeroDelay.Get()))) return false;
        if (!userIdentity.empty()) {
            ScopedBstr trigUser(userIdentity);
            logon->put_UserId(trigUser.Get());
        }
    }

    // Exec action: raw exePath + arguments + working directory.
    {
        ComPtr<IActionCollection> actions;
        if (FAILED(taskDef->get_Actions(actions.Put())) || !actions) return false;
        ComPtr<IAction> action;
        if (FAILED(actions->Create(TASK_ACTION_EXEC, action.Put())) || !action) return false;
        ComPtr<IExecAction> execAction;
        if (FAILED(action->QueryInterface(IID_IExecAction, execAction.PutVoid())) || !execAction)
            return false;

        ScopedBstr bPath(exePath);
        if (FAILED(execAction->put_Path(bPath.Get()))) return false;
        if (!args.empty()) {
            ScopedBstr bArgs(args);
            if (FAILED(execAction->put_Arguments(bArgs.Get()))) return false;
        }
        const std::wstring workDir = ParentDir(exePath);
        if (!workDir.empty()) {
            ScopedBstr bDir(workDir);
            execAction->put_WorkingDirectory(bDir.Get());
        }
    }

    ComPtr<IRegisteredTask> registered;
    ScopedBstr bTaskName(taskName);
    ScopedVariant empty;
    hr = targetFolder->RegisterTaskDefinition(bTaskName.Get(),
                                              taskDef.Get(),
                                              TASK_CREATE_OR_UPDATE,
                                              empty.Get(),
                                              empty.Get(),
                                              TASK_LOGON_INTERACTIVE_TOKEN,
                                              empty.Get(),
                                              registered.Put());
    return SUCCEEDED(hr) && registered;
}

bool InspectTaskInFolder(ITaskFolder* folder,
                         const std::wstring& folderPath,
                         const std::wstring& taskName,
                         AutoStartStatus& outStatus) {
    if (!folder || taskName.empty()) return false;
    ComPtr<IRegisteredTask> task;
    ScopedBstr bName(taskName);
    if (FAILED(folder->GetTask(bName.Get(), task.Put())) || !task) return false;

    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (FAILED(task->get_Enabled(&enabled)) || enabled == VARIANT_FALSE) return false;

    ComPtr<ITaskDefinition> def;
    if (FAILED(task->get_Definition(def.Put())) || !def) return false;

    AutoStartStatus status;
    status.enabled = true;
    status.engine = AutoStartEngine::TaskScheduler;
    status.taskFolder = folderPath;

    // Inspect actions.
    {
        ComPtr<IActionCollection> actions;
        if (SUCCEEDED(def->get_Actions(actions.Put())) && actions) {
            long count = 0;
            if (SUCCEEDED(actions->get_Count(&count)) && count > 0) {
                ComPtr<IAction> action;
                if (SUCCEEDED(actions->get_Item(1, action.Put())) && action) {
                    ComPtr<IExecAction> execAction;
                    if (SUCCEEDED(action->QueryInterface(IID_IExecAction, execAction.PutVoid())) &&
                        execAction) {
                        ScopedBstr path, args;
                        if (SUCCEEDED(execAction->get_Path(path.Put())))
                            status.exePath = path.ToString();
                        if (SUCCEEDED(execAction->get_Arguments(args.Put())))
                            status.arguments = args.ToString();
                    }
                }
            }
        }
    }

    // Inspect principal.
    {
        ComPtr<IPrincipal> principal;
        if (SUCCEEDED(def->get_Principal(principal.Put())) && principal) {
            ScopedBstr userId;
            if (SUCCEEDED(principal->get_UserId(userId.Put())))
                status.principalUserId = userId.ToString();
        }
    }

    // Inspect settings.
    {
        ComPtr<ITaskSettings> settings;
        if (SUCCEEDED(def->get_Settings(settings.Put())) && settings) {
            ScopedBstr limit;
            if (SUCCEEDED(settings->get_ExecutionTimeLimit(limit.Put())))
                status.executionTimeLimit = limit.ToString();
            VARIANT_BOOL disallowBatt = VARIANT_TRUE;
            VARIANT_BOOL stopBatt = VARIANT_TRUE;
            settings->get_DisallowStartIfOnBatteries(&disallowBatt);
            settings->get_StopIfGoingOnBatteries(&stopBatt);
            status.allowOnBatteries = (disallowBatt == VARIANT_FALSE && stopBatt == VARIANT_FALSE);

            VARIANT_BOOL demand = VARIANT_FALSE;
            if (SUCCEEDED(settings->get_AllowDemandStart(&demand)))
                status.allowDemandStart = (demand != VARIANT_FALSE);
            VARIANT_BOOL onlyIdle = VARIANT_TRUE;
            if (SUCCEEDED(settings->get_RunOnlyIfIdle(&onlyIdle)))
                status.runOnlyIfIdle = (onlyIdle != VARIANT_FALSE);
            int prio = -1;
            if (SUCCEEDED(settings->get_Priority(&prio)))
                status.priority = prio;

            ComPtr<IIdleSettings> idle;
            if (SUCCEEDED(settings->get_IdleSettings(idle.Put())) && idle) {
                VARIANT_BOOL stopIdle = VARIANT_TRUE;
                if (SUCCEEDED(idle->get_StopOnIdleEnd(&stopIdle)))
                    status.stopOnIdleEnd = (stopIdle != VARIANT_FALSE);
            }
            ComPtr<DwTaskSettings2> settings2;
            if (SUCCEEDED(settings->QueryInterface(kIidTaskSettings2, settings2.PutVoid())) && settings2) {
                VARIANT_BOOL disallowRemote = VARIANT_TRUE;
                if (SUCCEEDED(settings2->get_DisallowStartOnRemoteAppSession(&disallowRemote)))
                    status.disallowStartOnRemoteAppSession = (disallowRemote != VARIANT_FALSE);
            }
        }
    }

    // Inspect logon trigger delay and user identity.
    {
        ComPtr<ITriggerCollection> triggers;
        if (SUCCEEDED(def->get_Triggers(triggers.Put())) && triggers) {
            long count = 0;
            if (SUCCEEDED(triggers->get_Count(&count))) {
                for (long i = 1; i <= count; ++i) {
                    ComPtr<ITrigger> trigger;
                    if (SUCCEEDED(triggers->get_Item(i, trigger.Put())) && trigger) {
                        TASK_TRIGGER_TYPE2 type = TASK_TRIGGER_EVENT;
                        if (SUCCEEDED(trigger->get_Type(&type)) && type == TASK_TRIGGER_LOGON) {
                            ComPtr<ILogonTrigger> logon;
                            if (SUCCEEDED(trigger->QueryInterface(IID_ILogonTrigger, logon.PutVoid())) &&
                                logon) {
                                ScopedBstr delay;
                                if (SUCCEEDED(logon->get_Delay(delay.Put())))
                                    status.logonDelay = delay.ToString();
                                ScopedBstr trigUser;
                                if (SUCCEEDED(logon->get_UserId(trigUser.Put())))
                                    status.triggerUserId = trigUser.ToString();
                            }
                            break;
                        }
                    }
                }
            }
        }
    }

    status.hasBackgroundFlag = ContainsBackgroundFlag(status.arguments);
    outStatus = std::move(status);
    return true;
}

void DeleteRegistryValuesInKey(const wchar_t* subKey,
                               const std::wstring& primary,
                               const std::wstring& legacy) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    if (!primary.empty()) RegDeleteValueW(key, primary.c_str());
    if (!legacy.empty()) RegDeleteValueW(key, legacy.c_str());
    RegCloseKey(key);
}

void SweepOrphanedTestRunEntries() {
    static constexpr const wchar_t* kPrefixes[] = {
        L"DynamicWallpapers_TestRun_",
        L"DynamicWallpapers_TestFallbackRun_",
        L"DynamicWallpapers_ZeroResRun_",
        L"DynamicWallpapers_M6Run_",
        L"DynamicWallpapers_M7TestRun_",
        L"TimeWall_TestRun_",
        L"TimeWall_TestFallbackRun_",
        L"TimeWall_ZeroResRun_",
        L"TimeWall_M6Run_",
        L"TimeWall_M7TestRun_",
    };
    auto isOrphanTestName = [](const std::wstring& name) -> bool {
        for (const wchar_t* prefix : kPrefixes) {
            const size_t len = std::wcslen(prefix);
            if (name.size() > len && _wcsnicmp(name.c_str(), prefix, len) == 0) {
                return true;
            }
        }
        return false;
    };
    for (const wchar_t* subKey : {kRunKey, kStartupApprovedRunKey}) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
            continue;
        }
        std::vector<std::wstring> toDelete;
        wchar_t nameBuf[256] = {};
        for (DWORD idx = 0;; ++idx) {
            DWORD nameLen = static_cast<DWORD>(sizeof(nameBuf) / sizeof(nameBuf[0]));
            LSTATUS st = RegEnumValueW(key, idx, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
            if (st == ERROR_NO_MORE_ITEMS) break;
            if (st == ERROR_SUCCESS) {
                std::wstring nm(nameBuf, nameLen);
                if (isOrphanTestName(nm)) {
                    toDelete.push_back(std::move(nm));
                }
            }
        }
        for (const auto& nm : toDelete) {
            RegDeleteValueW(key, nm.c_str());
        }
        RegCloseKey(key);
    }
}

void DeleteRegistryRunValues(const AutoStartOptions& opt) {
    DeleteRegistryValuesInKey(kRunKey, opt.regValueName, opt.legacyRegValueName);
    DeleteRegistryValuesInKey(kStartupApprovedRunKey, opt.regValueName, opt.legacyRegValueName);
    if (_wcsicmp(opt.regValueName.c_str(), L"Dynamic Wallpapers") == 0) {
        SweepOrphanedTestRunEntries();
    }
}

bool WriteRegistryRunValue(const std::wstring& valueName,
                           const std::wstring& exePath,
                           const std::wstring& args) {
    if (valueName.empty() || exePath.empty()) return false;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring cmd = L"\"" + exePath + L"\"";
    if (!args.empty()) {
        cmd += L" ";
        cmd += args;
    }
    LSTATUS st = RegSetValueExW(key, valueName.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(cmd.c_str()),
                                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

void SplitCommandLine(const std::wstring& rawCmd, std::wstring& outExe, std::wstring& outArgs) {
    outExe.clear();
    outArgs.clear();
    const std::wstring trimmed = TrimWhitespace(rawCmd);
    if (trimmed.empty()) return;

    if (trimmed.front() == L'"') {
        const size_t close = trimmed.find(L'"', 1);
        if (close != std::wstring::npos) {
            outExe = trimmed.substr(1, close - 1);
            outArgs = TrimWhitespace(trimmed.substr(close + 1));
            return;
        }
    }

    const size_t sp = trimmed.find_first_of(L" \t");
    if (sp == std::wstring::npos) {
        outExe = trimmed;
    } else {
        outExe = trimmed.substr(0, sp);
        outArgs = TrimWhitespace(trimmed.substr(sp + 1));
    }
}

bool ReadRegistryRunStatus(const std::wstring& valueName, AutoStartStatus& outStatus) {
    if (valueName.empty()) return false;
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, valueName.c_str(),
                     RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring cmd = TrimWhitespace(buf);
    if (cmd.empty()) return false;

    outStatus = AutoStartStatus{};
    outStatus.enabled = true;
    outStatus.engine = AutoStartEngine::Registry;
    SplitCommandLine(cmd, outStatus.exePath, outStatus.arguments);
    outStatus.hasBackgroundFlag = ContainsBackgroundFlag(outStatus.arguments);
    return true;
}

} // namespace

AutoStartOptions DefaultAutoStartOptions() {
    AutoStartOptions opt;
    opt.taskFolder = L"\\DynamicWallpapers";
    std::wstring sam, sid, safeUser;
    QueryCurrentUserIdentity(sam, sid, safeUser);
    opt.taskName = std::wstring(kDefaultTaskNamePrefix) + safeUser;
    opt.regValueName = L"Dynamic Wallpapers";
    opt.legacyRegValueName = L"TimeWall";
    opt.allowRegistryFallback = true;
    opt.forceRegistryFallback = false;
    return opt;
}

bool HasLegacyRegistryAutoStart(const wchar_t* regValueName, const wchar_t* legacyRegValueName) {
    auto hasValue = [](const wchar_t* name) -> bool {
        if (!name || !name[0]) return false;
        DWORD type = 0;
        DWORD sz = 0;
        return RegGetValueW(HKEY_CURRENT_USER, kRunKey, name,
                            RRF_RT_REG_SZ, &type, nullptr, &sz) == ERROR_SUCCESS &&
               sz > sizeof(wchar_t);
    };
    return hasValue(regValueName) || hasValue(legacyRegValueName);
}

AutoStartStatus QueryAutoStartStatus(const AutoStartOptions& opt) {
    const std::wstring taskName = EffectiveTaskName(opt);
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    if (!opt.forceRegistryFallback) {
        ScopedComInit com;
        if (com.Usable()) {
            ComPtr<ITaskService> service;
            ComPtr<ITaskFolder> root;
            if (ConnectTaskService(service, root)) {
                ComPtr<ITaskFolder> folder;
                AutoStartStatus status;
                if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, false, folder) &&
                    InspectTaskInFolder(folder.Get(), preferredFolder, taskName, status)) {
                    return status;
                }
                if (preferredFolder != L"\\" &&
                    InspectTaskInFolder(root.Get(), L"\\", taskName, status)) {
                    return status;
                }
            }
        }
    }

    AutoStartStatus regStatus;
    if (ReadRegistryRunStatus(opt.regValueName, regStatus)) return regStatus;
    if (ReadRegistryRunStatus(opt.legacyRegValueName, regStatus)) return regStatus;
    return {};
}

AutoStartEngine GetAutoStartEngine(const AutoStartOptions& opt) {
    return QueryAutoStartStatus(opt).engine;
}

bool IsAutoStartEnabled(const AutoStartOptions& opt) {
    return QueryAutoStartStatus(opt).enabled;
}

AutoStartEngine EnableAutoStart(const std::wstring& exePath,
                                const std::wstring& args,
                                const AutoStartOptions& opt) {
    if (exePath.empty()) return AutoStartEngine::None;
    const std::wstring taskName = EffectiveTaskName(opt);
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    if (!opt.forceRegistryFallback) {
        ScopedComInit com;
        if (com.Usable()) {
            ComPtr<ITaskService> service;
            ComPtr<ITaskFolder> root;
            if (ConnectTaskService(service, root)) {
                std::wstring samName, sidString, safeUser;
                QueryCurrentUserIdentity(samName, sidString, safeUser);

                std::wstring registeredFolder;
                ComPtr<ITaskFolder> targetFolder;
                if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, true, targetFolder) &&
                    RegisterInTaskFolder(service.Get(), targetFolder.Get(), taskName,
                                         exePath, args, samName, sidString)) {
                    registeredFolder = preferredFolder;
                } else if (preferredFolder != L"\\" &&
                           RegisterInTaskFolder(service.Get(), root.Get(), taskName,
                                                exePath, args, samName, sidString)) {
                    registeredFolder = L"\\";
                }

                if (!registeredFolder.empty()) {
                    // Remove duplicate task in the alternate folder if present.
                    if (registeredFolder != L"\\") {
                        DeleteTaskInFolder(root.Get(), taskName);
                    } else if (preferredFolder != L"\\") {
                        ComPtr<ITaskFolder> sub;
                        if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, false, sub))
                            DeleteTaskInFolder(sub.Get(), taskName);
                    }
                    // Clean up legacy Run keys so Explorer doesn't launch a delayed duplicate.
                    DeleteRegistryRunValues(opt);
                    return AutoStartEngine::TaskScheduler;
                }
            }
        }
    }

    if (opt.allowRegistryFallback && WriteRegistryRunValue(opt.regValueName, exePath, args)) {
        if (!opt.legacyRegValueName.empty() && opt.legacyRegValueName != opt.regValueName) {
            DeleteRegistryValuesInKey(kRunKey, L"", opt.legacyRegValueName);
            DeleteRegistryValuesInKey(kStartupApprovedRunKey, L"", opt.legacyRegValueName);
        }
        return AutoStartEngine::Registry;
    }

    return AutoStartEngine::None;
}

bool DisableAutoStart(const AutoStartOptions& opt) {
    const std::wstring taskName = EffectiveTaskName(opt);
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    {
        ScopedComInit com;
        if (com.Usable()) {
            ComPtr<ITaskService> service;
            ComPtr<ITaskFolder> root;
            if (ConnectTaskService(service, root)) {
                DeleteTaskInFolder(root.Get(), taskName);
                if (preferredFolder != L"\\") {
                    ComPtr<ITaskFolder> sub;
                    if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, false, sub)) {
                        DeleteTaskInFolder(sub.Get(), taskName);
                        sub.Reset();
                        ScopedBstr bSub(preferredFolder);
                        root->DeleteFolder(bSub.Get(), 0); // Succeeds only if folder is now empty.
                    }
                }
            }
        }
    }

    DeleteRegistryRunValues(opt);
    return !QueryAutoStartStatus(opt).enabled;
}

bool SyncAutoStartWithConfig(bool desiredEnabled,
                             const std::wstring& exePath,
                             AutoStartEngine* outEngine,
                             const AutoStartOptions& opt) {
    if (desiredEnabled) {
        AutoStartEngine eng = EnableAutoStart(exePath, L"--autostart", opt);
        if (outEngine) *outEngine = eng;
        return eng != AutoStartEngine::None;
    }
    bool ok = DisableAutoStart(opt);
    if (outEngine) *outEngine = ok ? AutoStartEngine::None : GetAutoStartEngine(opt);
    return ok;
}

namespace {

std::wstring FormatDailyStartBoundary(int minuteOfDay) {
    int m = minuteOfDay % 1440;
    if (m < 0) m += 1440;
    const int hh = m / 60;
    const int mm = m % 60;
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"2026-01-01T%02d:%02d:00", hh, mm);
    return buf;
}

bool RegisterDailyApplyTask(ITaskService* service,
                            ITaskFolder* targetFolder,
                            const std::wstring& taskName,
                            const std::wstring& exePath,
                            int minuteOfDay,
                            const std::wstring& descText,
                            const std::wstring& samName,
                            const std::wstring& sidString) {
    if (!service || !targetFolder || taskName.empty() || exePath.empty()) return false;

    ComPtr<ITaskDefinition> taskDef;
    HRESULT hr = service->NewTask(0, taskDef.Put());
    if (FAILED(hr) || !taskDef) return false;

    {
        ComPtr<IRegistrationInfo> regInfo;
        if (SUCCEEDED(taskDef->get_RegistrationInfo(regInfo.Put())) && regInfo) {
            if (!samName.empty()) {
                ScopedBstr author(samName);
                regInfo->put_Author(author.Get());
            }
            ScopedBstr desc(descText);
            regInfo->put_Description(desc.Get());
        }
    }

    const std::wstring& userIdentity = !sidString.empty() ? sidString : samName;

    {
        ComPtr<IPrincipal> principal;
        if (FAILED(taskDef->get_Principal(principal.Put())) || !principal) return false;
        ScopedBstr id(L"Principal1");
        principal->put_Id(id.Get());
        if (!userIdentity.empty()) {
            ScopedBstr userId(userIdentity);
            principal->put_UserId(userId.Get());
        }
        if (FAILED(principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN))) return false;
        if (FAILED(principal->put_RunLevel(TASK_RUNLEVEL_LUA))) return false;
    }

    {
        ComPtr<ITaskSettings> settings;
        if (FAILED(taskDef->get_Settings(settings.Put())) || !settings) return false;
        if (FAILED(settings->put_Enabled(VARIANT_TRUE))) return false;
        if (FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE))) return false;
        if (FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE))) return false;
        settings->put_AllowDemandStart(VARIANT_TRUE);
        settings->put_RunOnlyIfIdle(VARIANT_FALSE);
        // Catch up missed transitions after sleep/hibernation or powered-off intervals.
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_Priority(4);
        {
            ComPtr<IIdleSettings> idle;
            if (SUCCEEDED(settings->get_IdleSettings(idle.Put())) && idle) {
                idle->put_StopOnIdleEnd(VARIANT_FALSE);
            }
        }
        {
            ComPtr<DwTaskSettings2> settings2;
            if (SUCCEEDED(settings->QueryInterface(kIidTaskSettings2, settings2.PutVoid())) && settings2) {
                settings2->put_DisallowStartOnRemoteAppSession(VARIANT_FALSE);
            }
        }
        ScopedBstr shortLimit(L"PT1M");
        if (FAILED(settings->put_ExecutionTimeLimit(shortLimit.Get()))) return false;
        if (FAILED(settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW))) return false;
    }

    {
        ComPtr<ITriggerCollection> triggers;
        if (FAILED(taskDef->get_Triggers(triggers.Put())) || !triggers) return false;
        ComPtr<ITrigger> trigger;
        if (FAILED(triggers->Create(TASK_TRIGGER_DAILY, trigger.Put())) || !trigger) return false;
        ComPtr<IDailyTrigger> daily;
        if (FAILED(trigger->QueryInterface(IID_IDailyTrigger, daily.PutVoid())) || !daily) return false;

        ScopedBstr trigId(L"DailyWallpaperSwitch");
        daily->put_Id(trigId.Get());
        if (FAILED(daily->put_Enabled(VARIANT_TRUE))) return false;
        if (FAILED(daily->put_DaysInterval(1))) return false;
        ScopedBstr boundary(FormatDailyStartBoundary(minuteOfDay));
        if (FAILED(daily->put_StartBoundary(boundary.Get()))) return false;
    }

    {
        ComPtr<IActionCollection> actions;
        if (FAILED(taskDef->get_Actions(actions.Put())) || !actions) return false;
        ComPtr<IAction> action;
        if (FAILED(actions->Create(TASK_ACTION_EXEC, action.Put())) || !action) return false;
        ComPtr<IExecAction> execAction;
        if (FAILED(action->QueryInterface(IID_IExecAction, execAction.PutVoid())) || !execAction)
            return false;

        ScopedBstr bPath(exePath);
        if (FAILED(execAction->put_Path(bPath.Get()))) return false;
        ScopedBstr bArgs(L"--apply");
        if (FAILED(execAction->put_Arguments(bArgs.Get()))) return false;
        const std::wstring workDir = ParentDir(exePath);
        if (!workDir.empty()) {
            ScopedBstr bDir(workDir);
            execAction->put_WorkingDirectory(bDir.Get());
        }
    }

    ComPtr<IRegisteredTask> registered;
    ScopedBstr bTaskName(taskName);
    ScopedVariant empty;
    hr = targetFolder->RegisterTaskDefinition(bTaskName.Get(),
                                              taskDef.Get(),
                                              TASK_CREATE_OR_UPDATE,
                                              empty.Get(),
                                              empty.Get(),
                                              TASK_LOGON_INTERACTIVE_TOKEN,
                                              empty.Get(),
                                              registered.Put());
    return SUCCEEDED(hr) && registered;
}

bool InspectDailyTaskInFolder(ITaskFolder* folder,
                              const std::wstring& taskName,
                              std::wstring& outBoundary,
                              std::wstring& outExePath) {
    outBoundary.clear();
    outExePath.clear();
    if (!folder || taskName.empty()) return false;

    ComPtr<IRegisteredTask> task;
    ScopedBstr bName(taskName);
    if (FAILED(folder->GetTask(bName.Get(), task.Put())) || !task) return false;

    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (FAILED(task->get_Enabled(&enabled)) || enabled == VARIANT_FALSE) return false;

    ComPtr<ITaskDefinition> def;
    if (FAILED(task->get_Definition(def.Put())) || !def) return false;

    {
        ComPtr<IActionCollection> actions;
        if (SUCCEEDED(def->get_Actions(actions.Put())) && actions) {
            long count = 0;
            if (SUCCEEDED(actions->get_Count(&count)) && count > 0) {
                ComPtr<IAction> action;
                if (SUCCEEDED(actions->get_Item(1, action.Put())) && action) {
                    ComPtr<IExecAction> execAction;
                    if (SUCCEEDED(action->QueryInterface(IID_IExecAction, execAction.PutVoid())) &&
                        execAction) {
                        ScopedBstr path;
                        if (SUCCEEDED(execAction->get_Path(path.Put())))
                            outExePath = path.ToString();
                    }
                }
            }
        }
    }

    {
        ComPtr<ITriggerCollection> triggers;
        if (SUCCEEDED(def->get_Triggers(triggers.Put())) && triggers) {
            long count = 0;
            if (SUCCEEDED(triggers->get_Count(&count))) {
                for (long i = 1; i <= count; ++i) {
                    ComPtr<ITrigger> trigger;
                    if (SUCCEEDED(triggers->get_Item(i, trigger.Put())) && trigger) {
                        TASK_TRIGGER_TYPE2 type = TASK_TRIGGER_EVENT;
                        if (SUCCEEDED(trigger->get_Type(&type)) && type == TASK_TRIGGER_DAILY) {
                            ScopedBstr sb;
                            if (SUCCEEDED(trigger->get_StartBoundary(sb.Put())))
                                outBoundary = sb.ToString();
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

} // namespace

bool EnableZeroResidentSchedule(const std::wstring& exePath,
                                int dayStartMinutes,
                                int nightStartMinutes,
                                const AutoStartOptions& opt) {
    if (exePath.empty() || opt.forceRegistryFallback) return false;
    const std::wstring baseName = EffectiveTaskName(opt);
    const std::wstring dayName = baseName + L"_Day";
    const std::wstring nightName = baseName + L"_Night";
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    ScopedComInit com;
    if (!com.Usable()) return false;

    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    if (!ConnectTaskService(service, root)) return false;

    std::wstring samName, sidString, safeUser;
    QueryCurrentUserIdentity(samName, sidString, safeUser);

    ComPtr<ITaskFolder> targetFolder;
    bool usingPreferred = OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, true, targetFolder);
    ITaskFolder* folder = usingPreferred ? targetFolder.Get() : root.Get();

    const bool dayOk = RegisterDailyApplyTask(
        service.Get(), folder, dayName, exePath, dayStartMinutes,
        L"Dynamic Wallpapers zero-resident daytime switch", samName, sidString);
    const bool nightOk = dayOk && RegisterDailyApplyTask(
        service.Get(), folder, nightName, exePath, nightStartMinutes,
        L"Dynamic Wallpapers zero-resident nighttime switch", samName, sidString);

    if (dayOk && nightOk) {
        if (usingPreferred && preferredFolder != L"\\") {
            DeleteTaskInFolder(root.Get(), dayName);
            DeleteTaskInFolder(root.Get(), nightName);
        }
        return true;
    }

    // Roll back partial registration on failure.
    DeleteTaskInFolder(folder, dayName);
    DeleteTaskInFolder(folder, nightName);
    return false;
}

bool DisableZeroResidentSchedule(const AutoStartOptions& opt) {
    const std::wstring baseName = EffectiveTaskName(opt);
    const std::wstring dayName = baseName + L"_Day";
    const std::wstring nightName = baseName + L"_Night";
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    ScopedComInit com;
    if (!com.Usable()) return false;

    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    if (!ConnectTaskService(service, root)) return false;

    DeleteTaskInFolder(root.Get(), dayName);
    DeleteTaskInFolder(root.Get(), nightName);
    if (preferredFolder != L"\\") {
        ComPtr<ITaskFolder> sub;
        if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, false, sub)) {
            DeleteTaskInFolder(sub.Get(), dayName);
            DeleteTaskInFolder(sub.Get(), nightName);
            sub.Reset();
            ScopedBstr bSub(preferredFolder);
            root->DeleteFolder(bSub.Get(), 0); // Only deletes if folder is completely empty.
        }
    }
    return true;
}

ZeroResidentStatus QueryZeroResidentStatus(const AutoStartOptions& opt) {
    ZeroResidentStatus st;
    if (opt.forceRegistryFallback) return st;

    const std::wstring baseName = EffectiveTaskName(opt);
    const std::wstring dayName = baseName + L"_Day";
    const std::wstring nightName = baseName + L"_Night";
    const std::wstring preferredFolder = NormalizeTaskFolder(opt.taskFolder);

    ScopedComInit com;
    if (!com.Usable()) return st;

    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    if (!ConnectTaskService(service, root)) return st;

    auto inspectFolder = [&](ITaskFolder* folder, const std::wstring& folderLabel) -> bool {
        std::wstring dayB, dayExe, nightB, nightExe;
        const bool d = InspectDailyTaskInFolder(folder, dayName, dayB, dayExe);
        const bool n = InspectDailyTaskInFolder(folder, nightName, nightB, nightExe);
        if (!d && !n) return false;
        st.hasDayTask = d;
        st.hasNightTask = n;
        st.active = d && n;
        st.dayStartBoundary = dayB;
        st.nightStartBoundary = nightB;
        st.exePath = !dayExe.empty() ? dayExe : nightExe;
        st.taskFolder = folderLabel;
        return true;
    };

    ComPtr<ITaskFolder> sub;
    if (OpenOrCreateTaskFolder(service.Get(), root.Get(), preferredFolder, false, sub) &&
        inspectFolder(sub.Get(), preferredFolder)) {
        return st;
    }
    if (preferredFolder != L"\\") {
        inspectFolder(root.Get(), L"\\");
    }
    return st;
}

bool SyncZeroResidentTasks(bool zeroResidentDesired,
                           bool autoSwitch,
                           int switchMode,
                           bool startOnBoot,
                           int dayStartMinutes,
                           int nightStartMinutes,
                           const std::wstring& exePath,
                           AutoStartEngine* outEngine,
                           const AutoStartOptions& opt) {
    const bool zeroActive = zeroResidentDesired && autoSwitch && (switchMode == 0);
    if (zeroActive) {
        const bool schedOk = EnableZeroResidentSchedule(exePath, dayStartMinutes, nightStartMinutes, opt);
        if (!schedOk) {
            if (outEngine) *outEngine = GetAutoStartEngine(opt);
            return false;
        }
        if (startOnBoot) {
            AutoStartEngine eng = EnableAutoStart(exePath, L"--apply", opt);
            if (outEngine) *outEngine = eng;
            return eng != AutoStartEngine::None;
        }
        DisableAutoStart(opt);
        if (outEngine) *outEngine = AutoStartEngine::None;
        return true;
    }

    DisableZeroResidentSchedule(opt);
    return SyncAutoStartWithConfig(startOnBoot, exePath, outEngine, opt);
}

} // namespace dw
