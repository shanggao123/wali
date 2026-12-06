#include "eye/eye_player.h"
#include "board/board_config.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_gc9a01.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "eye/rotate_rgb565.h"
#include "eye/sharingan_catalog.h"
#include "eye/sharingan_morph.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace eye {
static const char *TAG = "WaliEyePlayer";
static SemaphoreHandle_t transfer_done;
static esp_lcd_panel_handle_t left_panel;
static esp_lcd_panel_handle_t right_panel;
static uint8_t *dma_buffer;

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

class EmbeddedAssetStore final : public storage::EyeAssetStore {
public:
  bool LoadPair(unsigned image_id, storage::EyePair *result) override {
    if (result == nullptr || image_id < kFirstImage || image_id > kLastImage)
      return false;
    const eye_pair_t &pair = EYE_PAIRS[image_id - kFirstImage];
    const size_t left_size = pair.left_end - pair.left;
    const size_t right_size = pair.right_end - pair.right;
    if (left_size != board::kLcdBufferSize || right_size != left_size)
      return false;
    *result = {pair.left, pair.right, left_size, 0};
    return true;
  }
  void ReleasePair(const storage::EyePair &) override {}
  size_t ListIds(uint8_t *out, size_t capacity) const override {
    if (out == nullptr)
      return 0;
    const size_t count =
        std::min<size_t>(kLastImage - kFirstImage + 1, capacity);
    for (size_t i = 0; i < count; ++i)
      out[i] = kFirstImage + i;
    return count;
  }
};
static EmbeddedAssetStore embedded_store;
static storage::EyeAssetStore *active_store = &embedded_store;

void SetAssetStore(storage::EyeAssetStore *store) {
  active_store = store == nullptr ? &embedded_store : store;
}

static bool color_transfer_done(esp_lcd_panel_io_handle_t io,
                                esp_lcd_panel_io_event_data_t *event,
                                void *user_ctx) {
  (void)io;
  (void)event;
  BaseType_t task_woken = pdFALSE;
  xSemaphoreGiveFromISR((SemaphoreHandle_t)user_ctx, &task_woken);
  return task_woken == pdTRUE;
}

static esp_lcd_panel_handle_t init_panel(gpio_num_t cs_gpio,
                                         SemaphoreHandle_t transfer_done) {
  esp_lcd_panel_io_spi_config_t io_config{};
  io_config.cs_gpio_num = cs_gpio;
  io_config.dc_gpio_num = board::kLcdDc;
  io_config.spi_mode = 0;
  io_config.pclk_hz = board::kLcdSpiClockHz;
  io_config.trans_queue_depth = 1;
  io_config.on_color_trans_done = color_transfer_done;
  io_config.user_ctx = transfer_done;
  io_config.lcd_cmd_bits = 8;
  io_config.lcd_param_bits = 8;
  esp_lcd_panel_io_handle_t io = nullptr;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
      (esp_lcd_spi_bus_handle_t)board::kLcdHost, &io_config, &io));

  esp_lcd_panel_dev_config_t panel_config{};
  panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
  panel_config.bits_per_pixel = 16;
  panel_config.reset_gpio_num = static_cast<gpio_num_t>(-1);
  esp_lcd_panel_handle_t panel = nullptr;
  ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(io, &panel_config, &panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
  ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
  return panel;
}

static void send_frame(esp_lcd_panel_handle_t panel,
                       SemaphoreHandle_t transfer_done, const uint8_t *pixels) {
  ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, 0, board::kLcdWidth,
                                            board::kLcdHeight, pixels));
  if (xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
    ESP_LOGE(TAG, "LCD transfer timed out");
    abort();
  }
}

static void show_eye_pair(esp_lcd_panel_handle_t left_panel,
                          esp_lcd_panel_handle_t right_panel,
                          SemaphoreHandle_t transfer_done, uint8_t *dma_buffer,
                          const storage::EyePair &pair) {
  // The two displays are mounted opposite to the connector naming, so swap
  // the image sides here to preserve the expression's left/right geometry.
  memcpy(dma_buffer, pair.right_rgb565, board::kLcdBufferSize);
  send_frame(left_panel, transfer_done, dma_buffer);
  memcpy(dma_buffer, pair.left_rgb565, board::kLcdBufferSize);
  send_frame(right_panel, transfer_done, dma_buffer);
}

