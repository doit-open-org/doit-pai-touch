// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "board/board.h"
#include <driver/spi_master.h>
#include <cstddef>
#include <cstdint>

#ifndef PAI_LCD_TRANSFER_LINES
#define PAI_LCD_TRANSFER_LINES 4
#endif
static_assert(PAI_LCD_TRANSFER_LINES == 4 || PAI_LCD_TRANSFER_LINES == 8);

// Each chunk fits one DMA descriptor, and its size is a multiple of the
// PSRAM cache-line alignment.
inline constexpr std::size_t kPaiLcdTransferBytes =
    PAI_LCD_TRANSFER_LINES * pai::kHeight * sizeof(uint16_t);

// Board startup brackets the LCD IO constructor to bind its SPI device.
void PaiTouchDisplayDmaBeginBinding(spi_host_device_t host);
void PaiTouchDisplayDmaEndBinding();
uint32_t PaiTouchDisplayDmaFaults();
bool PaiTouchDisplayDmaUsesStaging();
