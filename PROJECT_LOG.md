# Gen1 Pro MicroPython 项目日志

- 2026-11-25，模拟空调远控候选：使用 UART5 对 ZJ-IR-V2 读地址并允许 AFN 22H 发送模拟空调绝对温度与 OFF。由现有输出任务保留 B1、epoch 与时效校验，模块应答和 F103 动作各自取证。主机回归通过，Keil AC6 0 错误、3 已有告警。待配对控制台、F413 和 F103 做真机联调。

## 当前快照

- 2026-12-02 EC200U Batch 2 本地候选具备断网／恢复语音、播报与遥测及回执耗时记录、24 条断网事件补报。配套部署云端与 Broker 事件权限后再做台架试烧。Batch 1 的 130 s 射频复测已通过，LCD 切页由用户确认验收成功。

- 2026-11-30 完整接线交接：基于main 7679de6重整MODULE-WIRING.md，补齐I2C 50kHz、SGP30/板载LIS2DH12、K230/EC200U、UART5红外、F103软件SPI OLED、LCD/NAV、灯扇及电源共地；窗户4af0d95和微动限位单列试验/建议，未混入main已验收资源。README新增入口；按用户授权已上传docs/full-wiring-20261130并创建PR #50（https://github.com/Confidence-huang/smart-classroom-device/pull/50），未合并main，最新CI以PR检查为准。仅文档，无新固件/烧录/硬件验收。

- 2026-11-30 防移动候选增加一次性中文语音、NAV 六行菜单和静音遥测。NUCLEO-F413ZH A3 是 PC1 / ADC1_IN11，NAV 用独立注入 rank，环境任务串行采样。若用飞线，接 LCD A3 到 CN9-7 并共地。

- 2026-11-30 LIS2DH12TR 防移动候选使用板载地址 `0x19` 和现有 I2C1 的空闲时段采样。移动锁存和 IMU 有效性独立上报。试烧需先配对支持可选布尔字段的控制服务。

- 2026-11-28 整机显示、声光联动与 SGP30 自恢复优化：
  - **LCD 状态栏与 SPI 提速减负**（`lcd_view.h/c`、`app_lcd.c`）：底部新增全宽状态栏（`AUTO`/`REM`/`LOCK`、风扇档位 `F:0..5`、灯光状态 `L:0/1`、语音 `TTS`/`MUTE`）；`SPI1` 提速至 `12 MHz`（`PRESCALER_8`，ST7735S 规格上限内提速 2×），并加入帧缓冲 FNV-1a 脏帧校验跳过无变化整屏重刷；
  - **声光联动告警与音量锁定**（`app_led.c`、`app_tts.h/c`、`app_net.c`）：WS281x 灯环在 `LOCAL_OFF`（红灯双点慢呼吸）、空气 `POOR`（橙红双点提示）及视觉/传感器故障（琥珀双点提示）时保持醒目灯效，静音期间依然可视且不干扰用户主动选择的 `7`/`8`/`9` 灯效；EC200U AT 就绪后显式锁定扬声器音量 `AT+CLVL=4`；
  - **SGP30 共享总线安全自恢复与运行期基线恢复**（`app_sgp30.h/c`、`app_environment.c`）：新增 `Sgp30_GetBaseline`（`0x2015`）与 `Sgp30_SetBaseline`（`0x201E`，按 Sensirion 规范先 TVOC 后 eCO₂）；SGP30 连续 10 次 I/O 或 CRC 错误后仅重置自身上下文重新初始化（绝不向共享 I²C1 广播 `0x00/0x06` General Call 影响 AHT20/BH1750，仅在检测到 `I2C_FLAG_BUSY` 真卡死时触发 9 时钟总线解锁），I²C1 降至 50 kHz，并每 5 分钟缓存有效基线、重初始化后自动回写；同步在 `app_net.c` 115200 首次 AT 探活超时后增加 `ESC(0x1B)` 退出残留 `>` 数据提示态。
  - 初版 `3b7c3dd` 的 9 组 C 主机单测（含 LCD 状态栏和 SGP30 基线测试）、`test_led_task_exit.py` 及 18 项契约全通过，AC6 74 对象 0 警告构建（HEX SHA256 `906da48bbec3086fd5a0ab6d6d5c96e84bbdeb0155c04ebc9cb4b83a87777f5e`，保留 `0x08160000` 私有配置），ST-Link 烧录并经 `COM4` 25 s 实测 LCD、AHT20、BH1750、SGP30（湿度补偿 + `valid=1`）、K230 与 IWDG 5 任务看门狗均正常。`896a3dd` 的 50 kHz 共总线与 SGP30 独立恢复待实板复测。

