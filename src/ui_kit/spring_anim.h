#pragma once
// 通用 QPC 物理弹簧引擎与 60–240 Hz 显示器刷新率自适应步进工具（纯头文件模块）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace dw {

// 高精度计时器采样与时间差换算（秒）
inline LONGLONG qpcNow() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

inline double qpcSeconds(LONGLONG from, LONGLONG to) {
    static const LONGLONG freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    if (freq <= 0 || from <= 0 || to <= from) return 0.0;
    return static_cast<double>(to - from) / static_cast<double>(freq);
}

// 通用一维弹簧状态（位置、目标、速度）
struct SpringState {
    double pos = 0.0;
    double target = 0.0;
    double vel = 0.0;

    void snap(double v) {
        pos = v;
        target = v;
        vel = 0.0;
    }

    bool isSettled(double posEps = 0.0015, double velEps = 0.01) const {
        if (!std::isfinite(pos) || !std::isfinite(target) || !std::isfinite(vel)) return true;
        return std::abs(target - pos) < posEps && std::abs(vel) < velEps;
    }
};

struct SpringParams {
    double stiffness = 420.0;
    double damping = 39.0;
    int subSteps = 2;
};

// 已调优的 Apple/Material 物理弹簧预设（对齐 REWRITE_PLAN.md §4.3）
inline constexpr SpringParams kSwitchPosSpring{440.0, 42.0, 4};      // 开关滑块临界阻尼 ~210ms
inline constexpr SpringParams kSwitchPressSpring{500.0, 45.0, 4};    // 开关按压形变 ~140ms
inline constexpr SpringParams kSegmentedSpring{480.0, 44.0, 2};      // 分段控件临界阻尼 ~205ms（无回弹顺滑减速）
inline constexpr SpringParams kControlStateSpring{540.0, 46.5, 2};   // 选中/启用/色板/字体行平滑过渡 ~185ms
inline constexpr SpringParams kHoverFadeSpring{760.0, 55.0, 2};      // 悬停/按压微交互过渡 ~130ms
inline constexpr SpringParams kPaletteFadeSpring{420.0, 41.0, 2};    // 明暗主题与强调色切换过渡 ~220ms
inline constexpr SpringParams kPageTransitionSpring{380.0, 39.0, 2}; // 子页推入/弹出 ~320ms
inline constexpr SpringParams kRailExpandSpring{460.0, 42.0, 2};     // 悬浮导航胶囊展开 ~190ms

// 推进单步弹簧积分：返回 true 表示仍在运动中，返回 false 表示已收敛并吸附到 target
inline bool stepSpring(SpringState& s, double dt, double stiffness, double damping,
                       int subSteps = 2, double posEps = 0.0015, double velEps = 0.01) {
    if (!std::isfinite(s.target)) s.target = 0.0;
    if (!std::isfinite(s.pos) || !std::isfinite(s.vel) ||
        !std::isfinite(stiffness) || !std::isfinite(damping) ||
        stiffness <= 0.0 || damping < 0.0) {
        s.snap(s.target);
        return false;
    }

    if (s.isSettled(posEps, velEps)) {
        s.pos = s.target;
        s.vel = 0.0;
        return false;
    }

    const double clampedDt = std::isfinite(dt) ? std::clamp(dt, 0.0005, 0.033) : (1.0 / 60.0);
    const int steps = std::clamp(subSteps, 1, 16);
    const double subDt = clampedDt / static_cast<double>(steps);

    for (int i = 0; i < steps; ++i) {
        const double force = (s.target - s.pos) * stiffness - s.vel * damping;
        s.vel += force * subDt;
        s.pos += s.vel * subDt;
    }

    if (!std::isfinite(s.pos) || !std::isfinite(s.vel) || s.isSettled(posEps, velEps)) {
        s.pos = s.target;
        s.vel = 0.0;
        return false;
    }
    return true;
}

inline bool stepSpring(SpringState& s, double dt, const SpringParams& params,
                       double posEps = 0.0015, double velEps = 0.01) {
    return stepSpring(s, dt, params.stiffness, params.damping, params.subSteps, posEps, velEps);
}

// 查询系统“在工作区中显示动画”开关（进程级缓存，仅在 WM_SETTINGCHANGE 时刷新，避免每帧重复内核调用）
namespace detail {
inline bool& animCacheValid() {
    static bool valid = false;
    return valid;
}
inline bool& animCacheValue() {
    static bool enabled = true;
    return enabled;
}
inline bool& refreshCacheValid() {
    static bool valid = false;
    return valid;
}
inline HMONITOR& refreshCacheMonitor() {
    static HMONITOR mon = nullptr;
    return mon;
}
inline double& refreshCacheHz() {
    static double hz = 60.0;
    return hz;
}
} // namespace detail

inline void refreshClientAreaAnimationsCache() {
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        detail::animCacheValue() = (enabled != FALSE);
    } else {
        detail::animCacheValue() = true;
    }
    detail::animCacheValid() = true;
}

inline void invalidateDisplayRefreshCache() {
    detail::refreshCacheValid() = false;
    detail::refreshCacheMonitor() = nullptr;
}

