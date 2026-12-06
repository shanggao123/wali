#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../wali_uart_protocol.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define LCD_HOST SPI2_HOST
#define LCD_MOSI GPIO_NUM_42
#define LCD_SCLK GPIO_NUM_41
#define LCD_DC GPIO_NUM_14
#define LCD_CS_LEFT GPIO_NUM_2
#define LCD_CS_RIGHT GPIO_NUM_21
#define LCD_WIDTH 240
#define LCD_HEIGHT 240
#define LCD_BUFFER_SIZE (LCD_WIDTH * LCD_HEIGHT * 2)
#define LCD_SPI_CLOCK_HZ (40 * 1000 * 1000)

// Carrier board U3 M_RX/M_TX appear to reach the camera module's U0TXD/U0RXD
// header pins. Confirm continuity on the assembled hardware before flashing.
#define MAINBOARD_UART UART_NUM_1
#define MAINBOARD_UART_TX GPIO_NUM_43
#define MAINBOARD_UART_RX GPIO_NUM_44

static const char *TAG = "round_lcd_eye_images";
static QueueHandle_t eye_command_queue;
static uint32_t subboard_session;

typedef struct {
  unsigned eye;
  uint16_t ttl_ms;
} eye_command_t;

#define DECLARE_ASSET(name)                                                    \
  extern const uint8_t name##_start[] asm("_binary_" #name "_rgb565_start");   \
  extern const uint8_t name##_end[] asm("_binary_" #name "_rgb565_end")

DECLARE_ASSET(pair_07_left);
DECLARE_ASSET(pair_07_right);
DECLARE_ASSET(pair_08_left);
DECLARE_ASSET(pair_08_right);
DECLARE_ASSET(pair_09_left);
DECLARE_ASSET(pair_09_right);
DECLARE_ASSET(pair_10_left);
DECLARE_ASSET(pair_10_right);

typedef struct {
  const char *name;
  const uint8_t *left;
  const uint8_t *left_end;
  const uint8_t *right;
  const uint8_t *right_end;
  uint32_t duration_ms;
} eye_pair_t;

static const eye_pair_t EYE_PAIRS[] = {
    {"IMAGE_07", pair_07_left_start, pair_07_left_end, pair_07_right_start,
     pair_07_right_end, 1800},
    {"IMAGE_08", pair_08_left_start, pair_08_left_end, pair_08_right_start,
     pair_08_right_end, 1800},
    {"IMAGE_09", pair_09_left_start, pair_09_left_end, pair_09_right_start,
     pair_09_right_end, 1800},
    {"IMAGE_10", pair_10_left_start, pair_10_left_end, pair_10_right_start,
     pair_10_right_end, 1800},
};

static bool color_transfer_done(esp_lcd_panel_io_handle_t io,
                                esp_lcd_panel_io_event_data_t *event,
                                void *user_ctx) {
  (void)io;
  (void)event;
  BaseType_t task_woken = pdFALSE;
  xSemaphoreGiveFromISR((SemaphoreHandle_t)user_ctx, &task_woken);
  return task_woken == pdTRUE;
}

static esp_lcd_panel_handle_t init_panel(int cs_gpio,
                                         SemaphoreHandle_t transfer_done) {
  const esp_lcd_panel_io_spi_config_t io_config = {
      .cs_gpio_num = cs_gpio,
      .dc_gpio_num = LCD_DC,
      .spi_mode = 0,
      .pclk_hz = LCD_SPI_CLOCK_HZ,
      .trans_queue_depth = 1,
      .on_color_trans_done = color_transfer_done,
      .user_ctx = transfer_done,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
  };
  esp_lcd_panel_io_handle_t io = NULL;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST,
                                           &io_config, &io));

  const esp_lcd_panel_dev_config_t panel_config = {
      .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
      .bits_per_pixel = 16,
      .reset_gpio_num = -1,
  };
  esp_lcd_panel_handle_t panel = NULL;
  ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(io, &panel_config, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  return panel;
}

static void send_frame(esp_lcd_panel_handle_t panel,
                       SemaphoreHandle_t transfer_done, const uint8_t *pixels) {
  ESP_ERROR_CHECK(
      esp_lcd_panel_draw_bitmap(panel, 0, 0, LCD_WIDTH, LCD_HEIGHT, pixels));
  if (xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
    ESP_LOGE(TAG, "LCD transfer timed out");
    abort();
  }
}

