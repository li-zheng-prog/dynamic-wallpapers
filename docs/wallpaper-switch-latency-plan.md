# 壁纸切换延迟优化方案与施工过程

## 一、改进方案

### 1. 热路径零 COM 阻塞（剥离主线程同步快照）
- **热路径注册表快检**：`ApplyCurrent()`（`!explicitRequest && !syncMode`）不再在主线程同步调用 `CheckExternalWallpaper()`（`IDesktopWallpaper` 跨进程 COM RPC）；改用 `DaemonCurrentWallpaperPath()`（内核读取 `HKCU\Control Panel\Desktop\WallPaper`）配合 `!g_daemon.wallpaper.Blocked()` 完成 O(1) 预检：
  - 注册表路径为空、匹配 `activeDayImg`/`activeNightImg` 或命中 `wallpaper.recentTargets` 时，直接放行入队切换。
  - 注册表路径明确为非主题外部路径时，才转入异步外部壁纸确认流程，保持防覆盖语义不变。
- **切后同会话确认**：`ShortLivedApplyWorkerProc` 执行 `SetWallpaper()` 后，复用当前线程的同一 `IDesktopWallpaper*` 实例顺手读取一次多屏快照，连同结果一起通过消息投递回主线程喂给 `DwWallpaperTracker::Observe()`，省去一次独立 COM 激活与主线程 RPC 阻塞。
- **异步快照消息化**：生产路径中由 `WM_SETTINGCHANGE(SPI_SETDESKWALLPAPER)`、`WM_DISPLAYCHANGE`、`WM_TIMER(kTimerWallpaper)` 触发的快照读取全部下沉到工作线程异步执行，结果通过新消息 `kSnapshotAsyncDoneMsg` 回写主线程状态机，确保 `DaemonWndProc` 处理广播消息耗时 < 1 ms，不与 PowerToys 的 `SendMessageTimeoutW(HWND_BROADCAST)` 互相拖慢。

### 2. 事件去重、在途抢占与双主题键感知
- **消除重复应用**：`kPersonalizeChangedMsg` 将 `ApplyCurrent(true, false)` 改为 `ApplyCurrent(false, false)`；在去重条件中同时检查已确认的 `appliedImage` 与在途的 `wallpaper.target`，过滤 PowerToys 连续写入 `AppsUseLightTheme` / `SystemUsesLightTheme` / `ColorPrevalence` 及后续 `ImmersiveColorSet` 广播造成的二次重刷。
- **在途不同目标抢占与脏标记补切**：
  - 当 `g_daemon.applyingWallpaper == true` 且新自动事件计算出的目标图/样式**不同于**在途 `wallpaper.target`/`style` 时，不再直接 `return` 丢弃：立即递增 generation、更新 `pendingApplyImage/Style/Gen` 并触发 `SetEvent(g_daemon.applyCancelEvent)`，中断旧目标退避或重试，原地切至新目标。
  - 当 `readingWallpaper == true` 或无法立刻切换时置位 `recheckAfterApply = true`，在 `kApplyAsyncDoneMsg` / `kSnapshotAsyncDoneMsg` 回调末尾自动触发一次 `ApplyCurrent(false, false)`。
- **双键主题感知**：读取并缓存 `(AppsUseLightTheme, SystemUsesLightTheme)` 二元组；常规同步切换下首键（`AppsUseLightTheme`）变化即刻触发且次键到达时命中去重短路；仅 `SystemUsesLightTheme` 单独变化时同样立即跟随。

