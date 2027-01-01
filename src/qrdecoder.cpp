#include "qrdecoder.h"

#include <QByteArray>
#include <QImage>
#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

#ifdef HAVE_ZBAR
#include <zbar.h>
#endif

#ifdef HAVE_ZXING
#include <ZXing/ReadBarcode.h>
#endif

namespace QrDecoder {
namespace {

QrDecodeResult resultFromBytes(const char *data, int length)
{
    QrDecodeResult out;
    if (!data || length <= 0)
        return out;
    out.found = true;
    const QByteArray raw(data, length);
    if (raw.isValidUtf8() && !raw.contains('\0'))
        out.text = QString::fromUtf8(raw);
    else
        out.binary = true;
    return out;
}

#ifdef HAVE_ZXING
QrDecodeResult tryZxing(const uint8_t *gray, int width, int height, int stride,
                        ZXing::Binarizer binarizer, bool tryHarder)
{
    ZXing::ImageView view(gray, width, height, ZXing::ImageFormat::Lum, stride);
    ZXing::ReaderOptions opts;
    opts.setFormats(ZXing::BarcodeFormat::QRCode | ZXing::BarcodeFormat::MicroQRCode);
    opts.setBinarizer(binarizer);
    opts.setTryHarder(tryHarder);
    opts.setTryRotate(true);
    opts.setTryInvert(true);
    opts.setTryDownscale(true);

    const ZXing::Barcode code = ZXing::ReadBarcode(view, opts);
    if (!code.isValid())
        return {};
    const auto &bytes = code.bytes();
    if (!bytes.empty()) {
        return resultFromBytes(reinterpret_cast<const char *>(bytes.data()),
                               static_cast<int>(bytes.size()));
    }
    const std::string text = code.text();
    if (text.empty())
        return {};
    return resultFromBytes(text.data(), static_cast<int>(text.size()));
}
#endif

#ifdef HAVE_ZBAR
QrDecodeResult tryZbar(const uint8_t *gray, int width, int height, int stride)
{
    using namespace zbar;
    std::vector<uint8_t> packed;
    const uint8_t *buf = gray;
    if (stride != width) {
        packed.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
        for (int y = 0; y < height; ++y)
            std::copy_n(gray + static_cast<size_t>(y) * static_cast<size_t>(stride),
                        width, packed.data() + static_cast<size_t>(y) * static_cast<size_t>(width));
        buf = packed.data();
    }

    zbar_image_scanner_t *scanner = zbar_image_scanner_create();
    if (!scanner)
        return {};
    zbar_image_scanner_set_config(scanner, ZBAR_NONE, ZBAR_CFG_ENABLE, 0);
    zbar_image_scanner_set_config(scanner, ZBAR_QRCODE, ZBAR_CFG_ENABLE, 1);

    zbar_image_t *image = zbar_image_create();
    zbar_image_set_format(image, zbar_fourcc('Y', '8', '0', '0'));
    zbar_image_set_size(image, static_cast<unsigned>(width), static_cast<unsigned>(height));
    zbar_image_set_data(image, buf, static_cast<unsigned long>(width) * static_cast<unsigned long>(height), nullptr);

    QrDecodeResult out;
    if (zbar_scan_image(scanner, image) > 0) {
        for (const zbar_symbol_t *sym = zbar_image_first_symbol(image); sym; sym = zbar_symbol_next(sym)) {
            if (zbar_symbol_get_type(sym) != ZBAR_QRCODE)
                continue;
            const char *data = zbar_symbol_get_data(sym);
            const unsigned len = zbar_symbol_get_data_length(sym);
            out = resultFromBytes(data, static_cast<int>(len));
            if (out.found)
                break;
        }
    }

    zbar_image_destroy(image);
    zbar_image_scanner_destroy(scanner);
    return out;
}
#endif

// Stretch the 2nd..98th luminance percentiles of the crop to 0..255 and apply a
// light 3x3 unsharp mask to recover washed-out or slightly blurred QR edges.
void enhanceRegion(const uint8_t *src, int srcStride,
                   int x0, int y0, int w, int h,
                   std::vector<uint8_t> &out)
{
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    std::array<uint32_t, 256> hist{};
    for (int y = 0; y < h; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y0 + y) * static_cast<size_t>(srcStride) + x0;
        for (int x = 0; x < w; ++x)
            hist[row[x]]++;
    }

    const uint64_t total = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
    const uint64_t lowTarget = total / 50;           // 2nd percentile
    const uint64_t highTarget = (total * 49) / 50;   // 98th percentile
    int lo = 0, hi = 255;
    uint64_t acc = 0;
    for (int v = 0; v < 256; ++v) {
        acc += hist[v];
        if (acc >= lowTarget) {
            lo = v;
            break;
        }
    }
    acc = 0;
    for (int v = 0; v < 256; ++v) {
        acc += hist[v];
        if (acc >= highTarget) {
            hi = v;
            break;
        }
    }

