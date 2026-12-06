# 瓦力云端 OTA v0.1

2026-10-20：新增后台扩展开发版 0.3.0，入口 `/admin/platform/`。整机与双板管理、动作版本、独立控制协议、命令 ACK 和模型选型信息见 [后台接入说明](PLATFORM.md)。本地开发不代表正式服务已升级，也不代表语音迁移或机械实物验收完成；下文保留既有 OTA 实现与部署历史。

本实现提供中文管理页、单设备升级任务及两板共用的 HTTPS 客户端。仅更新应用分区，保留现有 Wi-Fi、舵机校准和副板资源。服务器管理页规划地址为 `https://api.hdlbot.cn/admin/`。

2026-10-14 续接：用户要求清理已知异常程序后继续开发，安全复查留到 10 月 15 日。新版后台 0.2.1 已在独立环境通过八组集成测试，依赖升级和锁定，管理页新增设备/修改密码表单并保留自动刷新前的选择。DNS 已生效，离线部署包在 `/home/waliops/wali-cloud-next`；正式切换和 HTTPS 尚需终端 sudo 密码。详细入口见工作区开发文档 `3.开发文档/云端OTA开发续接-2026-10-14.md`。以下早期状态为历史记录。

正式上线更新：用户已于北京时间 21:28 执行部署，版本 0.2.1 正式运行；管理页 `https://api.hdlbot.cn/admin/`、健康接口和 HTTPS 证书验证均通过，未登录管理接口返回 401，HTTP 重定向 HTTPS。证书到期 2027-01-12，自动续期与 Nginx 重载钩子已配置。首次重载后的短暂证书错误已不再复现，部署脚本增加就绪重试；真实浏览器已检查正式登录页。管理员账号 waliadmin，新的初始密码在服务器 root-only 文件中，只在用户终端读取。

## 2026-10-14 交付状态

- 云端代码已备份后部署到原 Wali Cloud，监听仍为 `127.0.0.1:8000`；健康检查成功，未认证管理接口返回 401。
- 发现异常程序后停止继续改动服务器。本机最后补充的“任务状态报告刷新在线时间”已保存源码，尚未同步到原服务器；应随最终源码一起部署到处理后的可信环境。
- 初始管理员为 `waliadmin`；初始随机密码只保存在服务器 `/opt/wali-cloud/admin-initial-password.txt`，权限 0600，不写入源码或日志。
- 每日服务器本地时间 03:30 运行 `/usr/local/bin/backup-wali-cloud.py`，SQLite 使用 backup API，一并打包应用与固件，保留 14 天。上线前快照保存在 `/opt/backups/wali-cloud/predeploy_20261014_120958`。
- 主板和副板固件已编译；设备旧 LAN 地址无法访问，未安装到实物，也未进行断电、回滚和执行器实物验收。
- API DNS 尚未解析，尚未启用 API 公网 Nginx/HTTPS。
- **检查发现异常 root cron 和进程，公网 OTA 上线暂停。** `/dev/shm/w.sh` 包含 scanner/miner/bot 启动逻辑；root cron 开机及每小时执行它，`astats` 进程正在运行。未删除脚本、终止进程或改变这些 cron。必须确认来源并处理服务器可信度后，再开放管理入口、配置设备 Token 或安装云端固件。备份不能直接视为可信，应检查后迁移。

## 部署与管理员

后续安全清理：用户于 2026-10-14 北京时间 20:58 执行限定目标清理脚本，移除已知恶意 root cron、astats 进程及 /dev/shm 运行文件。证据隔离到 `/opt/security-quarantine/wali-20261014_125853`；服务健康检查正常。该结果只覆盖已知目标，服务器其余风险、Web 依赖升级和凭据更换仍待处理，不能记为整机安全验收。

源码位于 `app/`。在可信 Ubuntu 服务器上保留原 `/opt/wali-cloud` 布局，使用现有 Python venv 和 systemd。

`deploy/install.sh` 会先备份应用和 SQLite，再安装依赖、运行临时数据库集成测试、部署及初始化管理员。不会覆盖已有管理员。`deploy/https.sh` 仅在 `api.hdlbot.cn` 已解析到 `106.15.42.7` 时启用 Nginx、申请证书、HTTP 重定向 HTTPS 并验证管理页。暂不要在发现异常程序的原服务器运行公网上线脚本。

管理员密码重置：进入 `/opt/wali-cloud/app`，运行 `../venv/bin/python manage.py init-admin`，交互输入新密码；此操作撤销所有会话。首次登录后通过这个命令更换随机密码，并删除已保存的初始密码文件。

## 使用流程