### 3. 冷启动极致抢占、非阻塞托盘与后台零阻塞预热
- **首帧抢占前置**：冷启动（`!fastHit`）在 `DaemonLoadConfig` -> `ArmPersonalizeWatchEarly()` -> 缓存路径校验后，**先于托盘注册与其余辅助初始化**立即 `EnqueueAsyncWallpaperApply()`；冷启动首帧跳过 `IsFullscreenAppActive()` 避免开机壳层误拦截。
- **托盘注册防阻塞**：`TryAddTrayIconOnce()` 先检测 `FindWindowW(L"Shell_TrayWnd", nullptr)` 存在且 `SendMessageTimeoutW(trayWnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 30, &res)` 响应后再调用 `Shell_NotifyIconW`，未就绪时直接走 `kTimerTrayRetry`（首退避 100 ms），保证 `wWinMain` < 5 ms 进入 `MsgWaitForMultipleObjectsEx` 主循环。
- **消除 `Progman 0x052C` 每次同步等待**：按 `Progman` 句柄记录是否已初始化 `WorkerW`（`g_workerWReadyProgman`）；仅在每个 Explorer 会话首次且 `WorkerW` 未就绪时通过 `SendNotifyMessageW(progman, 0x052C, 0, 0)` 异步触发一次，后续热切换不再执行 250 ms 同步 `SendMessageTimeoutW`。
- **高频冷启动退避 + 事件唤醒**：
  - 将 `kColdBootApplyBackoffMs` 前段加密为 `{0, 50, 100, 150, 250, 500, 1000, 2000, 3000, 5000, 8000}`（前 5 次探针在 550 ms 内完成，总覆盖窗口仍约 20 s）。
  - 壳层就绪判定分层：`Progman != nullptr` 即允许直接尝试 `IDesktopWallpaper::SetWallpaper`；仅在 COM 失败需要回退 `SystemParametersInfoW` 时才要求 `Progman && Shell_TrayWnd`。
  - 新增 `applyWakeEvent`，收到 `TaskbarCreated` 时立即 `SetEvent` 唤醒处于退避睡眠中的工作线程。
- **冷启动后台一次性预热**：冷启动命中 `fastHit` 后 500 ms 发起低优先级一次性短任务（完成后即退出，维持空闲单线程）：预加载 `ole32.dll` 并预连接一次 `IDesktopWallpaper`（不立即 `CoFreeUnusedLibrariesEx`），同时以 `FILE_FLAG_SEQUENTIAL_SCAN` 顺序预读配对的另一张壁纸文件（进入系统 Standby Page Cache，消除切换瞬间的冷盘 I/O）。

### 4. 修正休眠修剪窗口与全屏检测误判
- **开机保护窗 + 温和修剪**：
  - 记录启动时间 `processStartTick`；冷启动后 **45 秒**内跳过 `PerformIdleTrim()`，全程以 `NORMAL_PRIORITY_CLASS` 待命覆盖 PowerToys `PT3S` 延迟启动及首轮深浅色切换。
  - `kIdleTrimDelayMs` 从 `2000` 调整为 `30000`；`SetEfficiencyMode()` 不再降级为 `BELOW_NORMAL_PRIORITY_CLASS`（保持 `NORMAL`）；移除空闲 2 秒即调用 `SetProcessWorkingSetSizeEx(-1, -1)` 全量清页与热切换后立刻 `CoFreeUnusedLibrariesEx`（COM 代理至少保留 60 秒空闲后再释放）。
  - `ShortLivedApplyWorkerProc` 执行切换期间短暂设为 `THREAD_PRIORITY_ABOVE_NORMAL`，完成后随线程退出自动释放。
- **收敛全屏判断**：`IsFullscreenAppActive()` 仅拦截 `QUNS_RUNNING_D3D_FULL_SCREEN (3)` 与 `QUNS_PRESENTATION_MODE (4)`，移除 `QUNS_BUSY (2)` 误伤；`kFullscreenPollMs` 从 `30000` 缩至 `5000`。

---

## 二、施工过程

