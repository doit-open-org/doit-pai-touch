#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/uart.h>

// JL701 controls its amplifier internally. Leave PA pin control disabled
// in the RPC handshake to match this board's coprocessor firmware.
#define PAI_JL701_UART UART_NUM_2
#define PAI_JL701_BAUD 2000000
#define PAI_JL701_TX GPIO_NUM_17
#define PAI_JL701_RX GPIO_NUM_18

// 240x296 native panel, 296x240 UI.
#define PAI_LCD_MOSI GPIO_NUM_38
#define PAI_LCD_RESET GPIO_NUM_21
#define PAI_LCD_CLOCK GPIO_NUM_47
#define PAI_LCD_DC GPIO_NUM_40
#define PAI_LCD_CS GPIO_NUM_48
#define PAI_LCD_TE GPIO_NUM_39
#define PAI_LCD_BACKLIGHT GPIO_NUM_41

#define PAI_TOUCH_RESET GPIO_NUM_46
#define PAI_TOUCH_SDA GPIO_NUM_45
#define PAI_TOUCH_SCL GPIO_NUM_42
#define PAI_TOUCH_INTERRUPT GPIO_NUM_NC
#define PAI_TOUCH_I2C_PORT I2C_NUM_1
