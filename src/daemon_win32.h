// ============================================================================
// daemon_win32.h - Pure Win32, zero-STL, zero-libstdc++ foundation for
//                  DynamicWallpapers.exe background daemon.
//
// Static imports required: KERNEL32.dll, USER32.dll, ADVAPI32.dll only.
// SHELL32.dll, OLE32.dll, OLEAUT32.dll, and IMM32.dll are resolved lazily at
// runtime only when actually needed.
// ============================================================================
#pragma once
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <oleauto.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <sddl.h>
#include <stdint.h>

// Fallback ABI definitions for older MinGW-w64 headers.
#ifndef FOF_ALLOWUNDO
#define FOF_ALLOWUNDO 0x0040
#endif
#ifndef FOF_NOCONFIRMATION
#define FOF_NOCONFIRMATION 0x0010
#endif
#ifndef FOF_SILENT
#define FOF_SILENT 0x0004
#endif
#ifndef FOF_NOERRORUI
#define FOF_NOERRORUI 0x0400
#endif
#ifndef STACK_SIZE_PARAM_IS_A_RESERVATION
#define STACK_SIZE_PARAM_IS_A_RESERVATION 0x00010000
#endif
#ifndef PROCESS_POWER_THROTTLING_CURRENT_VERSION
#define PROCESS_POWER_THROTTLING_CURRENT_VERSION 1
#endif
#ifndef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
#define PROCESS_POWER_THROTTLING_EXECUTION_SPEED 0x1
#endif
#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif

namespace dwd {

// ---------------------------------------------------------------------------
// ABI-stable Win11 EcoQoS structs & COM interfaces / GUIDs (zero uuid/taskschd link)
// ---------------------------------------------------------------------------
struct DwPowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};

struct DECLSPEC_NOVTABLE DwTaskSettings2 : public IDispatch {
    virtual HRESULT STDMETHODCALLTYPE get_DisallowStartOnRemoteAppSession(VARIANT_BOOL* pDisallowStart) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DisallowStartOnRemoteAppSession(VARIANT_BOOL disallowStart) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_UseUnifiedSchedulingEngine(VARIANT_BOOL* pUseUnifiedEngine) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UseUnifiedSchedulingEngine(VARIANT_BOOL useUnifiedEngine) = 0;
};

static constexpr GUID kClsidDesktopWallpaper = {
    0xc2cf3110, 0x460e, 0x4fc1, {0xb9, 0xd0, 0x8a, 0x1c, 0x0c, 0x9c, 0xc4, 0xbd}
};
static constexpr GUID kIidIDesktopWallpaper = {
    0xb92b56a9, 0x8b55, 0x4e14, {0x9a, 0x89, 0x01, 0x99, 0xbb, 0xb6, 0xf9, 0x3b}
};
static constexpr GUID kClsidTaskScheduler = {
    0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}
};
static constexpr GUID kIidITaskService = {
    0x2faba4c7, 0x4da9, 0x4013, {0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85}
};
static constexpr GUID kIidILogonTrigger = {
    0x72dade38, 0xfae4, 0x4b3e, {0xba, 0xf4, 0x5d, 0x00, 0x9a, 0xf0, 0x2b, 0x1c}
};
static constexpr GUID kIidIExecAction = {
    0x4c3d624d, 0xfd6b, 0x49a3, {0xb9, 0xb7, 0x09, 0xcb, 0x3c, 0xd3, 0xf0, 0x47}
};
static constexpr GUID kIidITaskSettings2 = {
    0x2c05c3f0, 0x6eed, 0x4c05, {0xa1, 0x5f, 0xed, 0x7d, 0x7a, 0x98, 0xa3, 0x69}
};
static constexpr GUID kClsidFileOperation = {
    0x3ad05575, 0x8857, 0x4850, {0x92, 0x77, 0x11, 0xb8, 0x5b, 0xdb, 0x8e, 0x09}
};
static constexpr GUID kIidIFileOperation = {
    0x947aab5f, 0x0a5c, 0x4c13, {0xb4, 0xd6, 0x4b, 0xf7, 0x83, 0x6f, 0xc9, 0xf8}
};
static constexpr GUID kIidIShellItem = {
    0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}
};

// ---------------------------------------------------------------------------
// Low-level memory & character helpers (zero CRT printf/STL bloat)
// ---------------------------------------------------------------------------
inline void MemCopy(void* dst, const void* src, size_t bytes) {
    BYTE* d = static_cast<BYTE*>(dst);
    const BYTE* s = static_cast<const BYTE*>(src);
    for (size_t i = 0; i < bytes; ++i) d[i] = s[i];
}

inline void MemZero(void* dst, size_t bytes) {
    BYTE* d = static_cast<BYTE*>(dst);
    for (size_t i = 0; i < bytes; ++i) d[i] = 0;
}

inline void* HeapAllocZ(size_t bytes) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes ? bytes : 1);
}

inline void HeapFreeSafe(void* p) {
    if (p) HeapFree(GetProcessHeap(), 0, p);
}

inline size_t WLen(const wchar_t* s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n] != L'\0') ++n;
    return n;
}

inline size_t ALen(const char* s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

inline wchar_t ToLowerAsciiW(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
}

inline bool EqualsW(const wchar_t* a, const wchar_t* b) {
    if (!a) a = L"";
    if (!b) b = L"";
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

inline bool EqualsIW(const wchar_t* a, const wchar_t* b) {
    if (!a) a = L"";
    if (!b) b = L"";
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

inline bool StartsWithW(const wchar_t* str, const wchar_t* prefix) {
    if (!str || !prefix) return false;
    while (*prefix) {
        if (*str != *prefix) return false;
        ++str;
        ++prefix;
    }
    return true;
}

inline bool ContainsW(const wchar_t* haystack, const wchar_t* needle) {
    if (!haystack || !needle) return false;
    if (!needle[0]) return true;
    const size_t nlen = WLen(needle);
    for (const wchar_t* p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] == needle[i]) ++i;
        if (i == nlen) return true;
    }
    return false;
}

inline int ParseIntW(const wchar_t* s, int fallback = 0) {
    if (!s) return fallback;
    while (*s == L' ' || *s == L'\t') ++s;
    bool neg = false;
    if (*s == L'-') {
        neg = true;
        ++s;
    } else if (*s == L'+') {
        ++s;
    }
    if (*s < L'0' || *s > L'9') return fallback;
    int val = 0;
    while (*s >= L'0' && *s <= L'9') {
        val = val * 10 + (*s - L'0');
        ++s;
    }
    return neg ? -val : val;
}

inline bool IsSpaceW(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

inline bool IsAlnumW(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

// ---------------------------------------------------------------------------
// Tiny ASCII buffer formatter (zero snprintf / libmingwex printf dependency)
// ---------------------------------------------------------------------------
struct AsciiBuf {
    char* data = nullptr;
    size_t cap = 0;
    size_t len = 0;

    AsciiBuf(char* buf, size_t capacity) : data(buf), cap(capacity), len(0) {
        if (data && cap > 0) data[0] = '\0';
    }

    void put(char c) {
        if (len + 1 < cap) {
            data[len++] = c;
            data[len] = '\0';
        }
    }

    void str(const char* s) {
        if (!s) return;
        while (*s) put(*s++);
    }

    void u64(ULONGLONG v) {
        char tmp[24];
        size_t n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + (v % 10));
            v /= 10;
        } while (v > 0 && n < sizeof(tmp));
        while (n > 0) put(tmp[--n]);
    }

    void u64Pad(ULONGLONG v, size_t width) {
        char tmp[24];
        size_t n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + (v % 10));
            v /= 10;
        } while (v > 0 && n < sizeof(tmp));
        for (size_t pad = n; pad < width; ++pad) put('0');
        while (n > 0) put(tmp[--n]);
    }

    void i32(int v) {
        if (v < 0) {
            put('-');
            u64(static_cast<ULONGLONG>(-static_cast<LONGLONG>(v)));
        } else {
            u64(static_cast<ULONGLONG>(v));
        }
    }

    // Format non-negative milliseconds as fixed 3 decimal places from QPC ticks.
    void qpcMs3(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER freq) {
        if (freq.QuadPart <= 0 || t1.QuadPart <= t0.QuadPart) {
            str("0.000");
            return;
        }
        const ULONGLONG delta = static_cast<ULONGLONG>(t1.QuadPart - t0.QuadPart);
        const ULONGLONG f = static_cast<ULONGLONG>(freq.QuadPart);
        // Compute micro-milliseconds (1/1000 ms) without floating-point overflow.
        const ULONGLONG wholeSec = delta / f;
        const ULONGLONG remTicks = delta % f;
        const ULONGLONG microMs = wholeSec * 1000000ULL + (remTicks * 1000000ULL + f / 2ULL) / f;
        u64(microMs / 1000ULL);
        put('.');
        u64Pad(microMs % 1000ULL, 3);
    }
};

// ---------------------------------------------------------------------------
// Heap-backed wide string (all-zero default state, zero STL / operator new)
// ---------------------------------------------------------------------------
class DwStr {
public:
    DwStr() = default;
    DwStr(const wchar_t* s) { assign(s); }
    DwStr(const wchar_t* s, size_t n) { assign(s, n); }
    DwStr(const DwStr& o) { assign(o.ptr_, o.len_); }
    DwStr(DwStr&& o) noexcept : ptr_(o.ptr_), len_(o.len_), cap_(o.cap_) {
        o.ptr_ = nullptr;
        o.len_ = 0;
        o.cap_ = 0;
    }
    ~DwStr() { clear(); }

    DwStr& operator=(const DwStr& o) {
        if (this != &o) assign(o.ptr_, o.len_);
        return *this;
    }
    DwStr& operator=(DwStr&& o) noexcept {
        if (this != &o) moveFrom(o);
        return *this;
    }
    DwStr& operator=(const wchar_t* s) {
        assign(s);
        return *this;
    }

    void moveFrom(DwStr& o) noexcept {
        clear();
        ptr_ = o.ptr_;
        len_ = o.len_;
        cap_ = o.cap_;
        o.ptr_ = nullptr;
        o.len_ = 0;
        o.cap_ = 0;
    }

    void clear() {
        if (ptr_) {
            HeapFreeSafe(ptr_);
            ptr_ = nullptr;
        }
        len_ = 0;
        cap_ = 0;
    }

    bool empty() const { return len_ == 0; }
    size_t size() const { return len_; }
    const wchar_t* c_str() const { return ptr_ ? ptr_ : L""; }
    wchar_t* data() { return ptr_; }
    const wchar_t* data() const { return ptr_ ? ptr_ : L""; }
    wchar_t front() const { return len_ ? ptr_[0] : L'\0'; }
    wchar_t back() const { return len_ ? ptr_[len_ - 1] : L'\0'; }
    wchar_t& operator[](size_t i) { return ptr_[i]; }
    wchar_t operator[](size_t i) const { return ptr_[i]; }

    bool reserve(size_t needChars) {
        const size_t want = needChars + 1;
        if (want <= cap_) return true;
        size_t nextCap = cap_ ? cap_ * 2 : 32;
        while (nextCap < want) nextCap *= 2;
        wchar_t* next = static_cast<wchar_t*>(
            ptr_ ? HeapReAlloc(GetProcessHeap(), 0, ptr_, nextCap * sizeof(wchar_t))
                 : HeapAlloc(GetProcessHeap(), 0, nextCap * sizeof(wchar_t)));
        if (!next) return false;
        ptr_ = next;
        cap_ = nextCap;
        ptr_[len_] = L'\0';
        return true;
    }

    bool resize(size_t newLen) {
        if (newLen == 0) {
            if (ptr_) ptr_[0] = L'\0';
            len_ = 0;
            return true;
        }
        if (!reserve(newLen)) return false;
        for (size_t i = len_; i < newLen; ++i) ptr_[i] = L'\0';
        ptr_[newLen] = L'\0';
        len_ = newLen;
        return true;
    }

    void assign(const wchar_t* s, size_t n) {
        if (!s || n == 0) {
            if (ptr_) ptr_[0] = L'\0';
            len_ = 0;
            return;
        }
        // Guard against aliasing our own buffer.
        if (ptr_ && s >= ptr_ && s < ptr_ + cap_) {
            DwStr tmp(s, n);
            moveFrom(tmp);
            return;
        }
        if (!reserve(n)) return;
        MemCopy(ptr_, s, n * sizeof(wchar_t));
        len_ = n;
        ptr_[len_] = L'\0';
    }

    void assign(const wchar_t* s) { assign(s, WLen(s)); }

    void append(const wchar_t* s, size_t n) {
        if (!s || n == 0) return;
        if (ptr_ && s >= ptr_ && s < ptr_ + cap_) {
            DwStr tmp(s, n);
            append(tmp.ptr_, tmp.len_);
            return;
        }
        if (!reserve(len_ + n)) return;
        MemCopy(ptr_ + len_, s, n * sizeof(wchar_t));
        len_ += n;
        ptr_[len_] = L'\0';
    }

