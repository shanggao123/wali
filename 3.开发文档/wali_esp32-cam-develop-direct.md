# 瓦力副板 ESP32-S3-CAM 程序框架总结

## 1. 副板定位

本副板基于 **ESP32-S3-CAM + ESP-IDF + C++** 开发。

副板不负责电机、舵机、运动控制以及其他传感器控制，这些功能统一由主板负责。

副板只承担以下 3 类核心功能：

1. **与主板通信**
2. **双眼图片/动画显示**
3. **与平台通信并进行数据交互**

其中平台通信包括：

- 设备状态上报
- 平台命令接收
- 双眼表情配置下发
- 双眼素材资源更新
- 摄像头数据采集与上传
- 固件 OTA 升级
- 配置同步

---

## 2. 系统职责边界

### 主板负责

```text
运动控制
电机控制
舵机控制
传感器采集
机器人动作逻辑
其他实时硬件控制
```

### 副板负责

```text
主板通信
双眼显示
摄像头采集
网络连接
平台数据交互
表情资源管理
OTA 升级
```

副板与主板之间保持明确边界，副板不直接参与机器人底层运动控制。

---

## 3. 总体架构

```text
                          ┌──────────────────────┐
                          │       Web 管理平台     │
                          │                      │
                          │ 设备状态              │
                          │ 双眼表情配置          │
                          │ 表情素材管理          │
                          │ 摄像头数据            │
                          │ OTA升级              │
                          └──────────┬───────────┘
                                     │
                               MQTT / HTTPS
                                     │
                          ┌──────────▼───────────┐
                          │       云端服务         │
                          │                      │
                          │ MQTT Broker          │
                          │ REST API             │
                          │ 文件/图片存储         │
                          │ OTA服务              │
                          └──────────┬───────────┘
                                     │ WiFi
                    ┌────────────────▼────────────────┐
                    │         ESP32-S3-CAM 副板       │
                    │                                 │
                    │  1. Mainboard Communication     │
                    │  2. Eye Display                 │
                    │  3. Platform Communication      │
                    │                                 │
                    │  Camera / OTA / Config / Storage│
                    └───────────┬───────────┬─────────┘
                                │           │
                              SPI/UART      SPI
                                │           │
                         ┌──────▼─────┐  ┌──▼──────────┐
                         │    主板     │  │ 左眼 / 右眼 │
                         └────────────┘  └─────────────┘
```

---

## 4. 核心设计原则

副板程序采用以下原则：

```text
通信逻辑
显示逻辑
平台逻辑
资源与配置
```

彼此解耦。

做到：

```text
修改通信协议    → 只修改主板通信模块
修改眼睛显示    → 只修改 Eye 模块
修改平台协议    → 只修改 Platform 模块
修改表情素材    → 不升级固件，直接下发资源
修改程序逻辑    → Firmware OTA
```

---

## 5. 推荐技术栈

设备端：

```text
ESP32-S3-CAM
ESP-IDF
C++
FreeRTOS
WiFi
UART / SPI（主板通信，根据最终硬件确定）
MQTT
HTTP / HTTPS
NVS
LittleFS / FATFS / SD
esp32-camera
ESP HTTPS OTA
A/B OTA
```

平台端可采用：

```text
Spring Boot / Flask
MQTT Broker
REST API
MySQL
MinIO / OSS / 本地文件存储
```

---

## 6. 推荐项目目录

```text
walle_subboard/
│
├── main/
│   ├── main.cc
│   │
│   ├── app/
│   │   ├── app_manager.cc
│   │   └── app_manager.h
│   │
│   ├── board/
│   │   ├── board.cc
│   │   ├── board.h
│   │   └── board_config.h
│   │
│   ├── mainboard/
│   │   ├── mainboard_comm.cc
│   │   ├── mainboard_comm.h
│   │   ├── mainboard_protocol.cc
│   │   └── mainboard_protocol.h
│   │
│   ├── eye/
│   │   ├── eye_manager.cc
│   │   ├── eye_manager.h
│   │   ├── eye_player.cc
│   │   ├── eye_player.h
│   │   ├── eye_storage.cc
│   │   └── eye_storage.h
│   │
│   ├── platform/
│   │   ├── platform_manager.cc
│   │   ├── platform_manager.h
│   │   ├── mqtt_client.cc
│   │   ├── mqtt_client.h
│   │   ├── http_client.cc
│   │   └── http_client.h
│   │
│   ├── camera/
│   │   ├── camera_manager.cc
│   │   └── camera_manager.h
│   │
│   ├── ota/
│   │   ├── ota_manager.cc
│   │   └── ota_manager.h
│   │
│   ├── config/
│   │   ├── config_manager.cc
│   │   └── config_manager.h
│   │
│   ├── storage/
│   │   ├── storage_manager.cc
│   │   └── storage_manager.h
│   │
│   └── protocol/
│       ├── platform_protocol.h
│       └── message_define.h
│
├── partitions.csv
├── sdkconfig.defaults
├── CMakeLists.txt
└── README.md
```

