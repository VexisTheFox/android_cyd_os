/**
 * @file ImageCodec.h
 * @brief Shared fast-path helpers for the BMP / JPEG renderers (Gallery, gui.drawImage,
 *        custom wallpapers).
 *
 * Previously every pixel was drawn with drawPixel() and, for BMP, fetched with its own
 * File::seek()+read(). These helpers stream rows through a small stack buffer and push
 * whole rows / JPEG MCU blocks to the panel in one SPI transaction.
 */

#pragma once

#include <Arduino.h>
#include <FS.h>
#include <TFT_eSPI.h>

namespace core {
namespace img {

/// Push native-endian RGB565 pixels (as produced by color565()) to the panel.
inline void pushNative565(TFT_eSPI& d, int32_t x, int32_t y, int32_t w, int32_t h, uint16_t* px) {
    bool prevSwap = d.getSwapBytes();
    d.setSwapBytes(true);   // TFT_eSPI expects big-endian buffers unless swap is enabled
    d.pushImage(x, y, w, h, px);
    d.setSwapBytes(prevSwap);
}

/**
 * @brief Sample one BMP row into @p out (dstW native RGB565 pixels).
 *        Source column for output pixel dx is (dx * num) / den, clamped to the row.
 *        Columns must be visited left-to-right, so the row is read sequentially through
 *        a 512-byte window and the file is only seeked when the window is exhausted.
 */
inline void bmpSampleRow(File& f, uint32_t rowPos, uint16_t bpp, int32_t bmpW,
                         int dstW, uint32_t num, uint32_t den, uint16_t* out) {
    const uint32_t bytesPP  = bpp / 8;
    const uint32_t rowBytes = (uint32_t)bmpW * bytesPP;
    uint8_t  buf[512];
    uint32_t bufStart = 0;
    uint32_t bufLen   = 0;

    for (int dx = 0; dx < dstW; dx++) {
        uint32_t srcX = (den != 0) ? ((uint32_t)dx * num) / den : (uint32_t)dx;
        if (srcX >= (uint32_t)bmpW) srcX = (uint32_t)bmpW - 1;
        uint32_t off = srcX * bytesPP;

        if (bufLen == 0 || off < bufStart || off + bytesPP > bufStart + bufLen) {
            uint32_t want = rowBytes - off;
            if (want > sizeof(buf)) want = sizeof(buf);
            f.seek(rowPos + off);
            bufStart = off;
            bufLen = (uint32_t)f.read(buf, want);
            if (bufLen < bytesPP) {
                bufLen = 0;
                out[dx] = 0;
                continue;
            }
        }

        const uint8_t* p = buf + (off - bufStart);
        if (bytesPP >= 3) {
            // BGR(A) little-endian -> RGB565
            out[dx] = (uint16_t)(((p[2] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[0] >> 3));
        } else {
            out[dx] = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
        }
    }
}

/**
 * @brief Draw one TJpgDec RGB888 output block, clipped to [clipX, clipX+clipW) x
 *        [clipY, clipY+clipH). Fully visible blocks (the normal case) are converted
 *        once and pushed as a single image; partially clipped ones fall back to pixels.
 */
inline void jpegDrawBlock(TFT_eSPI& d, const uint8_t* src, int left, int top, int w, int h,
                          int originX, int originY, int clipX, int clipY, int clipW, int clipH) {
    const int x0 = originX + left;
    const int y0 = originY + top;
    const bool inside = (x0 >= clipX) && (y0 >= clipY) &&
                        (x0 + w <= clipX + clipW) && (y0 + h <= clipY + clipH);

    if (inside && w * h <= 256) {
        uint16_t block[256];
        for (int i = 0; i < w * h; i++) {
            block[i] = (uint16_t)(((src[0] & 0xF8) << 8) | ((src[1] & 0xFC) << 3) | (src[2] >> 3));
            src += 3;
        }
        pushNative565(d, x0, y0, w, h, block);
        return;
    }

    for (int ry = 0; ry < h; ry++) {
        int py = y0 + ry;
        if (py < clipY || py >= clipY + clipH) {
            src += w * 3;
            continue;
        }
        for (int rx = 0; rx < w; rx++) {
            int px = x0 + rx;
            if (px >= clipX && px < clipX + clipW) {
                d.drawPixel(px, py, d.color565(src[0], src[1], src[2]));
            }
            src += 3;
        }
    }
}

} // namespace img
} // namespace core
