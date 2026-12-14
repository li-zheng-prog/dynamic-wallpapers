#pragma once
// Pixel 风格自绘模态弹窗与右键上下文菜单模块。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string_view>
#include <vector>
#include "material_theme.h"
#include "pixel_draw.h"

namespace dw {

// 模态对话框按钮返回选择
enum class DialogChoice {
    Primary,
    Secondary,
    Cancel,
};

// 模态对话框内容与按钮配置
struct PixelDialogSpec {
    std::wstring_view title;
    std::wstring_view body;
    px::Icon icon = px::Icon::Info;
    std::wstring_view primaryLabel = L"\u786E\u5B9A";
    std::wstring_view secondaryLabel = {};
    std::wstring_view cancelLabel = {};
    bool dangerPrimary = false;
};

// 显示居中的自绘模态对话框并阻塞等待用户选择
DialogChoice showPixelDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, const PixelDialogSpec& spec);

// 弹出菜单条目定义（id 为 0 表示分隔线）
struct PixelMenuItem {
    UINT id = 0; // 0 = separator
    std::wstring_view label;
    std::wstring_view shortcut;
    bool enabled = true;
    px::Icon icon = px::Icon::None;
};

// 在指定屏幕坐标处显示连续圆角上下文菜单，返回选中的条目 ID（取消则返回 0）
UINT showPixelMenu(HWND owner, HINSTANCE instance, const MaterialPalette& palette,
    int screenX, int screenY, const std::vector<PixelMenuItem>& items);

} // namespace dw