---

# 7. 三个核心功能模块

## 7.1 与主板通信

副板只负责与主板进行数据交换，不直接控制电机、舵机和传感器。

通信内容主要包括：

```text
主板 → 副板

机器人当前状态
动作状态
需要显示的表情
平台相关请求
其他需要展示的信息
```

以及：

```text
副板 → 主板

副板在线状态
网络连接状态
平台连接状态
摄像头状态
OTA状态
异常状态
平台下发给主板的数据
```

推荐独立实现：

```text
MainboardComm
      ↓
MainboardProtocol
      ↓
消息队列 / EventBus
      ↓
其他模块
```

避免主板通信模块直接操作屏幕或网络。

### 通信协议建议

建议使用统一的数据帧，例如：

```text
Header
Length
Command
Payload
CRC
```

示意：

```text
AA 55 | Length | CMD | Payload | CRC16
```

上层命令可定义为：

```text
CMD_SET_EXPRESSION
CMD_GET_STATUS
CMD_PLATFORM_DATA
CMD_CAMERA_CAPTURE
CMD_HEARTBEAT
```

通信接口最终可根据硬件选择：

```text
UART
SPI
```

协议层不要依赖具体接口，这样以后 UART 改成 SPI 时，上层业务基本不用修改。

---

## 7.2 双眼图片 / 动画显示

双眼显示由副板独立负责。

整体流程：

```text
主板命令 / 平台命令
        ↓
    EyeManager
        ↓
    EyePlayer
        ↓
读取本地表情资源
        ↓
    左眼 + 右眼
```

### EyeManager

负责：

- 当前表情状态
- 表情切换
- **表情切换过渡管理**
- 左右眼同步
- 播放优先级
- 默认待机表情
- 临时表情恢复

例如：

```cpp
SetExpression("happy");
SetExpression("angry");
SetExpression("sleepy");
SetExpression("idle");
```

### EyePlayer

负责：

- RGB565 图片显示
- JPEG 解码显示
- MJPEG / JPEG 帧序列动画播放
- **过渡动画播放**
- FPS 控制
- 循环播放
- 左右眼同步刷新
- 帧缓存管理

### EyeStorage

负责：

- 表情资源保存
- 表情资源查询
- 资源版本管理
- 下载资源校验
- 表情资源更新


### 表情切换必须有过渡

表情之间不能直接硬切，例如：

```text
待机 → 开心
待机 → 生气
开心 → 困倦
```

都应该有一个短暂的过渡过程，让眼睛变化更自然。

推荐优先采用 **预渲染过渡动画**，而不是在 ESP32 上实时计算复杂形变。

例如：

```text
idle
 ↓
idle_to_happy.mjpeg
 ↓
happy
```

或者：

```text
happy
 ↓
happy_to_idle.mjpeg
 ↓
idle
```

过渡动画建议控制在：

```text
时长：200 ~ 500 ms
帧率：15 ~ 25 FPS
```

整体播放状态可设计为：

```text
CURRENT_EXPRESSION
        ↓
   TRANSITION
        ↓
 TARGET_EXPRESSION
```

例如平台下发：

```json
{
  "cmd": "eye.set",
  "params": {
    "expression": "happy",
    "transition": true
  }
}
```

副板收到后：

```text
当前：idle
目标：happy
       ↓
查找 idle_to_happy 过渡资源
       ↓
播放过渡动画
       ↓
进入 happy 循环动画
```

如果没有专门的过渡素材，可以采用以下降级策略：

```text
方案 1：播放通用眨眼动画后切换
方案 2：短暂淡出 → 切换 → 淡入
方案 3：直接切换（最后兜底）
```

建议优先级：

```text
专用过渡动画
    ↓
通用眨眼过渡
    ↓
淡入淡出
    ↓
直接切换
```

这样既能保证视觉效果，也能避免因为缺少某组过渡素材导致无法切换。

表情资源结构建议增加 transition：

```text
/eyes/
├── idle/
├── happy/
├── angry/
├── sleepy/
└── transitions/
    ├── idle_to_happy.mjpeg
    ├── happy_to_idle.mjpeg
    ├── idle_to_angry.mjpeg
    ├── angry_to_idle.mjpeg
    └── blink.mjpeg
```