    void append(const wchar_t* s) { append(s, WLen(s)); }
    void append(const DwStr& o) { append(o.ptr_, o.len_); }

    void appendChar(wchar_t c) {
        if (!reserve(len_ + 1)) return;
        ptr_[len_++] = c;
        ptr_[len_] = L'\0';
    }

    void appendInt(int v) {
        if (v < 0) {
            appendChar(L'-');
            appendU64(static_cast<ULONGLONG>(-static_cast<LONGLONG>(v)));
        } else {
            appendU64(static_cast<ULONGLONG>(v));
        }
    }

    void appendU64(ULONGLONG v) {
        wchar_t tmp[24];
        size_t n = 0;
        do {
            tmp[n++] = static_cast<wchar_t>(L'0' + (v % 10));
            v /= 10;
        } while (v > 0 && n < 24);
        while (n > 0) appendChar(tmp[--n]);
    }

    void popBack() {
        if (len_ > 0) {
            --len_;
            ptr_[len_] = L'\0';
        }
    }

    bool equals(const wchar_t* o) const { return EqualsW(c_str(), o); }
    bool equals(const DwStr& o) const { return len_ == o.len_ && EqualsW(c_str(), o.c_str()); }
    bool equalsI(const wchar_t* o) const { return EqualsIW(c_str(), o); }
    bool equalsI(const DwStr& o) const { return EqualsIW(c_str(), o.c_str()); }
    bool startsWith(const wchar_t* prefix) const { return StartsWithW(c_str(), prefix); }

    size_t findChar(wchar_t ch, size_t start = 0) const {
        for (size_t i = start; i < len_; ++i) {
            if (ptr_[i] == ch) return i;
        }
        return static_cast<size_t>(-1);
    }

    size_t findLastOf(const wchar_t* chars) const {
        if (!chars || len_ == 0) return static_cast<size_t>(-1);
        for (size_t i = len_; i > 0; --i) {
            const wchar_t c = ptr_[i - 1];
            for (const wchar_t* p = chars; *p; ++p) {
                if (c == *p) return i - 1;
            }
        }
        return static_cast<size_t>(-1);
    }

    DwStr substr(size_t pos, size_t count = static_cast<size_t>(-1)) const {
        if (pos >= len_) return DwStr();
        const size_t avail = len_ - pos;
        const size_t n = (count < avail) ? count : avail;
        return DwStr(ptr_ + pos, n);
    }

private:
    wchar_t* ptr_ = nullptr;
    size_t len_ = 0;
    size_t cap_ = 0;
};

// ---------------------------------------------------------------------------
// Heap-backed byte buffer
// ---------------------------------------------------------------------------
class DwBytes {
public:
    DwBytes() = default;
    ~DwBytes() { clear(); }
    DwBytes(const DwBytes&) = delete;
    DwBytes& operator=(const DwBytes&) = delete;

    void clear() {
        HeapFreeSafe(ptr_);
        ptr_ = nullptr;
        len_ = 0;
        cap_ = 0;
    }

    bool resize(size_t n) {
        if (n > cap_) {
            BYTE* next = static_cast<BYTE*>(
                ptr_ ? HeapReAlloc(GetProcessHeap(), 0, ptr_, n)
                     : HeapAlloc(GetProcessHeap(), 0, n));
            if (!next) return false;
            ptr_ = next;
            cap_ = n;
        }
        len_ = n;
        return true;
    }

    BYTE* data() { return ptr_; }
    const BYTE* data() const { return ptr_; }
    size_t size() const { return len_; }

private:
    BYTE* ptr_ = nullptr;
    size_t len_ = 0;
    size_t cap_ = 0;
};

// ---------------------------------------------------------------------------
// Generic zero-STL growable array for types with all-zero default state,
// clear(), and moveFrom(T&).
// ---------------------------------------------------------------------------
template <typename T>
class DwArray {
public:
    DwArray() = default;
    ~DwArray() { clear(); }
    DwArray(const DwArray&) = delete;
    DwArray& operator=(const DwArray&) = delete;

    void clear() {
        if (ptr_) {
            for (size_t i = 0; i < len_; ++i) ptr_[i].clear();
            HeapFreeSafe(ptr_);
            ptr_ = nullptr;
        }
        len_ = 0;
        cap_ = 0;
    }

    void moveFrom(DwArray& o) noexcept {
        clear();
        ptr_ = o.ptr_;
        len_ = o.len_;
        cap_ = o.cap_;
        o.ptr_ = nullptr;
        o.len_ = 0;
        o.cap_ = 0;
    }

    void swap(DwArray& o) noexcept {
        T* tp = ptr_; ptr_ = o.ptr_; o.ptr_ = tp;
        size_t tl = len_; len_ = o.len_; o.len_ = tl;
        size_t tc = cap_; cap_ = o.cap_; o.cap_ = tc;
    }

    bool empty() const { return len_ == 0; }
    size_t size() const { return len_; }
    T* data() { return ptr_; }
    const T* data() const { return ptr_; }
    T& operator[](size_t i) { return ptr_[i]; }
    const T& operator[](size_t i) const { return ptr_[i]; }
    T& front() { return ptr_[0]; }
    const T& front() const { return ptr_[0]; }
    T& back() { return ptr_[len_ - 1]; }
    const T& back() const { return ptr_[len_ - 1]; }

    T* pushBackMove(T& val) {
        if (!growFor(len_ + 1)) return nullptr;
        ptr_[len_].moveFrom(val);
        return &ptr_[len_++];
    }

    T* emplaceBack() {
        if (!growFor(len_ + 1)) return nullptr;
        MemZero(&ptr_[len_], sizeof(T));
        return &ptr_[len_++];
    }

    void eraseAt(size_t idx) {
        if (idx >= len_) return;
        ptr_[idx].clear();
        for (size_t i = idx + 1; i < len_; ++i) {
            ptr_[i - 1].moveFrom(ptr_[i]);
        }
        --len_;
    }

private:
    bool growFor(size_t need) {
        if (need <= cap_) return true;
        size_t nextCap = cap_ ? cap_ * 2 : 8;
        while (nextCap < need) nextCap *= 2;
        T* next = static_cast<T*>(HeapAllocZ(nextCap * sizeof(T)));
        if (!next) return false;
        for (size_t i = 0; i < len_; ++i) {
            next[i].moveFrom(ptr_[i]);
        }
        HeapFreeSafe(ptr_);
        ptr_ = next;
        cap_ = nextCap;
        return true;
    }

    T* ptr_ = nullptr;
    size_t len_ = 0;
    size_t cap_ = 0;
};

// ---------------------------------------------------------------------------
// Dynamic DLL resolvers (zero static link to shell32/ole32/oleaut32/imm32)
// ---------------------------------------------------------------------------
template <typename Fn>
inline Fn ResolveProc(HMODULE mod, const char* name) {
    if (!mod) return nullptr;
    FARPROC raw = GetProcAddress(mod, name);
    Fn out = nullptr;
    if (raw) MemCopy(&out, &raw, sizeof(out));
    return out;
}

inline void DisableImeForProcess() {
    // Only call if user32 already mapped imm32.dll (CJK/IME systems); never force-load imm32.dll.
    HMODULE hImm = GetModuleHandleW(L"imm32.dll");
    if (!hImm) return;
    using FnImmDisableIME = BOOL(WINAPI*)(DWORD);
    if (auto fn = ResolveProc<FnImmDisableIME>(hImm, "ImmDisableIME")) {
        fn(static_cast<DWORD>(-1));
    }
}

inline void SetDpiAwarePerMonitorV2() {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    using FnSetDpi = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto fn = ResolveProc<FnSetDpi>(hUser, "SetProcessDpiAwarenessContext")) {
        fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
}

inline void SetEfficiencyMode(bool enable) {
    HMODULE hKernel = GetModuleHandleW(L"kernel32.dll");
    using FnSetProcInfo = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID, DWORD);
    if (auto fn = ResolveProc<FnSetProcInfo>(hKernel, "SetProcessInformation")) {
        DwPowerThrottlingState st{};
        st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
                         PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        st.StateMask = enable ? st.ControlMask : 0;
        // ProcessPowerThrottling == 4
        fn(GetCurrentProcess(), 4u, &st, sizeof(st));
    }
}

inline HMODULE LazyShell32() {
    static HMODULE mod = nullptr;
    if (!mod) mod = LoadLibraryW(L"shell32.dll");
    return mod;
}

inline HMODULE LazyOle32() {
    static HMODULE mod = nullptr;
    if (!mod) mod = LoadLibraryW(L"ole32.dll");
    return mod;
}

inline HMODULE LazyOleAut32() {
    static HMODULE mod = nullptr;
    if (!mod) mod = LoadLibraryW(L"oleaut32.dll");
    return mod;
}

inline BOOL DynShellNotifyIconW(DWORD msg, PNOTIFYICONDATAW nid) {
    using Fn = BOOL(WINAPI*)(DWORD, PNOTIFYICONDATAW);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyShell32(), "Shell_NotifyIconW");
    return fn ? fn(msg, nid) : FALSE;
}

inline HRESULT DynSHQueryUserNotificationState(DWORD* state) {
    using Fn = HRESULT(WINAPI*)(DWORD*);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyShell32(), "SHQueryUserNotificationState");
    return fn ? fn(state) : E_NOTIMPL;
}

inline HRESULT DynSHGetFolderPathW(HWND owner, int csidl, HANDLE token, DWORD flags, LPWSTR path) {
    using Fn = HRESULT(WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyShell32(), "SHGetFolderPathW");
    return fn ? fn(owner, csidl, token, flags, path) : E_FAIL;
}

inline HRESULT DynSHCreateItemFromParsingName(PCWSTR path, IBindCtx* pbc, REFIID riid, void** ppv) {
    using Fn = HRESULT(WINAPI*)(PCWSTR, IBindCtx*, REFIID, void**);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyShell32(), "SHCreateItemFromParsingName");
    return fn ? fn(path, pbc, riid, ppv) : E_FAIL;
}

inline HRESULT DynCoInitializeEx(LPVOID pv, DWORD coInit) {
    using Fn = HRESULT(WINAPI*)(LPVOID, DWORD);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOle32(), "CoInitializeEx");
    return fn ? fn(pv, coInit) : E_FAIL;
}

inline void DynCoUninitialize() {
    using Fn = void(WINAPI*)();
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOle32(), "CoUninitialize");
    if (fn) fn();
}

inline HRESULT DynCoCreateInstance(REFCLSID rclsid, LPUNKNOWN outer, DWORD clsCtx, REFIID riid, LPVOID* ppv) {
    using Fn = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOle32(), "CoCreateInstance");
    return fn ? fn(rclsid, outer, clsCtx, riid, ppv) : E_FAIL;
}

inline void DynCoTaskMemFree(LPVOID pv) {
    using Fn = void(WINAPI*)(LPVOID);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOle32(), "CoTaskMemFree");
    if (fn) fn(pv);
}

inline void FreeUnusedComIfLoaded() {
    HMODULE hOle = GetModuleHandleW(L"ole32.dll");
    if (!hOle) return;
    using Fn = void(WINAPI*)(DWORD, DWORD);
    if (auto fn = ResolveProc<Fn>(hOle, "CoFreeUnusedLibrariesEx")) {
        fn(0, 0);
    }
}

inline BSTR DynSysAllocString(const OLECHAR* s) {
    using Fn = BSTR(WINAPI*)(const OLECHAR*);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "SysAllocString");
    return fn ? fn(s) : nullptr;
}

inline BSTR DynSysAllocStringLen(const OLECHAR* s, UINT len) {
    using Fn = BSTR(WINAPI*)(const OLECHAR*, UINT);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "SysAllocStringLen");
    return fn ? fn(s, len) : nullptr;
}

inline void DynSysFreeString(BSTR b) {
    if (!b) return;
    using Fn = void(WINAPI*)(BSTR);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "SysFreeString");
    if (fn) fn(b);
}

inline UINT DynSysStringLen(BSTR b) {
    if (!b) return 0;
    using Fn = UINT(WINAPI*)(BSTR);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "SysStringLen");
    return fn ? fn(b) : 0;
}

inline void DynVariantInit(VARIANTARG* v) {
    using Fn = void(WINAPI*)(VARIANTARG*);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "VariantInit");
    if (fn) fn(v);
    else MemZero(v, sizeof(*v));
}

inline void DynVariantClear(VARIANTARG* v) {
    using Fn = HRESULT(WINAPI*)(VARIANTARG*);
    static Fn fn = nullptr;
    if (!fn) fn = ResolveProc<Fn>(LazyOleAut32(), "VariantClear");
    if (fn) fn(v);
}