static void show_eye_pair(esp_lcd_panel_handle_t left_panel,
                          esp_lcd_panel_handle_t right_panel,
                          SemaphoreHandle_t transfer_done, uint8_t *dma_buffer,
                          const eye_pair_t *pair) {
  const size_t left_size = pair->left_end - pair->left;
  const size_t right_size = pair->right_end - pair->right;
  if (left_size != LCD_BUFFER_SIZE || right_size != LCD_BUFFER_SIZE) {
    ESP_LOGE(TAG, "%s image size mismatch: left=%u right=%u", pair->name,
             (unsigned)left_size, (unsigned)right_size);
    abort();
  }

  // The two displays are mounted opposite to the connector naming, so swap
  // the image sides here to preserve the expression's left/right geometry.
  memcpy(dma_buffer, pair->right, LCD_BUFFER_SIZE);
  send_frame(left_panel, transfer_done, dma_buffer);
  memcpy(dma_buffer, pair->left, LCD_BUFFER_SIZE);
  send_frame(right_panel, transfer_done, dma_buffer);
}

static void send_link_frame(uint8_t type, uint16_t seq, const uint8_t *payload,
                            uint16_t length) {
  uint8_t bytes[WALI_FRAME_MAX_SIZE];
  size_t count = wali_encode(bytes, sizeof(bytes), type, seq, payload, length);
  if (count == 0 ||
      uart_write_bytes(MAINBOARD_UART, bytes, count) != (int)count) {
    ESP_LOGW(TAG, "UART write failed: type=%u seq=%u", type, seq);
  }
}

static void uart_link_task(void *arg) {
  (void)arg;
  wali_parser_t parser = {0};
  wali_frame_t frame = {0};
  uint32_t main_session = 0;
  bool has_main_session = false;
  uint16_t last_eye_seq = 0;
  uint8_t last_eye_payload[4] = {0};
  bool has_last_eye_seq = false;
  while (true) {
    uint8_t bytes[32];
    int count = uart_read_bytes(MAINBOARD_UART, bytes, sizeof(bytes),
                                pdMS_TO_TICKS(20));
    for (int i = 0; i < count; ++i) {
      if (!wali_parser_feed(&parser, bytes[i], &frame)) {
        continue;
      }
      if (frame.type == WALI_MSG_HEARTBEAT && frame.length == 4) {
        uint32_t session = wali_get_u32(frame.payload);
        if (!has_main_session || session != main_session) {
          main_session = session;
          has_main_session = true;
          has_last_eye_seq = false;
          ESP_LOGI(TAG, "Mainboard session=%08lx", (unsigned long)session);
        }
        uint8_t reply[4];
        wali_put_u32(reply, subboard_session);
        send_link_frame(WALI_MSG_HEARTBEAT_ACK, frame.seq, reply,
                        sizeof(reply));
      } else if (frame.type == WALI_MSG_EYE_SET && frame.length == 4 &&
                 has_main_session) {
        uint8_t eye = frame.payload[0];
        uint8_t transition = frame.payload[1];
        uint16_t ttl_ms = wali_get_u16(frame.payload + 2);
        uint8_t status = WALI_ACK_BAD_REQUEST;
        if (eye >= 7 && eye <= 10 && transition <= 1) {
          if (has_last_eye_seq && frame.seq == last_eye_seq &&
              memcmp(frame.payload, last_eye_payload,
                     sizeof(last_eye_payload)) == 0) {
            status = WALI_ACK_OK;
          } else {
            eye_command_t command = {.eye = eye, .ttl_ms = ttl_ms};
            if (xQueueOverwrite(eye_command_queue, &command) == pdPASS) {
              last_eye_seq = frame.seq;
              memcpy(last_eye_payload, frame.payload, sizeof(last_eye_payload));
              has_last_eye_seq = true;
              status = WALI_ACK_OK;
              ESP_LOGI(TAG, "EYE_SET IMAGE_%02u accepted, seq=%u", eye,
                       frame.seq);
            }
          }
        }
        uint8_t reply[] = {WALI_MSG_EYE_SET, status, eye};
        send_link_frame(WALI_MSG_ACK, frame.seq, reply, sizeof(reply));
      }
    }
  }
}

