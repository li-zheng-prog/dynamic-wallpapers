// ============================================================================
// ui_dialogs.cpp - Self-drawn continuous-corner modal dialogs with layered
//                  backdrop scrim, live image preview & full Chinese IME.
// ============================================================================
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <imm.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include "core.h"
#include "ui_dialogs.h"
#include "ui_internal.h"
#include "ui_kit/apple_corners.h"
#include "ui_kit/pixel_draw.h"

namespace dw {
using namespace dw::ui_detail;
namespace {

constexpr wchar_t kModalOverlayClass[] = L"DynamicWallpapersModalOverlay";
constexpr UINT_PTR TIMER_DIALOG_CARET = 901;

inline int prevUtf16Pos(const std::wstring& s, int pos) {
    if (pos <= 0) return 0;
    int p = std::min(pos, static_cast<int>(s.size())) - 1;
    if (p > 0 && s[static_cast<size_t>(p)] >= 0xDC00 && s[static_cast<size_t>(p)] <= 0xDFFF &&
        s[static_cast<size_t>(p - 1)] >= 0xD800 && s[static_cast<size_t>(p - 1)] <= 0xDBFF) {
        --p;
    }
    return p;
}

inline int nextUtf16Pos(const std::wstring& s, int pos) {
    const int n = static_cast<int>(s.size());
    if (pos >= n) return n;
    int p = std::max(0, pos) + 1;
    if (p < n && s[static_cast<size_t>(p - 1)] >= 0xD800 && s[static_cast<size_t>(p - 1)] <= 0xDBFF &&
        s[static_cast<size_t>(p)] >= 0xDC00 && s[static_cast<size_t>(p)] <= 0xDFFF) {
        ++p;
    }
    return p;
}

std::wstring fileBaseName(const std::wstring& path) {
    std::wstring s = path;
    const size_t sl = s.find_last_of(L"\\/");
    if (sl != std::wstring::npos) s = s.substr(sl + 1);
    const size_t dot = s.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) s = s.substr(0, dot);
    return s;
}

bool pickImageFileDialog(HWND owner, std::wstring_view title, std::wstring_view imagesLabel,
    std::wstring_view allLabel, std::wstring& outPath) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) || !dlg) {
        return false;
    }
    const std::wstring imgLbl(imagesLabel);
    const std::wstring allLbl(allLabel);
    COMDLG_FILTERSPEC filters[] = {
        {imgLbl.c_str(), L"*.jpg;*.jpeg;*.png;*.bmp;*.webp"},
        {allLbl.c_str(), L"*.*"}
    };
    dlg->SetFileTypes(2, filters);
    dlg->SetFileTypeIndex(1);
    dlg->SetTitle(std::wstring(title).c_str());
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);

    bool ok = false;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                outPath = path;
                CoTaskMemFree(path);
                ok = true;
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}

bool pickFolderFileDialog(HWND owner, std::wstring_view title, std::wstring& outFolder) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg))) || !dlg) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(std::wstring(title).c_str());

    bool ok = false;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                outFolder = path;
                CoTaskMemFree(path);
                ok = true;
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}

struct PreviewBitmap {
    std::vector<BYTE> pixels;
    std::unique_ptr<Gdiplus::Bitmap> bitmap;
};

std::unique_ptr<PreviewBitmap> loadPreviewBitmapWic(const std::wstring& path, UINT maxSide = 480) {
    if (path.empty()) return nullptr;
    IWICImagingFactory* factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(&factory))) || !factory) {
        return nullptr;
    }
    std::unique_ptr<PreviewBitmap> out;
    IWICBitmapDecoder* decoder = nullptr;
    if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
        IWICBitmapFrameDecode* frame = nullptr;
        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
            UINT srcW = 0, srcH = 0;
            if (SUCCEEDED(frame->GetSize(&srcW, &srcH)) && srcW > 0 && srcH > 0) {
                UINT dstW = srcW;
                UINT dstH = srcH;
                const UINT longest = std::max(srcW, srcH);
                if (longest > maxSide) {
                    const double scale = static_cast<double>(maxSide) / static_cast<double>(longest);
                    dstW = std::max<UINT>(1, static_cast<UINT>(std::lround(static_cast<double>(srcW) * scale)));
                    dstH = std::max<UINT>(1, static_cast<UINT>(std::lround(static_cast<double>(srcH) * scale)));
                }
                IWICBitmapSource* source = frame;
                IWICBitmapScaler* scaler = nullptr;
                if ((dstW != srcW || dstH != srcH) &&
                    SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler) {
                    if (SUCCEEDED(scaler->Initialize(frame, dstW, dstH, WICBitmapInterpolationModeFant))) {
                        source = scaler;
                    } else {
                        scaler->Release();
                        scaler = nullptr;
                    }
                }
                IWICFormatConverter* conv = nullptr;
                if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                                   WICBitmapPaletteTypeCustom))) {
                        auto pb = std::make_unique<PreviewBitmap>();
                        const UINT stride = dstW * 4u;
                        pb->pixels.resize(static_cast<size_t>(stride) * static_cast<size_t>(dstH));
                        if (SUCCEEDED(conv->CopyPixels(nullptr, stride,
                                                       static_cast<UINT>(pb->pixels.size()), pb->pixels.data()))) {
                            auto bmp = std::make_unique<Gdiplus::Bitmap>(
                                static_cast<INT>(dstW), static_cast<INT>(dstH),
                                static_cast<INT>(stride), PixelFormat32bppPARGB, pb->pixels.data());
                            if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
                                pb->bitmap = std::move(bmp);
                                out = std::move(pb);
                            }
                        }
                    }
                    conv->Release();
                }
                if (scaler) scaler->Release();
            }
            frame->Release();
        }
        decoder->Release();
    }
    factory->Release();
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// TextEditState
// ---------------------------------------------------------------------------
void TextEditState::selRange(int& a, int& b) const {
    const int n = static_cast<int>(text.size());
    const int c = std::clamp(caret, 0, n);
    const int s = (sel < 0) ? c : std::clamp(sel, 0, n);
    a = std::min(c, s);
    b = std::max(c, s);
}

void TextEditState::selectAll() {
    sel = 0;
    caret = static_cast<int>(text.size());
}

void TextEditState::deleteSelection() {
    if (!hasSel()) return;
    int a = 0, b = 0;
    selRange(a, b);
    text.erase(static_cast<size_t>(a), static_cast<size_t>(b - a));
    caret = a;
    clearSel();
}

