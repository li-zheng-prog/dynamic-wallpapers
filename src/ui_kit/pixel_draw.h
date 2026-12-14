#pragma once
// Pixel / Material You 抗锯齿 UI 绘制库：封装 GDI+ 离屏缓存、同心连续圆角控件、矢量图标与混排文字渲染。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <string_view>
#include <vector>
#include "apple_corners.h"
#include "material_theme.h"

namespace Gdiplus {
class Bitmap;
}

namespace dw::px {

// RAII 管理 GDI+ 运行时会话及配套 CJK 字体缓存的生命周期
class GraphicsSession {
public:
    GraphicsSession();
    ~GraphicsSession();
    GraphicsSession(const GraphicsSession&) = delete;
    GraphicsSession& operator=(const GraphicsSession&) = delete;

private:
    ULONG_PTR token_ = 0;
    bool initialized_ = false;
};

// 轻量级单帧双缓冲包装（用于模态弹窗/菜单等小窗口无闪烁绘制）
class DoubleBuffer {
public:
    DoubleBuffer(HDC targetDc, const RECT& rect);
    ~DoubleBuffer();
    DoubleBuffer(const DoubleBuffer&) = delete;
    DoubleBuffer& operator=(const DoubleBuffer&) = delete;

    HDC dc() const { return memDc_ ? memDc_ : targetDc_; }

private:
    HDC targetDc_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HBITMAP oldBitmap_ = nullptr;
    RECT rect_{};
};

// 可复用 32bpp DIB 离屏画布：支持透明通道感知（Win11 Acrylic）、多矩形精确裁剪与页面切换快照合成
class CachedBuffer {
public:
    CachedBuffer() = default;
    ~CachedBuffer();
    CachedBuffer(const CachedBuffer&) = delete;
    CachedBuffer& operator=(const CachedBuffer&) = delete;

    HDC begin(HDC targetDc, int width, int height, const RECT& dirtyRect, bool alphaAware = false, HRGN updateRgn = nullptr);
    void excludeRect(const RECT& r);
    void makeRectOpaque(const RECT& r);
    void makeRectsOpaque(const RECT* rects, size_t count);
    void finish();
    void compositeOnto(HDC destDc, int destW, int destH, int offsetX, int offsetY,
        int srcW, int srcH, BYTE opacity) const;
    void compositeSubRectOnto(HDC destDc, const RECT& clipDest, int destX, int destY,
        int srcX, int srcY, int srcW, int srcH, BYTE opacity) const;
    void drawScaledFrom(const CachedBuffer& src, int srcW, int srcH,
        float dstX, float dstY, float dstW, float dstH);
    bool blitSubRectTo(HDC destDc, int destX, int destY, int srcX, int srcY, int w, int h) const;
    void applyGaussianBlur(int w, int h, float sigma, float vibrancy = 1.0f);
    void* gdipBitmap() const { return gdipBitmap_; }
    bool presentLayered(HWND hwnd, POINT screenPos, SIZE size, BYTE opacity = 255);
    void present(HDC targetDc, const RECT& dirtyRect, bool forceOpaqueTopRow = false);
    void reset();
    bool hasContent() const { return memDc_ != nullptr && bitmap_ != nullptr; }
    bool canDirectPixelWrite() const { return bits_ != nullptr && fastPixelDirect_; }
    RECT activeDirtyRect() const { return activeDirtyRect_; }
    void clearTransparentFast(const RECT& r);
    void fillSolidFast(const RECT& r, COLORREF color);

private:
    void deactivateContext();