- 2026-11-28 EC200U 中文语音播报（云端/手机指令反馈、红外遥控反馈与持续故障重复警告）：
  - 新增纯 C11 编解码与优先级调度引擎 `tts_codec.h/c` 与线程安全封装 `app_tts.h/c`（`AT+QTTS=1,"<UCS2-BE-HEX>"`），由 `networkTask` 唯一独占 `USART6` 调度，不阻塞 MQTT/控制环路，断网 `OFFLINE` 回退期间只要模块 AT 就绪仍支持本地语音播报；
  - **云端/手机远程指令反馈**（`app_net.c`）：`finish_command()` 应用成功后自动对比前后状态，播报精确的风扇档位、灯光开关、模拟空调温度（16–30 °C/关）或恢复自动节能模式；
  - **白色 20 键红外遥控反馈**（`app_led.c`、`app_control.h/c`）：全按键播报（`7` 纯白照明灯光、`8` 炫彩动感灯光、`9` 彩色流动灯光/暖白切换、`0–5`/`±` 风扇档位、`▶` 灯光开关、`C`/`6`/`>>|`/`|<<` 空调开关/调温、`POWER` 全关、`MENU`/`↩` 恢复自动、`LOCAL_OFF` 拒绝提示），并分配 **`TEST`（`0x44`）为一键语音静音/恢复开关**；
  - **持续故障重复告警与恢复通知**：K230 视觉离线、AHT20 温湿度故障、SGP30 空气较差（持续 ≥ 10 s 消抖，避开开机 15 s 宽限）及 `LOCAL_OFF` 应急锁定（立即播报）在持续期间每 18 s 轮询重复警告并可打断低优先级播报，故障全部消除后自动播报恢复正常；看门狗重启后播报异常恢复提醒；
  - 主机单测（含新增 `test_tts_codec`、全部 C/Python 回归及 18 项契约测试）全通过，AC6 74 对象构建（0 警告，HEX SHA256 `c2686ce410810510f30b639cbe9b51fa6a4bba8bb433e0bad1b010a4c04daacd`，保留 `0x08160000` 私有配置），经 ST-Link 实板烧录与 `COM4` 35 s 验收：`2.39s [TTS] speak=BOOT`、4G `ONLINE` 连续 7/7 `PUBACK`、IWDG 5 任务看门狗 0 异常。

- 2026-11-28 节能自控与可靠性增强（BH1750 光照自适应控灯、SGP30 绝对湿度补偿、IWDG 五任务硬件看门狗）：
  - **BH1750 自然光自适应控灯**（`control_policy.h/c`、`app_control.c`）：`AUTO` + 有人且 BH1750 有效时，照度 `≥ 300 lx` 持续 5 s 自动关灯节能，`≤ 150 lx` 持续 3 s 自动开灯，中间死区保持不闪烁，传感器离线自动回退既有有人亮灯行为；
  - **SGP30 实时绝对湿度补偿**（`app_sgp30.h/c`、`app_environment.c`）：利用同板 AHT20 实测温湿度按分段饱和水汽压查表插值计算 8.8 定点绝对湿度（`g/m³`），每 60 s 下发 `0x2061` + CRC-8 补偿指令提升气体精度；
  - **IWDG 16 s 硬件看门狗正式启用**（`Src/main.c`）：开机检测复位源，任务全部拉起 2 s 后由 `StartHeartbeatTask` 启动 `AppHealth_Start()` 并每 500 ms 轮询喂狗，覆盖全部 5 个 FreeRTOS 任务心跳监测。