// ---------------------------------------------------------------------------
// Zero-shell32 Windows command-line splitter (matches CommandLineToArgvW rules)
// ---------------------------------------------------------------------------
inline void ParseCommandLine(const wchar_t* cmdLine, DwArray<DwStr>& outArgs) {
    outArgs.clear();
    if (!cmdLine) return;
    const wchar_t* p = cmdLine;
    while (*p) {
        while (*p == L' ' || *p == L'\t') ++p;
        if (!*p) break;

        DwStr arg;
        bool inQuotes = false;
        while (*p) {
            if (*p == L'\\') {
                size_t bs = 0;
                while (*p == L'\\') { ++bs; ++p; }
                if (*p == L'"') {
                    for (size_t i = 0; i < bs / 2; ++i) arg.appendChar(L'\\');
                    if (bs % 2 == 1) {
                        arg.appendChar(L'"');
                        ++p;
                    } else {
                        inQuotes = !inQuotes;
                        ++p;
                    }
                } else {
                    for (size_t i = 0; i < bs; ++i) arg.appendChar(L'\\');
                }
            } else if (*p == L'"') {
                if (inQuotes && p[1] == L'"') {
                    arg.appendChar(L'"');
                    p += 2;
                } else {
                    inQuotes = !inQuotes;
                    ++p;
                }
            } else if (!inQuotes && (*p == L' ' || *p == L'\t')) {
                break;
            } else {
                arg.appendChar(*p++);
            }
        }
        outArgs.pushBackMove(arg);
    }
}

// ---------------------------------------------------------------------------
// Paths & filesystem helpers (GetEnvironmentVariableW(APPDATA) fast-path)
// ---------------------------------------------------------------------------
inline DwStr JoinPath(const wchar_t* a, const wchar_t* b) {
    if (!a || !a[0]) return DwStr(b);
    DwStr r(a);
    if (!r.empty() && r.back() != L'\\' && r.back() != L'/') r.appendChar(L'\\');
    if (b && (b[0] == L'\\' || b[0] == L'/')) ++b;
    if (b && b[0]) r.append(b);
    return r;
}

inline bool FileExists(const wchar_t* p) {
    if (!p || !p[0]) return false;
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

inline bool DirExists(const wchar_t* p) {
    if (!p || !p[0]) return false;
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

inline void EnsureDir(const wchar_t* dir) {
    if (!dir || !dir[0]) return;
    DwStr cur;
    for (size_t i = 0; dir[i]; ++i) {
        cur.appendChar(dir[i]);
        if ((dir[i] == L'\\' || dir[i] == L'/') && cur.size() > 3) {
            CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir, nullptr);
}

inline DwStr ExePath() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return DwStr(buf, n < MAX_PATH * 2 ? n : 0);
}

inline DwStr ExeDir() {
    DwStr p = ExePath();
    size_t s = p.findLastOf(L"\\/");
    return s == static_cast<size_t>(-1) ? DwStr() : p.substr(0, s);
}

inline DwStr RoamingAppDataRoot() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH * 2);
    if (n > 0 && n < MAX_PATH * 2) {
        return DwStr(buf, n);
    }
    buf[0] = L'\0';
    if (SUCCEEDED(DynSHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf)) && buf[0]) {
        return DwStr(buf);
    }
    return DwStr();
}

inline DwStr NormalizeDirPath(DwStr p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.popBack();
    if (p.empty()) return DwStr();
    wchar_t full[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(p.c_str(), MAX_PATH * 4, full, nullptr);
    if (n > 0 && n < MAX_PATH * 4) {
        DwStr out(full, n);
        while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.popBack();
        return out;
    }
    return p;
}

inline DwStr ResolvePortableDataDirForExeDir(const DwStr& exeDir) {
    wchar_t envBuf[MAX_PATH * 2];
    DWORD envLen = GetEnvironmentVariableW(L"DW_PORTABLE_DIR", envBuf, MAX_PATH * 2);
    if (envLen > 0 && envLen < MAX_PATH * 2) {
        size_t b = 0, e = envLen;
        while (b < e && (envBuf[b] == L' ' || envBuf[b] == L'\t' || envBuf[b] == L'"')) ++b;
        while (e > b && (envBuf[e - 1] == L' ' || envBuf[e - 1] == L'\t' || envBuf[e - 1] == L'"')) --e;
        if (e > b) return NormalizeDirPath(DwStr(envBuf + b, e - b));
    }

    if (exeDir.empty()) return DwStr();
    DwStr marker = JoinPath(exeDir.c_str(), L"portable.mode");
    if (!FileExists(marker.c_str())) return DwStr();

    HANDLE h = CreateFileW(marker.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return NormalizeDirPath(exeDir);

    char raw[1024];
    DWORD rd = 0;
    ReadFile(h, raw, sizeof(raw) - 1, &rd, nullptr);
    CloseHandle(h);

    const char* p = raw;
    size_t len = rd;
    if (len >= 3 && static_cast<unsigned char>(p[0]) == 0xEF &&
        static_cast<unsigned char>(p[1]) == 0xBB && static_cast<unsigned char>(p[2]) == 0xBF) {
        p += 3;
        len -= 3;
    }
    while (len > 0 && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) { ++p; --len; }
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) --len;
    if (len == 0) return NormalizeDirPath(exeDir);

    int wlen = MultiByteToWideChar(CP_UTF8, 0, p, static_cast<int>(len), nullptr, 0);
    if (wlen <= 0) return NormalizeDirPath(exeDir);
    DwStr rel;
    if (!rel.resize(static_cast<size_t>(wlen))) return NormalizeDirPath(exeDir);
    MultiByteToWideChar(CP_UTF8, 0, p, static_cast<int>(len), rel.data(), wlen);

    const bool isAbs = (rel.size() >= 2 && rel[1] == L':') ||
                       (rel.size() >= 2 && rel[0] == L'\\' && rel[1] == L'\\');
    return NormalizeDirPath(isAbs ? rel : JoinPath(exeDir.c_str(), rel.c_str()));
}

inline DwStr PortableDataDir() {
    return ResolvePortableDataDirForExeDir(ExeDir());
}

inline bool IsPortableMode() {
    return !PortableDataDir().empty();
}

inline DwStr AppDataDir() {
    DwStr portable = PortableDataDir();
    if (!portable.empty()) {
        EnsureDir(portable.c_str());
        return portable;
    }

    static bool s_ready = false;
    static wchar_t s_cached[MAX_PATH * 2] = {};
    if (s_ready) return DwStr(s_cached);

    DwStr root = RoamingAppDataRoot();
    if (!root.empty()) {
        DwStr d = JoinPath(root.c_str(), L"Dynamic Wallpapers");
        if (GetFileAttributesW(d.c_str()) == INVALID_FILE_ATTRIBUTES) {
            DwStr oldDir = JoinPath(root.c_str(), L"TimeWall");
            if (GetFileAttributesW(oldDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
                if (!MoveFileExW(oldDir.c_str(), d.c_str(), MOVEFILE_COPY_ALLOWED)) {
                    CreateDirectoryW(d.c_str(), nullptr);
                    DwStr oldIni = JoinPath(oldDir.c_str(), L"config.ini");
                    DwStr newIni = JoinPath(d.c_str(), L"config.ini");
                    CopyFileW(oldIni.c_str(), newIni.c_str(), FALSE);
                }
            }
        }
        CreateDirectoryW(d.c_str(), nullptr);
        if (d.size() < MAX_PATH * 2) {
            MemCopy(s_cached, d.c_str(), (d.size() + 1) * sizeof(wchar_t));
            s_ready = true;
        }
        return d;
    }
    return DwStr();
}

inline DwStr ConfigPath() {
    DwStr ad = AppDataDir();
    return ad.empty() ? DwStr() : JoinPath(ad.c_str(), L"config.ini");
}

inline void CollectThemeDirs(DwArray<DwStr>& dirs) {
    dirs.clear();
    DwStr portable = PortableDataDir();
    if (!portable.empty()) {
        DwStr pThemes = JoinPath(portable.c_str(), L"themes");
        dirs.pushBackMove(pThemes);
        DwStr exeD = ExeDir();
        if (!exeD.empty()) {
            DwStr exeThemes = JoinPath(exeD.c_str(), L"themes");
            if (!dirs[0].equalsI(exeThemes)) dirs.pushBackMove(exeThemes);
        }
        return;
    }
    DwStr exeD = ExeDir();
    if (!exeD.empty()) {
        DwStr t = JoinPath(exeD.c_str(), L"themes");
        dirs.pushBackMove(t);
    }
    DwStr root = RoamingAppDataRoot();
    if (!root.empty()) {
        DwStr leg = JoinPath(JoinPath(root.c_str(), L"TimeWall").c_str(), L"themes");
        bool dup = false;
        for (size_t i = 0; i < dirs.size(); ++i) if (dirs[i].equals(leg)) dup = true;
        if (!dup) dirs.pushBackMove(leg);
    }
    DwStr ad = AppDataDir();
    if (!ad.empty()) {
        DwStr user = JoinPath(ad.c_str(), L"themes");
        bool dup = false;
        for (size_t i = 0; i < dirs.size(); ++i) if (dirs[i].equals(user)) dup = true;
        if (!dup) dirs.pushBackMove(user);
    }
}

// ---------------------------------------------------------------------------
// Localization helpers (zero STL)
// ---------------------------------------------------------------------------
static constexpr wchar_t kUninstallKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DynamicWallpapers";
static constexpr wchar_t kInstallLanguageValue[] = L"InstallLanguage";

inline bool WindowsPrefersChinese() {
    ULONG count = 0, size = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) && size > 1) {
        DwStr preferred;
        if (preferred.resize(size)) {
            if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, preferred.data(), &size) && count) {
                wchar_t lang[9] = {};
                if (GetLocaleInfoEx(preferred.c_str(), LOCALE_SISO639LANGNAME, lang, 9)) {
                    return lstrcmpiW(lang, L"zh") == 0;
                }
            }
        }
    }
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
}

inline bool ResolveLanguageChinese(const wchar_t* tag, bool windowsChinese) {
    if (EqualsIW(tag, L"zh-CN")) return true;
    if (EqualsIW(tag, L"en-US")) return false;
    return windowsChinese;
}

inline bool InstalledLanguageIsChinese() {
    const bool winZh = WindowsPrefersChinese();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return winZh;
    }
    wchar_t tag[16] = {};
    DWORD sz = sizeof(tag);
    if (RegGetValueW(key, nullptr, kInstallLanguageValue, RRF_RT_REG_SZ, nullptr, tag, &sz) != ERROR_SUCCESS) {
        tag[0] = L'\0';
    }
    RegCloseKey(key);
    return ResolveLanguageChinese(tag, winZh);
}

// ---------------------------------------------------------------------------
// Daemon Config (100% lossless roundtrip of all 20 config.ini fields)
// ---------------------------------------------------------------------------
struct DwConfig {
    DwStr theme;
    bool noTheme = false;
    int dayStart = 6 * 60;
    int nightStart = 18 * 60;
    bool autoSwitch = true;
    int switchMode = 0;
    bool startOnBoot = false;
    bool minimizeToTray = true;
    int wallpaperStyle = 4;
    int appearance = 0;
    int backdropMode = 2; // 0=Solid, 1=Mica, 2=Acrylic (default)
    DwStr language;       // "system", "zh-CN", "en-US"
    DwStr chineseFontRaw; // Preserved verbatim from INI
    DwStr englishFontRaw; // Preserved verbatim from INI
    int accentIndex = 0;
    int railPosition = 2;
    DwStr cachedThemeName;
    DwStr cachedDayImage;
    DwStr cachedNightImage;
    bool bootTrace = false;
    bool zeroResident = false;

    void resetDefaults() {
        theme.clear();
        noTheme = false;
        dayStart = 6 * 60;
        nightStart = 18 * 60;
        autoSwitch = true;
        switchMode = 0;
        startOnBoot = false;
        minimizeToTray = true;
        wallpaperStyle = 4;
        appearance = 0;
        backdropMode = 2;
        language.assign(L"system");
        chineseFontRaw.clear();
        englishFontRaw.clear();
        accentIndex = 0;
        railPosition = 2;
        cachedThemeName.clear();
        cachedDayImage.clear();
        cachedNightImage.clear();
        bootTrace = false;
        zeroResident = false;
    }
};

struct DwIniPair {
    DwStr key;
    DwStr val;
    void clear() { key.clear(); val.clear(); }
    void moveFrom(DwIniPair& o) noexcept { key.moveFrom(o.key); val.moveFrom(o.val); }
};

inline DwStr TrimIniWS(const wchar_t* s, size_t n) {
    size_t b = 0;
    while (b < n && (s[b] == L' ' || s[b] == L'\t')) ++b;
    size_t e = n;
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t')) --e;
    return DwStr(s + b, e - b);
}

inline DwStr StripIniQuotes(DwStr val) {
    if (val.size() >= 2 &&
        ((val.front() == L'"' && val.back() == L'"') ||
         (val.front() == L'\'' && val.back() == L'\''))) {
        return val.substr(1, val.size() - 2);
    }
    return val;
}