void InitPlayer() {
  transfer_done = xSemaphoreCreateBinary();
  if (transfer_done == nullptr) {
    ESP_LOGE(TAG, "Cannot create LCD transfer semaphore");
    abort();
  }

  spi_bus_config_t bus_config{};
  bus_config.mosi_io_num = board::kLcdMosi;
  bus_config.miso_io_num = -1;
  bus_config.sclk_io_num = board::kLcdSclk;
  bus_config.quadwp_io_num = -1;
  bus_config.quadhd_io_num = -1;
  bus_config.max_transfer_sz = board::kLcdBufferSize;
  ESP_ERROR_CHECK(
      spi_bus_initialize(board::kLcdHost, &bus_config, SPI_DMA_CH_AUTO));

  left_panel = init_panel(board::kLcdCsLeft, transfer_done);
  right_panel = init_panel(board::kLcdCsRight, transfer_done);

  dma_buffer = static_cast<uint8_t *>(heap_caps_malloc(
      board::kLcdBufferSize, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (dma_buffer == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate LCD DMA buffer");
    abort();
  }

  ESP_LOGI(TAG, "Dual GC9A01 ready: left CS=%d right CS=%d", board::kLcdCsLeft,
           board::kLcdCsRight);
}

static bool ShowPairFrame(unsigned image_id, unsigned degrees, bool rotate) {
  storage::EyePair pair{};
  storage::EyeAssetStore *source = active_store;
  const bool loaded = source->LoadPair(image_id, &pair);
  if (!loaded || pair.bytes_per_eye != board::kLcdBufferSize ||
      pair.left_rgb565 == nullptr || pair.right_rgb565 == nullptr) {
    if (loaded && source != &embedded_store)
      source->ReleasePair(pair);
    source = &embedded_store;
    if (!source->LoadPair(image_id, &pair)) {
      ESP_LOGE(TAG, "No valid asset for IMAGE_%02u", image_id);
      return false;
    }
  }
  if (rotate) {
    RotateRgb565(pair.right_rgb565, dma_buffer, board::kLcdWidth,
                 board::kLcdHeight, degrees);
    send_frame(left_panel, transfer_done, dma_buffer);
    RotateRgb565(pair.left_rgb565, dma_buffer, board::kLcdWidth,
                 board::kLcdHeight, degrees);
    send_frame(right_panel, transfer_done, dma_buffer);
  } else {
    show_eye_pair(left_panel, right_panel, transfer_done, dma_buffer, pair);
  }
  source->ReleasePair(pair);
  if (!rotate)
    ESP_LOGI(TAG, "Image expression: IMAGE_%02u, asset version=%lu", image_id,
             static_cast<unsigned long>(pair.version));
  return true;
}

bool ShowPair(unsigned image_id) { return ShowPairFrame(image_id, 0, false); }
bool ShowRotatedPair(unsigned image_id, unsigned degrees) {
  return ShowPairFrame(image_id, degrees, true);
}

extern const uint8_t
    sharingan_fields[] asm("_binary_sharingan_fields_bin_start");
extern const uint8_t
    sharingan_background[] asm("_binary_sharingan_background_bin_start");
bool ShowSharinganMorph(unsigned stage, unsigned next, unsigned progress,
                        unsigned degrees) {
  if (stage < kFirstSharingan || stage > kLastSharingan ||
      next < kFirstSharingan || next > kLastSharingan)
    return false;
  const size_t pixels = board::kLcdWidth * board::kLcdHeight;
  RenderSharinganMorph(
      dma_buffer, sharingan_background,
      reinterpret_cast<const int8_t *>(sharingan_fields +
                                       (stage - kFirstSharingan) * pixels),
      reinterpret_cast<const int8_t *>(sharingan_fields +
                                       (next - kFirstSharingan) * pixels),
      board::kLcdWidth, board::kLcdHeight, progress, degrees);
  send_frame(left_panel, transfer_done, dma_buffer);
  send_frame(right_panel, transfer_done, dma_buffer);
  return true;
}

bool IsAvailable(unsigned image_id) {
  if (image_id == 0 || image_id > 255)
    return false;
  storage::EyePair pair{};
  if (active_store->LoadPair(image_id, &pair)) {
    active_store->ReleasePair(pair);
    return true;
  }
  return embedded_store.LoadPair(image_id, &pair);
}

size_t ListAvailable(uint8_t *out, size_t capacity) {
  if (out == nullptr || capacity == 0)
    return 0;
  size_t count = active_store->ListIds(out, capacity);
  uint8_t fallback[4]{};
  const size_t fallback_count =
      embedded_store.ListIds(fallback, sizeof(fallback));
  for (size_t i = 0; i < fallback_count && count < capacity; ++i) {
    if (std::find(out, out + count, fallback[i]) == out + count)
      out[count++] = fallback[i];
  }
  std::sort(out, out + count);
  return count;
}

const char *Name(unsigned image_id) {
  return image_id >= kFirstImage && image_id <= kLastImage
             ? EYE_PAIRS[image_id - kFirstImage].name
             : "INVALID";
}
} // namespace eye