- 2026-11-28 舒适度精细调控方案：[规则、文献与验收用例](ecovision/algorithms/COMFORT-CONTROL-REFINEMENT.md)记录分档滞回、温湿度和空气质量仲裁、少人制热、白天照明与 F103 红外验收。基线候选 `0f36fba` 的控制策略与适配层回归通过，电脑回放复现四类临界值波动。本次提交为文档。新规则待实现、构建和实板标定。
- 2026-11-28 红外本地遥控、FreeRTOS 优先级重排与算法完善：基于 `main`（`0d52455`，含 BH1750/SGP30 遥测上报）新增 `PA2(A8/CN10-11) + TIM5(1 MHz) + EXTI2` NEC 红外接收驱动（`ir_nec_codec.h/c`、`app_ir_rx.h/c`），适配白色 20 键遥控器实现风扇 0–5 档/`±`、灯环开关、模拟空调开关/调温、一键全关与恢复 `AUTO`（遵守 `LOCAL_OFF` 急停锁、递增 `control_epoch` 并同步空调手动代次）；`app_led.c` 加入非阻塞 150 ms 风扇满速起步助推（Kick-Start）解决低档静摩擦死区；重排 FreeRTOS 五任务优先级（`ledTask AboveNormal` > `visionTask Normal` > `environmentTask BelowNormal` > `heartbeatTask Low1` > `networkTask Low`）并将 `app_aht20.c` 80 ms 忙等替换为 `osDelay`、补齐 5 任务 `AppHealth_Beat`；`app_environment.c` 加入 3 点中值滤波、`osKernelLock` I²C 保护与 SGP30 CRC 10 s 抗抖；`control_policy.c` 新增 SGP30 空气质量超标 10 s 迟滞自动通风与高温/重度污染 4 档强力升档。全部主机回归通过，AC6 72 对象构建并经 ST-Link 实板烧录核验。
- 2026-11-28 SGP30 本地采集、6 项 LCD 布局与 I²C1 总线锁死自恢复：基于 `main`（`31ee6f2`）接入 F413 I²C1（`0x58`）SGP30 每秒采集（20 ms 读等待、单次 CRC 抖动 5 s 保持，不改动冻结的 MQTT 1.2.0 公共契约与执行器策略）；同步将 ST7735 LCD 精简为 6 项大字布局（人数、联网状况、温度、湿度、空气质量含 `ECO2`/`TVOC`、光照强度 `LUX`），并加入 I²C1 9 时钟脉冲解锁与外设复位自恢复。主机回归通过（`test_sgp30`、`test_lcd_view`、18 项契约、33 项 K230 视觉），独立 AC6 编译链接 70 个对象生成 HEX（SHA256 `b1605e91ff7a76a5b98cad1e49f3f08561cece8c2cde33ae6c6d26c1a972a2f9`，保留 `0x08160000` 私有配置区）。经 ST-Link 烧录实板并通过 `COM4` 验收：验证 I²C1 锁死自动解锁（`before=scl:1,sda:0 -> after=scl:1,sda:1 busy=0`），AHT20（`0x38`、`27.02 °C`/`21.53 %RH`）、BH1750（`0x23`、`10.83 lx`）、SGP30（`0x58`、`valid=1`、`eCO₂=400–404 ppm`、`TVOC=1–9 ppb`）三颗传感器同时稳定在线 0 报错，4G `ONLINE` 与 `[ZJ-IR]` 正常。详见 `ecovision/firmware/stm32/SGP30.md`。

- 2026-11-28 实板供电优化与整机验收收尾：将电机（TB6612 `VM`）、灯环与红外发射模块（`ZJ-IR-V2`）改由独立电源模块供电并与 Nucleo 共地（`UART5` `PC12`/`PD2` 及其余控制信号脚不变），消除大负载压降引起的 EC200U 掉线与风扇起步延迟；板上保留已验收正式固件 `2f89a87` 与 K230 20 人 V4 模型，经免密总站 `smartroom.careerpathdesk.com` 实测风扇、模拟空调 `1.2.0` 与 4G 遥测均正常；同步更新 `ecovision/firmware/stm32/MODULE-WIRING.md`。