不建议给所有表情两两制作过渡动画，因为数量会快速膨胀。建议以 `idle` 作为主要中间状态：

```text
A → idle → B
```

只有常用组合再制作专用过渡，例如：

```text
idle → happy
idle → angry
idle → sleepy
happy → idle
angry → idle
sleepy → idle
```

这样后期维护和素材管理会简单很多。

---

## 8. 表情资源与固件分离

不要把所有眼睛素材编译进固件。

推荐：

```text
Firmware
    +
Eye Resource Pack
```

分别管理。

例如文件系统：

```text
/eyes/
│
├── idle/
│   ├── config.json
│   └── idle.mjpeg
│
├── happy/
│   ├── config.json
│   └── happy.mjpeg
│
├── angry/
│   ├── config.json
│   └── angry.mjpeg
│
└── sleepy/
    ├── config.json
    └── sleepy.mjpeg
```

每个表情对应配置：

```json
{
  "name": "happy",
  "file": "/eyes/happy/happy.mjpeg",
  "fps": 20,
  "loop": true,
  "brightness": 85,
  "transition_in": "/eyes/transitions/idle_to_happy.mjpeg",
  "transition_out": "/eyes/transitions/happy_to_idle.mjpeg"
}
```

这样平台修改表情时：

```text
网页上传素材
      ↓
平台保存
      ↓
通知副板下载
      ↓
副板保存到 LittleFS / SD
      ↓
校验
      ↓
切换资源版本
      ↓
立即生效
```

不需要升级 Firmware。

---

# 9. 与平台通信

PlatformManager 统一管理副板和平台之间的数据交互。

主要包括：

```text
WiFi连接
MQTT长连接
HTTP / HTTPS文件传输
状态上报
平台命令接收
配置同步
表情资源下载
摄像头数据上传
OTA更新
```

推荐：

```text
MQTT  → 控制和状态
HTTPS → 文件、图片、固件
```

不要通过 MQTT 持续传输大量图片或视频数据。

---

## 10. MQTT 主题建议

例如设备 ID：

```text
walle-001
```

推荐：

```text
walle/walle-001/command
walle/walle-001/state
walle/walle-001/event
walle/walle-001/ota
walle/walle-001/config
```

平台下发表情：

```json
{
  "id": "cmd_1001",
  "cmd": "eye.set",
  "params": {
    "expression": "happy"
  }
}
```

副板执行后返回：

```json
{
  "id": "cmd_1001",
  "code": 0,
  "message": "success"
}
```

---

# 11. 摄像头数据采集与平台上传

摄像头属于副板与平台通信功能的一部分。

推荐使用：

```text
PIXFORMAT_JPEG
```

基本流程：

```text
平台 / 主板请求拍照
        ↓
CameraManager
        ↓
ESP32-S3-CAM采集JPEG
        ↓
HTTPS上传平台
        ↓
平台存储图片
        ↓
副板返回上传结果
```

### 第一阶段

实现：

```text
单次 JPEG 拍照 + HTTPS 上传
```

### 后续需要时

可增加：

```text
定时采集
MJPEG实时预览
低帧率视频流
```

但这些仍然属于副板的“平台数据交互”能力，不扩展为独立业务职责。

---

# 12. 配置管理

设备自身配置建议存储在 NVS。

例如：

```text
WiFi配置
服务器地址
MQTT配置
设备ID
Firmware版本
EyePack版本
默认表情
屏幕亮度
摄像头配置
```

动态配置可使用 JSON：

```json
{
  "eye": {
    "default": "idle",
    "brightness": 80
  },
  "camera": {
    "quality": 12,
    "width": 640,
    "height": 480
  }
}
```

---

# 13. OTA 升级

OTA 属于平台通信模块提供的设备维护能力。

推荐使用 A/B OTA：

```text
Bootloader
Partition Table
NVS
OTA Data
APP_0
APP_1
LittleFS / FATFS
```

升级流程：

```text
当前运行 APP_0
      ↓
平台通知新版本
      ↓
HTTPS下载 Firmware
      ↓
写入 APP_1
      ↓
SHA256 / 签名校验
      ↓
重启
      ↓
APP_1自检
      ↓
成功 → 确认新版本
失败 → Rollback APP_0
```

平台 Firmware Manifest 示例：

```json
{
  "version": "1.2.0",
  "url": "https://server/firmware/walle_subboard_1.2.0.bin",
  "sha256": "xxxxxxxx",
  "mandatory": false,
  "hardware": "subboard-v1"
}
```

---

# 14. Firmware OTA 与 Resource OTA 分离

副板维护分成两类。

## Firmware OTA

用于：

```text
程序逻辑更新
通信协议修改
Bug修复
驱动修改
平台协议升级
```

