#include "thumbs.h"
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>

static bool DecodeCoverSliceIntoBuffer(IWICImagingFactory* wic,
                                       const std::wstring& path,
                                       UINT dstW, UINT dstH,
                                       UINT dstClipX, UINT dstClipW,
                                       std::vector<BYTE>& dstPixels) {
    if (!wic || path.empty() || dstW == 0 || dstH == 0 || dstClipW == 0 || dstClipX + dstClipW > dstW) {
        return false;
    }

    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapClipper* clipper = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;
    auto release = [&] {
        if (converter) converter->Release();
        if (scaler) scaler->Release();
        if (clipper) clipper->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
    };

    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr,
            GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) {
        release();
        return false;
    }

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || !srcW || !srcH) {
        release();
        return false;
    }

    // Compute aspect-fill (Cover) crop in source coordinates matching dstW / dstH.
    const double dstAspect = static_cast<double>(dstW) / static_cast<double>(dstH);
    const double srcAspect = static_cast<double>(srcW) / static_cast<double>(srcH);
    double cropX = 0.0, cropY = 0.0, cropW = static_cast<double>(srcW), cropH = static_cast<double>(srcH);
    if (srcAspect > dstAspect) {
        cropW = static_cast<double>(srcH) * dstAspect;
        cropX = (static_cast<double>(srcW) - cropW) * 0.5;
    } else if (srcAspect < dstAspect) {
        cropH = static_cast<double>(srcW) / dstAspect;
        cropY = (static_cast<double>(srcH) - cropH) * 0.5;
    }

    // Map horizontal destination slice [dstClipX, dstClipX + dstClipW) into the cover crop.
    const double fracL = static_cast<double>(dstClipX) / static_cast<double>(dstW);
    const double fracR = static_cast<double>(dstClipX + dstClipW) / static_cast<double>(dstW);
    const INT x0 = std::clamp(static_cast<INT>(std::floor(cropX + cropW * fracL)), 0, static_cast<INT>(srcW) - 1);
    const INT x1 = std::clamp(static_cast<INT>(std::ceil(cropX + cropW * fracR)), x0 + 1, static_cast<INT>(srcW));
    const INT y0 = std::clamp(static_cast<INT>(std::floor(cropY)), 0, static_cast<INT>(srcH) - 1);
    const INT y1 = std::clamp(static_cast<INT>(std::ceil(cropY + cropH)), y0 + 1, static_cast<INT>(srcH));

    WICRect clipRc{x0, y0, (std::max)(1, x1 - x0), (std::max)(1, y1 - y0)};
    IWICBitmapSource* source = frame;
    if (clipRc.X != 0 || clipRc.Y != 0 ||
        static_cast<UINT>(clipRc.Width) != srcW || static_cast<UINT>(clipRc.Height) != srcH) {
        if (FAILED(wic->CreateBitmapClipper(&clipper)) ||
            FAILED(clipper->Initialize(frame, &clipRc))) {
            release();
            return false;
        }
        source = clipper;
    }

    if (static_cast<UINT>(clipRc.Width) != dstClipW || static_cast<UINT>(clipRc.Height) != dstH) {
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source, dstClipW, dstH, WICBitmapInterpolationModeFant))) {
            release();
            return false;
        }
        source = scaler;
    }

    bool ok = false;
    if (SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
        const UINT sliceStride = dstClipW * 4u;
        if (dstClipX == 0 && dstClipW == dstW) {
            ok = SUCCEEDED(converter->CopyPixels(nullptr, sliceStride,
                                                 static_cast<UINT>(dstPixels.size()),
                                                 dstPixels.data()));
        } else {
            std::vector<BYTE> sliceBuf(static_cast<size_t>(sliceStride) * dstH);
            if (SUCCEEDED(converter->CopyPixels(nullptr, sliceStride,
                                                static_cast<UINT>(sliceBuf.size()),
                                                sliceBuf.data()))) {
                const size_t dstStride = static_cast<size_t>(dstW) * 4u;
                const size_t dstOffset = static_cast<size_t>(dstClipX) * 4u;
                for (UINT row = 0; row < dstH; ++row) {
                    std::memcpy(dstPixels.data() + static_cast<size_t>(row) * dstStride + dstOffset,
                                sliceBuf.data() + static_cast<size_t>(row) * sliceStride,
                                sliceStride);
                }
                ok = true;
            }
        }
    }
    release();
    return ok;
}