- 2026-11-27 K230新背景重训练：归档V1～V4权重/曲线/数据标签与SHA清单，最终目标0～20人。同一35图固定阈值V3=25/35、V4=30/35；同日相关布局不作独立准确率。V4已量化并上传，模型SHA7326229c…0cfd7；板端conf0.50/NMS0.45，20人场景600帧597正确、1漏检、2无效，约14FPS。用户确认机器重启、CanMV断开后STM32 PEOPLE更新为20；未做本轮物理断电/跨场景长测。设备入口只换模型及参数，UART/协议/ledger不变，旧模型与程序保留。详见ecovision/figurine-pilot/NEW-BACKGROUND-20261127.md。

- 2026-11-26 收尾同步（设备 `main` 已合入 #17 K230 冷启动自启、#18 接线参考、#14/#9/#19/#11、#20/#21/#22 双串口循环 DMA 与红外栈修复、#12 历史归档与 K230 离线自启 `README.md`）：
  - **板上实机基线**：用户已烧录并验收 `2f89a87`（与 `68da779` 固件源码树一致），包含 FreeRTOS 五任务框架（`heartbeatTask` / `ledTask` / `networkTask` / `environmentTask` / `visionTask`）、`USART2`/`USART6` 循环 DMA 接收（DMA1 Stream5 / DMA2 Stream1 + `AppHealth_Beat`）及模拟空调 `1.2.0` 链路；未移植旧 PR #13 中的旧 PE11 红外与重复看门狗。
  - **实板验收与 10 分钟并发基线**：2026-11-25 23:14 用户确认接线恢复后完成 1.2.0 验收（26°C/20°C 学习模块回执、恢复 AUTO 返回 `APPLIED`、控制台 `ONLINE / 1.2.0`）。23:24:55–23:35:00（605.1 s）COM15 只读并发采样 + 公开遥测 API 40/40 轮询通过：K230 有效 `EV1` 共 578 条（首 3 条残留 `17580–17582` + 连续 575 条 `18293–18867`，0 invalid），F413 正式 `PUBACK` 121 条（`seq=579..699` 无跳号），全程 0 异常，公开遥测推进至 `seq=848936083`。
  - **硬件未测项**：受控 `ORE`/溢出注入、K230 8 小时断流重握手、MQ135 实板采集、`I2C1` 总线锁死恢复均标为未测。
  - **仓库收口状态**：PR #12 已合并，非 `main` 分支已清理，Issue #7 / #8 已归档关闭；保留 `demo-20261125` / `.1` / `.2` 冻结 Tag。

- 2026-11-25 模拟空调联调：用户确认 F413 UART5 启动修复版烧录后云端正常，并确认 F103 OLED 精简版实板开机、调温、关机验收。F103 SSD1306 候选重新构建，HEX 与实板候选 27c326d 同 SHA256；F413 工程与已烧录的 d22c778 一致。温湿度阈值、无人和异常降级按主机策略用例验证，现场日志未逐条记录。

- 2026-11-25 F413 模拟空调 UART5 启动探测失败时，每 3 秒补读模块地址。现场 66a6d75 一次启动只上报 1.1.0 且控制区隐藏，黑色 RESET 后恢复 1.2.0。重试修订保留灯扇输出，模块有效应答后重新宣告能力并输出 COM15 诊断。

- 2026-11-25 模拟空调 AUTO：用户确认网页 → F413 → ZJ-IR-V2 → F103 手动链路实板通过。在现有输出任务增加 AHT20 温湿度判断、K230 确认无人后一次 OFF、两分钟网页手动优先及 B1 释放后重新计时。红外模块应答通过 COM15 记录，F103 OLED 仍为实际执行验收。AUTO 固件的实板验收待完成。

- D03 评审修订（2026-11-24）：恢复冻结 1.0.0 MQTT 报文，五档 1.1.0 由私有配置显式启用。已覆盖命令解析、实际遥测和兼容回退。8 组 C、18 项契约、32 项 K230 回归通过，Keil 0 错误 3 告警。生产 Broker 读回命令发布规则 retain=false，独立客户端首次与重连订阅均为 QoS 1、保留消息 0。已记录上线前的 ACL 与历史消息清理条件。该候选待烧录和实板复验。