void TextEditState::insertText(std::wstring_view s) {
    std::wstring add;
    add.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= 32 && c != 127) add.push_back(c);
    }
    if (add.empty()) return;
    deleteSelection();
    caret = std::clamp(caret, 0, static_cast<int>(text.size()));
    text.insert(static_cast<size_t>(caret), add);
    caret += static_cast<int>(add.size());
    clearSel();
}

bool TextEditState::copyToClipboard(HWND hwnd) const {
    if (!hasSel()) return false;
    int a = 0, b = 0;
    selRange(a, b);
    const std::wstring sub = text.substr(static_cast<size_t>(a), static_cast<size_t>(b - a));
    if (sub.empty() || !OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    const SIZE_T bytes = (sub.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* dst = GlobalLock(mem)) {
            std::memcpy(dst, sub.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
    return true;
}

bool TextEditState::cutToClipboard(HWND hwnd) {
    if (!hasSel()) return false;
    if (!copyToClipboard(hwnd)) return false;
    deleteSelection();
    return true;
}

bool TextEditState::pasteFromClipboard(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return false;
    bool changed = false;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const auto* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) {
            const std::wstring prev = text;
            insertText(p);
            changed = (text != prev);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return changed;
}

bool TextEditState::handleKeyDown(WPARAM vk, bool shift, bool ctrl, HWND hwnd) {
    if (ctrl) {
        if (vk == 'A') { selectAll(); return true; }
        if (vk == 'C') { copyToClipboard(hwnd); return false; }
        if (vk == 'X') { return cutToClipboard(hwnd); }
        if (vk == 'V') { return pasteFromClipboard(hwnd); }
        return false;
    }

    const int n = static_cast<int>(text.size());
    auto move = [&](int to) {
        if (shift) {
            if (!hasSel()) sel = caret;
            caret = to;
        } else {
            caret = to;
            clearSel();
        }
    };

    switch (vk) {
    case VK_LEFT:  move(prevUtf16Pos(text, caret)); return true;
    case VK_RIGHT: move(nextUtf16Pos(text, caret)); return true;
    case VK_HOME:  move(0); return true;
    case VK_END:   move(n); return true;
    case VK_BACK:
        if (hasSel()) {
            deleteSelection();
            return true;
        }
        if (caret > 0) {
            const int p = prevUtf16Pos(text, caret);
            text.erase(static_cast<size_t>(p), static_cast<size_t>(caret - p));
            caret = p;
            clearSel();
            return true;
        }
        return false;
    case VK_DELETE:
        if (hasSel()) {
            deleteSelection();
            return true;
        }
        if (caret < n) {
            const int nxt = nextUtf16Pos(text, caret);
            text.erase(static_cast<size_t>(caret), static_cast<size_t>(nxt - caret));
            clearSel();
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool TextEditState::handleChar(wchar_t ch) {
    if (ch < 32 || ch == 127) return false;
    std::wstring s(1, ch);
    insertText(s);
    return true;
}

std::wstring TextEditState::displayText(int* caretOut) const {
    std::wstring s = text;
    int c = std::clamp(caret, 0, static_cast<int>(text.size()));
    if (!preedit.empty()) {
        s.insert(static_cast<size_t>(c), preedit);
        c += static_cast<int>(preedit.size());
    }
    if (caretOut) *caretOut = c;
    return s;
}

void TextEditState::setCaretFromX(HDC dc, HFONT font, int relX, bool extendSel) {
    int caretDisp = 0;
    const std::wstring disp = displayText(&caretDisp);
    const int preLen = static_cast<int>(preedit.size());
    const int preStart = std::clamp(caret, 0, static_cast<int>(text.size()));
    const int targetX = relX + scrollX;

    int bestI = 0;
    int bestDist = 100000000;
    for (int i = 0; i <= static_cast<int>(disp.size()); ++i) {
        const int w = px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(i)), font);
        const int d = std::abs(w - targetX);
        if (d < bestDist) {
            bestDist = d;
            bestI = i;
        }
    }

    int pos = 0;
    if (bestI <= preStart) pos = bestI;
    else if (bestI >= preStart + preLen) pos = bestI - preLen;
    else pos = preStart;

    if (extendSel) {
        if (!hasSel()) sel = caret;
        caret = pos;
    } else {
        caret = pos;
        clearSel();
    }
}

bool TextEditState::handleImeComposition(HWND hwnd, LPARAM lParam) {
    HIMC himc = ImmGetContext(hwnd);
    if (!himc) return false;
    bool changed = false;

    if (lParam & GCS_RESULTSTR) {
        const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
        if (bytes > 0) {
            std::wstring result(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
            ImmGetCompositionStringW(himc, GCS_RESULTSTR, result.data(), bytes);
            // Trim trailing nulls if IME reports extra null byte
            while (!result.empty() && result.back() == L'\0') result.pop_back();
            insertText(result);
            changed = true;
        }
        preedit.clear();
    }
    if (lParam & GCS_COMPSTR) {
        const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
        if (bytes > 0) {
            preedit.assign(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
            ImmGetCompositionStringW(himc, GCS_COMPSTR, preedit.data(), bytes);
            while (!preedit.empty() && preedit.back() == L'\0') preedit.pop_back();
        } else {
            preedit.clear();
        }
        changed = true;
    }

    ImmReleaseContext(hwnd, himc);
    return changed;
}

void TextEditState::updateImePosition(HWND hwnd, const RECT& fieldRect, HDC dc, HFONT font, int dpi) const {
    if (!hwnd) return;
    HIMC himc = ImmGetContext(hwnd);
    if (!himc) return;

    const int padX = px::dpiScale(12, dpi);
    int caretDisp = 0;
    const std::wstring disp = displayText(&caretDisp);
    int caretPx = 0;
    if (dc && caretDisp > 0) {
        caretPx = px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(caretDisp)), font);
    }
    const int textLeft = fieldRect.left + padX - scrollX;
    const int cx = std::clamp(textLeft + caretPx,
        static_cast<int>(fieldRect.left + padX),
        static_cast<int>(fieldRect.right - padX));
    const int cy = fieldRect.bottom + px::dpiScale(4, dpi);

    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = POINT{cx, cy};
    ImmSetCompositionWindow(himc, &cf);

    CANDIDATEFORM cdf{};
    cdf.dwIndex = 0;
    cdf.dwStyle = CFS_CANDIDATEPOS;
    cdf.ptCurrentPos = POINT{cx, cy};
    ImmSetCandidateWindow(himc, &cdf);

    ImmReleaseContext(hwnd, himc);
}

void drawTextEditField(HDC dc, const RECT& rect, TextEditState& edit, std::wstring_view placeholder,
    bool focused, bool hasError, const MaterialPalette& p, HFONT font, int dpi, float radius,
    int padX, int rightReservePx, float focusT) {
    const int effPadX = (padX >= 0) ? padX : px::dpiScale(12, dpi);
    const float ft = (focusT >= 0.0f) ? std::clamp(focusT, 0.0f, 1.0f) : (focused ? 1.0f : 0.0f);
    const COLORREF fill = p.dark
        ? blendColor(p.surfaceContainerLow, p.surfaceContainer, 0.55f + 0.30f * ft)
        : blendColor(p.surfaceContainerLowest, p.surfaceContainerLow, 0.70f - 0.35f * ft);
    const COLORREF stroke = hasError
        ? p.danger
        : blendColor(p.outlineVariant, p.primary, ft);
    const float strokeW = hasError
        ? px::dpiScaleF(1.75f, dpi)
        : (1.0f + (px::dpiScaleF(1.75f, dpi) - 1.0f) * ft);
    px::fillStrokeRoundRect(dc, rect, radius, fill, stroke, strokeW);

    const RECT inner{
        rect.left + effPadX,
        rect.top + px::dpiScale(2, dpi),
        std::max(static_cast<int>(rect.left + effPadX + 4), static_cast<int>(rect.right - effPadX - rightReservePx)),
        rect.bottom - px::dpiScale(2, dpi)
    };
    const int availW = std::max(1, static_cast<int>(inner.right - inner.left));

    int caretDisp = 0;
    const std::wstring disp = edit.displayText(&caretDisp);
    if (disp.empty()) {
        edit.scrollX = 0;
        if (!placeholder.empty()) {
            px::drawText(dc, inner, placeholder, blendColor(fill, p.onSurfaceVariant, 0.78f), font,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        if (focused && edit.caretOn) {
            const int ch = std::max(px::dpiScale(16, dpi), px::measureTextHeight(dc, L"Ag", font));
            const int cy = (inner.top + inner.bottom) / 2;
            const RECT caretRc{inner.left, cy - ch / 2, inner.left + std::max(1, px::dpiScale(2, dpi)), cy + ch / 2};
            px::fillSolid(dc, caretRc, p.primary);
        }
        return;
    }

    const int totalW = px::measureTextWidth(dc, disp, font);
    const int caretX = px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(caretDisp)), font);
    const int caretPad = px::dpiScale(6, dpi);
    if (totalW <= availW) {
        edit.scrollX = 0;
    } else {
        if (caretX - edit.scrollX > availW - caretPad) {
            edit.scrollX = caretX - (availW - caretPad);
        } else if (caretX - edit.scrollX < 0) {
            edit.scrollX = std::max(0, caretX - caretPad);
        }
        edit.scrollX = std::clamp(edit.scrollX, 0, std::max(0, totalW - availW + caretPad));
    }

    px::ScopedClip clip(dc, inner);
    const int baseX = inner.left - edit.scrollX;

    // Selection highlight
    if (edit.hasSel() && edit.preedit.empty()) {
        int a = 0, b = 0;
        edit.selRange(a, b);
        const int x0 = baseX + px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(a)), font);
        const int x1 = baseX + px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(b)), font);
        const int ch = std::max(px::dpiScale(18, dpi), px::measureTextHeight(dc, L"Ag", font) + px::dpiScale(2, dpi));
        const int cy = (inner.top + inner.bottom) / 2;
        if (x1 > x0) {
            px::fillRoundRect(dc, RECT{x0, cy - ch / 2, x1, cy + ch / 2},
                px::dpiScaleF(4.0f, dpi), p.primaryContainer);
        }
    }

    const RECT drawRc{baseX, inner.top, baseX + totalW + px::dpiScale(20, dpi), inner.bottom};
    px::drawText(dc, drawRc, disp, p.onSurface, font, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    // Preedit underline
    if (!edit.preedit.empty()) {
        const int preStart = std::clamp(edit.caret, 0, static_cast<int>(edit.text.size()));
        const int preEnd = preStart + static_cast<int>(edit.preedit.size());
        const int px0 = baseX + px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(preStart)), font);
        const int px1 = baseX + px::measureTextWidth(dc, std::wstring_view(disp.data(), static_cast<size_t>(preEnd)), font);
        const int lineH = px::measureTextHeight(dc, L"Ag", font);
        const int uy = std::min<int>(static_cast<int>(inner.bottom) - 2,
            static_cast<int>((inner.top + inner.bottom) / 2) + lineH / 2 + px::dpiScale(1, dpi));
        if (px1 > px0) {
            px::fillSolid(dc, RECT{px0, uy, px1, uy + std::max(1, px::dpiScale(2, dpi))}, p.primary);
        }
    }

    // Caret
    if (focused && edit.caretOn) {
        const int ch = std::max(px::dpiScale(16, dpi), px::measureTextHeight(dc, L"Ag", font));
        const int cy = (inner.top + inner.bottom) / 2;
        const int cx = baseX + caretX;
        const RECT caretRc{cx, cy - ch / 2, cx + std::max(1, px::dpiScale(2, dpi)), cy + ch / 2};
        px::fillSolid(dc, caretRc, p.primary);
    }
}