inline bool clientAreaAnimationsEnabled() {
    if (!detail::animCacheValid()) {
        refreshClientAreaAnimationsCache();
    }
    return detail::animCacheValue();
}

// 探测当前窗口所在显示器的真实刷新率（60–240 Hz；缓存按显示器句柄生效，跨屏/变更自动刷新）
inline double detectDisplayRefreshHz(HWND hwnd = nullptr) {
    HMONITOR mon = hwnd
        ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (detail::refreshCacheValid() && detail::refreshCacheMonitor() == mon) {
        return detail::refreshCacheHz();
    }
    double hz = 0.0;

    if (mon) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (GetMonitorInfoW(mon, &mi) &&
            EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
            dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 360) {
            hz = static_cast<double>(dm.dmDisplayFrequency);
        }
    }

    using FnDwmGetCompositionTimingInfo = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
    if (HMODULE dwm = GetModuleHandleW(L"dwmapi.dll")) {
        auto fn = reinterpret_cast<FnDwmGetCompositionTimingInfo>(
            reinterpret_cast<void*>(GetProcAddress(dwm, "DwmGetCompositionTimingInfo")));
        if (fn) {
            DWM_TIMING_INFO ti{};
            ti.cbSize = sizeof(ti);
            if (SUCCEEDED(fn(nullptr, &ti)) &&
                ti.rateRefresh.uiDenominator > 0 && ti.rateRefresh.uiNumerator > 0) {
                const double dwmHz = static_cast<double>(ti.rateRefresh.uiNumerator) /
                                     static_cast<double>(ti.rateRefresh.uiDenominator);
                if (hz < 30.0) {
                    hz = dwmHz;
                } else if (std::abs(dwmHz - hz) < 2.0) {
                    // Use exact fractional DWM refresh rate (e.g. 119.98 Hz) when matching monitor rate.
                    hz = dwmHz;
                }
            }
        }
    }

    if (hz < 30.0 || !std::isfinite(hz)) {
        hz = 60.0;
    }
    hz = std::clamp(hz, 60.0, 240.0);
    detail::refreshCacheMonitor() = mon;
    detail::refreshCacheHz() = hz;
    detail::refreshCacheValid() = true;
    return hz;
}

// 查询与当前显示器匹配的 DWM VBlank 相位与单帧 QPC 周期，用于 120–240 Hz 锁帧步进
inline bool queryDisplayVBlankTiming(HWND hwnd, LONGLONG& outVBlankQpc, LONGLONG& outPeriodQpc) {
    static const LONGLONG freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return std::max<LONGLONG>(1, f.QuadPart);
    }();
    const double hz = detectDisplayRefreshHz(hwnd);
    const LONGLONG targetPeriod = std::max<LONGLONG>(1, static_cast<LONGLONG>(std::llround(static_cast<double>(freq) / hz)));
    outVBlankQpc = 0;
    outPeriodQpc = targetPeriod;

    using FnDwmGetCompositionTimingInfo = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
    if (HMODULE dwm = GetModuleHandleW(L"dwmapi.dll")) {
        auto fn = reinterpret_cast<FnDwmGetCompositionTimingInfo>(
            reinterpret_cast<void*>(GetProcAddress(dwm, "DwmGetCompositionTimingInfo")));
        if (fn) {
            DWM_TIMING_INFO ti{};
            ti.cbSize = sizeof(ti);
            if (SUCCEEDED(fn(nullptr, &ti)) && ti.qpcRefreshPeriod > 0 && ti.qpcVBlank > 0) {
                const double dwmPeriod = static_cast<double>(ti.qpcRefreshPeriod);
                const double ratio = dwmPeriod / static_cast<double>(targetPeriod);
                if (ratio >= 0.90 && ratio <= 1.10) {
                    outVBlankQpc = static_cast<LONGLONG>(ti.qpcVBlank);
                    outPeriodQpc = static_cast<LONGLONG>(ti.qpcRefreshPeriod);
                    return true;
                }
            }
        }
    }
    return false;
}

// 返回自适应显示器刷新率的动画步进周期（60–240 Hz，如 120 Hz -> 8 ms，144 Hz -> 6 ms）
inline UINT animationIntervalMs(HWND hwnd = nullptr) {
    const double hz = detectDisplayRefreshHz(hwnd);
    return std::clamp(static_cast<UINT>(std::floor(1000.0 / hz)), 4u, 16u);
}

// 尊重系统动画开关的弹簧步进：若用户关闭了客户端动画，直接瞬时吸附到目标值
inline bool stepSpringRespectingSystem(SpringState& s, double dt, double stiffness, double damping,
                                       int subSteps = 2, double posEps = 0.0015, double velEps = 0.01) {
    if (!clientAreaAnimationsEnabled()) {
        s.snap(s.target);
        return false;
    }
    return stepSpring(s, dt, stiffness, damping, subSteps, posEps, velEps);
}

inline bool stepSpringRespectingSystem(SpringState& s, double dt, const SpringParams& params,
                                       double posEps = 0.0015, double velEps = 0.01) {
    return stepSpringRespectingSystem(s, dt, params.stiffness, params.damping, params.subSteps, posEps, velEps);
}

} // namespace dw