- D03 五档候选（2026-11-24）：固件保留 AUTO 2 档、B1 本地关闭与 120 秒租期，MQTT 通过可选 fan_level 支持 0–5，灯环亮灭。8 组 C 主机、17 项契约、32 项 K230 测试通过，Keil 0 错误 3 告警。旧版开关候选换电池后，用户现场确认远程开启风扇转动。五档候选尚待烧录及逐档实测。

- 第三轮 D03 在 8cba6ef 基线上实现风扇开关、远程租期、B1 优先、EC200U 下行与 ACK。通过 7 组 C、17 项协议、32 项 K230 主机测试。Keil Arm Compiler 6.24 编译 0 错误、3 警告，现有 Pack 路径解析通过隔离副本处理。当前为待实测候选。远控保持私有配置显式启用，须先核实 Broker 拒绝保留命令并限制设备 cmd/ack 权限，未在运行板上烧录或发控制命令。

- 2026-11-22 D02联合候选：已在原分支同步main ee86e0c，源码提交fd67c80同时包含LED安全退出与无效帧中断确认；控制/视觉/LED退出、17项契约及32项K230主机回归通过；Keil0错误481告警，HEX 1682b085…ffd47。候选见ecovision/validation/candidates/D02-combined-20261122/和CANDIDATE.json；本步只交付HEX，未烧录/硬件短测，D02待后续短测与队友合并。

### 合并前双方快照（历史保留）

- 2026-11-22 D02审查修复：原PR #2分支加入内部无效帧计数，控制回归RED/GREEN、视觉C、17项契约和32项K230主机检查通过。D01修复dbbb873已上传并回PR，等待维护者合入main；D02待同步main后生成包含两处修复的同一HEX并做用户新授权短测。当前修改后源码尚无新HEX，不代队友合并。

- 2026-11-22 D01审查修复：原PR #1分支增加LED失败返回时osThreadExit；实际入口主机回归先失败后通过，Keil重建0错误459告警，HEX 97cd5764…60840。新镜像尚未烧录；待审查者合入main，再由D02同步并做用户新授权的短测。既有实板证据保留，不合并main。

以下为原MicroPython截至11月18日的历史快照，不代表本轮C/HAL状态：

- 项目：NUCLEO-F413ZH + UniKnect Gen1 Pro 的板载环境监测；K230 人数未接入。
- 固件：官方 F413ZH MicroPython ELF 候选保存在上级项目 `work/`，本仓库不含固件。板端 COM15 已返回 `micropython` 1.27.0 preview，机器标识 `NUCLEO-F413ZH with STM32F413`；所选 ELF 文件名在原烧录截图中未完整显示。
- 代码：`src/main.py` 周期采集并调度 LCD 与 4G 上报；`src/environment.py` 读取 AHT20/PC5；`src/classroom.py` 定义 JSON 契约，光敏只报 ADC 原码。
- 电脑环境：日常使用 VS Code 工作区、Python 3.12、`uv` 和 `mpremote`；Thonny 4.1.7 已于 2026-11-18 从本机卸载。STM32CubeProgrammer 保留用于固件烧录与校验。
- 验证：主机四项单元测试及七份脚本语法检查通过；实板 I2C 扫到 0x38，AHT20/PC5 有实时读数。2026-11-18 重烧官方 F413ZH MicroPython 固件后已恢复 `/flash` 全部公开模块、EMQX 根 CA、交互写入的 `settings.py` 及 `main.py`（SHA256 全一致）；软复位与物理按 NUCLEO `RESET` 均已实测自启，用户目视确认 LCD 显示 `Temp: 27.1 C`、`RH: 28.9 %`、`Light ADC: 18292`、`People: --` 与 `4G MQTT: sent`，串口连续输出 `PUBLISHED`。此前 11 月 16 日已验证本机 SQLite 历史订阅与公开网页 WSS 实时接收；每分钟 NTP 校时后采集/接收差约 3–9 秒。
- Git：第 12 次 git `a19d72523e16d7f63a667efa33a903871be04184` 为本次更新前的检查点；当前编号以 Git 现查为准。
- 安全：设备账号与根 CA 仅存本地忽略文件；不复制组长程序。
- 下一步：为长期历史准备可访问的 HTTPS 服务；与队长接入 K230 人数和光照标定。断电重启、断网重连需独立实测。不要运行带示例 MQTT 凭据的 `examples/application.py`。