inline DwStr DecodeIniBytes(const BYTE* data, size_t size) {
    DwStr out;
    if (!data || size == 0) return out;
    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        const size_t cnt = (size - 2) / sizeof(wchar_t);
        if (cnt > 0 && out.resize(cnt)) {
            MemCopy(out.data(), data + 2, cnt * sizeof(wchar_t));
        }
        return out;
    }
    if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        const size_t cnt = (size - 2) / 2;
        if (cnt > 0 && out.resize(cnt)) {
            for (size_t i = 0; i < cnt; ++i) {
                out[i] = static_cast<wchar_t>((static_cast<unsigned>(data[2 + i * 2]) << 8) |
                                              static_cast<unsigned>(data[2 + i * 2 + 1]));
            }
        }
        return out;
    }
    const char* txt = reinterpret_cast<const char*>(data);
    size_t bytes = size;
    bool hasBom = false;
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        hasBom = true;
        txt += 3;
        bytes -= 3;
    }
    if (bytes == 0) return out;
    UINT cp = CP_UTF8;
    DWORD flags = hasBom ? 0u : MB_ERR_INVALID_CHARS;
    int wlen = MultiByteToWideChar(cp, flags, txt, static_cast<int>(bytes), nullptr, 0);
    if (wlen <= 0 && !hasBom) {
        cp = CP_ACP;
        flags = 0;
        wlen = MultiByteToWideChar(cp, 0, txt, static_cast<int>(bytes), nullptr, 0);
    }
    if (wlen > 0 && out.resize(static_cast<size_t>(wlen))) {
        MultiByteToWideChar(cp, flags, txt, static_cast<int>(bytes), out.data(), wlen);
    }
    return out;
}

inline void SetIniPair(DwArray<DwIniPair>& list, DwStr& key, DwStr& val) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].key.equalsI(key)) {
            list[i].val.moveFrom(val);
            return;
        }
    }
    DwIniPair p;
    p.key.moveFrom(key);
    p.val.moveFrom(val);
    list.pushBackMove(p);
}

inline const DwStr* FindIniVal(const DwArray<DwIniPair>& list, const wchar_t* key) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].key.equalsI(key)) return &list[i].val;
    }
    return nullptr;
}

inline void LoadConfigFromFile(const wchar_t* path, DwConfig& c) {
    c.resetDefaults();
    if (path && path[0]) {
        HANDLE h = CreateFileW(path, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER li{};
            constexpr LONGLONG kMaxIniBytes = 4LL * 1024 * 1024;
            if (GetFileSizeEx(h, &li) && li.QuadPart > 0 && li.QuadPart <= kMaxIniBytes) {
                DwBytes raw;
                const DWORD sz = static_cast<DWORD>(li.QuadPart);
                DWORD rd = 0;
                if (raw.resize(sz) && ReadFile(h, raw.data(), sz, &rd, nullptr) && rd > 0) {
                    DwStr text = DecodeIniBytes(raw.data(), rd);
                    DwArray<DwIniPair> primary, legacy;
                    int sec = 0; // 0=none, 1=primary, 2=legacy, 3=other
                    size_t pos = 0;
                    const size_t n = text.size();
                    while (pos < n) {
                        size_t eol = pos;
                        while (eol < n && text[eol] != L'\r' && text[eol] != L'\n') ++eol;
                        const wchar_t* lp = text.c_str() + pos;
                        size_t ln = eol - pos;
                        if (ln > 0 && lp[0] == 0xFEFF) { ++lp; --ln; }
                        DwStr line = TrimIniWS(lp, ln);
                        if (!line.empty() && line.front() != L';' && line.front() != L'#') {
                            if (line.front() == L'[') {
                                size_t close = line.findChar(L']', 1);
                                if (close != static_cast<size_t>(-1)) {
                                    DwStr sname = TrimIniWS(line.c_str() + 1, close - 1);
                                    if (sname.equalsI(L"Dynamic Wallpapers")) sec = 1;
                                    else if (sname.equalsI(L"TimeWall")) sec = 2;
                                    else sec = 3;
                                }
                            } else if (sec == 1 || sec == 2) {
                                size_t eq = line.findChar(L'=', 0);
                                if (eq != static_cast<size_t>(-1)) {
                                    DwStr k = TrimIniWS(line.c_str(), eq);
                                    if (!k.empty()) {
                                        DwStr v = StripIniQuotes(TrimIniWS(line.c_str() + eq + 1, line.size() - eq - 1));
                                        SetIniPair(sec == 1 ? primary : legacy, k, v);
                                    }
                                }
                            }
                        }
                        pos = eol;
                        if (pos < n && text[pos] == L'\r') ++pos;
                        if (pos < n && text[pos] == L'\n') ++pos;
                    }

                    auto getStr = [&](const wchar_t* key, const wchar_t* def) -> DwStr {
                        if (const DwStr* v = FindIniVal(primary, key); v && !v->empty()) return *v;
                        if (const DwStr* v = FindIniVal(legacy, key); v && !v->empty()) return *v;
                        return DwStr(def);
                    };
                    auto getInt = [&](const wchar_t* key, int def) -> int {
                        DwStr s = getStr(key, L"");
                        return s.empty() ? def : ParseIntW(s.c_str(), def);
                    };

                    c.theme            = getStr(L"Theme", L"");
                    c.noTheme          = getInt(L"NoTheme", 0) != 0;
                    c.dayStart         = getInt(L"DayStart", 6 * 60);
                    c.nightStart       = getInt(L"NightStart", 18 * 60);
                    c.autoSwitch       = getInt(L"AutoSwitch", 1) != 0;
                    c.switchMode       = getInt(L"SwitchMode", 0);
                    c.startOnBoot      = getInt(L"StartOnBoot", 0) != 0;
                    c.minimizeToTray   = getInt(L"MinimizeToTray", 1) != 0;
                    c.wallpaperStyle   = getInt(L"WallpaperStyle", 4);
                    c.appearance       = getInt(L"Appearance", 0);
                    c.backdropMode     = getInt(L"BackdropMode", 2);
                    c.language         = getStr(L"Language", L"system");
                    c.chineseFontRaw   = getStr(L"ChineseFont", L"");
                    c.englishFontRaw   = getStr(L"EnglishFont", L"");
                    c.accentIndex      = getInt(L"AccentIndex", 0);
                    c.railPosition     = getInt(L"RailPosition", 2);
                    c.cachedThemeName  = getStr(L"CachedThemeName", L"");
                    c.cachedDayImage   = getStr(L"CachedDayImage", L"");
                    c.cachedNightImage = getStr(L"CachedNightImage", L"");
                    c.bootTrace        = getInt(L"BootTrace", 0) != 0;
                    c.zeroResident     = getInt(L"ZeroResident", 0) != 0;
                }
            }
            CloseHandle(h);
        }
    }

    auto clamp = [](int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); };
    c.dayStart = clamp(c.dayStart, 0, 1439);
    c.nightStart = clamp(c.nightStart, 0, 1439);
    if (c.dayStart == c.nightStart) c.nightStart = (c.dayStart + 720) % 1440;
    if (c.switchMode < 0 || c.switchMode > 1) c.switchMode = 0;
    if (c.wallpaperStyle < 0 || c.wallpaperStyle > 5) c.wallpaperStyle = 4;
    if (c.appearance < 0 || c.appearance > 2) c.appearance = 0;
    if (c.backdropMode < 0 || c.backdropMode > 2) c.backdropMode = 2;
    if (c.accentIndex < 0 || c.accentIndex > 6) c.accentIndex = 0;
    if (c.railPosition < 0 || c.railPosition > 2) c.railPosition = 2;
    if (!c.language.equalsI(L"zh-CN") && !c.language.equalsI(L"en-US")) {
        c.language.assign(L"system");
    }
}

inline bool WriteAllBytes(HANDLE h, const void* data, DWORD total) {
    const BYTE* p = static_cast<const BYTE*>(data);
    DWORD done = 0;
    while (done < total) {
        DWORD chunk = 0;
        if (!WriteFile(h, p + done, total - done, &chunk, nullptr) || chunk == 0) return false;
        done += chunk;
    }
    return true;
}