    std::array<uint8_t, 256> lut{};
    if (hi > lo + 4) {
        const int span = hi - lo;
        for (int v = 0; v < 256; ++v) {
            const int mapped = ((v - lo) * 255 + span / 2) / span;
            lut[v] = static_cast<uint8_t>(std::clamp(mapped, 0, 255));
        }
    } else {
        for (int v = 0; v < 256; ++v)
            lut[v] = static_cast<uint8_t>(v);
    }

    std::vector<uint8_t> stretched(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y0 + y) * static_cast<size_t>(srcStride) + x0;
        uint8_t *dst = stretched.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x)
            dst[x] = lut[row[x]];
    }

    if (w < 3 || h < 3) {
        out = std::move(stretched);
        return;
    }

    // Mild 3x3 unsharp mask: sharp = clamp(2 * center - mean3x3, 0, 255)
    std::copy_n(stretched.data(), w, out.data());
    std::copy_n(stretched.data() + static_cast<size_t>(h - 1) * static_cast<size_t>(w),
                w, out.data() + static_cast<size_t>(h - 1) * static_cast<size_t>(w));
    for (int y = 1; y < h - 1; ++y) {
        const uint8_t *prev = stretched.data() + static_cast<size_t>(y - 1) * static_cast<size_t>(w);
        const uint8_t *curr = stretched.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        const uint8_t *next = stretched.data() + static_cast<size_t>(y + 1) * static_cast<size_t>(w);
        uint8_t *dst = out.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        dst[0] = curr[0];
        dst[w - 1] = curr[w - 1];
        for (int x = 1; x < w - 1; ++x) {
            const int sum = prev[x - 1] + prev[x] + prev[x + 1]
                          + curr[x - 1] + curr[x] + curr[x + 1]
                          + next[x - 1] + next[x] + next[x + 1];
            const int blurred = (sum + 4) / 9;
            const int sharp = curr[x] + (curr[x] - blurred);
            dst[x] = static_cast<uint8_t>(std::clamp(sharp, 0, 255));
        }
    }
}

} // namespace

QrDecodeResult decodeGrayscale(const uint8_t *gray, int width, int height, int stride)
{
    if (!gray || width < 16 || height < 16)
        return {};
    if (stride <= 0)
        stride = width;
    if (stride < width)
        return {};

#ifdef HAVE_ZXING
    // Pass 1: full frame, local adaptive binarizer.
    if (auto r = tryZxing(gray, width, height, stride, ZXing::Binarizer::LocalAverage, true); r.found)
        return r;
#endif

    // Pass 2: center 70% ROI with contrast stretch + mild sharpening.
    const int roiW = std::max(16, (width * 7) / 10);
    const int roiH = std::max(16, (height * 7) / 10);
    const int roiX = (width - roiW) / 2;
    const int roiY = (height - roiH) / 2;
    std::vector<uint8_t> enhancedRoi;
    enhanceRegion(gray, stride, roiX, roiY, roiW, roiH, enhancedRoi);

#ifdef HAVE_ZXING
    if (auto r = tryZxing(enhancedRoi.data(), roiW, roiH, roiW, ZXing::Binarizer::LocalAverage, true); r.found)
        return r;

    // Pass 3: global histogram binarizer on enhanced center ROI (helps very close/large codes).
    if (auto r = tryZxing(enhancedRoi.data(), roiW, roiH, roiW, ZXing::Binarizer::GlobalHistogram, true); r.found)
        return r;
#endif

    // Pass 4: full-frame contrast stretch + ZBar / ZXing fallback.
    std::vector<uint8_t> enhancedFull;
    enhanceRegion(gray, stride, 0, 0, width, height, enhancedFull);

#ifdef HAVE_ZXING
    if (auto r = tryZxing(enhancedFull.data(), width, height, width, ZXing::Binarizer::LocalAverage, true); r.found)
        return r;
#endif

#ifdef HAVE_ZBAR
    if (auto r = tryZbar(gray, width, height, stride); r.found)
        return r;
    if (auto r = tryZbar(enhancedRoi.data(), roiW, roiH, roiW); r.found)
        return r;
    if (auto r = tryZbar(enhancedFull.data(), width, height, width); r.found)
        return r;
#endif

    return {};
}

int decodeImageFileMain(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    QImage image(QString::fromLocal8Bit(argv[2]));
    if (image.isNull())
        return 1;
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    const QrDecodeResult res = decodeGrayscale(gray.constBits(), gray.width(), gray.height(),
                                               static_cast<int>(gray.bytesPerLine()));
    if (!res.found)
        return 1;
    if (res.binary) {
        std::fputs("This QR code contains binary data.\n", stderr);
        return 3;
    }
    const QByteArray utf8 = res.text.toUtf8();
    std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stdout);
    std::fputc('\n', stdout);
    return 0;
}

} // namespace QrDecoder