## 关键文件索引

- `README.md`：环境、配置和实板验证顺序。
- `src/settings.example.py`：无秘密配置模板。
- `provision.py`：交互输入密码并直接写板端运行配置，不落电脑明文文件。
- `src/classroom.py`：模拟载荷及编码。
- `src/environment.py`：板载 AHT20 与 PC5 光敏采样。
- `src/screen.py`：LCD 四项布局。
- `src/uplink.py`：4G、NTP、TLS 和 MQTT。
- `src/main.py`：板端运行入口。
- `src/cellular_check.py`：不使用账号的 4G 附着与 DNS 最小测试。
- `tests/test_payload.py`：电脑端契约测试。
- `移远杯-MicroPython.code-workspace`：VS Code 双根工作区与语法、测试、串口、REPL 任务。
- `check_syntax.py`：不运行板端代码的主机语法检查。

## 近期任务记录

- 2026-12-02 EC200U Batch 2 候选：第 59 次 git `c0267e29fd92a7db35010e205d9de8bb3a068f25` 接入语音边沿与串口时序采集，第 60 次 git `e42e984c8bd391ca67d53334ce275387a98fc5fc` 接入有界事件 FIFO。主机 Bash/PowerShell 入口均通过 28 组 C 和 66 项 Python 单测，Keil 0 错误、608 警告。应用 HEX 地址范围 `0x08000000..0x0801FEB7`，SHA-256 `E76C55CDF417CDBB8BA2FA8343E8F48BB3EA56021D5844AE5B7DEFFAFB44C97E`。本地候选未烧录。正式实测前需验证 Broker 事件主题 ACL 和网页仓配套版本。

- 2026-12-02 EC200U Batch 1：第 56 次 git `b9ce5056567b9b8595e3e5ca82d684a9e50bad06` 新增 net_diag 解析及主机测试。第 57 次 git `7cdf0a8708405c267fdbbb684f9802eb4b26a39f` 接入 AppNet 快照、串行诊断、重连打点与采集脚本。随后接入 LCD 诊断页与渲染测试。两种主机入口各通过 27 组 C、66 项 Python 单测及 LED 入口检查和 MicroPython 语法检查。Keil AC6 V6.16 Rebuild 0 错误、607 警告；未烧录。复测用 130 s 射频断开，历史恢复 62.729 s 与本机 `[NET_TL]` 的尝试内用时分别比较。

- 2026-11-30：按用户要求整理并上传完整模块接线与板间连接（PR #50），核对main源码和ST孔位，纠正旧TIM5/I2C频率表述，保留未知电压、模块脚序与试验窗户边界。

- 2026-11-30 防移动与 NAV 补充候选：主机回归通过，Keil AC6 6.16 重建 0 错误、3 条既有 HAL 告警。B1 优先、远程旧 epoch 拒绝、静态重标定与超时回退已有主机用例，真实喇叭、NAV 电压和实板执行器待验。

- 2026-11-30 防移动候选通过设备主机回归和 Keil AC6 6.16 重建（0 错误、3 条既有 HAL 告警）。本候选待 I2C 共存、风扇及桌面抗误报、真机倾斜和消警验收。

- 2026-11-22：同步共享PROGRESS与首页入口，更新灯扇动作用户反馈及实际关闭、供电、AUTO和远控等剩余事项；合并仅涉及进度文档，固件与契约未改。

- 2026-11-22：按最新“直接开”授权准备上传选定功能分支及证据，创建D01→main、D02→D01的两个PR供队友审查；不新增软件/硬件复验、不自动合并。最终链接及远端SHA见总控日报。

- 2026-11-22 本次实板复验：确认模型/源资产、纠正UART内侧引脚接线，保留net8一小时670/720与net9失败窗口；恢复候选和最小AUTO软件/构建通过，实测B1与正式遥测对应。用户放宽人数精度；负载缺席、空场景误检和最终固件稳定性未完成，不开PR。下一步先解决主UART稳定性并补实际负载，最终证据门槛通过后由用户开PR。

