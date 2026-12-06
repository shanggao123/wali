# 主板离线唤醒词：你好瓦力

更新日期：2026-10-17。

## 功能与当前状态

- 用户选择唤醒词：**你好瓦力**，拼音 `ni hao wa li`。
- 复用仓库的 ESP-SR MultiNet7 中文模型及自定义唤醒词实现，默认检测阈值 0.2。
- INMP441 的 L/R 接 3.3V，沿用已验证的右声道采样；不更换麦克风接线。
- 待机时本地检测唤醒词，检测后进入现有小智语音流程；语音对话仍依赖当前后台和网络。
- 未添加麦克风播放参考信号，不能据此宣称支持可靠的远场识别、播放回声消除或说话中打断。
- 源码、应用和模型资源准备完成后的安装及实物识别结果，另在本文末尾记录；编译通过不代表整机唤醒验收。

## 构建

唤醒词是构建参数，不写进板型身份，也不手动修改生成的 sdkconfig。使用本机 ESP-IDF v6.1 环境：

```powershell
python scripts/build.py wali-main-v1 --name wali-main-v1 --wake-word 'custom:ni hao wa li:你好瓦力'
```

构建生成 `build/xiaozhi.bin` 与 `build/generated_assets.bin`。后者包含 `srmodels.bin`、字体及表情资源，以及 `index.json` 中的：

```json
{
  "multinet_model": {
    "language": "cn",
    "duration": 3000,
    "threshold": 0.2,
    "commands": [
      {"command": "ni hao wa li", "text": "你好瓦力", "action": "wake"}
    ]
  }
}
```

后续重编译必须带相同 `--wake-word` 参数；切回 `--wake-word disabled` 只改变应用编译选项，已保存资源中仍可能存在模型，不能当作已彻底移除识别资源的证明。

## 通过网络安装（无需拆机接 USB）

当前网络：主板 `192.168.31.32:8080`。地址改变时替换以下参数。
两步更新均需要主屏六位验证码；两分钟有效，分别请求，不复用已消费的验证码。

### 第一步：安装支持资源更新的应用

在项目目录执行：

```powershell
& 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' -u scripts\wali_lan_ota.py --device-ip 192.168.31.32 --port 18767 --bin 'D:\work\wali\build\wali-main-v1-nihaowali.bin'
```

应用 OTA 只写应用分区，**不会安装唤醒模型**。脚本核对运行固件 ELF SHA 和 OTA valid 状态。

### 第二步：安装语音资源

待主板进入待机后执行：

```powershell
& 'D:\software\espressif\v6.1\tools\python\v6.1\venv\Scripts\python.exe' -u scripts\wali_wake_assets.py --device-ip 192.168.31.32 --port 18768 --assets 'D:\work\wali\build\wali-main-v1-nihaowali-assets.bin'
```

输入新验证码后，主板停止执行器并保存资源地址，然后重启。使用现有小智启动资源下载流程，下载完成后加载模型并启动识别。
电脑下载服务与主板保持供电及网络，直到脚本报告模型配置、资源长度／校验和匹配且 `wake_running=true`。
这表示软件检测器运行，最终识别效果需实物验证。

资源分区仍为原 `assets`（8MiB），不修改分区表，不擦除 Wi-Fi、激活信息、舵机校准或副板资源。
主板正常重启仍执行现有舵机开机自检。更新时让整机处于适合自检的状态。

## 新增局域网接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/wali/assets/status` | 待机时读取资源校验状态、长度、校验和、模型词条及检测器运行标志 |
| POST | `/wali/assets/update` | 保存本地 HTTP 资源地址并安排重启下载 |

POST 请求使用 `Content-Type: application/json`、`X-Wali-Pin: <六位验证码>`：

```json
{"url":"http://电脑局域网IP:18768/wake-assets-文件摘要.bin"}
```

资源 URL 由安装脚本生成并提供独占端口和内存文件快照；不复用旧下载服务。
主板验证验证码、请求长度、URL、待机状态、升级互斥和执行器停止结果，再提交 NVS。
HTTP 202 表示安排成功，不代表资源写入完成；应等待状态验证和实物唤醒。

## 验收与恢复

1. 等待联网、激活完成及舵机自检结束，不按 BOOT，先在麦克风附近清晰说“你好瓦力”。
2. 确认主屏进入聆听、能正常问答、结束后能再次唤醒。
3. 在不同距离重复，记录成功次数；播放对话、普通谈话和舵机动作期间观察误唤醒情况。
4. 验证重启后仍能唤醒，并回归网页、主副板通信及机械控制。

资源使用单分区，更新不能像应用 OTA 一样切回另一资源分区。下载中断时可能需要重新执行第二步。
已补充“现有资源校验失败但物理分区存在时仍允许下载修复”的启动路径，避免只能通过 USB 修复。
检测器不运行时检查 `assets_valid` 和 `multinet_model`；模型安装成功但识别不好，再根据整机测试调整阈值、安装位置和噪声条件。

## 开发验证

- 最终回归：96 项主机测试通过，包含资源完整性、越界文件表和实际更新处理器的授权／错误／持久化／重启顺序测试。
- 初次完整编译与模型打包通过；语音资源大小 3,605,227 字节，小于 8MiB 分区。
- 最终完整构建通过：应用 2,835,728 字节，应用分区剩余约 31%；ELF SHA `0a08e2b6e0f8b4eb`。
- 导出文件：`D:/work/wali/build/wali-main-v1-nihaowali.bin`、`wali-main-v1-nihaowali-assets.bin`，同目录保存 ELF 与 SHA-256 清单 `wali-main-v1-nihaowali-manifest.json`。
- 应用已通过局域网 OTA 安装至 `ota_0`，运行 ELF SHA `0a08e2b6e0f8b4eb`，`ota_state=valid`、`upgrade_phase=success`。
- 资源已通过第二步独立验证码授权安装，脚本验证成功并正常退出。主板读回：`assets_valid=true`、长度 3,605,227 字节、校验和 1,357、`srmodels=srmodels.bin`，词条为 `ni hao wa li`／“你好瓦力”，`wake_running=true`。
- 更新后状态：主板 idle，A/B 输出及目标均为 0，无电机故障；副板 UART 在线、IP 为 `192.168.31.216`。最后读取时舵机自检进行到 CH8，无故障。
- 应用和模型网络安装完成；用户实际呼叫、识别距离、误唤醒及对话回归仍待实物验收。