// ---------------------------------------------------------------------------
// Layered Modal Overlay Host (18 dp continuous squircle + 10 dp inner)
// ---------------------------------------------------------------------------
namespace {

enum class ModalKind {
    AddTheme,
    RenameTheme,
    DeleteTheme,
};

struct ModalButton {
    UINT id = 0;
    RECT rect{};
    std::wstring label;
    px::ButtonVariant variant = px::ButtonVariant::Text;
    bool enabled = true;
};

struct ModalState {
    ModalKind kind = ModalKind::DeleteTheme;
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    const MaterialPalette* palette = nullptr;
    bool eng = false;
    int dpi = 96;
    bool ownerZoomed = false;

    int clientW = 0;
    int clientH = 0;
    POINT screenPos{};
    px::CachedBuffer buffer;

    HFONT titleFont = nullptr;
    HFONT bodyFont = nullptr;
    HFONT smallFont = nullptr;
    HFONT boldFont = nullptr;
    HFONT captionFont = nullptr;

    RECT cardRect{};
    RECT fieldRect{};
    RECT daySlotRect{};
    RECT nightSlotRect{};
    RECT pickFolderBtnRect{};
    std::vector<ModalButton> buttons;

    TextEditState edit;
    bool hasEditor = false;
    bool mouseSelecting = false;
    HIMC himc = nullptr;

    std::wstring title;
    std::wstring body;
    std::wstring hint;
    bool hintIsError = false;

