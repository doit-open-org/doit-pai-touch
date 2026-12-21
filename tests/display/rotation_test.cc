// SPDX-License-Identifier: Apache-2.0
#include "rotation.h"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace pai;
    std::vector<uint16_t> src(kWidth * kHeight);
    for (unsigned i = 0; i < src.size(); ++i) src[i] = i * 29 + 71;
    Rows combined;
    combined.Include({213, 235});
    combined.Include({7, 32});
    combined.Include({76, 96});
    assert(combined.first == 7 && combined.end == 235);
    for (auto rows : {Rows{0, kHeight}, combined, Rows{239, 240}, Rows{}}) {
        for (int split : {0, 144, 149, 296}) {
            std::vector<uint16_t> dst(src.size(), 0x1234);
            RotateColumns(src.data(), dst.data(), split, kWidth, rows);
            RotateColumns(src.data(), dst.data(), 0, split, rows);
            for (int y = 0; y < kWidth; ++y) {
                for (int x = 0; x < kHeight; ++x) {
                    Point p = ToLogical(x, y);
                    assert(p.x == y && p.y == 239 - x);
                    uint16_t pixel = src[p.y * kWidth + p.x];
                    uint16_t want = (p.y >= rows.first && p.y < rows.end) ?
                        uint16_t((pixel >> 8) | (pixel << 8)) : 0x1234;
                    assert(dst[y * kHeight + x] == want);
                }
            }
        }
    }
    puts("RGB565 rotation, dirty rows and inverse touch mapping passed");
}
