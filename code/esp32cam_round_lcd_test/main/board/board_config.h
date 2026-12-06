#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/uart.h"

namespace board {
constexpr spi_host_device_t kLcdHost = SPI2_HOST;
constexpr gpio_num_t kLcdMosi = GPIO_NUM_42;
constexpr gpio_num_t kLcdSclk = GPIO_NUM_41;
constexpr gpio_num_t kLcdDc = GPIO_NUM_14;
constexpr gpio_num_t kLcdCsLeft = GPIO_NUM_2;
constexpr gpio_num_t kLcdCsRight = GPIO_NUM_21;
constexpr int kLcdWidth = 240;
constexpr int kLcdHeight = 240;
constexpr int kLcdBufferSize = kLcdWidth * kLcdHeight * 2;
constexpr int kLcdSpiClockHz = 40 * 1000 * 1000;
constexpr uart_port_t kMainboardUart = UART_NUM_1;
constexpr gpio_num_t kMainboardTx = GPIO_NUM_43;
constexpr gpio_num_t kMainboardRx = GPIO_NUM_44;
}  // namespace board
