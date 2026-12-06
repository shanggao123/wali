# 瓦力主板 ESP32-S3 × 小智 AI 开发指导文档

> 基线：2026-09-20 的《ESP32主板.pdf》原理图、`wali.md` 和《瓦力副板 ESP32-S3-CAM 程序框架总结》。本文按当前原理图的**网络标签**规划；打板前仍需完成第 3 节的硬件核对。项目依赖小智 AI 开源固件，实际 API 与构建配置以选定的仓库提交为准。

## 1. 主板定位与目标

主板是瓦力的**语音交互入口和机器人控制中心**：ESP32-S3-N16R8 运行小智 AI 固件，连接 INMP441 麦克风、GY-PCM5102 DAC、PAM8406 功放、1.3 寸 SPI 主屏，并管理双路电机、LU9685 舵机板以及与 ESP32-S3-CAM 副板的 UART。副板继续负责双眼动画、摄像头和它自己的平台通信。

第一版目标：说话 → 小智识别意图 → 调用主板注册的 MCP 工具 → 主板校验后执行一个**有时长上限的动作** → 回报执行结果；普通聊天与语音播放不依赖动作控制是否可用。主板只向副板发送表情等高层请求；副板选择素材并完成过渡播放。

## 2. 系统职责和控制链

```text
用户语音 → INMP441 → 小智音频/联网/对话 → 设备端 MCP 工具
                                         ↓
                                 RobotCommandGateway
                                         ↓
                             权限与参数校验 / 状态仲裁
                                         ↓
                         MotionController / ServoController
                                         ↓
                              TB6612 / LU9685

小智状态与机器人事件 → UIStateAdapter → 主屏
机器人表情事件       → SubboardLink  → 副板 EyeManager → 双眼
副板状态/拍照结果    → SubboardLink  → 主板状态机
```

小智固件负责 Wi-Fi 配网、对话链路、Opus 音频、唤醒/语音状态和 MCP 设备能力；主板业务模块负责动作、状态、安全和硬件。**MCP 回调只校验并提交命令，不在网络回调里直接长时间驱动电机或等待舵机。** 主板不重复实现一套语音服务器，也不通过副板转发自己的小智音频流。

## 3. 当前原理图基线与打板前待核对项

下表是当前 PDF 的**实际网络标签**，不是早先对话中的建议分配。U1 的数字是该原理图符号脚号；J1/J2 是所购模块的两排排针编号，不能混用。

| 功能 | 当前 U1 引脚 / GPIO | 当前网络或器件 |
|---|---|---|
| 电机 A | 4/GPIO4、5/GPIO5、6/GPIO6 | PWMA、AIN1、AIN2 |
| 电机 B | 7/GPIO7、8/GPIO15、9/GPIO16 | PWMB、BIN1、BIN2 |
| 电机使能 | 10/GPIO17 | STBY |
| 舵机板 I²C | 12/GPIO8、15/GPIO9 | SDA、SCL |
| PCM5102 输出 | 11/GPIO18、36/GPIO39、37/GPIO40 | BCK、LCK/LRCK、DIN |
| INMP441 输入 | 38/GPIO41、39/GPIO42、40/GPIO2 | SCK、WS、SD |
| 主屏 SPI | 18/GPIO12、17/GPIO11、16/GPIO10 | SCL/SCK、SDA/MOSI、CS |
| 主屏控制 | 19/GPIO13、20/GPIO14、27/GPIO21 | DC、RST、BLK |
| 副板 UART | 41/GPIO1、28/GPIO47 | M_TX、M_RX |
| 默认串口 | 43/TXD、42/RXD | 留给模块下载/调试方案核查 |

**必须在 PCB 定稿前核对：**

