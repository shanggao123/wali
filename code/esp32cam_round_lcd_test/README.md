# ESP32-S3-CAM：瓦力副板固件

副板已新增连接外部 Wi-Fi 的网页配网与局域网 OTA；首次迁移、访问地址和断线恢复见 [LAN_UPDATE.md](LAN_UPDATE.md)。

资源网页下发、固件 OTA 及首次串口迁移步骤见
[SUBBOARD_DEVELOPMENT.md](SUBBOARD_DEVELOPMENT.md)。
现有双眼显示和主板 UART 通信已拆成 C++ 模块；本地网页已接入，
MQTT/HTTPS 平台和摄像头仍未接入。下面保留原测试工程的硬件记录。

这是独立的 **ESP-IDF** 工程，已使用 ESP-IDF 6.1 和 GC9A01 组件 2.0.4 编译通过。CN1 和 CN2 两块 240×240 圆屏分别作为左右眼，共用 SPI 总线并使用独立片选。程序以 40 MHz SPI 循环显示 `7.png` 中的四组双眼表情。

工程按开发板实际的 16 MB Flash 配置，采用两份 3 MB 应用分区和两份
2 MB 眼睛资源分区。八张原始左右眼图片仍以 RGB565 大端格式嵌入固件
作为回退素材，每张大小为 115200 字节。

## 在 VS Code 中运行

1. 使用“文件 → 打开文件夹”打开本目录 `D:\work\wali\code\esp32cam_round_lcd_test`。
2. 打开命令面板，运行 `ESP-IDF: Set Espressif Device Target`，选择 `esp32s3`。
3. 运行 `ESP-IDF: Select Port to Use`，选择插入开发板后新出现的 COM 口。
4. 运行 `ESP-IDF: Build, Flash and Start a Monitor on Your Device`。首次编译会由组件管理器下载 GC9A01 驱动。若烧录不能自动进入下载模式，可按住 BOOT、点按 RST/EN、松开 BOOT，再执行烧录。

程序运行后，监视器会打印当前图片编号，例如 `Image expression: IMAGE_07`。按 `Ctrl+]` 退出监视器。

## 接线依据

| 信号 | ESP32-S3 引脚 | 底板屏幕座 |
| --- | ---: | --- |
| MOSI | GPIO42 | CN1、CN2 的 4 脚 |
| SCLK | GPIO41 | CN1、CN2 的 5 脚 |
| DC | GPIO14 | CN1、CN2 的 3 脚 |
| 左屏片选 CSL | GPIO2 | CN1 的 2 脚 |
| 右屏片选 CSR | GPIO21 | CN2 的 2 脚 |
| RST | ESP32 的 EN | CN1、CN2 的 1 脚 |
| 电源 | 3.3V、GND | CN1、CN2 的 6、7 脚 |

GPIO 对应关系是按开发板与底板原理图的预期对插方向推得的。给组装好的板子通电前，请用万用表确认 5V、3.3V 和 GND 没有对错位置。圆屏驱动芯片已确认为 GC9A01；本例按 240×240 分辨率配置。

屏幕 RST 与 ESP32 EN 共网，所以程序将 `reset_gpio_num` 设为 `-1`，
通过 SPI 命令分别软件复位两块屏幕。目前副板不使用摄像头或 SD 卡；
本地 Wi-Fi AP、网页、主板串口已启用。

七张原始素材位于 `assets/original_pairs`。其中前六张各包含一组双眼，`7.png` 是 4 列 × 2 行网格，按每行相邻两格拆成第 7～10 组表情。运行 `python tools/prepare_eye_assets.py` 可重新生成精确裁切预览和固件使用的 RGB565 文件。
## 主板 UART 通信

副板 UART1 使用 TX=GPIO43、RX=GPIO44，115200 8N1。主板 U7 使用
TX=GPIO1、RX=GPIO47，TX/RX 交叉连接并共地。5V 只用于供电，UART
信号为 3.3V。共用的 CRC16 帧格式见 [UART 协议](../wali-uart-protocol.md)。
串口协议保持不变。更换分区表后的固件须按开发说明首次通过串口迁移，
之后才能从网页上传图片资源或应用固件。