    // Add theme state
    std::wstring dayPath;
    std::wstring nightPath;
    std::unique_ptr<PreviewBitmap> dayPreview;
    std::unique_ptr<PreviewBitmap> nightPreview;

    // Rename theme state
    std::wstring originalName;
    std::wstring themeFolder;

    UINT hoveredId = 0;
    UINT pressedId = 0;
    bool confirmed = false;
    bool finished = false;

    std::wstring_view tr(std::wstring_view zh, std::wstring_view enStr) const {
        return eng ? enStr : zh;
    }

    void createFonts() {
        const wchar_t* face = px::uiEnFontFamily();
        titleFont = px::createUiFont(px::dpiScale(18, dpi), FW_SEMIBOLD, face);
        bodyFont = px::createUiFont(px::dpiScale(14, dpi), FW_NORMAL, face);
        smallFont = px::createUiFont(px::dpiScale(13, dpi), FW_NORMAL, face);
        boldFont = px::createUiFont(px::dpiScale(13, dpi), FW_SEMIBOLD, face);
        captionFont = px::createUiFont(px::dpiScale(12, dpi), FW_MEDIUM, face);
    }

    void destroyFonts() {
        auto kill = [](HFONT& f) { if (f) { DeleteObject(f); f = nullptr; } };
        kill(titleFont);
        kill(bodyFont);
        kill(smallFont);
        kill(boldFont);
        kill(captionFont);
    }

    void validateLive() {
        hint.clear();
        hintIsError = false;
        const std::wstring trimmed = trimStr(edit.text);

        if (kind == ModalKind::AddTheme) {
            if (!dayPath.empty() && !nightPath.empty() && _wcsicmp(dayPath.c_str(), nightPath.c_str()) == 0) {
                hint = tr(L"\u8BF7\u4E3A\u6D45\u8272\u548C\u6DF1\u8272\u6A21\u5F0F\u9009\u62E9\u4E0D\u540C\u7684\u56FE\u7247\u3002",
                          L"Choose different images for light and dark modes.");
                hintIsError = true;
            } else if (!trimmed.empty()) {
                std::wstring err;
                if (!ThemeNameValid(trimmed, err)) {
                    hint = err;
                    hintIsError = true;
                }
            }
            const bool canOk = !dayPath.empty() && !nightPath.empty() &&
                               _wcsicmp(dayPath.c_str(), nightPath.c_str()) != 0 &&
                               !trimmed.empty() && !hintIsError;
            for (auto& b : buttons) {
                if (b.id == 1) b.enabled = canOk;
            }
        } else if (kind == ModalKind::RenameTheme) {
            std::wstring err;
            if (trimmed.empty()) {
                hint = tr(L"\u8BF7\u8F93\u5165\u4E3B\u9898\u540D\u79F0\u3002", L"Enter a theme name.");
                hintIsError = true;
            } else if (!ThemeNameValid(trimmed, err)) {
                hint = err;
                hintIsError = true;
            } else if (trimmed != originalName && !ThemeNameAvailable(trimmed, themeFolder, err)) {
                hint = err;
                hintIsError = true;
            }
            for (auto& b : buttons) {
                if (b.id == 1) b.enabled = !hintIsError;
            }
        }
    }

    void layout() {
        buttons.clear();
        fieldRect = RECT{0, 0, 0, 0};
        daySlotRect = RECT{0, 0, 0, 0};
        nightSlotRect = RECT{0, 0, 0, 0};
        pickFolderBtnRect = RECT{0, 0, 0, 0};

        const int pad = px::dpiScale(22, dpi);
        const int btnH = px::dpiScale(36, dpi);
        const int btnGap = px::dpiScale(10, dpi);
        const int badgeD = px::dpiScale(38, dpi);

        int cardW = px::dpiScale(430, dpi);
        int cardH = px::dpiScale(220, dpi);
        if (kind == ModalKind::AddTheme) {
            cardW = px::dpiScale(540, dpi);
            cardH = px::dpiScale(402, dpi);
        } else if (kind == ModalKind::RenameTheme) {
            cardW = px::dpiScale(440, dpi);
            cardH = px::dpiScale(234, dpi);
        } else {
            cardW = px::dpiScale(430, dpi);
            cardH = px::dpiScale(216, dpi);
        }
        cardW = std::min(cardW, std::max(px::dpiScale(300, dpi), clientW - px::dpiScale(32, dpi)));
        cardH = std::min(cardH, std::max(px::dpiScale(180, dpi), clientH - px::dpiScale(32, dpi)));

        const int cx = (clientW - cardW) / 2;
        const int cy = (clientH - cardH) / 2;
        cardRect = RECT{cx, cy, cx + cardW, cy + cardH};

        const int innerL = cardRect.left + pad;
        const int innerR = cardRect.right - pad;
        const int innerW = std::max(100, innerR - innerL);

        if (kind == ModalKind::AddTheme) {
            const int hdrTop = cardRect.top + pad;
            const std::wstring_view folderLbl = tr(L"\u4ECE\u6587\u4EF6\u5939\u5BFC\u5165", L"From Folder");
            HDC tdc = GetDC(nullptr);
            const int folderTw = tdc ? px::measureTextWidth(tdc, folderLbl, smallFont) : px::dpiScale(76, dpi);
            if (tdc) ReleaseDC(nullptr, tdc);
            const int folderBtnW = std::max(px::dpiScale(102, dpi), folderTw + px::dpiScale(34, dpi));
            const int folderBtnH = px::dpiScale(30, dpi);
            pickFolderBtnRect = RECT{
                innerR - folderBtnW,
                hdrTop + (badgeD - folderBtnH) / 2,
                innerR,
                hdrTop + (badgeD - folderBtnH) / 2 + folderBtnH
            };

            const int slotsTop = hdrTop + badgeD + px::dpiScale(16, dpi);
            const int slotGap = px::dpiScale(14, dpi);
            const int slotW = (innerW - slotGap) / 2;
            const int slotH = std::clamp(MulDiv(slotW, 10, 16), px::dpiScale(106, dpi), px::dpiScale(156, dpi));
            daySlotRect = RECT{innerL, slotsTop, innerL + slotW, slotsTop + slotH};
            nightSlotRect = RECT{innerL + slotW + slotGap, slotsTop, innerR, slotsTop + slotH};

            const int labelTop = slotsTop + slotH + px::dpiScale(14, dpi);
            const int fieldTop = labelTop + px::dpiScale(22, dpi);
            const int fieldH = px::dpiScale(38, dpi);
            fieldRect = RECT{innerL, fieldTop, innerR, fieldTop + fieldH};
        } else if (kind == ModalKind::RenameTheme) {
            const int hdrTop = cardRect.top + pad;
            const int labelTop = hdrTop + badgeD + px::dpiScale(16, dpi);
            const int fieldTop = labelTop + px::dpiScale(22, dpi);
            const int fieldH = px::dpiScale(38, dpi);
            fieldRect = RECT{innerL, fieldTop, innerR, fieldTop + fieldH};
        }

        // Footer buttons
        HDC dc = GetDC(nullptr);
        auto measureBtn = [&](std::wstring_view lbl) -> int {
            const int tw = dc ? px::measureTextWidth(dc, lbl, boldFont) : px::dpiScale(52, dpi);
            return std::max(px::dpiScale(82, dpi), tw + px::dpiScale(36, dpi));
        };
        const int by1 = cardRect.bottom - pad;
        const int by0 = by1 - btnH;
        int rx = innerR;

        const std::wstring okLbl = (kind == ModalKind::DeleteTheme)
            ? std::wstring(tr(L"\u79FB\u81F3\u56DE\u6536\u7AD9", L"Move to Bin"))
            : ((kind == ModalKind::AddTheme)
                ? std::wstring(tr(L"\u6DFB\u52A0\u4E3B\u9898", L"Add Theme"))
                : std::wstring(tr(L"\u4FDD\u5B58", L"Save")));
        const int okW = measureBtn(okLbl);
        buttons.push_back({1, RECT{rx - okW, by0, rx, by1}, okLbl,
            (kind == ModalKind::DeleteTheme) ? px::ButtonVariant::Danger : px::ButtonVariant::Filled, true});
        rx -= okW + btnGap;

        const std::wstring cancelLbl(tr(L"\u53D6\u6D88", L"Cancel"));
        const int cancelW = measureBtn(cancelLbl);
        buttons.push_back({2, RECT{rx - cancelW, by0, rx, by1}, cancelLbl, px::ButtonVariant::Text, true});

        if (dc) ReleaseDC(nullptr, dc);
        validateLive();
    }