1. PDF 中 TB6612 的 `VCC` 标成 **5V**，ESP32 控制输出为 3.3V。核对所购驱动板输入高电平门限；如不满足裕量，逻辑 VCC 改用兼容的 3.3V 方案。`VM=12V` 还需核对电池满电电压、电机额定电压和实测堵转电流是否落在驱动及电机允许范围内。不能仅依据“12V 电池”判断安全。
2. LU9685 的 `V+` 和 `DVCC` 在这版图上**都标为 5V**。确认模块实际丝印/规格、舵机总启动电流与降压器容量；舵机动力分支要有独立的电流路径和去耦。别从 ESP32 排针给舵机供电。所有设备共地。
3. U1 的 `3V3` 两脚、5V 输入、RST/CHIP_PU、BOOT、USB/UART 下载通道、去耦、屏幕背光极性均要按所购模块的真实原理图核对。PDF 只显示部分电源/使能连接，不代表其它脚可以悬空。
4. GY-PCM5102 的 SCK/MCLK 在 PDF 中未接；若你买的板子已按其配置把 SCK 接地并启用芯片内部 PLL，可采用 BCK/LRCK/DIN 三线模式。核对跳线焊盘 `FMT/XSMT/DEMP/FLT` 的实物状态和音频格式，别把屏幕的 `SCL/SCK` 当成 DAC 的 SCK。PCM5102 的模拟输出接 PAM8406 输入，功放桥接输出负端不可接地。
5. 两只 INMP441 在 PDF 中共用 SCK/WS/SD；**只有把两只麦克风的 L/R 选择脚分别固定为左右声道，且对应模块允许共用 SD，才能这样接**。若都是同一声道，会在数据线上冲突。若目标仅单麦，先装一只并测试；录音帧格式和小智音频驱动也要按实际单双声道配置。
6. PDF 目前没有展示避障、编码器、急停按键和电流检测。这些功能不能在软件中假定存在；第一版仅实现限速、限时、掉线停止及手动停止。物理急停/避障需求需增补硬件。

## 4. 软件基线与仓库组织

以 `78/xiaozhi-esp32` 的一个**固定提交或版本标签**建分支，记录上游版本、ESP-IDF 版本及构建配置。当前上游 README 对新代码要求 ESP-IDF 6.0.1 起，并推荐 6.1；以后升级时重新检查其版本要求。上游自定义开发板指南要求建立独立板型与 `config.json`，以免 OTA 误将其它板型的固件刷到本板。

```text
xiaozhi-esp32/
├── main/boards/wali-main-v1/
│   ├── wali_main_board.cc     # 上游 Board/WifiBoard 对接、硬件初始化
│   ├── config.h               # 本表 GPIO、屏幕和音频参数
│   ├── config.json            # 独立板型 / 构建变体 / OTA 标识
│   └── README.md              # PCB 版本、实际模块、刷机方式
├── main/wali/
│   ├── robot_command_gateway.*
│   ├── robot_state.*
│   ├── motion_controller.*
│   ├── servo_controller.*
│   ├── subboard_link.*
│   ├── subboard_protocol.*
│   ├── ui_state_adapter.*
│   └── fault_monitor.*
└── docs/wali/
    ├── pinmap.md
    ├── uart-protocol.md
    └── bringup-checklist.md
```

遵循当时上游的板型注册与构建机制（`main/boards/...`、`main/CMakeLists.txt`/Kconfig 及 `scripts/build.py`），不要把业务代码散写在小智 `application`、音频或协议底层。`Board` 层仅组装驱动并注册工具。音频适配先参考上游 `NoAudioCodec` 一类直连 I²S 实现，再按本板**输入和输出时钟分离**的接线验证：输出 BCK=GPIO18、LRCK=GPIO39、DOUT=GPIO40；输入 SCK=GPIO41、WS=GPIO42、DIN=GPIO2。不得套用“麦克风与 DAC 共用 BCLK/WS”的旧引脚建议。

## 5. 模块接口与数据流

| 模块 | 唯一职责 | 公开接口示例 |
|---|---|---|
| `MotionController` | 两电机 PWM/方向、斜坡、定时停止、STBY | `Move(v, turn, duration_ms)`、`Stop()` |
| `ServoController` | LU9685 初始化、通道映射、动作片段 | `RunPose(pose_id)`、`Neutral()` |
| `RobotState` | 当前模式、运动状态、故障、控制源与时间戳 | `Snapshot()`、`Transition()` |
| `RobotCommandGateway` | 校验来源/参数、仲裁、投递队列、回执 | `Submit(Command)` |
| `SubboardLink` | UART 帧、ACK、心跳、超时、重连 | `SetExpression(name, transition)` |
| `UIStateAdapter` | 小智听/想/说状态投射到主屏与副板 | `OnAssistantState(...)` |
| `FaultMonitor` | 看门狗、掉线、欠压等已具备的故障输入 | `Trip(reason)`、`Clear(...)` |

FreeRTOS 中让电机控制任务独占 TB6612、舵机任务独占 LU9685、UART 任务独占串口；各入口通过有界命令队列传递。显示与网络低优先级，不得阻塞停止动作。状态写入集中管理，避免 MCP、按键、UART 同时改 PWM。

## 6. 小智 AI 控制接入：设备端 MCP