    HDC memDc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HBITMAP oldBitmap_ = nullptr;
    void* bits_ = nullptr;
    void* gdipBitmap_ = nullptr;
    void* gdipGraphics_ = nullptr;
    int capW_ = 0;
    int capH_ = 0;
    bool alphaAware_ = false;
    bool fastPixelDirect_ = false;
    RECT activeDirtyRect_{};
    HDC prevActiveDc_ = nullptr;
    void* prevActiveGraphics_ = nullptr;
    bool prevActiveAlphaAware_ = false;
    CachedBuffer* prevActiveBuffer_ = nullptr;
    bool savedPrevActive_ = false;
    std::vector<uint32_t> blurScratchA_;
    std::vector<uint32_t> blurScratchB_;
};

class ScopedClip {
public:
    ScopedClip(HDC dc, const RECT& rect);
    ~ScopedClip();
    ScopedClip(const ScopedClip&) = delete;
    ScopedClip& operator=(const ScopedClip&) = delete;

private:
    HDC dc_ = nullptr;
    int savedDc_ = 0;
    void* gdipGraphics_ = nullptr;
    unsigned int gdipState_ = 0;
};

// 标记不透明卡片内部绘制区域：在 Alpha-Aware（Acrylic/Mica）模式下跳过逐段文本离屏合成，
// 直接用 GDI 绘制清晰 ClearType 文本，并在作用域结束时批量一次 SSE2 makeRectOpaque 恢复 Alpha=0xFF。
class ScopedOpaqueSurface {
public:
    ScopedOpaqueSurface(HDC dc, const RECT& opaqueBounds);
    ~ScopedOpaqueSurface();
    ScopedOpaqueSurface(const ScopedOpaqueSurface&) = delete;
    ScopedOpaqueSurface& operator=(const ScopedOpaqueSurface&) = delete;