### Step 1：改造 `src/daemon_win32.h`（COM 切图、预热与修剪原语）
1. **重构 `ApplyWallpaperDyn`（`src/daemon_win32.h:2172-2203`）**：
   - 新增同会话复合接口 `ApplyWallpaperWithSnapshotDyn(const wchar_t* image, int style, DwArray<DwMonitorWallpaper>* outPostSnapshot, bool keepComWarm)`，原 `ApplyWallpaperDyn` 转发调用。
   - 新增静态会话缓存 `HWND s_workerWProgman` 与检查辅助函数，仅当 `progman != s_workerWProgman` 时调用 `SendNotifyMessageW(progman, 0x052C, 0, 0)`，移除每次切换前的 `SendMessageTimeoutW(..., 250)`。
   - 仅当 `progman != nullptr` 时直接尝试 `IDesktopWallpaper::SetWallpaper(nullptr, image)`；若提供 `outPostSnapshot` 且 `SetWallpaper` 成功，直接复用当前 `dw` 读取多屏快照（不重复 `CoCreateInstance`）。
   - `keepComWarm == true` 时不在本次调用末尾执行 `FreeUnusedComIfLoaded()`。
   - COM 失败且 `progman && trayWnd` 时回退 `SystemParametersInfoW(SPI_SETDESKWALLPAPER, ...)`。
2. **新增预热辅助函数（`src/daemon_win32.h`）**：
   - `PrefetchFileToOsCache(const wchar_t* path)`：以 `FILE_FLAG_SEQUENTIAL_SCAN` 分块读取 256 KB 直至 EOF 后关闭句柄，静默忽略错误。
   - `WarmupDesktopWallpaperCom()`：预加载 `ole32.dll` 并执行一次轻量 `CoCreateInstance(CLSID_DesktopWallpaper)` + `Release`（不调用 `FreeUnusedComIfLoaded()`）及一次 `WorkerW` 非阻塞初始化。
3. **调整 `SetEfficiencyMode`（`src/daemon_win32.h:639-652`）**：
   - 保留 `SetProcessInformation(ProcessPowerThrottling)` 控制接口，**移除** `SetPriorityClass(..., BELOW_NORMAL_PRIORITY_CLASS)` 降权，保持进程始终处于 `NORMAL_PRIORITY_CLASS`。

### Step 2：改造 `src/daemon_main.cpp`（状态机、事件调度、工作线程与冷启动路径）
1. **常量与状态扩展（`src/daemon_main.cpp:48-148`）**：
   - 新增消息 `kSnapshotAsyncDoneMsg = WM_APP + 25`、定时器 `kTimerWarmup = 6`。
   - 调整常量：
     - `kColdBootApplyBackoffMs[] = {0, 50, 100, 150, 250, 500, 1000, 2000, 3000, 5000, 8000}`
     - `kTrayRetryBackoffMs[] = {100, 250, 500, 1000, 2000, 4000}`
     - `kBootGracePeriodMs = 45000`、`kIdleTrimDelayMs = 30000`、`kComReleaseIdleMs = 60000`、`kFullscreenPollMs = 5000`。
   - 在 `DaemonState` 中新增：`ULONGLONG processStartTick`、`ULONGLONG lastApplyTick`、`bool recheckAfterApply`、`HANDLE applyWakeEvent`、`bool warmupDone`、`DwArray<DwMonitorWallpaper> postApplySnapshot`、`bool hasPostApplySnapshot`、`int lastAppsLight`、`int lastSysLight`、`bool hasLastThemePair`。
2. **双键主题判定与全屏收敛（`src/daemon_main.cpp:375-416`）**：
   - 扩展 `SystemUsesDarkMode()`：同时查询 `AppsUseLightTheme` 与 `SystemUsesLightTheme`；与 `(lastAppsLight, lastSysLight)` 比对后更新缓存，仅在 `SystemUsesLightTheme` 单独变动时以系统键结果为准，其余情况优先 `AppsUseLightTheme`（缺省回退 `SystemUsesLightTheme`）。
   - 修改 `IsFullscreenAppActive()`：将 `st == 2u || st == 3u || st == 4u` 改为 `st == 3u || st == 4u`。
3. **开机保护窗与温和空闲修剪（`src/daemon_main.cpp:326-370`）**：
   - `ScheduleIdleTrim()` / `PerformIdleTrim()` 检查 `GetTickCount64() - g_daemon.processStartTick < kBootGracePeriodMs`，保护窗内延后至保护窗结束再触发。
   - `PerformIdleTrim()` 仅在空闲满 `kComReleaseIdleMs` 后才调用 `FreeUnusedComIfLoaded()`；仅执行 `HeapCompact(GetProcessHeap(), 0)`，移除 `SetProcessWorkingSetSizeEx(..., -1, -1, 0)`。
