# 小智 MCP 接入（0.4.0）

本版将服务器动作库接入现有小智智能体，沿用其语音识别、大模型和合成服务；不要求现在选定自建 ASR／LLM／TTS。自建语音服务、自动情绪动作、回复打断仍未实现。

## 操作

1. 先部署 0.4.0，打开 `https://api.hdlbot.cn/admin/platform/` → **小智 MCP**。
2. 在小智控制台选择实际使用的智能体，从 MCP 配置取得完整接入点。在后台选择已经绑定主板的整机，将接入点粘贴到密码输入框，点击“保存并连接”。不要把接入点发到聊天或提交进 Git。
3. “已建立连接”仅表示 WebSocket 连通；“小智已初始化并读取工具列表”表示初始化和工具发现完成。真实语音调用需另行验证。
4. 主板必须连接 `/api/v1/devices/{device_id}/control` 并上报本次会话的能力、校准和状态。主板 **2.5.1** 已加入该客户端，通过本地维护页保存设备 ID 和设备 Token 后自动连接；旧版 2.5.0 不支持。未接入时工具返回不可执行，不排队等待上线。
5. 实物调试并发布动作后，可先说“列出瓦力可用动作”，再明确要求执行其中动作。动作名称、ID、版本来自实际动作库，不会自动创建示例机械动作。

2026-10-25：服务器已运行 0.4.0；主板 `192.168.31.32` 已通过局域网 OTA 升级至 2.5.1，OTA 状态 valid／success、固件摘要匹配、开机自检结束、九路校准不变、电机输出为零。保存新的设备身份后，已核实 `configured=true`、`connected=true`、`telemetry_ready=true`。真实语音动作尚未验收。

可通过 `deploy/seed-voice-actions.py --robot wali-001 --device wali-main-001 --save` 按服务器收到的实时校准生成三个最多偏离预设 3 度的小幅草稿。该工具需服务器 sudo，以当前生产 venv 的校验逻辑写入；默认不带 `--save` 仅预览。重复执行相同校准／计划不会新增版本，不会下发运动或发布动作。仍需管理页试运行、观察实物并确认发布。

小幅动作实物试运行后，用户要求增大幅度并提速：增加 `--profile normal` 可生成新草稿版本，点头偏转 15°、摇头左右各 20°、双眉各偏转 15°，每度间隔统一为 40ms，目标仍按实时校准裁剪并校验。已根据真实主板校准验证三套计划通过；本配置尚需保存到服务器、实物试运行和发布，无需再次 OTA。

## 工具

| 名称 | 用途 |
|---|---|
| `get_robot_status` | 绑定整机主板的新鲜度、遥测与控制连接 |
| `list_actions` | 最多 200 条已确认发布且校准有效的动作版本 |
| `perform_action` | 指定动作 ID、版本、唯一 `request_id`；只允许发布版本 |
| `get_command_status` | 查询该整机命令状态，不可读取其他整机 |
| `stop_motion` | 明确要求停止时，关闭舵机 PWM、归零轮子；会失去保持力 |

不暴露任意 GPIO、角度或车轮运动。MCP 与网页复用控制服务的设备在线、会话、校准、并发命令、OTA 和动作计划检查。`request_id` 按整机持久去重：重试复用同一标识，新动作使用新标识；重复标识配不同参数会被拒绝。整机重新绑定后也不能把旧请求当作新动作自动重放。

`created`、`delivered` 不能表述成动作完成。设备依次 ACK `accepted → running → completed`，最后一项仍仅表示软件执行完成；无位置反馈不能声称实际角度到位。`unknown` 不自动重试。

## 运行与凭据

桥接随现有单 worker FastAPI 生命周期启动、关闭，通过服务器**出站 WSS**连接小智，不需要新增公网端口。当前仅接受官方 `wss://api.xiaozhi.me/mcp/?token=…` 接入点。协议按[小智官方桥接示例](https://github.com/78/mcp-calculator)的 WebSocket JSON-RPC 方式接入，初始化版本兼容现有小智 `2024-11-05`。没有复制其脚本或启动额外子进程。

`POST /api/v1/admin/mcp` 保存配置并连接；`GET` 同一路径只返回连接状态和整机 ID；`POST /api/v1/admin/mcp/disable` 停用。三个接口都要求现有管理员会话，写操作校验 CSRF。停用 MCP 不代替机械停止。

Token 保存于 `/opt/wali-cloud/data/xiaozhi-mcp.json`，Linux 文件权限 0600、原子替换；浏览器不回显，审计和传输错误不记录 URL、Token 或远端异常原文。没有独立密钥管理服务，凭据为受文件权限保护的明文，服务器 root 和服务账号可读取。每日受限备份包含此文件，恢复时保持权限。页面不提供凭据下载。

自动重连间隔 1～60 秒；重连后重新握手，不重放工具请求或历史动作。配置错误、断线、初始化和工具发现分别显示。一个接入点绑定一台整机；变更整机必须管理员保存配置。

## 验证与部署

本机：30 项单元／集成测试（包括 5 项 MCP 场景），桌面／手机浏览器验证，真实 Uvicorn WebSocket 模拟设备 ACK；均不接触真实机构。服务器离线预检通过后，使用已上传升级包中的 `deploy/upgrade-platform.sh` 完成正式切换。部署状态见项目进度表。

```powershell
.tmp/cloud-dev-venv/Scripts/python.exe -m unittest discover -s code/wali-cloud/tests -p test_*.py -v
.tmp/cloud-dev-venv/Scripts/python.exe code/wali-cloud/tests/browser_platform.py .tmp/mcp-qa
```