static void DecodeCompositeThumb(IWICImagingFactory* wic, ThumbResult& result) {
    if (!wic) return;
    const UINT dstW = std::clamp(result.request.targetWidth ? result.request.targetWidth : 320u, 16u, 512u);
    const UINT dstH = std::clamp(result.request.targetHeight ? result.request.targetHeight : 200u, 16u, 512u);
    std::vector<BYTE> pixels(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u, 0);

    const bool hasSecond = !result.request.secondaryPath.empty() &&
                           _wcsicmp(result.request.path.c_str(), result.request.secondaryPath.c_str()) != 0;
    bool ok = false;
    if (hasSecond) {
        const UINT midX = dstW / 2u;
        const bool leftOk = DecodeCoverSliceIntoBuffer(wic, result.request.path, dstW, dstH, 0, midX, pixels);
        const bool rightOk = DecodeCoverSliceIntoBuffer(wic, result.request.secondaryPath, dstW, dstH, midX, dstW - midX, pixels);
        if (leftOk && rightOk) {
            ok = true;
        } else if (leftOk) {
            ok = DecodeCoverSliceIntoBuffer(wic, result.request.path, dstW, dstH, 0, dstW, pixels);
        } else if (rightOk) {
            ok = DecodeCoverSliceIntoBuffer(wic, result.request.secondaryPath, dstW, dstH, 0, dstW, pixels);
        }
    } else {
        ok = DecodeCoverSliceIntoBuffer(wic, result.request.path, dstW, dstH, 0, dstW, pixels);
    }

    if (ok) {
        result.width = dstW;
        result.height = dstH;
        result.pixels = std::move(pixels);
    }
}

static void DecodeThumb(IWICImagingFactory* wic, ThumbResult& result) {
    if (!wic) return;
    if (result.request.slot == 2 && result.request.targetWidth > 0 && result.request.targetHeight > 0) {
        DecodeCompositeThumb(wic, result);
        return;
    }
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;
    auto release = [&] {
        if (converter) converter->Release();
        if (scaler) scaler->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
    };
    if (FAILED(wic->CreateDecoderFromFilename(result.request.path.c_str(), nullptr,
            GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) {
        release();
        return;
    }
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height) {
        release();
        return;
    }
    // Constrain both dimensions to avoid oversized decode buffers for extreme aspect ratios.
    const double capW = static_cast<double>(result.request.maxWidth ? result.request.maxWidth : 420u);
    double scale = (std::min)(1.0, (std::min)(capW / width, 4096.0 / height));
    result.width = (std::max)(1u, (UINT)(width * scale));
    result.height = (std::max)(1u, (UINT)(height * scale));
    IWICBitmapSource* source = frame;
    if (result.width != width || result.height != height) {
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame, result.width, result.height,
                                     WICBitmapInterpolationModeFant))) {
            release();
            return;
        }
        source = scaler;
    }
    if (SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
        UINT stride = result.width * 4;
        result.pixels.resize((size_t)stride * result.height);
        if (FAILED(converter->CopyPixels(nullptr, stride, (UINT)result.pixels.size(),
                                        result.pixels.data())))
            result.pixels.clear();
    }
    release();
}

void ThumbLoader::submit(HWND hwnd, UINT message, size_t generation,
                         std::vector<ThumbRequest> requests) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    hwnd_ = hwnd;
    message_ = message;
    generation_ = generation;
    auto same = [](const ThumbRequest& a, const ThumbRequest& b) {
        return a.generation == b.generation && a.index == b.index &&
               a.slot == b.slot && a.maxWidth == b.maxWidth &&
               a.targetWidth == b.targetWidth && a.targetHeight == b.targetHeight &&
               a.path == b.path && a.secondaryPath == b.secondaryPath;
    };
    requests.erase(std::remove_if(requests.begin(), requests.end(), [&](const ThumbRequest& r) {
        if (same(r, active_)) return true;
        for (const auto& ready : results_) if (same(r, ready.request)) return true;
        return false;
    }), requests.end());
    requests_ = std::move(requests);
    if (!requests_.empty() && !worker_.joinable()) worker_ = std::thread(&ThumbLoader::run, this);
    wake_.notify_one();
}

std::vector<ThumbResult> ThumbLoader::takeResults() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ThumbResult> ready;
    ready.swap(results_);
    return ready;
}

void ThumbLoader::cancel(size_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    generation_ = generation;
    requests_.clear();
    results_.clear();
}

void ThumbLoader::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        requests_.clear();
        results_.clear();
    }
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void ThumbLoader::run() {
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* wic = nullptr;
    if (SUCCEEDED(com)) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_IWICImagingFactory, (void**)&wic);
    for (;;) {
        ThumbResult result;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !requests_.empty(); });
            if (stopping_) break;
            result.request = std::move(requests_.front());
            requests_.erase(requests_.begin());
            active_ = result.request;
        }
        DecodeThumb(wic, result);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_ = ThumbRequest{};
            if (!stopping_ && result.request.generation == generation_) {
                results_.push_back(std::move(result));
                // The message only wakes the UI; pixels stay in the queue, avoiding dangling pointers on shutdown.
                PostMessageW(hwnd_, message_, 0, 0);
            }
        }
    }
    if (wic) wic->Release();
    if (SUCCEEDED(com)) CoUninitialize();
}
