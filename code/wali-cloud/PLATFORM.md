# 瓦力后台：实现与接入说明

2026-10-25 新增 0.4.0 小智 MCP 桥接和配置页面；主板 2.5.1 已 OTA 安装，并核实身份配置、控制连接和遥测认证成功。接入操作、凭据与当前限制见 [MCP.md](MCP.md)。以下基础平台范围说明按后续验证持续更新。

日期：2026-10-20。依据《瓦力云平台后台开发 PRD v1.0 修订 2》。

本版是后台扩展开发版，不代表 PRD P0 或 M0～M5 已整体验收。已有 OTA 身份、设备、固件、任务和历史记录继续使用；新功能只增加表和接口。

## 本版范围

- 中文管理页 `/admin/platform/`：整机绑定、主副板独立状态、动作库、机械调试、对话选型和命令记录。原 `/admin/` 保留固件、账号与设备创建入口。
- Robot 与双板绑定，按板型检查角色，每块板仅绑定一台整机；活动任务期间拒绝换绑。
- 设备主动上报能力与校准，不用历史默认值覆盖 NVS。校准版本不可覆盖；版本变化后旧动作需复核。
- 动作逐步编辑、并行通道、新版本、复制、导出、草稿试运行和人工实物确认发布。每步通道不重复、最多 20 步、单路缓动最多 10 秒、保守总时长最多 30 秒。
- 独立设备控制 WebSocket、会话、命令去重、有限同 ID 重发、ACK 时间线、过期与结果待确认。命令携带完整计划，不要求设备预存动作 ID。
- 限时 A/B 电机请求，时长最多 2 秒，协议要求本地看门狗和换向归零。升级等待机械命令结束；有活动 OTA 时禁止新运动，停止入口保持可用。
- 主副板 Token 可独立撤销：`POST /api/v1/admin/devices/{device_id}/revoke`。进行中 OTA 拒绝撤销。重新接入可在旧设备创建入口提供同一设备 ID 并获取新 Token；旧 Token 立即失效，历史保留。
- 服务商、模型、音色与服务端环境变量引用。仅保存选型信息，不调用模型、不读取密钥给浏览器。

## 当前不具备的能力

主板 2.5.1 已实现独立控制客户端和新遥测，2026-10-25 已在真实主板验证连接与遥测认证。旧版 2.5.0 和单纯 OTA 心跳不能替代该连接。没有控制连接时，页面禁用运动按钮。ACK 完成只表示设备报告的软件执行结果，不代表真实位置；具体动作仍待实物试运行。

自建社区语音服务尚未选定固定提交、部署或验收，ASR／LLM／TTS 尚未配置。配置接口为后续适配保留信息，不代表已实现语音。自动情绪规则、服务间对话事件、会话管理、动作曲线预览、实物“开心／点头／摇头”动作及双板新固件接入留待后续阶段。副板不接语音、不接机械控制，也不接受主板身份代理；固定写轮眼能力由实际固件上报，缺失字段保持未知。

## 接入契约

新增管理接口复用现有管理员 Cookie 和 `X-CSRF-Token`。设备接口只接受该板独立 `Authorization: Bearer <token>`，禁止在 URL 传 Token。

| 方法 / 路径（均以 `/api/v1` 开头） | 用途 |
|---|---|
| GET `/admin/platform` | 整机、双板状态和最近 50 条命令 |
| POST `/admin/robots` | 新增或修改整机绑定；空板卡 ID 表示解除该角色绑定 |
| POST `/devices/{device_id}/telemetry` | 设备能力、状态、校准；只更新自身云在线时间 |
| GET / POST `/admin/actions` | 列出动作版本 / 创建新草稿版本 |
| POST `/admin/actions/{action_id}/{version}/publish` | 显式 `physical_verified: true`，确认实物检查 |
| POST `/admin/devices/{device_id}/execute` | 试运行草稿或运行已发布版本；HTTP 202 仅表示命令创建 |
| POST `/admin/devices/{device_id}/motor` | A/B PWM 和 duration_ms，一次限时控制 |
| POST `/admin/devices/{device_id}/stop` | 停止 PWM、车轮归零或回预设 |
| GET `/admin/commands/{command_id}` | 完整计划、状态、错误、ACK 时间线 |
| GET `/admin/audit` | 最近管理操作，limit 范围 1～200 |
| GET / POST `/admin/providers` | 选型信息与凭据是否存在；不返回真实凭据 |
| WS `/devices/{device_id}/control` | 主板主动发起的独立控制连接 |

遥测示例（数值仅演示字段，不能用于覆盖设备校准）：