4. **非阻塞托盘注册与 `TaskbarCreated` 唤醒（`src/daemon_main.cpp:548-600, 1498-1505`）**：
   - `TryAddTrayIconOnce()` 调用 `DynShellNotifyIconW` 前增加 `Shell_TrayWnd` 存在性与 30 ms `WM_NULL` 存活探测，未就绪直接返回 `false` 走异步重试。
   - `DaemonWndProc` 处理 `taskbarCreatedMsg` 时，若 `g_daemon.applyWakeEvent` 有效则立即 `SetEvent(g_daemon.applyWakeEvent)`。
5. **工作线程抢占、退避唤醒与同会话快照回传（`src/daemon_main.cpp:837-980`）**：
   - `IsDesktopShellReady()` 放宽为 `FindWindowW(L"Progman", nullptr) != nullptr`（保留 `DW_DAEMON_UNIT_TEST` 钩子不变）。
   - `ShortLivedApplyWorkerProc` 入口执行 `SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL)`。
   - 退避等待从监听 `{applyStopEvent, applyCancelEvent}` 扩展为 `{applyStopEvent, applyCancelEvent, applyWakeEvent}`：收到 `applyWakeEvent` 后 `ResetEvent` 并立刻跳入下一轮尝试，不消耗剩余睡眠时间。
   - 生产模式下调用 `ApplyWallpaperWithSnapshotDyn(..., &snap, true)`，将 `snap` 在 `applyLock` 下写入 `g_daemon.postApplySnapshot`（置 `hasPostApplySnapshot = true`），再 `PostMessageW(hwnd, kApplyAsyncDoneMsg, ...)`。
   - 新增异步快照任务（或复用工作线程标志 `pendingSnapshotRead`）用于非热路径的外部壁纸巡检，完成后投递 `kSnapshotAsyncDoneMsg`。
6. **重构 `ApplyCurrent` 与消息处理（`src/daemon_main.cpp:1079-1158, 1548-1662`）**：
   - `ApplyCurrent()` 热路径（`!explicitRequest && !syncMode`）用 `DaemonCurrentWallpaperPath()` 替代同步 `CheckExternalWallpaper()`；若注册表值非空且既不等于 `activeDayImg`/`activeNightImg` 也不在 `recentTargets` 内，触发外部核验并中止本次自动覆盖。
   - 在途抢占逻辑：
     - 先计算目标 `(img, style)`；若 `g_daemon.applyingWallpaper` 为 `true`：
       - 若 `g_daemon.wallpaper.SameRequest(img.c_str(), style)`，直接幂等返回（过滤双触发）。
       - 若目标不同，立即调用 `g_daemon.wallpaper.Begin(...)` + `EnqueueAsyncWallpaperApply(...)`（内部 `SetEvent(applyCancelEvent)` 原地抢占旧任务）。
     - 若 `g_daemon.readingWallpaper` 为 `true`，置 `g_daemon.recheckAfterApply = true` 后返回。
   - `kPersonalizeChangedMsg` 改为调用 `ApplyCurrent(false, false)`。
   - `kApplyAsyncDoneMsg`：若 `hasPostApplySnapshot` 为真，直接将工作线程带回的快照喂给 `g_daemon.wallpaper.Observe()` 完成状态确认（零主线程 COM 调用）；随后若 `g_daemon.recheckAfterApply` 为真，清标志并调用 `ApplyCurrent(false, false)`。
   - 新增 `WM_TIMER(kTimerWarmup)`：仅在冷启动后触发一次，派生短暂后台线程（64 KB 栈、`THREAD_PRIORITY_BELOW_NORMAL`）执行 `WarmupDesktopWallpaperCom()` + `PrefetchFileToOsCache(alternateImg)`。