    UINT hitTest(int x, int y) const {
        const POINT pt{x, y};
        for (const auto& b : buttons) {
            if (b.enabled && PtInRect(&b.rect, pt)) return b.id;
        }
        if (kind == ModalKind::AddTheme) {
            if (PtInRect(&pickFolderBtnRect, pt)) return 10;
            if (PtInRect(&daySlotRect, pt)) return 11;
            if (PtInRect(&nightSlotRect, pt)) return 12;
        }
        if (hasEditor && PtInRect(&fieldRect, pt)) return 20;
        return 0;
    }

    void importFromFolder(const std::wstring& folder) {
        if (folder.empty()) return;
        const std::wstring base = fileBaseName(folder);
        std::wstring probeName = base.empty() ? L"Custom Theme" : base;
        std::wstring dayImg, nightImg;
        if (!DiscoverThemeImages(folder, probeName, dayImg, nightImg)) {
            hint = tr(L"\u6240\u9009\u6587\u4EF6\u5939\u9700\u8981\u81F3\u5C11\u4E24\u5F20\u56FE\u7247\u6216\u6709\u6548\u7684 theme.json\u3002",
                      L"Folder needs at least two images or a valid theme.json.");
            hintIsError = true;
            return;
        }
        dayPath = dayImg;
        nightPath = nightImg;
        dayPreview = loadPreviewBitmapWic(dayPath);
        nightPreview = loadPreviewBitmapWic(nightPath);
        if (trimStr(edit.text).empty() || edit.text == L"Custom Theme") {
            edit.text = probeName;
            edit.caret = static_cast<int>(edit.text.size());
            edit.clearSel();
        }
        validateLive();
    }

    void pickImage(bool isDay) {
        std::wstring path;
        const std::wstring_view dlgTitle = isDay
            ? tr(L"\u9009\u62E9\u6D45\u8272\uFF08\u65E5\u95F4\uFF09\u58C1\u7EB8", L"Choose Light (Day) Wallpaper")
            : tr(L"\u9009\u62E9\u6DF1\u8272\uFF08\u591C\u95F4\uFF09\u58C1\u7EB8", L"Choose Dark (Night) Wallpaper");
        if (!pickImageFileDialog(hwnd, dlgTitle,
                tr(L"\u56FE\u7247\u6587\u4EF6", L"Image Files"),
                tr(L"\u6240\u6709\u6587\u4EF6", L"All Files"), path)) {
            return;
        }
        auto bmp = loadPreviewBitmapWic(path);
        if (!bmp) {
            hint = tr(L"\u65E0\u6CD5\u89E3\u7801\u8BE5\u56FE\u7247\uFF0C\u8BF7\u9009\u62E9 JPG\u3001PNG \u6216 BMP \u6587\u4EF6\u3002",
                      L"Cannot open this image. Choose JPG, PNG, or BMP.");
            hintIsError = true;
            return;
        }
        if (isDay) {
            dayPath = path;
            dayPreview = std::move(bmp);
        } else {
            nightPath = path;
            nightPreview = std::move(bmp);
        }
        if (trimStr(edit.text).empty()) {
            edit.text = fileBaseName(path);
            edit.caret = static_cast<int>(edit.text.size());
            edit.clearSel();
        }
        validateLive();
    }

    void tryConfirm() {
        validateLive();
        if (kind == ModalKind::AddTheme) {
            const std::wstring nm = trimStr(edit.text);
            if (dayPath.empty() || nightPath.empty()) {
                hint = tr(L"\u8BF7\u9009\u62E9\u4E00\u5F20\u6D45\u8272\u56FE\u7247\u548C\u4E00\u5F20\u6DF1\u8272\u56FE\u7247\u3002",
                          L"Choose both a light and a dark image.");
                hintIsError = true;
                return;
            }
            if (_wcsicmp(dayPath.c_str(), nightPath.c_str()) == 0) {
                hint = tr(L"\u8BF7\u4E3A\u6D45\u8272\u548C\u6DF1\u8272\u6A21\u5F0F\u9009\u62E9\u4E0D\u540C\u7684\u56FE\u7247\u3002",
                          L"Choose different images for light and dark modes.");
                hintIsError = true;
                return;
            }
            if (nm.empty()) {
                hint = tr(L"\u8BF7\u8F93\u5165\u4E3B\u9898\u540D\u79F0\u3002", L"Enter a theme name.");
                hintIsError = true;
                return;
            }
            std::wstring err;
            if (!ThemeNameValid(nm, err)) {
                hint = err;
                hintIsError = true;
                return;
            }
            confirmed = true;
            finished = true;
            DestroyWindow(hwnd);
        } else if (kind == ModalKind::RenameTheme) {
            const std::wstring nm = trimStr(edit.text);
            if (hintIsError || nm.empty()) return;
            confirmed = true;
            finished = true;
            DestroyWindow(hwnd);
        } else {
            confirmed = true;
            finished = true;
            DestroyWindow(hwnd);
        }
    }