- 2026-11-22：按先完整验证后 PR 的要求准备 D01 独立 worktree，选择 1,586 个基础文件并修正入口/忽略规则；58 个工程引用齐全，主机检查与 Keil 0 错误/456 告警，HEX 与历史已烧录镜像同哈希；公共契约 16 通过/1 跳过，历史 44/44/20 复核。实板缺席，未烧录、推送或开 PR，下一步接入硬件补当前上报与 1 小时证据。

- 2026-11-18：官方固件重烧后完成板端恢复与自启验收：恢复 `classroom.py`、`environment.py`、`screen.py`、`uplink.py`、`mqtt_ca.pem` 与 `main.py` 至 `/flash`（逐文件 SHA256 与本地一致），用户交互写入 `/flash/settings.py`（密码未落盘）。软复位后连续打印 `PUBLISHED`；用户目视确认 LCD 实显（`Temp: 27.1 C`、`RH: 28.9 %`、`Light ADC: 18292`、`4G MQTT: sent`），并实测按 NUCLEO 物理 `RESET` 后先白屏再自动恢复显示与上报。主机 4 项单测与 7 份脚本语法检查全部通过，全历史安全扫描无凭据或无关代码；准备绑定并推送至公开 GitHub 远端。
- 2026-11-18：核对本机 Thonny 4.1.7 仍有卸载项与程序文件，完整备份并逐文件 SHA256 校验后运行原安装目录的卸载程序；退出码 0，卸载项与安装目录均已消失。README 改为 VS Code/uv/mpremote 操作与测试命令，四项数据契约测试通过；未改板端固件或设备文件。
- 2026-11-16：公开 GitHub Pages 实际订阅同一 EMQX 主题，显示实测温湿度/ADC、人数未接入；发现板端 `captured_at` 比服务接收时间落后约 8 分钟，网页标记“数据已过期”。`src/main.py` 增加每 60 秒 NTP 校时，主机四项测试和语法检查通过；新入口上传 COM15 设备并读回 SHA256 一致、软复位自启后持续上报，历史 API 的采集/接收差约 3–9 秒。公开网页重新连接后显示“实时数据”及实测 4G 链路状态。多条历史仍只在本机 SQLite。
- 2026-11-16：新增无密码落盘的 `provision.py`，板端写入 `settings.py` 并哈希比对；含密码配置不入电脑项目和 Git。临时运行 `src/main.py` 连续打印同一设备的 `PUBLISHED`，本机历史服务 `STORED` 相同序号，API 最新记录 `simulated:false`、温湿度/ADC 实测、人数和 lx 为 null。原厂占位 `main.py` 已备份到 E 盘后上传新脚本，软复位后历史服务继续收到新序号。公开网页浏览器端的逐值实收待核对；本机历史尚非云端历史库。
- 2026-11-16：官方硬件指导确认板载 AHT20-F、GL5528 光敏与 S502 MCU/模组切换；实板 I2C1 扫到 0x38，AHT20 约 25.2 °C/49.36%，PC5 ADC 约 22917。新增实测环境载荷：`simulated:false`、`people_count:null`、`light_lux:null`、`light_raw_u16`；LCD 用同次采样显示 ADC，用户目视确认清晰。EMQX 公共根 CA 1294 字节经板端 SHA256 校验，IPv4 TCP 和 CA 校验 TLS 握手成功。MQTT 凭据、QoS 1 发布和云端订阅未验证。
- 2026-11-16：板端 RTC 初始读数为 2015 年。`src/uplink.py` 临时运行 NTP 首次在厂商 `usocket.recv` 报 `UnicodeError`，`recvfrom` 同样失败；改用 `readinto(bytearray(48))` 后，板端返回 `NTP_UTC_OK (2026, 11, 16, 7, 0, 35)`，再次读取 RTC 为 2026-11-16 07:00:40 UTC。NTP 包校验和 RTC 写入通过；未使用 MQTT 凭据、未发布消息。下一步 TLS/MQTT 配置与设备自主发布。
- 2026-11-16：增加 `src/cellular_check.py`，依照官方 Network 示例对 EC200U 执行初始化、USIM 检查、4G 附着及 `example.com` DNS 查询。首次发现固件不提供标准名 `socket`，按官方 `modules/socket/udp.py` 用 `usocket as socket` 修正检查脚本及 `src/uplink.py`；实板重试返回 `CELLULAR_ATTACH_OK`、`CELLULAR_DNS_OK`，模组底层有 IPv6 `inet_pton` 报错但 IPv4 DNS 查询完成。未验证 NTP、TLS/MQTT 或网页。
- 2026-11-16：用户确认官方 LCD 最小例程运行正常。发现该无限循环任务仍占用 COM15，精确停止其 `uv/mpremote/python` 进程后，本工程 `src/screen.py` 增加单次模拟布局入口；主机语法检查、3 项既有单测通过，`mpremote run src/screen.py` 返回 `SCREEN_DEMO_DRAWN people=3 temp=24.3 humidity=47 light=320`，用户目视确认四项清晰且无重叠。没有上传脚本、写入固件或连接网络。
- 2026-11-16：用户 VS Code 截图证实 `mpremote` 经 COM15 返回 MicroPython 1.27.0 preview 与 NUCLEO-F413ZH 机器标识；本机只读 `fs ls` 及 `os.listdir('/flash')` 见 `boot.py`、`main.py`，`st7735.LCD`、`quectel.Network`、`umqtt.robust.MQTTClient`、`tls` 导入均成功。EC200U AT COM18 当前也已枚举。未运行 LCD 例程、上传文件或联网发布，下一步屏幕最小验收。
- 2026-11-16：为本工程建立 VS Code 专用工作区和配置文件，接入 Python 3.12、锁定 mpremote 1.29.0，配置语法检查、数据测试及板端串口任务。电脑端 3 项测试和两份脚本语法检查通过；Python/Pylance 在专用配置文件安装并列出。未执行实板串口任务或上传，REPL 状态待验。
- 2026-11-15：创建独立源码工程，记录第 1 次 git；电脑端三项载荷测试与语法编译通过。板端和云端验收尚未执行。