inline bool SaveConfigToFile(const DwConfig& c, const wchar_t* path) {
    if (!path || !path[0]) return false;
    DwStr pStr(path);
    size_t sl = pStr.findLastOf(L"\\/");
    if (sl != static_cast<size_t>(-1) && sl > 0) {
        DwStr parent = pStr.substr(0, sl);
        EnsureDir(parent.c_str());
    }

    DwStr out;
    out.reserve(1024);
    auto appendSanitized = [&](const wchar_t* k, const wchar_t* v) {
        out.append(k);
        out.appendChar(L'=');
        if (v) {
            for (size_t i = 0; v[i]; ++i) {
                if (v[i] != L'\r' && v[i] != L'\n') out.appendChar(v[i]);
            }
        }
        out.append(L"\r\n");
    };
    auto appendInt = [&](const wchar_t* k, int v) {
        out.append(k);
        out.appendChar(L'=');
        out.appendInt(v);
        out.append(L"\r\n");
    };

    out.append(L"[Dynamic Wallpapers]\r\n");
    appendSanitized(L"Theme", c.theme.c_str());
    appendInt(L"NoTheme", c.noTheme ? 1 : 0);
    appendInt(L"DayStart", c.dayStart);
    appendInt(L"NightStart", c.nightStart);
    appendInt(L"AutoSwitch", c.autoSwitch ? 1 : 0);
    appendInt(L"SwitchMode", c.switchMode);
    appendInt(L"StartOnBoot", c.startOnBoot ? 1 : 0);
    appendInt(L"MinimizeToTray", c.minimizeToTray ? 1 : 0);
    appendInt(L"WallpaperStyle", c.wallpaperStyle);
    appendInt(L"Appearance", c.appearance);
    appendInt(L"BackdropMode", c.backdropMode);
    appendSanitized(L"Language", c.language.empty() ? L"system" : c.language.c_str());
    appendSanitized(L"ChineseFont", c.chineseFontRaw.c_str());
    appendSanitized(L"EnglishFont", c.englishFontRaw.c_str());
    appendInt(L"AccentIndex", c.accentIndex);
    appendInt(L"RailPosition", c.railPosition);
    appendSanitized(L"CachedThemeName", c.cachedThemeName.c_str());
    appendSanitized(L"CachedDayImage", c.cachedDayImage.c_str());
    appendSanitized(L"CachedNightImage", c.cachedNightImage.c_str());
    appendInt(L"BootTrace", c.bootTrace ? 1 : 0);
    appendInt(L"ZeroResident", c.zeroResident ? 1 : 0);

    DwStr tmpPath(path);
    tmpPath.append(L".tmp.");
    tmpPath.appendU64(GetCurrentProcessId());
    tmpPath.appendChar(L'.');
    tmpPath.appendU64(GetTickCount64());

    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    const BYTE bom[2] = {0xFF, 0xFE};
    bool ok = WriteAllBytes(h, bom, 2);
    if (ok && !out.empty()) {
        ok = WriteAllBytes(h, out.c_str(), static_cast<DWORD>(out.size() * sizeof(wchar_t)));
    }
    if (ok) ok = FlushFileBuffers(h) != FALSE;
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    for (int attempt = 0; attempt < 4; ++attempt) {
        if (MoveFileExW(tmpPath.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        if (attempt < 3) Sleep(5);
    }
    DeleteFileW(tmpPath.c_str());
    return false;
}

inline void ClearThemeCache(DwConfig& c) {
    c.cachedThemeName.clear();
    c.cachedDayImage.clear();
    c.cachedNightImage.clear();
}

// ---------------------------------------------------------------------------
// Time & stage math
// ---------------------------------------------------------------------------
inline int StageAt(const DwConfig& c, int m) {
    int d = c.dayStart, n = c.nightStart;
    if (d == n) return 0;
    if (d < n) return (m >= d && m < n) ? 0 : 1;
    return (m >= d || m < n) ? 0 : 1;
}

inline int NextSwitchAt(const DwConfig& c, int m) {
    int d = c.dayStart, n = c.nightStart;
    if (d == n) return d;
    int best = -1, bestDelta = 0;
    int cands[2] = {d, n};
    for (int i = 0; i < 2; ++i) {
        int delta = ((cands[i] - m) % 1440 + 1440) % 1440;
        if (delta == 0) delta = 1440;
        if (best < 0 || delta < bestDelta) { best = cands[i]; bestDelta = delta; }
    }
    return best;
}

inline int MinutesUntilSwitch(const DwConfig& c, int m) {
    int next = NextSwitchAt(c, m);
    return ((next - m) % 1440 + 1440) % 1440;
}

// ---------------------------------------------------------------------------
// Theme discovery (pure Win32, WDD-compatible theme.json)
// ---------------------------------------------------------------------------
struct DwThemeInfo {
    DwStr name;
    DwStr folder;
    DwStr dayImage;
    DwStr nightImage;
    void clear() { name.clear(); folder.clear(); dayImage.clear(); nightImage.clear(); }
    void moveFrom(DwThemeInfo& o) noexcept {
        name.moveFrom(o.name);
        folder.moveFrom(o.folder);
        dayImage.moveFrom(o.dayImage);
        nightImage.moveFrom(o.nightImage);
    }
    bool valid() const { return !dayImage.empty() && !nightImage.empty(); }
};

inline bool IsImageFileName(const DwStr& name) {
    size_t dot = name.findLastOf(L".");
    if (dot == static_cast<size_t>(-1)) return false;
    const wchar_t* ext = name.c_str() + dot;
    return EqualsIW(ext, L".jpg") || EqualsIW(ext, L".jpeg") ||
           EqualsIW(ext, L".png") || EqualsIW(ext, L".bmp");
}

inline int TrailingNumber(const DwStr& file) {
    size_t dot = file.findLastOf(L".");
    DwStr stem = (dot == static_cast<size_t>(-1)) ? file : file.substr(0, dot);
    size_t p = stem.findLastOf(L"_");
    if (p == static_cast<size_t>(-1)) return 0;
    return ParseIntW(stem.c_str() + p + 1, 0);
}

inline void ListImagesSorted(const wchar_t* folder, DwArray<DwStr>& out) {
    out.clear();
    DwStr pat = JoinPath(folder, L"*.*");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        DwStr n(fd.cFileName);
        if (IsImageFileName(n)) out.pushBackMove(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // Insertion sort (theme folders typically have 2..24 images).
    for (size_t i = 1; i < out.size(); ++i) {
        DwStr key;
        key.moveFrom(out[i]);
        const int keyNum = TrailingNumber(key);
        size_t j = i;
        while (j > 0) {
            const int prevNum = TrailingNumber(out[j - 1]);
            const bool greater = (prevNum != keyNum)
                ? (prevNum > keyNum)
                : (CompareStringOrdinal(out[j - 1].c_str(), -1, key.c_str(), -1, FALSE) == CSTR_GREATER_THAN);
            if (!greater) break;
            out[j].moveFrom(out[j - 1]);
            --j;
        }
        out[j].moveFrom(key);
    }
}

inline bool JsonFindString(const DwStr& js, const wchar_t* key, DwStr& out) {
    DwStr pat;
    pat.appendChar(L'"');
    pat.append(key);
    pat.appendChar(L'"');
    const wchar_t* base = js.c_str();
    const size_t n = js.size();
    const size_t plen = pat.size();
    size_t p = static_cast<size_t>(-1);
    for (size_t i = 0; i + plen <= n; ++i) {
        size_t k = 0;
        while (k < plen && base[i + k] == pat[k]) ++k;
        if (k == plen) { p = i; break; }
    }
    if (p == static_cast<size_t>(-1)) return false;
    size_t col = js.findChar(L':', p + plen);
    if (col == static_cast<size_t>(-1)) return false;
    size_t q1 = js.findChar(L'"', col + 1);
    if (q1 == static_cast<size_t>(-1)) return false;
    size_t q2 = js.findChar(L'"', q1 + 1);
    if (q2 == static_cast<size_t>(-1)) return false;
    out = js.substr(q1 + 1, q2 - q1 - 1);
    return true;
}

inline bool JsonFindIntFirstLast(const DwStr& js, const wchar_t* key, int& outFirst, int& outLast) {
    DwStr pat;
    pat.appendChar(L'"');
    pat.append(key);
    pat.appendChar(L'"');
    const wchar_t* base = js.c_str();
    const size_t n = js.size();
    const size_t plen = pat.size();
    size_t p = static_cast<size_t>(-1);
    for (size_t i = 0; i + plen <= n; ++i) {
        size_t k = 0;
        while (k < plen && base[i + k] == pat[k]) ++k;
        if (k == plen) { p = i; break; }
    }
    if (p == static_cast<size_t>(-1)) return false;
    size_t lb = js.findChar(L'[', p + plen);
    if (lb == static_cast<size_t>(-1)) return false;
    size_t rb = js.findChar(L']', lb + 1);
    if (rb == static_cast<size_t>(-1)) return false;
    bool any = false, inNum = false;
    int cur = 0;
    for (size_t i = lb + 1; i < rb; ++i) {
        wchar_t ch = base[i];
        if (ch >= L'0' && ch <= L'9') {
            cur = cur * 10 + (ch - L'0');
            inNum = true;
        } else if (inNum) {
            if (!any) outFirst = cur;
            outLast = cur;
            any = true;
            cur = 0;
            inNum = false;
        }
    }
    if (inNum) {
        if (!any) outFirst = cur;
        outLast = cur;
        any = true;
    }
    return any;
}

inline DwStr ResolveImageByPattern(const wchar_t* folder, const DwStr& pattern,
                                   int index, const DwArray<DwStr>& files) {
    if (!pattern.empty()) {
        size_t star = pattern.findChar(L'*', 0);
        if (star != static_cast<size_t>(-1)) {
            DwStr name = pattern.substr(0, star);
            name.appendInt(index);
            name.append(pattern.c_str() + star + 1, pattern.size() - star - 1);
            if (FileExists(JoinPath(folder, name.c_str()).c_str())) return name;
        } else if (FileExists(JoinPath(folder, pattern.c_str()).c_str())) {
            return pattern;
        }
    }
    for (size_t i = 0; i < files.size(); ++i) {
        if (TrailingNumber(files[i]) == index) return files[i];
    }
    return DwStr();
}

inline bool LoadThemeFolder(const wchar_t* folder, const wchar_t* folderName, DwThemeInfo& t) {
    t.clear();
    DwArray<DwStr> files;
    ListImagesSorted(folder, files);
    if (files.empty()) return false;
    t.folder.assign(folder);
    t.name.assign(folderName);

    DwStr json;
    DwStr jsonPath = JoinPath(folder, L"theme.json");
    if (FileExists(jsonPath.c_str())) {
        HANDLE h = CreateFileW(jsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER li{};
            if (GetFileSizeEx(h, &li) && li.QuadPart > 0 && li.QuadPart < 1024 * 1024) {
                DwBytes buf;
                DWORD sz = static_cast<DWORD>(li.QuadPart), rd = 0;
                if (buf.resize(sz) && ReadFile(h, buf.data(), sz, &rd, nullptr) && rd > 0) {
                    int wlen = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(buf.data()),
                                                   static_cast<int>(rd), nullptr, 0);
                    if (wlen > 0 && json.resize(static_cast<size_t>(wlen))) {
                        MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(buf.data()),
                                            static_cast<int>(rd), json.data(), wlen);
                        if (!json.empty() && json.front() == 0xFEFF) {
                            json = json.substr(1);
                        }
                    }
                }
            }
            CloseHandle(h);
        }
    }

    DwStr display, pattern, dayName, nightName;
    if (!json.empty()) {
        JsonFindString(json, L"displayName", display);
        JsonFindString(json, L"imageFilename", pattern);
    }
    if (!display.empty()) t.name.moveFrom(display);

    int df = 0, dl = 0, nf = 0, nl = 0, srf = 0, srl = 0, ssf = 0, ssl = 0;
    if (!json.empty()) {
        if (JsonFindIntFirstLast(json, L"dayImageList", df, dl))
            dayName = ResolveImageByPattern(folder, pattern, df, files);
        else if (JsonFindIntFirstLast(json, L"sunriseImageList", srf, srl))
            dayName = ResolveImageByPattern(folder, pattern, srl, files);

        if (JsonFindIntFirstLast(json, L"nightImageList", nf, nl))
            nightName = ResolveImageByPattern(folder, pattern, nf, files);
        else if (JsonFindIntFirstLast(json, L"sunsetImageList", ssf, ssl))
            nightName = ResolveImageByPattern(folder, pattern, ssl, files);
    }

    if (dayName.empty()) dayName = files.front();
    if (nightName.empty()) nightName = (files.size() > 1) ? files.back() : files.front();
    t.dayImage = JoinPath(folder, dayName.c_str());
    t.nightImage = JoinPath(folder, nightName.c_str());
    return t.valid();
}

inline void ScanAllThemes(DwArray<DwThemeInfo>& out) {
    out.clear();
    DwArray<DwStr> roots;
    CollectThemeDirs(roots);
    for (size_t r = 0; r < roots.size(); ++r) {
        DwStr pat = JoinPath(roots[r].c_str(), L"*.*");
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (EqualsW(fd.cFileName, L".") || EqualsW(fd.cFileName, L"..")) continue;
            DwStr full = JoinPath(roots[r].c_str(), fd.cFileName);
            DwThemeInfo t;
            if (LoadThemeFolder(full.c_str(), fd.cFileName, t)) {
                bool dup = false;
                for (size_t k = 0; k < out.size(); ++k) {
                    if (out[k].name.equals(t.name)) { dup = true; break; }
                }
                if (!dup) out.pushBackMove(t);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // Insertion sort by name.
    for (size_t i = 1; i < out.size(); ++i) {
        DwThemeInfo key;
        key.moveFrom(out[i]);
        size_t j = i;
        while (j > 0 &&
               CompareStringOrdinal(out[j - 1].name.c_str(), -1, key.name.c_str(), -1, FALSE) == CSTR_GREATER_THAN) {
            out[j].moveFrom(out[j - 1]);
            --j;
        }
        out[j].moveFrom(key);
    }
}

inline bool ResolveFastThemePair(const DwConfig& cfg, DwStr& outDay, DwStr& outNight) {
    outDay.clear();
    outNight.clear();
    if (cfg.noTheme || cfg.theme.empty()) return false;

    if (cfg.cachedThemeName.equals(cfg.theme) &&
        !cfg.cachedDayImage.empty() && !cfg.cachedNightImage.empty() &&
        FileExists(cfg.cachedDayImage.c_str()) && FileExists(cfg.cachedNightImage.c_str())) {
        outDay = cfg.cachedDayImage;
        outNight = cfg.cachedNightImage;
        return true;
    }

    DwArray<DwStr> roots;
    CollectThemeDirs(roots);
    for (size_t r = 0; r < roots.size(); ++r) {
        DwStr cand = JoinPath(roots[r].c_str(), cfg.theme.c_str());
        if (!DirExists(cand.c_str())) continue;
        DwThemeInfo t;
        if (LoadThemeFolder(cand.c_str(), cfg.theme.c_str(), t) && t.name.equals(cfg.theme)) {
            outDay.moveFrom(t.dayImage);
            outNight.moveFrom(t.nightImage);
            return true;
        }
    }

    DwArray<DwThemeInfo> all;
    ScanAllThemes(all);
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].name.equals(cfg.theme)) {
            outDay.moveFrom(all[i].dayImage);
            outNight.moveFrom(all[i].nightImage);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Wallpaper path normalization & state machine (pure Win32 mirror of wallpaper_state.h)
// ---------------------------------------------------------------------------
inline DwStr NormalizeWallpaperPath(const wchar_t* raw) {
    if (!raw || !raw[0]) return DwStr();
    DwStr path(raw);
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] == L'/') path[i] = L'\\';
    }
    if (path.startsWith(L"\\\\?\\UNC\\")) {
        DwStr unc(L"\\\\");
        unc.append(path.c_str() + 8, path.size() - 8);
        path.moveFrom(unc);
    } else if (path.startsWith(L"\\\\?\\")) {
        path = path.substr(4);
    }
    DWORD sz = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (sz > 0) {
        DwStr full;
        if (full.resize(sz)) {
            DWORD len = GetFullPathNameW(path.c_str(), sz, full.data(), nullptr);
            if (len > 0 && len < sz) {
                full.resize(len);
                path.moveFrom(full);
            }
        }
    }
    return path;
}

inline bool SameWallpaperPath(const wchar_t* a, const wchar_t* b) {
    DwStr na = NormalizeWallpaperPath(a);
    DwStr nb = NormalizeWallpaperPath(b);
    return na.equalsI(nb);
}

struct DwMonitorWallpaper {
    DwStr monitor;
    DwStr image;
    void clear() { monitor.clear(); image.clear(); }
    void moveFrom(DwMonitorWallpaper& o) noexcept { monitor.moveFrom(o.monitor); image.moveFrom(o.image); }
};

struct DwRecentTarget {
    DwStr image;
    ULONGLONG expireMs = 0;
    void clear() { image.clear(); expireMs = 0; }
    void moveFrom(DwRecentTarget& o) noexcept { image.moveFrom(o.image); expireMs = o.expireMs; o.expireMs = 0; }
};

struct DwWallpaperTracker {
    static constexpr ULONGLONG settleMs = 5000;
    static constexpr ULONGLONG confirmMs = 1000;
    static constexpr unsigned maxAttempts = 3;
    static constexpr unsigned maxReadRetries = 5;
    static constexpr DWORD readRetryBackoffMs[maxReadRetries] = {300, 600, 1200, 2400, 4000};
    enum class Result { None, Confirmed, TimedOut, External };