    void recordTextRect(const RECT& r);
    const RECT& bounds() const { return bounds_; }

private:
    static constexpr size_t kMaxRects = 48;
    HDC dc_ = nullptr;
    CachedBuffer* buf_ = nullptr;
    RECT bounds_{};
    RECT rects_[kMaxRects]{};
    size_t rectCount_ = 0;
    ScopedOpaqueSurface* prev_ = nullptr;
};

enum class Icon {
    None,
    Sun,
    Moon,
    Wallpaper,
    Trash,
    TrashOutline,
    Refresh,
    Monitor,
    Clock,
    LayoutFill,
    FolderOpen,
    Plus,
    Minus,
    Edit,
    Palette,
    TextSize,
    Settings,
    Check,
    Close,
    Minimize,
    Maximize,
    Restore,
    ChevronLeft,
    ChevronRight,
    ChevronDown,
    ChevronUp,
    MoreHoriz,
    Reset,
    Info,
};

enum class ButtonVariant {
    Filled,
    Tonal,
    Outlined,
    Text,
    Danger,
};

struct SegmentedItem {
    std::wstring_view label;
    Icon icon = Icon::None;
};

const wchar_t* systemDefaultFontFamily();
const wchar_t* systemDefaultLocaleName();
void refreshSystemDefaultFont();
void setGlobalUiFonts(std::wstring_view zhFamily, std::wstring_view enFamily);
const wchar_t* uiZhFontFamily();
const wchar_t* uiEnFontFamily();
const wchar_t* preferredUiFontFamily();
const wchar_t* preferredDisplayFontFamily();
const wchar_t* preferredMonoFontFamily();
HFONT createUiFont(int pxHeight, int weight, const wchar_t* family);

int dpiScale(int value, int dpi);
float dpiScaleF(float value, int dpi);
int windowDpi(HWND hwnd);
int scaleFor(HWND hwnd, int value);

void clearTransparent(HDC dc, const RECT& r);
void fillSolid(HDC dc, const RECT& r, COLORREF color);
void fillSolidAlpha(HDC dc, const RECT& r, COLORREF color, BYTE alpha);
void fillRoundRect(HDC dc, const RECT& r, float radius, COLORREF fill);
void fillRoundRectAlpha(HDC dc, const RECT& r, float radius, COLORREF fill, BYTE fillAlpha);
void fillRoundRectRadii(HDC dc, const RECT& r, float rTL, float rTR, float rBR, float rBL,
    COLORREF fill, BYTE fillAlpha = 255);
void fillRoundRectRadiiF(HDC dc, float x, float y, float w, float h,
    float rTL, float rTR, float rBR, float rBL, COLORREF fill, BYTE fillAlpha = 255);
void strokeRoundRect(HDC dc, const RECT& r, float radius, COLORREF stroke, float strokeWidth = 1.0f);
void fillStrokeRoundRect(HDC dc, const RECT& r, float radius, COLORREF fill, COLORREF stroke, float strokeWidth = 1.0f);
void fillStrokeRoundRectAlpha(HDC dc, const RECT& r, float radius, COLORREF fill, BYTE fillAlpha,
    COLORREF stroke, BYTE strokeAlpha, float strokeWidth = 1.0f);
void fillCircle(HDC dc, float cx, float cy, float radius, COLORREF fill);
void fillCircleAlpha(HDC dc, float cx, float cy, float radius, COLORREF fill, BYTE fillAlpha);
void strokeCircle(HDC dc, float cx, float cy, float radius, COLORREF stroke, float strokeWidth = 1.5f);

void drawBrowserTab(HDC dc, const RECT& r, float topRadius, float footRadius,
    COLORREF fill, COLORREF stroke, BYTE strokeAlpha, float strokeWidth = 1.0f,
    float bottomOverlapPx = 0.0f, BYTE fillAlpha = 255);

void drawCard(HDC dc, const RECT& r, float radius, COLORREF fill, COLORREF outline, bool dark);
void drawFloatingSurface(HDC dc, const RECT& r, float radius, COLORREF fill, COLORREF outline, bool dark, int dpi);
void drawFrostedGlassSurface(HDC dc, const RECT& r, float radius,
    const CachedBuffer* blurredBackdrop, float backdropOriginX, float backdropOriginY,
    COLORREF tintColor, BYTE tintAlpha, COLORREF outline, bool dark, int dpi,
    float glassMix = 1.0f, COLORREF shadowTint = RGB(15, 23, 42));

void drawIcon(HDC dc, const RECT& bounds, Icon icon, COLORREF color, float strokeWidth = 1.75f, BYTE alpha = 255);

// 按 Aspect-Fill（Cover）模式绘制位图：支持连续圆角裁切及交互拖拽期双线性降载/静止期高质量立方插值
void drawBitmapCover(HDC dc, Gdiplus::Bitmap* bmp, const RECT& r, float radius,
    bool fastResizeMode, BYTE alpha = 255);

// 按 Aspect-Fill（Cover）模式左右各半无缝拼接绘制两张位图（左图左半 + 右图右半）
void drawBitmapSplitCover(HDC dc, Gdiplus::Bitmap* leftBmp, Gdiplus::Bitmap* rightBmp, const RECT& r,
    float radius, bool fastResizeMode, BYTE alpha = 255);

void drawText(HDC dc, const RECT& r, std::wstring_view text, COLORREF color, HFONT font,
    UINT format = DT_SINGLELINE | DT_VCENTER | DT_LEFT, bool useUiMixedFonts = true);
void drawTextAlpha(HDC dc, const RECT& r, std::wstring_view text, COLORREF color, BYTE alpha, HFONT font,
    UINT format = DT_SINGLELINE | DT_VCENTER | DT_LEFT, bool useUiMixedFonts = true);
void releaseThreadTextScratch();
int measureTextWidth(HDC dc, std::wstring_view text, HFONT font, bool useUiMixedFonts = true);
int measureTextHeight(HDC dc, std::wstring_view text, HFONT font, bool useUiMixedFonts = true);

void drawPillButton(HDC dc, const RECT& r, std::wstring_view label, Icon icon, ButtonVariant variant,
    bool hovered, bool pressed, bool focused, const MaterialPalette& p, HFONT font, int dpi,
    float cornerRadius = -1.0f, float hoverT = -1.0f, float pressT = -1.0f);

void drawFab(HDC dc, const RECT& r, Icon icon, bool hovered, bool pressed, const MaterialPalette& p, int dpi,
    float cornerRadius = -1.0f);

void drawSwitch(HDC dc, const RECT& r, bool checked, bool hovered, bool pressed, const MaterialPalette& p, int dpi,
    float animPos = -1.0f, float stretchFactor = -1.0f);

std::vector<RECT> computeSegmentRects(const RECT& bounds, size_t count);
std::vector<RECT> computeWeightedSegmentRects(const RECT& bounds, const std::vector<int>& weights);
void drawSegmentedControl(HDC dc, const RECT& bounds, const std::vector<SegmentedItem>& items,
    int activeIndex, int hoveredIndex, int pressedIndex, const MaterialPalette& p, HFONT font, int dpi,
    float cornerRadius = -1.0f, int insetPad = -1, float activePos = -1.0f, int prevActiveIndex = -1,
    const std::vector<int>* segmentWeights = nullptr, const float* hoverWeights = nullptr,
    bool enabled = true);

void drawPixelSwatch(HDC dc, const RECT& bounds, COLORREF topHalf, COLORREF bottomLeft, COLORREF bottomRight,
    bool selected, bool hovered, const MaterialPalette& p, int dpi,
    float selectT = -1.0f, float hoverT = -1.0f);

void drawSnackbar(HDC dc, const RECT& bounds, std::wstring_view message, const MaterialPalette& p, HFONT font, int dpi);

} // namespace dw::px
