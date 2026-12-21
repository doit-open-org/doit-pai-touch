// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "board/board.h"

namespace pai {
constexpr int kTileSize = 16;
struct Point { int x, y; };
constexpr Point ToLogical(int x, int y) { return {y, kHeight - 1 - x}; }

// Half-open interval in the logical source image.
struct Rows {
    int first = kHeight;
    int end = 0;
    void Include(Rows other) {
        if (other.first < first) first = other.first;
        if (other.end > end) end = other.end;
    }
};

// Each core writes disjoint physical scanlines. Swap RGB565 bytes in the tile.
inline void RotateColumns(const uint16_t* source, uint16_t* output,
                          int first_column, int last_column, Rows rows) {
    alignas(16) uint16_t tile[kTileSize][kTileSize];
    for (int32_t y0 = rows.first; y0 < rows.end; y0 += kTileSize) {
        const int32_t y1 = (y0 + kTileSize < rows.end) ?
            y0 + kTileSize : rows.end;
        for (int32_t x0 = first_column; x0 < last_column; x0 += kTileSize) {
            const int32_t x1 = (x0 + kTileSize < last_column) ?
                x0 + kTileSize : last_column;

            const int32_t tile_width = x1 - x0;
            const int32_t tile_height = y1 - y0;
            for (int32_t y = y0; y < y1; ++y) {
                const uint16_t* pixel = source + y * kWidth + x0;
                uint16_t* tile_row = tile[y - y0];
                for (int32_t x = 0; x < tile_width; ++x) {
                    tile_row[x] = __builtin_bswap16(*pixel++);
                }
            }

            // Transpose the internal tile into contiguous destination
            // columns. Both PSRAM reads and writes are now burst-friendly.
            for (int32_t x = 0; x < tile_width; ++x) {
                uint16_t* destination =
                    output + (x0 + x) * kHeight +
                    (kHeight - y1);
                for (int32_t y = 0; y < tile_height; ++y) {
                    destination[y] = tile[tile_height - y - 1][x];
                }
            }
        }
    }
}

} // namespace pai