7. **调整 `wWinMain` 冷启动顺序与埋点（`src/daemon_main.cpp:1985-2160`）**：
   - 入口记录 `g_daemon.processStartTick = entryTick`。
   - 冷启动 `!fastHit` 时跳过 `IsFullscreenAppActive()`，在 `AddTrayIcon()` 之前立即入队首帧 `EnqueueAsyncWallpaperApply()`。
   - `fastHit == true` 且 `SwitchMode == 1` 时设置 `SetTimer(hwnd, kTimerWarmup, 500, nullptr)`。
   - 补充 `BootTrace` 埋点：`apply_worker_start`、`apply_com_ms`、`personalize_preempted`、`warmup_done`。

### Step 3：同步 `src/core.cpp` 的 `0x052C` 一次性保护
- 在 `src/core.cpp:1184-1215` (`ApplyWallpaper`) 中增加同 `Progman` 句柄去重与 `SendNotifyMessageW` 异步发送，与 `daemon_win32.h` 行为保持一致。

### Step 4：更新与补充单元测试（`tests/startup_tests.cpp`）
1. 更新 `TestColdBootP0Fixes`（`tests/startup_tests.cpp:799-804`）中的新 `kColdBootApplyBackoffMs` 数组长度与总时长断言。
2. 新增回归用例验证以下 6 项核心行为：
   - **双触发去重**：连续投递 2 次 `kPersonalizeChangedMsg` + 1 次 `WM_SETTINGCHANGE("ImmersiveColorSet")`（同一深浅色目标），断言 `g_applyCalls == 1`。
   - **在途不同目标抢占**：在 `applyingWallpaper == true` 且正在应用旧图期间切换 `g_appDark` 并发送 `kPersonalizeChangedMsg`，断言旧任务被 `applyCancelEvent` 中断且立即切换为新图（无 500 ms 轮询等待）。
   - **热路径免主线程 COM**：在 `g_snapshotAvailable = false` 且注册表匹配当前主题时发送 `kPersonalizeChangedMsg`，断言直接完成切换且不进入 `readFailed` 阻塞。
   - **外部壁纸保护不回归**：在手动更换外部壁纸（注册表指向 `C:\manual.jpg`）后发送 `kPersonalizeChangedMsg`，断言不覆盖外部壁纸并正确转入确认退出。
   - **冷启动退避与 `TaskbarCreated` 唤醒**：验证 `TaskbarCreated` 触发 `applyWakeEvent` 提前结束退避睡眠并立即应用成功。
   - **仅 `SystemUsesLightTheme` 变更感知**与**`QUNS_BUSY` 不误拦截**。

### Step 5：构建、自动化测试与重启实测验证
1. **编译与全量单测**：
   ```powershell
   cmake --preset mingw-release
   cmake --build --preset mingw-release
   ctest --test-dir out/build/mingw-release --output-on-failure
   ```
   （如使用 MSVC 工具链，将 `mingw-release` 替换为 `msvc-release`。）
2. **安装与开机实测比对**：
   - 使用新生成的安装程序更新 `DynamicWallpapers.exe`，在 `%APPDATA%\Dynamic Wallpapers\config.ini` 临时设置 `BootTrace=1`。
   - **日常热切换验证**：按下 PowerToys 切换快捷键 `Win+Ctrl+Shift+D`，核对 `%APPDATA%\Dynamic Wallpapers\boot-trace.log` 中 `personalize_changed` -> `apply_done` 耗时应 **< 300 ms** 且无二次 `apply_done`。
   - **重启冷启动验证**：跨昼夜时段重启登录，对比 `%LOCALAPPDATA%\Microsoft\PowerToys\LightSwitch\Service\Logs\*\log_*.log` 与 `%APPDATA%\Dynamic Wallpapers\boot-trace.log` 时间戳，验证壁纸切换与 PowerToys 深浅色切换同步完成（延迟从 ~3000 ms 降至 **< 300 ms**），验证完毕后恢复 `BootTrace=0`。