- 2026-11-22 PR #2审查7080789667：在原分支应用五文件补丁，先仅加入回归和计数声明，旧控制逻辑在无效帧被覆盖场景提前OCCUPIED/亮灯的断言失败；补齐生产代码后控制/视觉C通过，17项契约和32项K230主机检查通过。公共1.0.0字段/主题未改。待D01复审合入main再同步、重新Keil Build、记录SHA/HEX哈希并做指定短测；旧实板记录不改写。

- 2026-11-22 PR #1审查7080788516：核对FreeRTOS任务返回断言及CMSIS vTaskDelete路径后应用补丁；新增实际任务入口故障返回回归，修复前退出码1、修复后0。Keil0错误459告警（新增StartLedTask可标注noreturn告警），应用区边界及HEX哈希已核对。未将此缺陷认定为当前间歇上报的已证实根因；未烧录或合并main。详见ecovision/validation/review-fixes/D01/RESULTS.md。

- 2026-11-22：按用户要求新增PROGRESS.md与首页入口，分别记录已做/软件/实物观察及剩余任务，更新灯扇可动作反馈；仅文档同步，未新测或修改固件。

- 2026-11-22 联合同步：按用户指令把origin/main ee86e0c合入原D02分支；仅PROJECT_LOG.md与CANDIDATE.json冲突，双方历史逐条保留，候选沿用D02验证及旧版本信息、新HEX保持null。合并辅助脚本初次在内存处理冲突文本时失败，尚未写入即退出；修正解析后保留双方记录。同步源码以fd67c80提交后，Keil重建0错误481告警，HEX哈希及日志见候选目录；未修改已构建源码。本轮不烧录、不做实板短测、不合并D02到main。

- 2026-11-27：将今天新背景重训练和已发生的板端部署整理为独立PR候选；完整权重与最终kmodel配套，原图/私有配置/临时设备备份不入库。PC浮点评估与板端现场阈值分别记录；旧18人仍有错误。未改STM32/云端/契约，未在本次PR整理阶段再次操作硬件。PR整理复核K230主机33项、协议18项及权重/数据/kmodel完整性通过；WSL完整C脚本因无cc未运行，交由目标提交CI确认。