在自定义板型的工具初始化处注册**少量语义清楚的工具**，由 Gateway 转换为动作。小智官方 MCP 文档使用 `McpServer::AddTool` 注册普通工具，`AddUserOnlyTool` 用于需要用户侧明确发起的管理动作；函数签名与属性类型依选定上游提交实现。

| MCP 工具建议 | 参数 | Gateway 行为 |
|---|---|---|
| `self.wali.get_status` | 无 | 返回运动、连接、故障、版本 |
| `self.wali.move` | `direction`、`speed`、`duration_ms` | 范围校验、限时运动，到时自动停止 |
| `self.wali.stop` | 无 | 最高优先级，立即清空待执行运动命令 |
| `self.wali.pose` | `pose` | 仅允许 `wave`、`look_left`、`look_right` 等白名单动作 |
| `self.wali.set_expression` | `expression` | 发副板请求；副板决定动画过渡 |

首版推荐 `speed=0..30`（相对档位，实际 PWM 经台架标定），`duration_ms=100..1500`，并限制重复调用频率；这些是**首版软件策略**，不是电机硬件额定值。返回 `accepted` 表示已入队，执行完成/失败要通过状态或事件反馈，不能把“收到命令”说成“动作成功”。缺少障碍传感器时，语音前进只适用于人在场的开阔测试区域；不要实现无限时运动、自动跟随或绕障声称。

伪代码（按上游当前 API 补全）：

```cpp
mcp.AddTool("self.wali.move", "Move Wali briefly at a limited speed",
            move_properties, [&](const PropertyList& args) -> ReturnValue {
  auto cmd = ParseAndClampMove(args);
  auto result = RobotCommandGateway::Get().Submit(cmd);
  return result.ToJson(); // 只做短操作；电机动作由独立任务执行
});
```

控制优先级：**物理急停（如果装有）/故障停机 > 本地 Stop > 远程或语音 Stop > 本地人工控制 > AI 动作 > 默认待机**。新运动命令替换旧命令前先安全停机；TTS 播报并不延长动作时限。服务器断线、任务卡住、心跳丢失或命令过期时，电机停止并撤销动作队列。舵机超时回中位须按机构机械限位设置。

## 7. 主副板 UART 协议

当前 PDF 中主板 4P 接口 U7：`1=5V, 2=GND, 3=M_TX(GPIO1), 4=M_RX(GPIO47)`。线缆接法必须按**端到端信号方向**核查：主板 TX → 副板 RX；主板 RX ← 副板 TX；逻辑为 3.3V UART，5V 只是供电。保留 U0TXD/U0RXD 供下载与日志，避免启动日志变成副板命令。

双方共用一份 `uart-protocol.md` 与版本号。建议帧格式：`magic(2) | version(1) | type(1) | seq(2) | length(2) | payload(N) | crc16(2)`；多字节字段统一小端，长度设上限，接收侧按 CRC、长度、版本拒绝坏帧。协议层先用 UART；副板文档提到 UART/SPI 可选，本项目 4P 硬件已选择 UART。

| 方向 | 消息 | 作用 |
|---|---|---|
| 主 → 副 | `HELLO`、`HEARTBEAT` | 版本协商与在线检测 |
| 主 → 副 | `EYE_SET {name, transition, ttl_ms}` | 高层表情命令，不传图片帧 |
| 主 → 副 | `STATE_UPDATE {assistant, robot}` | 可选状态显示 |
| 主 → 副 | `CAMERA_CAPTURE {request_id}` | 可选触发拍照，不走 UART 传 JPEG |
| 副 → 主 | `ACK {seq, status}` | 去重和确认 |
| 副 → 主 | `SUB_STATUS`、`CAMERA_RESULT` | 副板网络/摄像头/眼睛状态及结果 |

`EYE_SET` 示例逻辑体：`{"name":"happy","transition":true,"ttl_ms":3000}`。UART 重传只作用于幂等请求，按 `seq` 去重。心跳间隔和断线阈值先配置为 1 秒与 3 秒并实测调整；副板掉线时主板保持聊天及基础运动能力，主屏报告副板离线。若未来需要向小智发起视觉问答，应另行设计**副板上传图片后的引用和后端能力**；这不是把副板相机等同于上游“板载摄像头 MCP 工具”。

## 8. 音频与主屏

音频链路：`INMP441 → I²S RX → 小智编码/上传`；`小智 TTS → I²S TX → PCM5102 → PAM8406 → 喇叭`。当前输入输出使用不同 BCLK/WS，先以录音回放和 1 kHz/语音播报实测驱动可否支持这两组时钟；如果选定上游音频封装不能表达分离时钟，就在板级音频适配层实现，不要为了复用示例强行改错 GPIO。检查麦克风左右通道、采样率、DMA 缓冲及回声串入；第一版先以单麦半双工对话验收，AEC/全双工后置。