例如：

```text
Firmware v1.0.0
Firmware v1.1.0
```

## Resource OTA

用于：

```text
新增表情
修改表情
修改动画
调整FPS
调整表情配置
```

例如：

```text
EyePack v1.0
EyePack v1.1
```

最终设备可同时维护：

```text
Firmware : 1.2.3
EyePack  : 2.4.0
```

---

# 15. 模块之间的通信方式

不要让各模块彼此直接耦合。

推荐：

```text
MainboardComm ─┐
               │
PlatformManager├──→ Event Queue / Message Bus
               │             ↓
               └────────→ AppManager
                             ↓
              ┌──────────────┼──────────────┐
              ↓              ↓              ↓
          EyeManager    CameraManager    OtaManager
```

例如主板要求切换表情：

```text
MainboardComm
     ↓
解析 CMD_SET_EXPRESSION
     ↓
发送 EVENT_EYE_SET
     ↓
EyeManager
     ↓
播放 happy
```

平台要求切换表情：

```text
MQTT
 ↓
PlatformManager
 ↓
EVENT_EYE_SET
 ↓
EyeManager
```

这样两个入口最终走同一套业务逻辑。

---

# 16. 推荐任务划分

FreeRTOS 可按照功能划分：

```text
MainboardCommTask
        │
        ├── 主板通信
        └── 数据解析

EyeTask
        │
        ├── 表情状态管理
        └── 双屏刷新

PlatformTask
        │
        ├── MQTT
        └── 网络状态

CameraTask
        │
        └── 摄像头采集

UploadTask
        │
        └── 图片 / 文件上传

OtaTask
        │
        └── OTA下载与升级
```

任务之间使用：

```text
Queue
EventGroup
Semaphore / Mutex
```

不要使用大量全局变量相互控制。

---

# 17. 副板状态上报

建议定期向平台发送：

```json
{
  "device_id": "walle-001-subboard",
  "online": true,
  "firmware": "1.2.0",
  "eye_pack": "2.1.0",
  "expression": "idle",
  "mainboard_connected": true,
  "camera": "ready",
  "rssi": -51,
  "free_heap": 168420
}
```

这样平台能判断：

```text
副板是否在线
主副板通信是否正常
屏幕当前表情
摄像头是否正常
固件版本
表情包版本
设备资源是否异常
```

---

# 18. 推荐开发顺序

## V0.1 主板通信

完成：

```text
ESP32-S3-CAM正常启动
主板 ↔ 副板通信
心跳
基础命令收发
```

## V0.2 双眼显示

完成：

```text
两个240×240圆屏初始化
RGB565 / JPEG显示
表情切换
左右眼同步
```

## V0.3 平台连接

完成：

```text
WiFi
MQTT
设备上线
状态上报
平台命令下发
```

## V0.4 摄像头

完成：

```text
JPEG采集
HTTPS上传
平台显示图片
```

## V0.5 表情远程管理

完成：

```text
网页上传EyePack
副板下载
文件校验
自动更新
```

## V1.0 OTA

完成：

```text
Firmware远程升级
A/B OTA
升级校验
失败回滚
```

---

# 19. 最终副板程序结构

```text
                 ESP32-S3-CAM 副板
                         │
          ┌──────────────┼──────────────┐
          │              │              │
          ↓              ↓              ↓
     主板通信模块     双眼显示模块     平台通信模块
          │              │              │
       UART/SPI      EyeManager       MQTT
                        │             HTTPS
                   EyePlayer           │
                        │        ┌──────┼──────┐
                   左眼 / 右眼    ↓      ↓      ↓
                              Camera  OTA   Resource
```

副板始终只围绕三个核心职责：

> **主板通信 + 双眼显示 + 平台通信。**

摄像头、OTA、配置、表情资源更新都作为“平台通信与设备维护”的子能力，不再扩展到电机、舵机、传感器等主板职责。

---

# 20. 最终建议

副板第一版建议采用：

```text
ESP-IDF + C++

主板通信：UART / SPI + 自定义帧协议

双眼：
EyeManager
+ EyePlayer
+ EyeStorage

平台：
WiFi
+ MQTT控制
+ HTTPS文件传输
+ Camera JPEG上传
+ Firmware OTA
+ EyePack资源更新
```

开发时始终坚持：

```text
主板业务不放到副板
副板只做通信、显示、平台交互
表情资源与Firmware分离
控制数据与大文件传输分离
所有模块通过事件/消息解耦
```

这样后期无论修改主板通信协议、增加新的眼睛表情、升级平台接口还是更新摄像头功能，都不会影响整个副板工程结构。