1. 登录管理页，添加设备，选择 `wali-main-v1`（主板）或 `wali-eyes-v1`（副板）；记录设备 ID 和仅显示一次的 Token。
2. 通过原局域网网页安装云端接入固件；选择对应板的应用 BIN，不能交叉上传，不能擦除 NVS 或资源分区。
3. 主板页面获取主屏六位 PIN，在“接入云端管理”保存 ID/Token。副板页面使用现有局域网认证保存 ID/Token。固件只连接 `https://api.hdlbot.cn`，配置原子保存到 `wali_cloud/config`。
4. 检查管理页显示设备在线、版本与预期相符。上传带内嵌板型标识的应用 BIN，服务器读取真实版本、项目名、芯片、ELF SHA，校验镜像与文件 SHA-256。
5. 在指定设备行选择固件并确认；旧版本额外确认降级。支持任务协议和配置 schema 1 的固件才能发布。
6. 查看任务阶段与进度；重启后只有实际 ELF SHA、版本一致且 ESP-IDF OTA 状态 valid 才上报成功。失联显示“结果待确认”，不推断成功。

## 协议与恢复

- 管理员使用 8 小时安全会话 Cookie，写操作携带 `X-CSRF-Token`；设备使用 `Authorization: Bearer <token>`。数据库存设备 Token 哈希。
- 注册/心跳/配置与 OTA 都需设备认证。设备列表由管理员读取。旧云端无认证测试脚本需更新。
- 同一设备最多一个活动任务；设备每 10 秒领取任务，30 秒心跳，90 秒判离线；有效任务状态报告同样刷新在线时间。
- 创建任务后 5 分钟未领取过期；领取后 5 分钟未能停止执行器并准备升级则失败。只允许取消 queued/waiting_idle。进入下载的任务不自动重试。
- 状态：queued → waiting_idle → downloading → validating → rebooting → boot_check → success，或 failed/cancelled/expired。事件历史保存在 SQLite。
- 下载前服务器必须确认 downloading 状态，校验后确认 rebooting 状态，最后才选择启动分区；若报告确认失败，原固件继续使用。
- 任务 ID、目标 ELF SHA 和版本保存到 NVS `wali_cloud/pending`，进度不写 NVS。重启发现写入中断或运行固件不同则报告失败，网络恢复后补报。云端失败不会覆盖小智激活地址。
- 主板使用原局域网 OTA 的互斥标志，并停止语音采集、等待自检完成和确认 PWM 停用。失败恢复语音并解除执行器禁止；不会自动恢复升级前的动作。副板 OTA 与本地固件/资源上传互斥。
- HTTP 下载禁止重定向；HTTPS 验证证书链和主机名，SNTP 时间有效后才连接。不使用跳过证书校验。
- 分区、板型、数字版本和 schema 改动必须明确建立新的兼容标识；首版不支持跨 schema 升级。

## 构建与验证

Windows ESP-IDF v6.1：`powershell -ExecutionPolicy Bypass -File code/wali-cloud/build-firmware.ps1 main`，副板改为 `sub`。脚本使用本机已安装的编译工具路径，不修改全局环境。

- 云端测试：`python -m unittest discover -s tests -p test_cloud.py -v`，使用临时 SQLite；已在服务器 venv 验证六组场景。
- 客户端测试：在整个工作区执行 `python -m unittest discover -s code/wali-cloud/tests -p test_client.py -v`。编译生产客户端配合 SDK/HTTP/Flash 替身，检查中断、拒绝访问、写入/镜像校验错误、错误板型/项目/哈希/下载域名、跨块标识和启动确认；SHA 运算本身由 SDK PSA 实现。
- 主板既有 85 项测试通过；Windows 临时目录清理通过工作区临时运行器恢复 cwd 并等待 EXE 文件释放，未修改仓库测试。
- 主副板完整编译通过，镜像小于各自 OTA 分区。真实生成的 BIN 通过云端镜像解析器，不仅使用合成测试镜像。
- 仍需实物：完整升级及降级、供电中断、Wi-Fi 断线恢复、自动回滚、语音/舵机自检/校准回归、副板动画/UART/备用热点/资源保留。

## API

管理员：`POST /api/v1/admin/login`、`GET /api/v1/admin/session`、`POST /api/v1/admin/logout`、`GET/POST /api/v1/admin/devices`、`GET/POST /api/v1/admin/firmwares`、`POST /api/v1/admin/ota/tasks`、`GET /api/v1/admin/ota/tasks/{task_id}`、`POST /api/v1/admin/ota/tasks/{task_id}/cancel`。

设备：`POST /api/v1/devices/register`、`POST /api/v1/devices/{device_id}/heartbeat`、`GET /api/v1/devices/{device_id}/config`、`GET /api/v1/devices/{device_id}/ota/task`、`GET /api/v1/devices/{device_id}/ota/tasks/{task_id}`、`POST /api/v1/devices/{device_id}/ota/tasks/{task_id}/status`、`GET /api/v1/ota/firmwares/{release_id}/download`。

下载需该设备处于对应发布的 downloading/validating 任务。设备不能读取或操作其他设备任务。FastAPI `/docs` 提供字段说明；旧 `/api/v1/ota/check` 保留占位，不下发任务。