static void init_uart_link(void) {
  eye_command_queue = xQueueCreate(1, sizeof(eye_command_t));
  if (eye_command_queue == NULL) {
    ESP_LOGE(TAG, "Failed to create eye command queue");
    abort();
  }
  uart_config_t uart_config = {
      .baud_rate = 115200,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };
  ESP_ERROR_CHECK(uart_driver_install(MAINBOARD_UART, 512, 0, 0, NULL, 0));
  ESP_ERROR_CHECK(uart_param_config(MAINBOARD_UART, &uart_config));
  ESP_ERROR_CHECK(uart_set_pin(MAINBOARD_UART, MAINBOARD_UART_TX,
                               MAINBOARD_UART_RX, UART_PIN_NO_CHANGE,
                               UART_PIN_NO_CHANGE));
  subboard_session = esp_random();
  if (xTaskCreate(uart_link_task, "cam_uart_link", 3072, NULL, 4, NULL) !=
      pdPASS) {
    ESP_LOGE(TAG, "Failed to create UART probe task");
    abort();
  }
  ESP_LOGI(TAG, "Framed UART1 ready: TX=GPIO%d RX=GPIO%d, 115200 8N1",
           MAINBOARD_UART_TX, MAINBOARD_UART_RX);
}

void app_main(void) {
  init_uart_link();
  SemaphoreHandle_t transfer_done = xSemaphoreCreateBinary();
  if (transfer_done == NULL) {
    ESP_LOGE(TAG, "Cannot create LCD transfer semaphore");
    abort();
  }

  const spi_bus_config_t bus_config = {
      .mosi_io_num = LCD_MOSI,
      .miso_io_num = -1,
      .sclk_io_num = LCD_SCLK,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .max_transfer_sz = LCD_BUFFER_SIZE,
  };
  ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO));

  esp_lcd_panel_handle_t left_panel = init_panel(LCD_CS_LEFT, transfer_done);
  esp_lcd_panel_handle_t right_panel = init_panel(LCD_CS_RIGHT, transfer_done);

  uint8_t *dma_buffer =
      heap_caps_malloc(LCD_BUFFER_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (dma_buffer == NULL) {
    ESP_LOGE(TAG, "Cannot allocate LCD DMA buffer");
    abort();
  }

  const size_t pair_count = sizeof(EYE_PAIRS) / sizeof(EYE_PAIRS[0]);
  ESP_LOGI(TAG, "Image eye demo: left CS=%d right CS=%d, SPI=%d MHz, pairs=%u",
           LCD_CS_LEFT, LCD_CS_RIGHT, LCD_SPI_CLOCK_HZ / 1000000,
           (unsigned)pair_count);

  size_t demo_index = 0;
  int selected_index = -1;
  uint32_t selected_deadline_ms = 0;
  while (true) {
    size_t index = selected_index >= 0 ? (size_t)selected_index : demo_index;
    show_eye_pair(left_panel, right_panel, transfer_done, dma_buffer,
                  &EYE_PAIRS[index]);
    ESP_LOGI(TAG, "Image expression: %s", EYE_PAIRS[index].name);

    eye_command_t command;
    TickType_t wait = pdMS_TO_TICKS(EYE_PAIRS[index].duration_ms);
    if (selected_index >= 0) {
      if (selected_deadline_ms == 0) {
        wait = portMAX_DELAY;
      } else {
        uint32_t now = esp_log_timestamp();
        wait = now >= selected_deadline_ms
                   ? 0
                   : pdMS_TO_TICKS(selected_deadline_ms - now);
      }
    }
    if (xQueueReceive(eye_command_queue, &command, wait) == pdTRUE) {
      selected_index = (int)command.eye - 7;
      selected_deadline_ms =
          command.ttl_ms == 0 ? 0 : esp_log_timestamp() + command.ttl_ms;
    } else {
      if (selected_index >= 0) {
        selected_index = -1;
      } else {
        demo_index = (demo_index + 1) % pair_count;
      }
    }
  }
}