主屏只显示主板信息：网络连接、配网/激活、正在听、正在思考、正在说、动作状态与故障。双眼表情由副板播放；主板状态 `speaking` 可映射为眼睛活跃状态，但遇到显式情绪命令时按状态优先级处理。屏幕实际驱动芯片、分辨率、BLK 高低有效、颜色顺序须实测后落进 `config.h`。

## 9. 配置、日志与升级

主板 NVS 保存 Wi-Fi/小智设备配置、机器人参数版本、电机校准、舵机安全角与主副板协议版本。硬件脚位常量编译期固定；用户可调整的速度上限只能在硬件安全界限内收紧。日志记录命令来源、序号、拒绝原因、执行起止和故障；不要记录音频凭据。主板与副板拥有**各自固件版本和独立 OTA**，任何一方升级前停止运动；升级失败后验证回滚。主板的上游 OTA 板型标识必须独立且匹配本 PCB 修订。双眼资源更新继续由副板管理，主板不保存眼睛素材。

## 10. 分阶段开发进程与验收

| 版本 | 开发内容 | 可验收结果 |
|---|---|---|
| V0.1 板卡点亮 | 锁定小智提交；新建 `wali-main-v1` 板型；电源、下载/日志、GPIO 与主屏 | 上电不异常发热；刷机/日志稳定；屏幕显示状态 |
| V0.2 音频对话 | 单麦 I²S、DAC/功放、Wi-Fi 配网、小智连接与对话 | 能唤醒/收听、回答并播报；无明显破音和持续重启 |
| V0.3 本地执行器 | TB6612 双路、LU9685、限速限时、状态机与故障停止 | 台架上左/右轮方向正确，超时自动停；舵机不撞限位 |
| V0.4 副板联调 | UART 帧、心跳、表情 ACK、断线恢复 | 主板能发 `happy`，副板完成过渡；副板拔线可检测 |
| V0.5 小智 MCP | 状态、短时移动、停止、姿态、表情工具 | 口令调用对应工具；越界/重复命令被拒；Stop 可抢占 |
| V0.6 整机验证 | 同时说话/显示/动作；长时间运行；掉电/断网；真实负载 | 音频不中断，控制超时停机，重启安全默认态 |
| V1.0 维护 | 主板独立 OTA、故障回滚、参数版本迁移、日志 | 两块板分别升级，失败可恢复，升级过程电机保持停止 |

**推荐实际顺序：先断开电机/舵机电源验证语音与主屏，再单独接电机测试，最后进行整机联动。** 每一版保留串口日志、GPIO/协议表和可复现的测试动作。首次上电的固件默认 `STBY=低`、PWM=0、舵机不执行动作；确认 GPIO 初始化和故障策略后才允许使能。

## 11. 现在就可以开始的任务清单

1. 以 PDF 的当前网络表建立 `config.h`，逐项对照实际模块与 PCB；先解决第 3 节的电源、双麦、SCK 和电机电流核查。
2. 固定小智仓库提交及对应 ESP-IDF，建立独立 `wali-main-v1` 板型；先只做语音、主屏、日志。
3. 独立跑 TB6612、LU9685 台架程序，测得安全 PWM/舵机限位，再将驱动并入 `main/wali/`。
4. 与副板工程共用一份 UART 协议定义；先心跳、状态、表情，再考虑相机触发。
5. 最后注册 MCP 工具，所有调用经 `RobotCommandGateway`；执行器从不直接依赖对话协议或云端返回文本。

## 12. 参考资料

- 用户工程输入：《ESP32主板.pdf》（2026-09-20）、`wali.md`、《瓦力副板 ESP32-S3-CAM 程序框架总结》。
- 小智官方仓库：<https://github.com/78/xiaozhi-esp32>。
- 小智自定义开发板指南：<https://github.com/78/xiaozhi-esp32/blob/main/docs/custom-board_zh.md>。
- 小智设备端 MCP 工具指南：<https://github.com/78/xiaozhi-esp32/blob/main/docs/mcp-usage.md>。
- Toshiba TB6612FNG 规格：<https://toshiba.semicon-storage.com/info/TB6612FNG_datasheet_en_20141001.pdf?did=10660&prodName=TB6612FNG>。
- TI PCM5102A 资料：<https://www.ti.com/product/PCM5102A>。