```json
{
  "schema_version": 1,
  "capabilities": {"control_schema": 1, "servo_action": true, "motor_timed": true},
  "wifi_connected": true,
  "control_source": "idle",
  "calibration": {
    "version": "实际NVS快照版本",
    "channels": [{"channel": 4, "minimum": 90, "maximum": 180, "preset": 140, "ms_per_degree": 20}]
  },
  "subboard": {"uart_reachable": true, "wifi_connected": null, "ip_address": null}
}
```

每条遥测是完整快照，未提供的字段不继承为正常。主板的 `subboard` 是 UART 观察，不会刷新副板独立云在线时间。副板可上报 `display_mode: sharingan_only` 与 `supports_expression_override: false`，禁止把 UART 入队 ACK 记成画面切换。校准快照版本与内容一一对应；实际内容变化必须换版本。

控制连接建立后服务端返回 `control.hello`，其中含新的 `session_id`。设备每 2 秒发送 `{"type":"ping","session_id":"当前会话"}`，服务端回 pong。云端超过 10 秒未收到 ping / ACK 关闭该会话并将未完成命令标为 unknown。设备的断线和电机看门狗必须独立执行，不能依赖云端 10 秒检测。

每次建立控制连接后，设备必须取消旧计划、归零车轮，并重新 POST 遥测，携带 `control_session_id: "本次hello的session_id"`。缺少本会话遥测时拒绝新运动，上一连接的 idle 状态不能复用。紧急停止仍可下发；回预设属于运动，要求当前会话能力和校准且禁止在 OTA 中执行。

设备 ACK 是 `{"schema_version":1,"command_id":"...","session_id":"...","state":"accepted","error":""}`。合法顺序：delivered → accepted → running → completed；delivered 可 rejected / failed，accepted / running 可 cancelled / failed。重复相同状态幂等，不允许倒退或直接从 delivered 宣称 completed。每条 ACK 返回 ack.received；错误返回 protocol.error。

普通命令 3 秒内接受，最多发送 3 次且始终用同一 ID。设备必须按 ID 去重、校验目标和会话、以单调时钟限制执行时间。accepted 后不再自动重发；超过执行期限显示 unknown。当前会话有 unknown 时拒绝新运动，需停止并重建连接确认安全状态。服务器重启和设备重连均不重放旧命令。客户端重连前须取消原计划、车轮归零，并重新上报控制来源。

从未送达的请求到期为 expired；尝试送达但未收到接受确认时到期为 unknown，因为不能据此证明设备没有执行。超期 ACK 不会把 unknown 自动改成成功。

`control.stop` 的 `disable_pwm` / `return_preset` 取消原机械计划并归零车轮，`wheels_zero` 仅停止车轮。只有设备报告停止 completed 后，才将目标命令取消；停止请求本身不会提前把旧命令标为成功或已停止。`disable_pwm` 会使机构失去保持力，设备和使用者须确认承重行为。

客户端执行前还必须校验本地 NVS 范围、通道定位、控制者、OTA 互斥和故障；云端校验无法代替固件安全措施。回预设不能绕过定位和速度限制；return_commanded 只能使用已知指令姿态，不能假定 90°或实测角度。并行通道一起开始，不保证同时到达。

## 测试与部署

```powershell
.tmp/cloud-dev-venv/Scripts/python.exe -m unittest discover -s code/wali-cloud/tests -p test_cloud.py -v
.tmp/cloud-dev-venv/Scripts/python.exe -m unittest discover -s code/wali-cloud/tests -p test_platform.py -v
.tmp/cloud-dev-venv/Scripts/python.exe code/wali-cloud/tests/browser_platform.py .tmp/platform-qa
```

前两项只需 requirements.txt；浏览器检查另需隔离安装 Playwright，并使用本机 Chrome（可设置 WALI_TEST_CHROME）。使用临时数据库和模拟设备，不连接实物。浏览器检查还通过真实 Uvicorn WebSocket 验证命令和 ACK。

生产当前使用 SQLite 和单进程控制会话，必须保持一个 Uvicorn worker、一个实例。增加 worker 或水平扩展前需实现跨进程会话租约和集中调度。Nginx 必须允许 WebSocket Upgrade；新模板已配置。

`deploy/verify-stage.sh` 仅使用上传目录中的独立 venv、临时数据库和离线依赖运行两组测试。`deploy/upgrade-platform.sh` 需要 sudo，在现有 HTTPS 安装上执行：先测试，再备份数据库与应用、创建新版本和 venv、切换服务，启动检查失败回退服务；保留管理员密码及设备 Token。随后备份并补充现有 Nginx 的 WSS 转发字段，不重新申请证书。Nginx 失败恢复原配置并报告，此时应用版本仍已更新。

数据库迁移只新增表，服务回退可继续读取原 OTA 表；回退不自动用旧备份覆盖新数据库。服务器配置、数据库、固件副本和 root 维护项仍需在正式迁移前按 M0 核对。
