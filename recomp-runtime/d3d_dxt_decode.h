// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RECOMP_D3D_DXT_DECODE_H
#define RECOMP_D3D_DXT_DECODE_H

#include "d3d_texture_model.h"

#include <cstddef>
#include <cstdint>

// Software DXT1 (BC1) / DXT3 (BC2) / DXT5 (BC3) -> B8G8R8A8_UNORM fallback for
// ARM Mali (MediaTek Dimensity/Helio, Exynos, Tensor) and PowerVR Vulkan GPUs
// that do not advertise textureCompressionBC. Zero overhead on Adreno/desktop.
inline void decodeDxtMipToBgra8(uint32_t format_byte, const uint8_t *src,
                                uint8_t *dst, uint32_t width, uint32_t height)
{
    const uint32_t blocks_x = (width + 3u) / 4u;
    const uint32_t blocks_y = (height + 3u) / 4u;
    const uint32_t block_bytes = (format_byte == RECOMP_D3D_TEXTURE_FORMAT_DXT1) ? 8u : 16u;

    for (uint32_t by = 0u; by < blocks_y; ++by) {
        for (uint32_t bx = 0u; bx < blocks_x; ++bx) {
            const uint8_t *blk = src + (static_cast<size_t>(by) * blocks_x + bx) * block_bytes;
            const uint8_t *cblk = (format_byte == RECOMP_D3D_TEXTURE_FORMAT_DXT1) ? blk : (blk + 8u);

            const uint16_t c0 = static_cast<uint16_t>(cblk[0] | (cblk[1] << 8));
            const uint16_t c1 = static_cast<uint16_t>(cblk[2] | (cblk[3] << 8));

            uint8_t palette[4][4];
            const auto unpack565 = [](uint16_t c, uint8_t out[4]) {
                const uint8_t r5 = static_cast<uint8_t>((c >> 11) & 31u);
                const uint8_t g6 = static_cast<uint8_t>((c >> 5) & 63u);
                const uint8_t b5 = static_cast<uint8_t>(c & 31u);
                out[0] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2)); // B
                out[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4)); // G
                out[2] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2)); // R
                out[3] = 255u;                                        // A
            };
            unpack565(c0, palette[0]);
            unpack565(c1, palette[1]);

            if (format_byte != RECOMP_D3D_TEXTURE_FORMAT_DXT1 || c0 > c1) {
                for (int ch = 0; ch < 3; ++ch) {
                    palette[2][ch] = static_cast<uint8_t>((2u * palette[0][ch] + palette[1][ch] + 1u) / 3u);
                    palette[3][ch] = static_cast<uint8_t>((palette[0][ch] + 2u * palette[1][ch] + 1u) / 3u);
                }
                palette[2][3] = 255u;
                palette[3][3] = 255u;
            } else {
                for (int ch = 0; ch < 3; ++ch) {
                    palette[2][ch] = static_cast<uint8_t>((palette[0][ch] + palette[1][ch]) >> 1);
                    palette[3][ch] = 0u;
                }
                palette[2][3] = 255u;
                palette[3][3] = 0u;
            }

            uint8_t alpha_lut[8]{};
            uint64_t alpha_bits = 0u;
            if (format_byte == RECOMP_D3D_TEXTURE_FORMAT_DXT5) {
                const uint8_t a0 = blk[0];
                const uint8_t a1 = blk[1];
                alpha_lut[0] = a0;
                alpha_lut[1] = a1;
                if (a0 > a1) {
                    for (int k = 1; k <= 6; ++k) {
                        alpha_lut[k + 1] = static_cast<uint8_t>(((7 - k) * a0 + k * a1 + 3) / 7);
                    }
                } else {
                    for (int k = 1; k <= 4; ++k) {
                        alpha_lut[k + 1] = static_cast<uint8_t>(((5 - k) * a0 + k * a1 + 2) / 5);
                    }
                    alpha_lut[6] = 0u;
                    alpha_lut[7] = 255u;
                }
                for (int b = 0; b < 6; ++b) {
                    alpha_bits |= static_cast<uint64_t>(blk[2 + b]) << (8 * b);
                }
            }

            const uint32_t cidx = static_cast<uint32_t>(cblk[4]) |
                                  (static_cast<uint32_t>(cblk[5]) << 8) |
                                  (static_cast<uint32_t>(cblk[6]) << 16) |
                                  (static_cast<uint32_t>(cblk[7]) << 24);

            for (uint32_t py = 0u; py < 4u; ++py) {
                const uint32_t y = by * 4u + py;
                if (y >= height) break;
                uint8_t *row = dst + static_cast<size_t>(y) * width * 4u;
                for (uint32_t px = 0u; px < 4u; ++px) {
                    const uint32_t x = bx * 4u + px;
                    if (x >= width) break;
                    const uint32_t p = py * 4u + px;
                    const uint32_t ci = (cidx >> (p * 2u)) & 3u;
                    uint8_t a = palette[ci][3];
                    if (format_byte == RECOMP_D3D_TEXTURE_FORMAT_DXT3) {
                        const uint8_t nib = (blk[p >> 1u] >> ((p & 1u) * 4u)) & 0x0fu;
                        a = static_cast<uint8_t>(nib | (nib << 4));
                    } else if (format_byte == RECOMP_D3D_TEXTURE_FORMAT_DXT5) {
                        a = alpha_lut[(alpha_bits >> (p * 3u)) & 7u];
                    }
                    uint8_t *out = row + static_cast<size_t>(x) * 4u;
                    out[0] = palette[ci][0];
                    out[1] = palette[ci][1];
                    out[2] = palette[ci][2];
                    out[3] = a;
                }
            }
        }
    }
}

#endif // RECOMP_D3D_DXT_DECODE_H