    DwArray<DwMonitorWallpaper> observed, before, candidate;
    DwStr target;
    int style = -1;
    ULONGLONG generation = 0, started = 0, candidateSince = 0;
    unsigned attempts = 0;
    unsigned readFailStreak = 0;
    bool pending = false, awaitingConfirmation = false, readFailed = false, inconclusive = false;
    DwArray<DwRecentTarget> recentTargets;

    static const DwStr* Find(const DwArray<DwMonitorWallpaper>& snap, const DwStr& mon) {
        for (size_t i = 0; i < snap.size(); ++i) {
            if (snap[i].monitor.equalsI(mon)) return &snap[i].image;
        }
        return nullptr;
    }

    static bool SameSnapshot(const DwArray<DwMonitorWallpaper>& a, const DwArray<DwMonitorWallpaper>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            const DwStr* other = Find(b, a[i].monitor);
            if (!other || !SameWallpaperPath(a[i].image.c_str(), other->c_str())) return false;
        }
        return true;
    }

    static bool AllMatch(const DwArray<DwMonitorWallpaper>& snap, const DwStr& image) {
        if (snap.empty()) return false;
        for (size_t i = 0; i < snap.size(); ++i) {
            if (!SameWallpaperPath(snap[i].image.c_str(), image.c_str())) return false;
        }
        return true;
    }

    static void CopySnapshot(const DwArray<DwMonitorWallpaper>& src, DwArray<DwMonitorWallpaper>& dst) {
        dst.clear();
        for (size_t i = 0; i < src.size(); ++i) {
            DwMonitorWallpaper item;
            item.monitor = src[i].monitor;
            item.image = src[i].image;
            dst.pushBackMove(item);
        }
    }

    void PruneRecent(ULONGLONG now) {
        size_t i = 0;
        while (i < recentTargets.size()) {
            if (recentTargets[i].expireMs <= now) recentTargets.eraseAt(i);
            else ++i;
        }
    }

    bool HasBaseline() const { return !observed.empty(); }
    bool NeedsReadRetry() const {
        return readFailed && readFailStreak > 0 && readFailStreak <= maxReadRetries;
    }
    bool Blocked() const { return readFailed || inconclusive || !candidate.empty(); }
    bool NeedsPoll() const { return pending || !candidate.empty() || NeedsReadRetry(); }
    DWORD PollIntervalMs() const {
        if (pending || !candidate.empty()) return 500;
        if (NeedsReadRetry()) return readRetryBackoffMs[readFailStreak - 1];
        return 0;
    }
    bool SameRequest(const wchar_t* image, int position) const {
        return style == position && SameWallpaperPath(target.c_str(), image);
    }
    bool CanRequest(const wchar_t* image, int position) const {
        return !Blocked() && (!SameRequest(image, position) || (!pending && attempts < maxAttempts));
    }

    void ResetSelection() {
        ++generation;
        observed.clear();
        before.clear();
        candidate.clear();
        target.clear();
        style = -1;
        attempts = 0;
        readFailStreak = 0;
        pending = awaitingConfirmation = readFailed = inconclusive = false;
    }

    void ReadFailed() {
        candidate.clear();
        if (!HasBaseline()) {
            readFailed = false;
            readFailStreak = 0;
            return;
        }
        ++readFailStreak;
        if (readFailStreak > maxReadRetries) {
            readFailed = false;
            readFailStreak = 0;
        } else {
            readFailed = true;
        }
    }

    ULONGLONG Begin(const wchar_t* image, int position, ULONGLONG now) {
        if (!SameRequest(image, position)) attempts = 0;
        ++attempts;
        ++generation;
        target.assign(image);
        style = position;
        started = now;
        CopySnapshot(observed, before);
        pending = true;
        awaitingConfirmation = false;
        PruneRecent(now);
        DwRecentTarget rt;
        rt.image.assign(image);
        rt.expireMs = now + settleMs;
        recentTargets.pushBackMove(rt);
        return generation;
    }

    void Applied(bool success) {
        awaitingConfirmation = success;
        if (!success) pending = false;
    }

    Result Observe(const DwArray<DwMonitorWallpaper>& current, const wchar_t* day,
                   const wchar_t* night, ULONGLONG now) {
        if (current.empty()) { ReadFailed(); return Result::None; }
        readFailed = false;
        readFailStreak = 0;
        inconclusive = false;
        PruneRecent(now);

        DwArray<DwMonitorWallpaper> strangers, accepted;
        CopySnapshot(current, accepted);

        for (size_t i = 0; i < accepted.size(); ++i) {
            DwMonitorWallpaper& item = accepted[i];
            const DwStr* previous = Find(observed, item.monitor);
            if (!previous) continue;
            if (SameWallpaperPath(item.image.c_str(), day) || SameWallpaperPath(item.image.c_str(), night)) continue;
            if (pending && now - started < settleMs && item.image.empty()) {
                inconclusive = true;
                item.image = *previous;
                continue;
            }
            if (SameWallpaperPath(item.image.c_str(), previous->c_str())) continue;
            const DwStr* original = Find(before, item.monitor);
            if (pending && now - started < settleMs && original &&
                SameWallpaperPath(item.image.c_str(), original->c_str())) continue;
            bool ownWrite = false;
            for (size_t r = 0; r < recentTargets.size(); ++r) {
                if (SameWallpaperPath(item.image.c_str(), recentTargets[r].image.c_str())) {
                    ownWrite = true;
                    break;
                }
            }
            if (!ownWrite) {
                DwMonitorWallpaper s;
                s.monitor = item.monitor;
                s.image = item.image;
                strangers.pushBackMove(s);
            }
        }

        if (!strangers.empty()) {
            if (!SameSnapshot(strangers, candidate)) {
                candidate.moveFrom(strangers);
                candidateSince = now;
            } else if (now - candidateSince >= confirmMs) {
                return Result::External;
            }
        } else {
            candidate.clear();
            observed.moveFrom(accepted);
        }

        if (awaitingConfirmation && candidate.empty() && AllMatch(current, target)) {
            pending = awaitingConfirmation = false;
            attempts = 0;
            return Result::Confirmed;
        }
        if (pending && now - started >= settleMs) {
            pending = false;
            return Result::TimedOut;
        }
        return Result::None;
    }
};

// ---------------------------------------------------------------------------
// Wire-compatible WM_COPYDATA IPC & Single-Instance Mutex (matches src/ipc.h)
// ---------------------------------------------------------------------------
static constexpr wchar_t kDaemonMutex[] = L"Local\\DynamicWallpapers_Daemon_Mutex_v1";
static constexpr wchar_t kDaemonWindowClass[] = L"DynamicWallpapersDaemonHiddenWindow";
static constexpr wchar_t kUiWindowClass[] = L"DynamicWallpapersMainWindow";
static constexpr wchar_t kLegacyUiWindowClass[] = L"TimeWallMainWindow";

static constexpr uint32_t kIpcMagicMask = 0xFFFF0000u;
static constexpr uint32_t kIpcMagicPrefix = 0x44570000u; // 'DW'
static constexpr LRESULT kIpcAck = 0x44574F4Bu;           // 'DWOK'
static constexpr uint32_t kIpcProtocolVersion = 1u;
static constexpr uint32_t kIpcMaxPayloadChars = 65536u;
static constexpr DWORD kIpcDefaultTimeoutMs = 3000u;

enum class IpcCmd : uint16_t {
    ShowUi = 1,
    SetTheme = 2,
    ReloadConfigAndApply = 3,
    ApplyNow = 4,
    DaemonStateSync = 5,
    QuitDaemon = 6,
    QuitUi = 7,
};

struct DwIpcMessage {
    IpcCmd cmd = IpcCmd::ShowUi;
    DwStr payload;
    void clear() { cmd = IpcCmd::ShowUi; payload.clear(); }
    void moveFrom(DwIpcMessage& o) noexcept { cmd = o.cmd; payload.moveFrom(o.payload); }
};

inline ULONG_PTR PackIpcTag(IpcCmd cmd) {
    return static_cast<ULONG_PTR>(kIpcMagicPrefix | static_cast<uint16_t>(cmd));
}

inline bool UnpackIpcTag(ULONG_PTR dwData, IpcCmd& outCmd) {
    if ((dwData & ~static_cast<ULONG_PTR>(0xFFFFFFFFu)) != 0) return false;
    const uint32_t tag = static_cast<uint32_t>(dwData);
    if ((tag & kIpcMagicMask) != kIpcMagicPrefix) return false;
    const uint16_t raw = static_cast<uint16_t>(tag & 0xFFFFu);
    if (raw < static_cast<uint16_t>(IpcCmd::ShowUi) || raw > static_cast<uint16_t>(IpcCmd::QuitUi)) return false;
    outCmd = static_cast<IpcCmd>(raw);
    return true;
}

inline void WriteU32Le(BYTE* dst, uint32_t v) {
    dst[0] = static_cast<BYTE>(v & 0xFFu);
    dst[1] = static_cast<BYTE>((v >> 8) & 0xFFu);
    dst[2] = static_cast<BYTE>((v >> 16) & 0xFFu);
    dst[3] = static_cast<BYTE>((v >> 24) & 0xFFu);
}

inline uint32_t ReadU32Le(const BYTE* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

inline bool ParseIpcCopyData(const COPYDATASTRUCT* cds, DwIpcMessage& outMsg) {
    if (!cds) return false;
    IpcCmd cmd = IpcCmd::ShowUi;
    if (!UnpackIpcTag(cds->dwData, cmd)) return false;
    if (!cds->lpData || cds->cbData < 8u) return false;
    const BYTE* bytes = static_cast<const BYTE*>(cds->lpData);
    const uint32_t ver = ReadU32Le(bytes);
    const uint32_t charCount = ReadU32Le(bytes + 4);
    if (ver != kIpcProtocolVersion || charCount > kIpcMaxPayloadChars) return false;
    const size_t rem = static_cast<size_t>(cds->cbData) - 8u;
    if (rem % sizeof(wchar_t) != 0 || rem / sizeof(wchar_t) != charCount) return false;
    outMsg.cmd = cmd;
    outMsg.payload.clear();
    if (charCount > 0 && outMsg.payload.resize(charCount)) {
        MemCopy(outMsg.payload.data(), bytes + 8, rem);
    }
    return true;
}

inline HWND FindIpcWindow(const wchar_t* cls, bool excludeSelf = true) {
    if (!cls || !cls[0]) return nullptr;
    const DWORD selfPid = GetCurrentProcessId();
    HWND parents[2] = {nullptr, HWND_MESSAGE};
    for (int p = 0; p < 2; ++p) {
        HWND prev = nullptr;
        for (;;) {
            HWND h = FindWindowExW(parents[p], prev, cls, nullptr);
            if (!h) break;
            if (!excludeSelf) return h;
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != 0 && pid != selfPid) return h;
            prev = h;
        }
    }
    return nullptr;
}

inline bool SendIpcToWindow(HWND target, IpcCmd cmd, const wchar_t* payload,
                            DWORD timeoutMs = kIpcDefaultTimeoutMs, bool allowFg = false) {
    if (!target || !IsWindow(target)) return false;
    if (allowFg || cmd == IpcCmd::ShowUi) {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        if (pid != 0 && pid != GetCurrentProcessId()) AllowSetForegroundWindow(pid);
    }
    const size_t rawLen = WLen(payload);
    const uint32_t charCount = rawLen > kIpcMaxPayloadChars
        ? kIpcMaxPayloadChars : static_cast<uint32_t>(rawLen);
    const size_t byteLen = static_cast<size_t>(charCount) * sizeof(wchar_t);
    DwBytes buf;
    if (!buf.resize(8u + byteLen)) return false;
    WriteU32Le(buf.data(), kIpcProtocolVersion);
    WriteU32Le(buf.data() + 4, charCount);
    if (byteLen > 0) MemCopy(buf.data() + 8, payload, byteLen);

    COPYDATASTRUCT cds{};
    cds.dwData = PackIpcTag(cmd);
    cds.cbData = static_cast<DWORD>(buf.size());
    cds.lpData = buf.data();
    DWORD_PTR res = 0;
    LRESULT sent = SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                       SMTO_ABORTIFHUNG | SMTO_BLOCK, timeoutMs, &res);
    return sent != 0 && static_cast<LRESULT>(res) == kIpcAck;
}

inline bool SendIpcToDaemon(IpcCmd cmd, const wchar_t* payload, DWORD timeoutMs = kIpcDefaultTimeoutMs) {
    HWND target = FindIpcWindow(kDaemonWindowClass, true);
    if (!target) return false;
    return SendIpcToWindow(target, cmd, payload, timeoutMs, false);
}

