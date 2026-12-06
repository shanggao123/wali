#include "mainboard/mainboard_comm.h"
#include "board/board_config.h"
#include "platform/wifi_network.h"
#include "../../../wali_uart_protocol.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/task.h"

namespace mainboard {
static const char* TAG = "WaliMainboard";
static QueueHandle_t eye_command_queue;
static uint32_t subboard_session;
static bool (*eye_available)(unsigned);

static void send_link_frame(uint8_t type, uint16_t seq, const uint8_t *payload,
                            uint16_t length) {
  uint8_t bytes[WALI_FRAME_MAX_SIZE];
  size_t count = wali_encode(bytes, sizeof(bytes), type, seq, payload, length);
  if (count == 0 ||
      uart_write_bytes(board::kMainboardUart, bytes, count) != (int)count) {
    ESP_LOGW(TAG, "UART write failed: type=%u seq=%u", type, seq);
  }
}

static void uart_link_task(void *arg) {
  (void)arg;
  wali_parser_t parser{};
  wali_frame_t frame{};
  uint32_t main_session = 0;
  bool has_main_session = false;
  uint16_t last_eye_seq = 0;
  uint8_t last_eye_payload[4] = {0};
  bool has_last_eye_seq = false;
  while (true) {
    uint8_t bytes[32];
    int count = uart_read_bytes(board::kMainboardUart, bytes, sizeof(bytes),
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
        const auto network = platform::GetNetworkStatus();
        uint8_t status[WALI_NET_STATUS_SIZE]{};
        wali_put_u32(status, subboard_session);
        unsigned a, b, c, d;
        char tail;
        if (network.connected &&
            sscanf(network.ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 &&
            a > 0 && a < 224 && b <= 255 && c <= 255 && d <= 255) {
          status[4] = WALI_NET_STA;
          status[5] = a; status[6] = b; status[7] = c; status[8] = d;
        } else if (network.recovery_ap) {
          status[4] = WALI_NET_AP;
          status[5] = 192; status[6] = 168; status[7] = 4; status[8] = 1;
        }
        send_link_frame(WALI_MSG_NET_STATUS, frame.seq, status, sizeof(status));
      } else if (frame.type == WALI_MSG_EYE_SET && frame.length == 4 &&
                 has_main_session) {
        uint8_t eye = frame.payload[0];
        uint8_t transition = frame.payload[1];
        uint16_t ttl_ms = wali_get_u16(frame.payload + 2);
        uint8_t status = WALI_ACK_BAD_REQUEST;
        if (eye != 0 && transition <= 1 && eye_available(eye)) {
          if (has_last_eye_seq && frame.seq == last_eye_seq &&
              memcmp(frame.payload, last_eye_payload,
                     sizeof(last_eye_payload)) == 0) {
            status = WALI_ACK_OK;
          } else {
            EyeCommand command{eye, ttl_ms};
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

void Start(QueueHandle_t queue, bool (*available)(unsigned)) {
  eye_command_queue = queue;
  eye_available = available;
  if (eye_command_queue == nullptr || eye_available == nullptr) abort();
  uart_config_t uart_config{};
  uart_config.baud_rate = 115200;
  uart_config.data_bits = UART_DATA_8_BITS;
  uart_config.parity = UART_PARITY_DISABLE;
  uart_config.stop_bits = UART_STOP_BITS_1;
  uart_config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  uart_config.source_clk = UART_SCLK_DEFAULT;
  ESP_ERROR_CHECK(uart_driver_install(board::kMainboardUart, 512, 0, 0, nullptr, 0));
  ESP_ERROR_CHECK(uart_param_config(board::kMainboardUart, &uart_config));
  ESP_ERROR_CHECK(uart_set_pin(board::kMainboardUart, board::kMainboardTx,
                               board::kMainboardRx, UART_PIN_NO_CHANGE,
                               UART_PIN_NO_CHANGE));
  subboard_session = esp_random();
  if (xTaskCreate(uart_link_task, "cam_uart_link", 3072, nullptr, 4, nullptr) !=
      pdPASS) {
    ESP_LOGE(TAG, "Failed to create UART probe task");
    abort();
  }
  ESP_LOGI(TAG, "Framed UART1 ready: TX=GPIO%d RX=GPIO%d, 115200 8N1",
           board::kMainboardTx, board::kMainboardRx);
}

}  // namespace mainboard