    void render() {
        if (!hwnd || clientW <= 0 || clientH <= 0) return;
        HDC screenDc = GetDC(nullptr);
        if (!screenDc) return;

        const RECT fullRc{0, 0, clientW, clientH};
        HDC dc = buffer.begin(screenDc, clientW, clientH, fullRc, true);
        if (!dc) {
            ReleaseDC(nullptr, screenDc);
            return;
        }
        px::clearTransparent(dc, fullRc);

        const auto& p = *palette;
        // Soft dim scrim matching the owner's Win11 rounded corners when not maximized
        const BYTE scrimAlpha = p.dark ? 142 : 102;
        const float scrimR = ownerZoomed ? 0.0f : px::dpiScaleF(apple::kWin11DwmRadiusDp, dpi);
        if (scrimR > 0.5f) {
            px::fillRoundRectAlpha(dc, fullRc, scrimR, RGB(0, 0, 0), scrimAlpha);
        } else {
            px::fillSolidAlpha(dc, fullRc, RGB(0, 0, 0), scrimAlpha);
        }

        // Floating 18dp continuous squircle dialog card
        const float cardR = px::dpiScaleF(apple::kDropdownCardRadiusDp, dpi);
        const float innerR = apple::concentricRadius(cardR,
            px::dpiScaleF(static_cast<float>(apple::kDropdownCardPadDp), dpi),
            px::dpiScaleF(apple::kMinNestedRadiusDp, dpi));
        const COLORREF cardFill = p.dark ? p.surfaceContainerHigh : p.cardBg;
        const COLORREF cardStroke = p.dark
            ? blendColor(p.outlineVariant, p.onSurface, 0.14f)
            : p.outlineVariant;
        px::drawFloatingSurface(dc, cardRect, cardR, cardFill, cardStroke, p.dark, dpi);

        const int pad = px::dpiScale(22, dpi);
        const int innerL = cardRect.left + pad;
        const int innerRBound = cardRect.right - pad;
        const int hdrTop = cardRect.top + pad;
        const int badgeD = px::dpiScale(38, dpi);

        // Header badge + title
        const bool isDanger = (kind == ModalKind::DeleteTheme);
        const COLORREF badgeBg = isDanger ? p.errorContainer : p.primaryContainer;
        const COLORREF badgeFg = isDanger ? p.onErrorContainer : p.onPrimaryContainer;
        const px::Icon hdrIcon = (kind == ModalKind::AddTheme)
            ? px::Icon::Plus
            : ((kind == ModalKind::RenameTheme) ? px::Icon::Edit : px::Icon::TrashOutline);
        const RECT badgeRc{innerL, hdrTop, innerL + badgeD, hdrTop + badgeD};
        px::fillRoundRect(dc, badgeRc, innerR, badgeBg);
        const int hdrIconSz = px::dpiScale(isDanger ? 20 : 19, dpi);
        const float hdrIconStroke = isDanger ? 1.6f : 1.9f;
        px::drawIcon(dc, centeredSquareRect(badgeRc, hdrIconSz), hdrIcon, badgeFg, hdrIconStroke);

        const int titleRight = (kind == ModalKind::AddTheme)
            ? (pickFolderBtnRect.left - px::dpiScale(10, dpi))
            : innerRBound;
        const RECT titleRc{badgeRc.right + px::dpiScale(12, dpi), hdrTop,
            std::max<int>(static_cast<int>(badgeRc.right) + px::dpiScale(16, dpi), titleRight), hdrTop + badgeD};
        px::drawText(dc, titleRc, title, p.onSurface, titleFont,
            DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        if (kind == ModalKind::AddTheme) {
            px::drawPillButton(dc, pickFolderBtnRect,
                tr(L"\u4ECE\u6587\u4EF6\u5939\u5BFC\u5165", L"From Folder"),
                px::Icon::FolderOpen, px::ButtonVariant::Tonal,
                hoveredId == 10, pressedId == 10, false, p, captionFont, dpi, innerR);

            auto drawSlot = [&](const RECT& r, UINT cmdId, PreviewBitmap* preview, bool isDay) {
                const bool hov = (hoveredId == cmdId);
                const bool pre = (pressedId == cmdId);
                const bool hasImg = (preview && preview->bitmap);
                COLORREF bg = p.dark ? p.surfaceContainer : p.surfaceContainerLow;
                if (pre) bg = blendColor(bg, p.onSurface, 0.08f);
                else if (hov) bg = blendColor(bg, p.onSurface, 0.04f);
                const COLORREF border = hov ? p.primary : p.outlineVariant;
                px::fillStrokeRoundRect(dc, r, innerR, bg, border, hov ? 1.5f : 1.0f);

                if (hasImg) {
                    const RECT imgRc{r.left + 2, r.top + 2, r.right - 2, r.bottom - 2};
                    px::drawBitmapCover(dc, preview->bitmap.get(), imgRc,
                        std::max(px::dpiScaleF(4.0f, dpi), innerR - 2.0f), false, 255);
                } else {
                    const RECT promptRc{r.left + px::dpiScale(8, dpi), r.top + px::dpiScale(8, dpi),
                        r.right - px::dpiScale(8, dpi), r.bottom - px::dpiScale(8, dpi)};
                    px::drawText(dc, promptRc,
                        isDay ? tr(L"\u9009\u62E9\u6D45\u8272\u58C1\u7EB8", L"Choose Light Image")
                              : tr(L"\u9009\u62E9\u6DF1\u8272\u58C1\u7EB8", L"Choose Dark Image"),
                        p.onSurfaceVariant, captionFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                }

                // Corner stage chip (text only)
                const int chipPad = px::dpiScale(8, dpi);
                const int chipH = px::dpiScale(22, dpi);
                const std::wstring_view tag = isDay ? tr(L"\u6D45\u8272", L"Day") : tr(L"\u6DF1\u8272", L"Night");
                const int tagW = px::measureTextWidth(dc, tag, captionFont) + px::dpiScale(16, dpi);
                const RECT chipRc{r.left + chipPad, r.top + chipPad,
                    std::min(static_cast<int>(r.right - chipPad), static_cast<int>(r.left + chipPad + tagW)),
                    r.top + chipPad + chipH};
                const COLORREF chipBg = isDay ? p.dayBadgeBg : p.nightBadgeBg;
                const COLORREF chipFg = isDay ? p.dayBadgeFg : p.nightBadgeFg;
                px::fillRoundRectAlpha(dc, chipRc, px::dpiScaleF(apple::kChipRadiusDp, dpi), chipBg, 232);
                px::drawText(dc, chipRc, tag, chipFg, captionFont, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            };

            drawSlot(daySlotRect, 11, dayPreview.get(), true);
            drawSlot(nightSlotRect, 12, nightPreview.get(), false);
        }

        if (hasEditor) {
            const RECT lblRc{innerL, fieldRect.top - px::dpiScale(22, dpi), innerRBound, fieldRect.top - px::dpiScale(2, dpi)};
            px::drawText(dc, lblRc, tr(L"\u4E3B\u9898\u540D\u79F0", L"Theme Name"),
                p.onSurfaceVariant, captionFont, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            drawTextEditField(dc, fieldRect, edit,
                tr(L"\u8F93\u5165\u4E3B\u9898\u540D\u79F0...", L"Enter theme name..."),
                true, hintIsError, p, bodyFont, dpi, innerR);

            if (!hint.empty()) {
                const RECT hintRc{innerL, fieldRect.bottom + px::dpiScale(6, dpi),
                    innerRBound, cardRect.bottom - pad - px::dpiScale(42, dpi)};
                px::drawText(dc, hintRc, hint, hintIsError ? p.danger : p.onSurfaceVariant,
                    captionFont, DT_LEFT | DT_WORDBREAK);
            }
        } else {
            const RECT bodyRc{innerL, hdrTop + badgeD + px::dpiScale(14, dpi),
                innerRBound, cardRect.bottom - pad - px::dpiScale(48, dpi)};
            px::drawText(dc, bodyRc, body, p.onSurfaceVariant, bodyFont, DT_LEFT | DT_WORDBREAK);
        }

        for (const auto& b : buttons) {
            px::drawPillButton(dc, b.rect, b.label, px::Icon::None, b.variant,
                b.enabled && (hoveredId == b.id),
                b.enabled && (pressedId == b.id),
                false, p, boldFont, dpi, innerR);
        }

        buffer.presentLayered(hwnd, screenPos, SIZE{clientW, clientH}, 255);
        ReleaseDC(nullptr, screenDc);
    }
};

LRESULT CALLBACK modalOverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        st = static_cast<ModalState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        if (st) st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const UINT hit = st->hitTest(pt.x, pt.y);
            if (hit == 20) SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
            else if (hit != 0) SetCursor(LoadCursorW(nullptr, IDC_HAND));
            else SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        if (st->mouseSelecting && st->hasEditor) {
            HDC dc = GetDC(hwnd);
            const int padX = px::dpiScale(12, st->dpi);
            st->edit.setCaretFromX(dc, st->bodyFont, x - (st->fieldRect.left + padX), true);
            if (dc) ReleaseDC(hwnd, dc);
            st->edit.caretOn = true;
            st->render();
            return 0;
        }
        const UINT hit = st->hitTest(x, y);
        if (hit != st->hoveredId) {
            st->hoveredId = hit;
            st->render();
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st->hoveredId != 0) {
            st->hoveredId = 0;
            st->render();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        const POINT pt{x, y};
        if (!PtInRect(&st->cardRect, pt)) {
            st->confirmed = false;
            st->finished = true;
            DestroyWindow(hwnd);
            return 0;
        }
        const UINT hit = st->hitTest(x, y);
        if (hit == 20 && st->hasEditor) {
            st->mouseSelecting = true;
            SetCapture(hwnd);
            HDC dc = GetDC(hwnd);
            const int padX = px::dpiScale(12, st->dpi);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            st->edit.setCaretFromX(dc, st->bodyFont, x - (st->fieldRect.left + padX), shift);
            st->edit.updateImePosition(hwnd, st->fieldRect, dc, st->bodyFont, st->dpi);
            if (dc) ReleaseDC(hwnd, dc);
            st->edit.caretOn = true;
            st->render();
            return 0;
        }
        if (hit != 0) {
            st->pressedId = hit;
            SetCapture(hwnd);
            st->render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (st->mouseSelecting) {
            st->mouseSelecting = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        }
        const UINT wasPressed = st->pressedId;
        st->pressedId = 0;
        if (GetCapture() == hwnd) ReleaseCapture();
        const UINT hit = st->hitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        st->hoveredId = hit;
        st->render();
        if (hit != 0 && hit == wasPressed) {
            if (hit == 1) {
                st->tryConfirm();
                st->render();
            } else if (hit == 2) {
                st->confirmed = false;
                st->finished = true;
                DestroyWindow(hwnd);
            } else if (hit == 10 && st->kind == ModalKind::AddTheme) {
                std::wstring folder;
                if (pickFolderFileDialog(hwnd,
                        st->tr(L"\u9009\u62E9\u5305\u542B\u65E5/\u591C\u58C1\u7EB8\u7684\u4E3B\u9898\u6587\u4EF6\u5939",
                               L"Select theme folder with day/night images"),
                        folder)) {
                    st->importFromFolder(folder);
                    st->render();
                }
            } else if ((hit == 11 || hit == 12) && st->kind == ModalKind::AddTheme) {
                st->pickImage(hit == 11);
                st->render();
            }
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == TIMER_DIALOG_CARET && st->hasEditor) {
            st->edit.caretOn = !st->edit.caretOn;
            st->render();
            return 0;
        }
        return 0;
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_IME_STARTCOMPOSITION:
        if (st->hasEditor) {
            HDC dc = GetDC(hwnd);
            st->edit.updateImePosition(hwnd, st->fieldRect, dc, st->bodyFont, st->dpi);
            if (dc) ReleaseDC(hwnd, dc);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_IME_COMPOSITION:
        if (st->hasEditor) {
            st->edit.handleImeComposition(hwnd, lParam);
            st->edit.caretOn = true;
            st->validateLive();
            HDC dc = GetDC(hwnd);
            st->edit.updateImePosition(hwnd, st->fieldRect, dc, st->bodyFont, st->dpi);
            if (dc) ReleaseDC(hwnd, dc);
            st->render();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_IME_ENDCOMPOSITION:
        if (st->hasEditor) {
            st->edit.preedit.clear();
            st->render();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_CHAR:
        if (st->hasEditor && (GetKeyState(VK_CONTROL) & 0x8000) == 0) {
            if (st->edit.handleChar(static_cast<wchar_t>(wParam))) {
                st->edit.caretOn = true;
                st->validateLive();
                st->render();
            }
            return 0;
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            st->confirmed = false;
            st->finished = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (!st->hasEditor || st->edit.preedit.empty()) {
                st->tryConfirm();
                if (!st->finished) st->render();
            }
            return 0;
        }
        if (st->hasEditor) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (st->edit.handleKeyDown(wParam, shift, ctrl, hwnd)) {
                st->edit.caretOn = true;
                st->validateLive();
                HDC dc = GetDC(hwnd);
                st->edit.updateImePosition(hwnd, st->fieldRect, dc, st->bodyFont, st->dpi);
                if (dc) ReleaseDC(hwnd, dc);
                st->render();
            }
            return 0;
        }
        return 0;
    case WM_CLOSE:
        st->confirmed = false;
        st->finished = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_DIALOG_CARET);
        if (st->hasEditor) {
            if (HIMC himc = ImmGetContext(hwnd)) {
                ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(hwnd, himc);
            }
            ImmAssociateContext(hwnd, nullptr);
        }
        st->finished = true;
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool runModalOverlay(HWND owner, HINSTANCE instance, ModalState& state) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = modalOverlayProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kModalOverlayClass;
        RegisterClassExW(&wc);
        registered = true;
    }

    RECT ownerClient{};
    if (owner && IsWindow(owner) && GetClientRect(owner, &ownerClient) &&
        ownerClient.right > 0 && ownerClient.bottom > 0) {
        POINT pt{0, 0};
        ClientToScreen(owner, &pt);
        state.screenPos = pt;
        state.clientW = static_cast<int>(ownerClient.right);
        state.clientH = static_cast<int>(ownerClient.bottom);
        state.ownerZoomed = (IsZoomed(owner) != FALSE);
    } else {
        RECT wa{0, 0, 1280, 800};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        state.screenPos = POINT{wa.left, wa.top};
        state.clientW = static_cast<int>(wa.right - wa.left);
        state.clientH = static_cast<int>(wa.bottom - wa.top);
        state.ownerZoomed = true;
    }

    state.dpi = px::windowDpi(owner);
    state.createFonts();
    state.layout();

    HWND dlg = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        kModalOverlayClass,
        state.title.c_str(),
        WS_POPUP,
        state.screenPos.x, state.screenPos.y, state.clientW, state.clientH,
        owner, nullptr, instance, &state);
    if (!dlg) {
        state.destroyFonts();
        return false;
    }

    if (state.hasEditor) {
        state.himc = ImmCreateContext();
        if (state.himc) {
            ImmAssociateContext(dlg, state.himc);
        }
        SetTimer(dlg, TIMER_DIALOG_CARET, 500, nullptr);
    } else {
        ImmAssociateContext(dlg, nullptr);
    }

    state.render();
    if (owner && IsWindow(owner)) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(dlg);

    if (state.hasEditor) {
        HDC dc = GetDC(dlg);
        state.edit.updateImePosition(dlg, state.fieldRect, dc, state.bodyFont, state.dpi);
        if (dc) ReleaseDC(dlg, dc);
    }

    MSG msg{};
    bool gotQuit = false;
    int quitCode = 0;
    while (!state.finished) {
        const BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            gotQuit = true;
            quitCode = static_cast<int>(msg.wParam);
            break;
        }
        if (gm < 0) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (IsWindow(dlg)) DestroyWindow(dlg);
    if (state.himc) {
        ImmDestroyContext(state.himc);
        state.himc = nullptr;
    }
    state.buffer.reset();
    state.destroyFonts();

    if (owner && IsWindow(owner)) {
        ImmAssociateContext(owner, nullptr);
        EnableWindow(owner, TRUE);
        if (!gotQuit) {
            SetForegroundWindow(owner);
            SetActiveWindow(owner);
        }
    }
    if (gotQuit) PostQuitMessage(quitCode);
    return state.confirmed;
}

} // namespace

bool showAddThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    const std::wstring& initialFolder, AddThemeDialogResult& outResult) {
    ModalState st{};
    st.kind = ModalKind::AddTheme;
    st.owner = owner;
    st.palette = &palette;
    st.eng = (lang == UiLanguage::English);
    st.hasEditor = true;
    st.title = st.tr(L"\u6DFB\u52A0\u52A8\u6001\u58C1\u7EB8\u4E3B\u9898", L"Add Wallpaper Theme");
    if (!initialFolder.empty()) {
        st.importFromFolder(initialFolder);
    }
    if (!runModalOverlay(owner, instance, st)) return false;

    outResult.name = trimStr(st.edit.text);
    outResult.dayImage = st.dayPath;
    outResult.nightImage = st.nightPath;
    return true;
}

bool showRenameThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    std::wstring_view currentName, const std::wstring& themeFolder, std::wstring& outNewName) {
    ModalState st{};
    st.kind = ModalKind::RenameTheme;
    st.owner = owner;
    st.palette = &palette;
    st.eng = (lang == UiLanguage::English);
    st.hasEditor = true;
    st.title = st.tr(L"\u91CD\u547D\u540D\u4E3B\u9898", L"Rename Theme");
    st.originalName.assign(currentName.data(), currentName.size());
    st.themeFolder = themeFolder;
    st.edit.text = st.originalName;
    st.edit.selectAll();
    if (!runModalOverlay(owner, instance, st)) return false;

    outNewName = trimStr(st.edit.text);
    return true;
}

bool showDeleteThemeDialog(HWND owner, HINSTANCE instance, const MaterialPalette& palette, UiLanguage lang,
    std::wstring_view themeName) {
    ModalState st{};
    st.kind = ModalKind::DeleteTheme;
    st.owner = owner;
    st.palette = &palette;
    st.eng = (lang == UiLanguage::English);
    st.hasEditor = false;
    st.title = st.tr(L"\u5220\u9664\u4E3B\u9898", L"Delete Theme");
    st.body = std::wstring(st.tr(L"\u5C06\u628A\u4E3B\u9898\u201C", L"Move theme \"")) +
        std::wstring(themeName) +
        std::wstring(st.tr(L"\u201D\u79FB\u81F3\u56DE\u6536\u7AD9\uFF0C\u60A8\u53EF\u968F\u65F6\u4ECE\u56DE\u6536\u7AD9\u6062\u590D\u6B64\u4E3B\u9898\u6587\u4EF6\u5939\u3002",
                           L"\" to the Recycle Bin. You can restore it from the Recycle Bin anytime."));
    return runModalOverlay(owner, instance, st);
}

} // namespace dw
