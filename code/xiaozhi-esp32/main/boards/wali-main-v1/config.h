#ifndef WALI_MAIN_V1_CONFIG_H_
#define WALI_MAIN_V1_CONFIG_H_

#include <driver/gpio.h>
#include <esp_lcd_panel_io.h>

// Initialize TB6612 PWM and direction inputs low before any optional bench output.
// The assembled board's STBY is reported tied to 5 V. Do not drive GPIO17.
#define WALI_MOTOR_A_PWM GPIO_NUM_4
#define WALI_MOTOR_A_IN1 GPIO_NUM_5
#define WALI_MOTOR_A_IN2 GPIO_NUM_6
#define WALI_MOTOR_B_PWM GPIO_NUM_7
#define WALI_MOTOR_B_IN1 GPIO_NUM_15
#define WALI_MOTOR_B_IN2 GPIO_NUM_16

// PCM5102 DAC I2S input and INMP441 right-slot output (L/R tied to 3V3).
#define WALI_SPEAKER_BCLK GPIO_NUM_18
#define WALI_SPEAKER_LRCK GPIO_NUM_39
#define WALI_SPEAKER_DIN GPIO_NUM_40
#define WALI_MIC_SCK GPIO_NUM_41
#define WALI_MIC_WS GPIO_NUM_42
#define WALI_MIC_SD GPIO_NUM_2

// Mainboard U7: M_TX -> subboard RX, M_RX <- subboard TX. Verify subboard pins
// before flashing its UART test firmware.
#define WALI_SUBBOARD_TX GPIO_NUM_1
#define WALI_SUBBOARD_RX GPIO_NUM_47

// The photographed 7-pin ST7789 module has no CS header pin.
#define WALI_DISPLAY_CLK GPIO_NUM_12
#define WALI_DISPLAY_MOSI GPIO_NUM_11
#define WALI_DISPLAY_CS GPIO_NUM_NC
#define WALI_DISPLAY_DC GPIO_NUM_13
#define WALI_DISPLAY_RST GPIO_NUM_14
#define WALI_DISPLAY_BLK GPIO_NUM_21
#define WALI_DISPLAY_WIDTH 240
#define WALI_DISPLAY_HEIGHT 240

// Settings confirmed by the first display bring-up.
#define WALI_DISPLAY_SPI_MODE 3
#define WALI_DISPLAY_SPI_CLOCK_HZ (4 * 1000 * 1000)
#define WALI_DISPLAY_INVERT_COLOR true
#define WALI_DISPLAY_RGB_ORDER LCD_RGB_ELEMENT_ORDER_BGR
#define WALI_DISPLAY_DEFAULT_BRIGHTNESS 40
#define WALI_DISPLAY_IDLE_TIMEOUT_MS 60000
#define WALI_DISPLAY_IDLE_BRIGHTNESS 20
#define WALI_DISPLAY_OFFSET_X 0
#define WALI_DISPLAY_OFFSET_Y 0
#define WALI_DISPLAY_MIRROR_X false
#define WALI_DISPLAY_MIRROR_Y false
#define WALI_DISPLAY_SWAP_XY false
#define WALI_DISPLAY_BLK_INVERT false

// BOOT on the YD-ESP32-S3 development board.
#define WALI_BOOT_BUTTON GPIO_NUM_0

// Set to 1 only for local bench tests, then rebuild the mainboard firmware.
// Enables BOOT double/triple/long-press tests and periodic microphone peak logs.
#define WALI_ENABLE_BENCH_DIAGNOSTICS 0

// Supervised motor bench mode only. Keep at 0 in the normal firmware.
// When enabled, PWM runs continuously after boot, with no button action.
#define WALI_ENABLE_MOTOR_BENCH_TEST 0
#define WALI_MOTOR_BENCH_CHANNEL_MASK 3  // 1=A, 2=B, 3=A+B.
#define WALI_MOTOR_BENCH_DUTY_PERCENT 20

// LU9685 bench mode. Disabled in the normal firmware. Power-on only probes the
// I2C bus; it never sends a servo angle or a reset command automatically.
#define WALI_ENABLE_SERVO_BENCH_TEST 0
#define WALI_ENABLE_SERVO_WEB 1
#define WALI_ENABLE_MOTOR_WEB (!WALI_ENABLE_MOTOR_BENCH_TEST && !WALI_ENABLE_SERVO_BENCH_TEST)
// Position all calibrated CH0..CH8 after boot, including both arms.
#define WALI_SERVO_BOOT_INITIAL_POSITION 1
#define WALI_SERVO_BOOT_SELF_TEST 1
#define WALI_SERVO_BOOT_SELF_TEST_STEP_MS 50
#define WALI_SERVO_HOLD_TIMEOUT_MS 0  // Keeps PWM enabled until explicitly stopped.
#define WALI_SERVO_SDA GPIO_NUM_8
#define WALI_SERVO_SCL GPIO_NUM_9
#define WALI_SERVO_I2C_ADDRESS 0x00  // Only address ACKed by the assembled LU9685 bus.
#define WALI_SERVO_BENCH_CHANNEL 0
#define WALI_SERVO_BENCH_CENTER_DEGREES 90
#define WALI_SERVO_BENCH_STEP_DEGREES 1

#if WALI_ENABLE_SERVO_WEB && (WALI_ENABLE_SERVO_BENCH_TEST || WALI_ENABLE_MOTOR_BENCH_TEST)
#error "Servo web and actuator bench modes cannot be enabled together"
#endif

#if WALI_ENABLE_MOTOR_BENCH_TEST && WALI_ENABLE_BENCH_DIAGNOSTICS
#error "Motor bench and other bench diagnostics cannot be enabled together"
#endif

#if WALI_ENABLE_SERVO_BENCH_TEST && (WALI_ENABLE_MOTOR_BENCH_TEST || WALI_ENABLE_BENCH_DIAGNOSTICS)
#error "Servo bench cannot be enabled with other bench modes"
#endif

#endif  // WALI_MAIN_V1_CONFIG_H_