// ---------------------------------------------------------------------------
// Dynamic COM Wallpaper Reader & Applier (zero static ole32 import)
// ---------------------------------------------------------------------------
inline DwStr ReadCurrentWallpaperReg() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_READ, &k) != ERROR_SUCCESS) {
        return DwStr();
    }
    DWORD n = 0, type = 0;
    LSTATUS st = RegQueryValueExW(k, L"WallPaper", nullptr, &type, nullptr, &n);
    DwStr path;
    if (st == ERROR_SUCCESS && type == REG_SZ && n >= sizeof(wchar_t)) {
        if (path.resize(n / sizeof(wchar_t))) {
            st = RegQueryValueExW(k, L"WallPaper", nullptr, nullptr,
                                  reinterpret_cast<LPBYTE>(path.data()), &n);
        } else {
            st = ERROR_OUTOFMEMORY;
        }
    }
    RegCloseKey(k);
    while (!path.empty() && path.back() == L'\0') path.popBack();
    if (st != ERROR_SUCCESS || path.empty() || !FileExists(path.c_str())) return DwStr();
    return path;
}

inline bool ReadWallpaperSnapshotFromCom(IDesktopWallpaper* dw, DwArray<DwMonitorWallpaper>& snapshot) {
    if (!dw) return false;
    UINT count = 0;
    bool ok = SUCCEEDED(dw->GetMonitorDevicePathCount(&count));
    DwArray<DwMonitorWallpaper> result;
    for (UINT i = 0; ok && i < count; ++i) {
        LPWSTR mon = nullptr, img = nullptr;
        HRESULT hr = dw->GetMonitorDevicePathAt(i, &mon);
        if (SUCCEEDED(hr)) hr = dw->GetWallpaper(mon, &img);
        if (SUCCEEDED(hr) && mon) {
            DwMonitorWallpaper item;
            item.monitor.assign(mon);
            item.image.assign(img ? img : L"");
            result.pushBackMove(item);
        } else {
            ok = false;
        }
        if (img) DynCoTaskMemFree(img);
        if (mon) DynCoTaskMemFree(mon);
    }
    if (!ok || result.empty()) return false;
    snapshot.moveFrom(result);
    return true;
}

inline bool ReadWallpaperSnapshotDyn(DwArray<DwMonitorWallpaper>& snapshot) {
    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    if (!didInit && hrCom != RPC_E_CHANGED_MODE) return false;

    IDesktopWallpaper* dw = nullptr;
    bool ok = false;
    if (SUCCEEDED(DynCoCreateInstance(kClsidDesktopWallpaper, nullptr, CLSCTX_ALL,
                                      kIidIDesktopWallpaper, reinterpret_cast<void**>(&dw))) && dw) {
        ok = ReadWallpaperSnapshotFromCom(dw, snapshot);
        dw->Release();
    }
    if (didInit) {
        FreeUnusedComIfLoaded();
        DynCoUninitialize();
    }
    return ok;
}

inline void EnsureWorkerWOnceAsync(HWND progman) {
    if (!progman) return;
    static PVOID volatile s_workerWProgman = nullptr;
    if (InterlockedCompareExchangePointer(&s_workerWProgman, nullptr, nullptr) ==
        reinterpret_cast<PVOID>(progman)) {
        return;
    }
    if (SendNotifyMessageW(progman, 0x052C, 0, 0) != FALSE) {
        InterlockedExchangePointer(&s_workerWProgman, reinterpret_cast<PVOID>(progman));
    }
}

inline bool ApplyWallpaperWithSnapshotDyn(const wchar_t* image, int /*style*/,
                                          DwArray<DwMonitorWallpaper>* outPostSnapshot = nullptr,
                                          bool keepComWarm = false) {
    if (outPostSnapshot) outPostSnapshot->clear();
    if (!image || !image[0] || !FileExists(image)) return false;

    const HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return false;

    EnsureWorkerWOnceAsync(progman);

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    bool ok = false;
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        IDesktopWallpaper* dw = nullptr;
        if (SUCCEEDED(DynCoCreateInstance(kClsidDesktopWallpaper, nullptr, CLSCTX_ALL,
                                          kIidIDesktopWallpaper, reinterpret_cast<void**>(&dw))) && dw) {
            ok = SUCCEEDED(dw->SetWallpaper(nullptr, image));
            if (ok && outPostSnapshot) {
                ReadWallpaperSnapshotFromCom(dw, *outPostSnapshot);
            }
            dw->Release();
        }
        if (didInit) {
            if (!keepComWarm) FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
    if (!ok) {
        const HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (trayWnd != nullptr) {
            ok = SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(image),
                                       SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
        }
    }
    return ok;
}

inline bool ApplyWallpaperDyn(const wchar_t* image, int style) {
    return ApplyWallpaperWithSnapshotDyn(image, style, nullptr, false);
}

inline void PrefetchFileToOsCache(const wchar_t* path) {
    if (!path || !path[0]) return;
    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    static constexpr DWORD kChunkBytes = 256u * 1024u;
    DwBytes buf;
    if (buf.resize(kChunkBytes)) {
        DWORD rd = 0;
        while (ReadFile(h, buf.data(), kChunkBytes, &rd, nullptr) && rd > 0) {
        }
    }
    CloseHandle(h);
}

inline void WarmupDesktopWallpaperCom() {
    if (HWND progman = FindWindowW(L"Progman", nullptr)) {
        EnsureWorkerWOnceAsync(progman);
    }
    if (!LazyOle32()) return;

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    if (!didInit && hrCom != RPC_E_CHANGED_MODE) return;

    IDesktopWallpaper* dw = nullptr;
    if (SUCCEEDED(DynCoCreateInstance(kClsidDesktopWallpaper, nullptr, CLSCTX_ALL,
                                      kIidIDesktopWallpaper, reinterpret_cast<void**>(&dw))) && dw) {
        dw->Release();
    }
    if (didInit) {
        DynCoUninitialize();
    }
}

// ---------------------------------------------------------------------------
// Dynamic Task Scheduler 2.0 COM Autostart + Registry fallback (zero static COM)
// ---------------------------------------------------------------------------
static constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static constexpr wchar_t kStartupApprovedSubKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

inline bool HasLegacyRunEntry() {
    auto hasVal = [](const wchar_t* name) -> bool {
        DWORD type = 0, sz = 0;
        return RegGetValueW(HKEY_CURRENT_USER, kRunSubKey, name, RRF_RT_REG_SZ,
                            &type, nullptr, &sz) == ERROR_SUCCESS && sz > sizeof(wchar_t);
    };
    return hasVal(L"Dynamic Wallpapers") || hasVal(L"TimeWall");
}

inline void DeleteLegacyRunEntries() {
    auto delIn = [](const wchar_t* subKey) {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
        RegDeleteValueW(k, L"Dynamic Wallpapers");
        RegDeleteValueW(k, L"TimeWall");
        RegCloseKey(k);
    };
    delIn(kRunSubKey);
    delIn(kStartupApprovedSubKey);
}

inline bool QueryCurrentUserId(DwStr& samName, DwStr& sidString, DwStr& safeUser) {
    samName.clear();
    sidString.clear();
    safeUser.clear();
    auto sanitize = [](const wchar_t* raw) -> DwStr {
        DwStr out;
        for (size_t i = 0; raw && raw[i]; ++i) {
            wchar_t ch = raw[i];
            out.appendChar((IsAlnumW(ch) || ch == L'_' || ch == L'-' || ch == L'.') ? ch : L'_');
        }
        if (out.empty()) out.assign(L"User");
        return out;
    };

    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        DWORD need = 0;
        GetTokenInformation(tok, TokenUser, nullptr, 0, &need);
        DwBytes buf;
        if (need > 0 && buf.resize(need) && GetTokenInformation(tok, TokenUser, buf.data(), need, &need)) {
            const TOKEN_USER* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
            LPWSTR sid = nullptr;
            if (ConvertSidToStringSidW(tu->User.Sid, &sid) && sid) {
                sidString.assign(sid);
                LocalFree(sid);
            }
            wchar_t user[256] = {}, domain[256] = {};
            DWORD uLen = 256, dLen = 256;
            SID_NAME_USE use = SidTypeUnknown;
            if (LookupAccountSidW(nullptr, tu->User.Sid, user, &uLen, domain, &dLen, &use)) {
                if (domain[0]) {
                    samName.assign(domain);
                    samName.appendChar(L'\\');
                    samName.append(user);
                } else {
                    samName.assign(user);
                }
                safeUser = sanitize(user);
            }
        }
        CloseHandle(tok);
    }
    if (safeUser.empty()) {
        wchar_t envU[256] = {};
        if (GetEnvironmentVariableW(L"USERNAME", envU, 256) > 0) {
            safeUser = sanitize(envU);
            if (samName.empty()) samName.assign(envU);
        }
    }
    if (safeUser.empty()) safeUser.assign(L"CurrentUser");
    return !sidString.empty() || !samName.empty();
}

struct DynBstr {
    BSTR b = nullptr;
    DynBstr() = default;
    explicit DynBstr(const wchar_t* s) { if (s) b = DynSysAllocString(s); }
    explicit DynBstr(const DwStr& s) { b = DynSysAllocStringLen(s.c_str(), static_cast<UINT>(s.size())); }
    ~DynBstr() { reset(); }
    void reset() { if (b) { DynSysFreeString(b); b = nullptr; } }
    BSTR* put() { reset(); return &b; }
    DwStr toStr() const { return b ? DwStr(b, DynSysStringLen(b)) : DwStr(); }
};

struct DynVar {
    VARIANT v{};
    DynVar() { DynVariantInit(&v); }
    ~DynVar() { DynVariantClear(&v); }
};

inline bool DynConnectTaskService(ITaskService** outSvc, ITaskFolder** outRoot) {
    *outSvc = nullptr;
    *outRoot = nullptr;
    ITaskService* svc = nullptr;
    if (FAILED(DynCoCreateInstance(kClsidTaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                   kIidITaskService, reinterpret_cast<void**>(&svc))) || !svc) {
        return false;
    }
    DynVar empty;
    if (FAILED(svc->Connect(empty.v, empty.v, empty.v, empty.v))) {
        svc->Release();
        return false;
    }
    ITaskFolder* root = nullptr;
    DynBstr rootPath(L"\\");
    if (FAILED(svc->GetFolder(rootPath.b, &root)) || !root) {
        svc->Release();
        return false;
    }
    *outSvc = svc;
    *outRoot = root;
    return true;
}

inline bool DynRegisterTask(ITaskService* svc, ITaskFolder* folder, const DwStr& taskName,
                            const DwStr& exePath, const wchar_t* args,
                            const DwStr& samName, const DwStr& sidString) {
    ITaskDefinition* def = nullptr;
    if (FAILED(svc->NewTask(0, &def)) || !def) return false;

    const DwStr& userIdentity = !sidString.empty() ? sidString : samName;
    bool ok = true;

    {
        IRegistrationInfo* regInfo = nullptr;
        if (SUCCEEDED(def->get_RegistrationInfo(&regInfo)) && regInfo) {
            if (!samName.empty()) { DynBstr a(samName); regInfo->put_Author(a.b); }
            DynBstr d(L"Dynamic Wallpapers fast logon autostart");
            regInfo->put_Description(d.b);
            regInfo->Release();
        }
    }
    {
        IPrincipal* pr = nullptr;
        if (FAILED(def->get_Principal(&pr)) || !pr) { ok = false; }
        else {
            DynBstr pid(L"Principal1");
            pr->put_Id(pid.b);
            if (!userIdentity.empty()) { DynBstr uid(userIdentity); pr->put_UserId(uid.b); }
            if (FAILED(pr->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) ||
                FAILED(pr->put_RunLevel(TASK_RUNLEVEL_LUA))) {
                ok = false;
            }
            pr->Release();
        }
    }
    if (ok) {
        ITaskSettings* st = nullptr;
        if (FAILED(def->get_Settings(&st)) || !st) { ok = false; }
        else {
            DynBstr noLimit(L"PT0S");
            if (FAILED(st->put_Enabled(VARIANT_TRUE)) ||
                FAILED(st->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) ||
                FAILED(st->put_StopIfGoingOnBatteries(VARIANT_FALSE)) ||
                FAILED(st->put_ExecutionTimeLimit(noLimit.b)) ||
                FAILED(st->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW))) {
                ok = false;
            }
            st->put_AllowDemandStart(VARIANT_TRUE);
            st->put_RunOnlyIfIdle(VARIANT_FALSE);
            st->put_StartWhenAvailable(VARIANT_FALSE);
            st->put_Priority(4);
            IIdleSettings* idle = nullptr;
            if (SUCCEEDED(st->get_IdleSettings(&idle)) && idle) {
                idle->put_StopOnIdleEnd(VARIANT_FALSE);
                idle->Release();
            }
            DwTaskSettings2* st2 = nullptr;
            if (SUCCEEDED(st->QueryInterface(kIidITaskSettings2, reinterpret_cast<void**>(&st2))) && st2) {
                st2->put_DisallowStartOnRemoteAppSession(VARIANT_FALSE);
                st2->Release();
            }
            st->Release();
        }
    }
    if (ok) {
        ITriggerCollection* trigs = nullptr;
        if (FAILED(def->get_Triggers(&trigs)) || !trigs) { ok = false; }
        else {
            ITrigger* trig = nullptr;
            if (FAILED(trigs->Create(TASK_TRIGGER_LOGON, &trig)) || !trig) { ok = false; }
            else {
                ILogonTrigger* logon = nullptr;
                if (FAILED(trig->QueryInterface(kIidILogonTrigger, reinterpret_cast<void**>(&logon))) || !logon) {
                    ok = false;
                } else {
                    DynBstr tid(L"LogonTrigger");
                    DynBstr zDelay(L"PT0S");
                    logon->put_Id(tid.b);
                    if (FAILED(logon->put_Enabled(VARIANT_TRUE)) || FAILED(logon->put_Delay(zDelay.b))) {
                        ok = false;
                    }
                    if (!userIdentity.empty()) { DynBstr tu(userIdentity); logon->put_UserId(tu.b); }
                    logon->Release();
                }
                trig->Release();
            }
            trigs->Release();
        }
    }
    if (ok) {
        IActionCollection* acts = nullptr;
        if (FAILED(def->get_Actions(&acts)) || !acts) { ok = false; }
        else {
            IAction* act = nullptr;
            if (FAILED(acts->Create(TASK_ACTION_EXEC, &act)) || !act) { ok = false; }
            else {
                IExecAction* exec = nullptr;
                if (FAILED(act->QueryInterface(kIidIExecAction, reinterpret_cast<void**>(&exec))) || !exec) {
                    ok = false;
                } else {
                    DynBstr bp(exePath);
                    if (FAILED(exec->put_Path(bp.b))) ok = false;
                    if (ok && args && args[0]) {
                        DynBstr ba(args);
                        if (FAILED(exec->put_Arguments(ba.b))) ok = false;
                    }
                    size_t sl = exePath.findLastOf(L"\\/");
                    if (ok && sl != static_cast<size_t>(-1)) {
                        DwStr wd = (sl == 2 && exePath[1] == L':') ? exePath.substr(0, 3) : exePath.substr(0, sl);
                        DynBstr bwd(wd);
                        exec->put_WorkingDirectory(bwd.b);
                    }
                    exec->Release();
                }
                act->Release();
            }
            acts->Release();
        }
    }
    if (ok) {
        IRegisteredTask* regTask = nullptr;
        DynBstr bn(taskName);
        DynVar empty;
        HRESULT hr = folder->RegisterTaskDefinition(
            bn.b, def, TASK_CREATE_OR_UPDATE, empty.v, empty.v,
            TASK_LOGON_INTERACTIVE_TOKEN, empty.v, &regTask);
        ok = SUCCEEDED(hr) && regTask != nullptr;
        if (regTask) regTask->Release();
    }
    def->Release();
    return ok;
}

