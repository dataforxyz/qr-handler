#pragma once

#include <QString>
#include <cstdint>

struct QrDecodeResult {
    bool found = false;
    bool binary = false;
    QString text;
};

namespace QrDecoder {

// Decode a QR code from an 8-bit grayscale image using multi-pass detection
// (raw frame, contrast-stretched center ROI with mild sharpening, and fallback
// binarizers/decoders).
QrDecodeResult decodeGrayscale(const uint8_t *gray, int width, int height, int stride = 0);

// CLI self-test helper for automated decoder verification on image files.
int decodeImageFileMain(int argc, char **argv);

} // namespace QrDecoder
