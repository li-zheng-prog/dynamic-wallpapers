// ============================================================================
// ui_dialogs.h - Self-drawn continuous-corner modal dialogs & IME text editor.
// ============================================================================
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include <string_view>

#include "ui_kit/material_theme.h"

namespace dw {

// Shared single-line text editor state with selection, clipboard, scroll, and IME composition.
struct TextEditState {
    std::wstring text;
    std::wstring preedit;
    int caret = 0;
    int sel = -1;
    bool caretOn = true;
    int scrollX = 0;

    bool hasSel() const { return sel >= 0 && sel != caret; }
    void selRange(int& a, int& b) const;
    void clearSel() { sel = -1; }
    void selectAll();
    void deleteSelection();
    void insertText(std::wstring_view s);
    bool copyToClipboard(HWND hwnd) const;
    bool cutToClipboard(HWND hwnd);
    bool pasteFromClipboard(HWND hwnd);
    bool handleKeyDown(WPARAM vk, bool shift, bool ctrl, HWND hwnd);
    bool handleChar(wchar_t ch);
    std::wstring displayText(int* caretOut = nullptr) const;
    void setCaretFromX(HDC dc, HFONT font, int relX, bool extendSel);
    bool handleImeComposition(HWND hwnd, LPARAM lParam);
    void updateImePosition(HWND hwnd, const RECT& fieldRect, HDC dc, HFONT font, int dpi) const;
};

// Draw a continuous-corner single-line text input box with selection, IME preedit underline, and caret.
void drawTextEditField(HDC dc, const RECT& rect, TextEditState& edit, std::wstring_view placeholder,
    bool focused, bool hasError, const MaterialPalette& p, HFONT font, int dpi, float radius,
    int padX = -1, int rightReservePx = 0, float focusT = -1.0f);

struct AddThemeDialogResult {
    std::wstring name;
    std::wstring dayImage;
    std::wstring nightImage;
};

// Show the continuous-corner "Add Theme" modal dialog (day/night image slots + folder import + IME name).
bool showAddThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    const std::wstring& initialFolder, AddThemeDialogResult& outResult);

// Show the continuous-corner "Rename Theme" modal dialog with live ThemeNameValid / availability checks.
bool showRenameThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    std::wstring_view currentName, const std::wstring& themeFolder, std::wstring& outNewName);

// Show the continuous-corner "Delete Theme" Recycle Bin confirmation modal dialog.
bool showDeleteThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    std::wstring_view themeName);

} // namespace dw