inline bool DynEnableAutoStart(const DwStr& exePath, const wchar_t* args = L"--autostart") {
    if (exePath.empty()) return false;
    DwStr sam, sid, safeU;
    QueryCurrentUserId(sam, sid, safeU);
    DwStr taskName(L"DynamicWallpapers_");
    taskName.append(safeU);

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    bool taskOk = false;
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        ITaskService* svc = nullptr;
        ITaskFolder* root = nullptr;
        if (DynConnectTaskService(&svc, &root)) {
            ITaskFolder* sub = nullptr;
            DynBstr subPath(L"\\DynamicWallpapers");
            DynVar sddl;
            if (FAILED(svc->GetFolder(subPath.b, &sub)) || !sub) {
                root->CreateFolder(subPath.b, sddl.v, &sub);
            }
            if (sub && DynRegisterTask(svc, sub, taskName, exePath, args, sam, sid)) {
                DynBstr bn(taskName);
                root->DeleteTask(bn.b, 0);
                taskOk = true;
            } else if (DynRegisterTask(svc, root, taskName, exePath, args, sam, sid)) {
                if (sub) {
                    DynBstr bn(taskName);
                    sub->DeleteTask(bn.b, 0);
                }
                taskOk = true;
            }
            if (sub) sub->Release();
            root->Release();
            svc->Release();
        }
        if (didInit) {
            FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
    if (taskOk) {
        DeleteLegacyRunEntries();
        return true;
    }

    // Registry fallback.
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    DwStr cmd(L"\"");
    cmd.append(exePath);
    cmd.appendChar(L'"');
    if (args && args[0]) {
        cmd.appendChar(L' ');
        cmd.append(args);
    }
    LSTATUS st = RegSetValueExW(key, L"Dynamic Wallpapers", 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(cmd.c_str()),
                                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    RegDeleteValueW(key, L"TimeWall");
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

inline bool DynIsAutoStartEnabled() {
    DwStr sam, sid, safeU;
    QueryCurrentUserId(sam, sid, safeU);
    DwStr taskName(L"DynamicWallpapers_");
    taskName.append(safeU);

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    bool enabled = false;
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        ITaskService* svc = nullptr;
        ITaskFolder* root = nullptr;
        if (DynConnectTaskService(&svc, &root)) {
            auto checkFolder = [&](ITaskFolder* f) -> bool {
                if (!f) return false;
                IRegisteredTask* task = nullptr;
                DynBstr bn(taskName);
                if (FAILED(f->GetTask(bn.b, &task)) || !task) return false;
                VARIANT_BOOL en = VARIANT_FALSE;
                bool ok = SUCCEEDED(task->get_Enabled(&en)) && en != VARIANT_FALSE;
                task->Release();
                return ok;
            };
            ITaskFolder* sub = nullptr;
            DynBstr subPath(L"\\DynamicWallpapers");
            if (SUCCEEDED(svc->GetFolder(subPath.b, &sub)) && sub) {
                enabled = checkFolder(sub);
                sub->Release();
            }
            if (!enabled) enabled = checkFolder(root);
            root->Release();
            svc->Release();
        }
        if (didInit) {
            FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
    if (enabled) return true;
    return HasLegacyRunEntry();
}

inline bool DynDisableAutoStart() {
    DwStr sam, sid, safeU;
    QueryCurrentUserId(sam, sid, safeU);
    DwStr taskName(L"DynamicWallpapers_");
    taskName.append(safeU);

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        ITaskService* svc = nullptr;
        ITaskFolder* root = nullptr;
        if (DynConnectTaskService(&svc, &root)) {
            DynBstr bn(taskName);
            root->DeleteTask(bn.b, 0);
            ITaskFolder* sub = nullptr;
            DynBstr subPath(L"\\DynamicWallpapers");
            if (SUCCEEDED(svc->GetFolder(subPath.b, &sub)) && sub) {
                sub->DeleteTask(bn.b, 0);
                sub->Release();
                root->DeleteFolder(subPath.b, 0);
            }
            root->Release();
            svc->Release();
        }
        if (didInit) {
            FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
    DeleteLegacyRunEntries();
    return !DynIsAutoStartEnabled();
}

inline void DynDisableZeroResidentSchedule() {
    DwStr sam, sid, safeU;
    QueryCurrentUserId(sam, sid, safeU);
    DwStr dayName(L"DynamicWallpapers_");
    dayName.append(safeU);
    dayName.append(L"_Day");
    DwStr nightName(L"DynamicWallpapers_");
    nightName.append(safeU);
    nightName.append(L"_Night");

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        ITaskService* svc = nullptr;
        ITaskFolder* root = nullptr;
        if (DynConnectTaskService(&svc, &root)) {
            DynBstr bd(dayName);
            DynBstr bn(nightName);
            root->DeleteTask(bd.b, 0);
            root->DeleteTask(bn.b, 0);
            ITaskFolder* sub = nullptr;
            DynBstr subPath(L"\\DynamicWallpapers");
            if (SUCCEEDED(svc->GetFolder(subPath.b, &sub)) && sub) {
                sub->DeleteTask(bd.b, 0);
                sub->DeleteTask(bn.b, 0);
                sub->Release();
                root->DeleteFolder(subPath.b, 0);
            }
            root->Release();
            svc->Release();
        }
        if (didInit) {
            FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
}

inline bool DynDeleteFolderToRecycleBin(const wchar_t* folder) {
    if (!folder || !folder[0] || !DirExists(folder)) return false;
    const size_t len = WLen(folder);
    if (len <= 3 || folder[1] != L':' || (folder[2] != L'\\' && folder[2] != L'/')) return false;

    HRESULT hrCom = DynCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = (hrCom == S_OK || hrCom == S_FALSE);
    bool ok = false;
    if (didInit || hrCom == RPC_E_CHANGED_MODE) {
        IFileOperation* pfo = nullptr;
        if (SUCCEEDED(DynCoCreateInstance(kClsidFileOperation, nullptr, CLSCTX_ALL,
                                          kIidIFileOperation, reinterpret_cast<void**>(&pfo))) && pfo) {
            pfo->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI);
            IShellItem* item = nullptr;
            if (SUCCEEDED(DynSHCreateItemFromParsingName(folder, nullptr, kIidIShellItem,
                                                         reinterpret_cast<void**>(&item))) && item) {
                if (SUCCEEDED(pfo->DeleteItem(item, nullptr))) {
                    ok = SUCCEEDED(pfo->PerformOperations());
                }
                item->Release();
            }
            pfo->Release();
        }
        if (didInit) {
            FreeUnusedComIfLoaded();
            DynCoUninitialize();
        }
    }
    return ok && !DirExists(folder);
}

inline bool DynImportTheme(const wchar_t* name, const wchar_t* dayImg,
                           const wchar_t* nightImg, DwStr& outName) {
    if (!name || !name[0] || !dayImg || !dayImg[0] || !nightImg || !nightImg[0]) return false;
    if (WLen(name) > 60 || EqualsW(name, L".") || EqualsW(name, L"..")) return false;
    for (const wchar_t* p = name; *p; ++p) {
        if (*p < 32 || *p == L'\\' || *p == L'/' || *p == L':' || *p == L'*' ||
            *p == L'?' || *p == L'"' || *p == L'<' || *p == L'>' || *p == L'|') {
            return false;
        }
    }

    DwStr root;
    if (IsPortableMode()) {
        root = JoinPath(AppDataDir().c_str(), L"themes");
        EnsureDir(root.c_str());
    } else {
        root = JoinPath(ExeDir().c_str(), L"themes");
        EnsureDir(root.c_str());
        DwStr probe = JoinPath(root.c_str(), L".write_test");
        HANDLE hp = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (hp != INVALID_HANDLE_VALUE) {
            CloseHandle(hp);
        } else {
            root = JoinPath(AppDataDir().c_str(), L"themes");
            EnsureDir(root.c_str());
        }
    }
    if (root.empty()) return false;

    DwArray<DwThemeInfo> existing;
    ScanAllThemes(existing);
    DwStr finalName(name);
    for (int i = 2; i <= 99; ++i) {
        bool taken = false;
        for (size_t k = 0; k < existing.size(); ++k) {
            if (existing[k].name.equalsI(finalName)) { taken = true; break; }
        }
        if (!taken && !DirExists(JoinPath(root.c_str(), finalName.c_str()).c_str())) break;
        finalName.assign(name);
        finalName.append(L" (");
        finalName.appendInt(i);
        finalName.appendChar(L')');
        if (i == 99) return false;
    }

    DwStr target = JoinPath(root.c_str(), finalName.c_str());
    if (!CreateDirectoryW(target.c_str(), nullptr)) return false;

    DwStr dst1 = JoinPath(target.c_str(), finalName.c_str());
    dst1.append(L"_1.jpg");
    DwStr dst2 = JoinPath(target.c_str(), finalName.c_str());
    dst2.append(L"_2.jpg");
    if (!CopyFileW(dayImg, dst1.c_str(), FALSE)) return false;
    if (!CopyFileW(nightImg, dst2.c_str(), FALSE)) return false;

    DwStr json(L"{\r\n  \"imageFilename\": \"");
    json.append(finalName);
    json.append(L"_*.jpg\",\r\n  \"displayName\": \"");
    json.append(finalName);
    json.append(L"\",\r\n  \"dayImageList\": [1],\r\n  \"nightImageList\": [2]\r\n}\r\n");

    DwStr jsonPath = JoinPath(target.c_str(), L"theme.json");
    HANDLE hj = CreateFileW(jsonPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hj == INVALID_HANDLE_VALUE) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, json.c_str(), static_cast<int>(json.size()),
                                nullptr, 0, nullptr, nullptr);
    DwBytes utf8;
    bool ok = false;
    if (n > 0 && utf8.resize(static_cast<size_t>(n))) {
        WideCharToMultiByte(CP_UTF8, 0, json.c_str(), static_cast<int>(json.size()),
                            reinterpret_cast<char*>(utf8.data()), n, nullptr, nullptr);
        ok = WriteAllBytes(hj, utf8.data(), static_cast<DWORD>(n));
    }
    CloseHandle(hj);
    if (!ok) return false;
    outName.moveFrom(finalName);
    return true;
}

} // namespace dwd
