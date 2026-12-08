# SHADOW PRISM 241 — 便携式主飞行显示（PFD）设计与使用手册
# SHADOW PRISM 241 — Portable Primary Flight Display: Design & User Manual

**中英文对照版 / Bilingual Edition (CN–EN)** · [PDF 说明书下载 / Download PDF Manual](docs/SHADOW-PRISM-241-Manual-CN-EN.pdf) · 固件版本 / Firmware: fix12.6 · 平台 / Platform: Waveshare ESP32-S3-Touch-AMOLED-2.41 (V2)

---

## 1. 项目概述 / Project Overview

### 1.1 中文

本项目受「SHADOW PRISM」DIY 玻璃座舱视频启发，在 Waveshare ESP32-S3-Touch-AMOLED-2.41 开发板（硬件 V2 / Rev2.0）上实现一台便携式主飞行显示（Primary Flight Display, PFD）。固件基于 ESP-IDF v6.0.1 与 LVGL 9.6，在 600×450 横屏 AMOLED 上呈现姿态仪、地速带、高度带、垂直速度与航向指示，并接入板载六轴 IMU、实时时钟以及外接 LC76G GPS 模块。姿态、气压高度与航向还可由外部传感器节点通过 ESP-NOW 无线遥测实时注入（协议见第 6 节）。

一期（phase 1）范围：PFD 界面复刻、板载 IMU 姿态解算、RTC 时钟、LC76G 的 GGA/RMC 解析（地速、航迹、定位与卫星数、UTC 时间、GPS 高度）、ESP-NOW 遥测接收、QNH 与航向标的触控调节、USB 串口控制台。全部功能已于 2026-11-23 在实机上验收通过（姿态面板约定、GPS 定位、15 FPS、BOOT 归零、触控对位）。

后续迭代：fix11 增加**静止航向保持**（静止检测 + 陀螺零偏在线重估，治静止航向漂移）；fix12 系列增加 **SD 飞行记录**（侧键单击录制、10 Hz CSV、停录自动转 KML）与 **Wi-Fi 文件管理**（侧键双击开 AP，网页端下载/删除/转 KML），并完成内部 RAM 治理。fix11 与 fix12 的功能已于 2026-11-26 全部实机验收（航向 206 秒恒定 001、漂移 0°；KML 自动转换、AP 开关均正常），详见第 4、8 节。

> **重要声明：本设备为台架演示 / 参考系统（advisory），不是经认证的航空电子设备，不得用于导航或作为飞行参考。**

### 1.1 English

Inspired by the "SHADOW PRISM" DIY glass-cockpit video, this project implements a portable Primary Flight Display (PFD) on the Waveshare ESP32-S3-Touch-AMOLED-2.41 board (hardware V2 / Rev2.0). The firmware, built on ESP-IDF v6.0.1 and LVGL 9.6, renders an attitude indicator, ground-speed tape, altitude tape, vertical speed and heading on the 600×450 landscape AMOLED, using the onboard 6-axis IMU, the real-time clock, and an external LC76G GPS module. Attitude, barometric altitude and heading can also be injected live by an external sensor node over ESP-NOW telemetry (protocol in Section 6).

Phase-1 scope: the PFD user interface, onboard-IMU attitude solution, RTC clock, LC76G GGA/RMC parsing (ground speed, course, fix and satellite count, UTC time, GPS altitude), the ESP-NOW telemetry receiver, touch adjustment of QNH and the heading bug, and a USB serial console. All functions were verified on real hardware on 2026-11-23 (panel-frame attitude, GPS fix, 15 FPS, BOOT cage, touch alignment).

Later iterations: fix11 added the **stationary heading hold** (stillness detection + online gyro-bias re-estimation, curing the at-rest heading drift); the fix12 series added the **SD flight recorder** (side-key click to record, 10 Hz CSV, automatic KML conversion on stop) and the **Wi-Fi file manager** (side-key double-click opens an AP; download / delete / convert from a web page), plus an internal-RAM overhaul. The fix11 and fix12 features were all verified on hardware on 2026-11-26 (heading constant at 001 for 206 s with 0° drift; automatic KML conversion and AP toggling working) — see Sections 4 and 8.

> **Notice: this is a bench / advisory demonstration system, not certified avionics. Do not use it for navigation or as a flight reference.**

---

## 2. 硬件 / Hardware

### 2.1 中文

| 部件 / Part | 说明 / Description |
|---|---|
| 主板 / Board | Waveshare ESP32-S3-Touch-AMOLED-2.41，**硬件 V2（Rev2.0 丝印）**；V1/V2 引脚不同、例程不通用，本固件仅适用于 V2 |
| 主控 / SoC | ESP32-S3R8：双核 240 MHz，16 MB Flash，8 MB PSRAM，2.4 GHz Wi-Fi / BLE 5 |
| 显示 / Display | 2.41″ AMOLED，600×450（横屏；原生 450×600 竖屏经 MADCTL MX\|MV 旋转），RM690B0 驱动，QSPI 接口 |
| 触控 / Touch | FT6336 电容触控（I2C 0x38），固件采用轮询读取 |
| IMU | QMI8658 六轴（加速度 + 陀螺，I2C 0x6B），±8 g / ±512 dps |
| RTC | PCF85063（I2C 0x51） |
| IO 扩展 / Expander | TCA9554（I2C 0x20）：EXIO0 = 显示复位，EXIO1 = 触控复位 |
| 电源 / PMIC | ETA6098；MX1.25 锂电池接口（带充电） |
| GPS | 外接 LC76G 模块，接板载引出 UART 口（见 `hardware/pins-and-wiring.md`） |
| SD 卡槽 / SD slot | MicroSD，SDMMC 1-bit：CMD = GPIO5、D0 = GPIO6、CLK = GPIO4；飞行记录存 `/sdcard/flight_logs/` |
| 侧键 / Side key | GPIO15（板上标 PWR，低电平有效）：单击 = 录制开关、双击 = Wi-Fi 文件管理开关。**该键与硬件电源锁存电路共用，长按约 2 秒会硬件断电/重启，固件已移除长按手势（见 4.1 节）** |
| 电池检测 / Battery sense | ADC2 通道 6（GPIO17），×3 分压，曲线拟合校准；ADC2 与 Wi-Fi 共用，采样约 1 Hz、失败重试并保持上次值 |
| USB | Type-C 原生 USB（GPIO19/20）：刷机 + 串口控制台（COM9 @ Windows） |

**电池注意事项：** 板子接有锂电池时，拔掉 USB **不会**断电——电池会继续供电。需要彻底断电重启时，必须同时拔 USB 并断开电池，等待约 10 秒后再上电。GPIO16 是电池通路保持（latch）引脚，固件开机即拉高。

### 2.1 English

See the table above (bilingual). Key points in English:

- The firmware targets **hardware V2 only** (Rev2.0 silkscreen). V1 and V2 have different pin maps and their example code is not interchangeable.
- **Battery note:** with a lithium battery attached, unplugging USB does **not** power the board down — the battery keeps it alive. For a true cold restart, unplug USB **and** disconnect the battery, wait ~10 s, then power up again. GPIO16 is the battery-path hold latch and is driven high at boot.
- The Type-C port is native USB (GPIO19/20) and carries both flashing and the serial console; the GPS uses the separate UART header, so there is no pin conflict.

---

## 3. 界面与功能 / UI & Functions

### 3.1 中文

![PFD 界面预览 / PFD UI preview](docs/pfd_preview.png)

界面布局（600×450 横屏，与上图一致）：

- **顶栏**：日期 | 时间（RTC，或 GPS 授时）| GPS 状态（如 `GPS FIX 15 SAT` / `NO FIX` / `NO GPS`）与 GPS UTC | 气压基准（inHg）、VS 数字、大高度读数；左上角为**数据源标志**（见下）。
- **左侧**：地速带（蓝色）与中央数字窗，下方有 m/s、km/h 公制小读数。
- **中央**：姿态仪（ADI）——渐变天空 / 棕色地面球、俯仰梯（±10/20/30）、滚转刻度与黄色指针、粉色飞行指引（FD）杆、固定黄色飞机符号、HDG / ALT 角标。
- **右侧**：高度带（蓝色）与中央数字窗、VS 刻度（×100 fpm，绿点指示）、0 ft 以下红色斜纹区。
- **底部**：HSI 罗盘弧与航向数字窗（如 `001 MAG`）；GPS 高度（米，如 `37 M`）；QNH −/+ 按钮；**ALT SRC** 来源框。
- **左下角**：FPS 诊断读数。
- **记录指示**（fix12 起）：位于左上角日期下方一行、数据源标志右侧，显示记录器 / Wi-Fi 状态：`[SD RDY]` 就绪、`[* REC]` 录制中（红/白约 2 Hz 闪烁）、`[KML...]` 停录后 KML 转换中（琥珀色）、`[NO SD]` 无卡、绿色 `WIFI: 192.168.4.1` 文件管理开启。显示优先级：Wi-Fi > REC > KML > NO SD > RDY。语义要点：`[SD RDY]` 出现即代表 CSV 已完整落盘**且** KML 已转完（见 4.2 节）。

**数据源与优先级（fix10 起）：**

| 量 / Quantity | 优先 / 1st | 次选 / 2nd | 兜底 / Fallback |
|---|---|---|---|
| 姿态 Pitch/Roll | ESP-NOW 遥测 | 板载 QMI8658 IMU | — |
| 高度 Altitude | ESP-NOW 气压高度 | **GPS 高度**（定位有效时） | 演示发生器 |
| 垂直速度 VS | ESP-NOW | GPS 高度微分（τ≈2 s 低通） | 演示发生器 |
| 航向 Heading | GPS 航迹（地速 > 3 kt 时） | ESP-NOW | 陀螺积分（会漂移） |
| 地速 GS | GPS (RMC) | ESP-NOW | `--` |
| 时钟 Clock | GPS UTC | PCF85063 RTC | — |

**标志语义：** 顶栏数据源标志与 ALT SRC 框始终如实报告当前高度来源——`GPS`（绿）= GPS 高度，`ESPNOW`（绿）= ESP-NOW 气压高度，`DEMO`（橙）= 演示发生器（仅当高度确由演示数据驱动时出现）。GPS 高度是几何高度，**不受 QNH 修正**（QNH 只修正气压源）；GPS 定位丢失超过 10 秒后回落到演示源，DEMO 标志随之回来；短暂丢失（<10 s）时高度带保持最后有效值。

### 3.1 English

Layout (600×450 landscape, as in the preview above): top bar with date, time (RTC or GPS-disciplined), GPS status and UTC, baro setting in inHg, digital VS and the big altitude readout, plus the **data-source flag** at the top-left. Left: blue ground-speed tape with a centre digital window and metric sub-readouts. Centre: attitude indicator with gradient sky/brown ground ball, pitch ladder (±10/20/30), roll scale and pointer, pink flight-director bars, fixed yellow aircraft symbol and HDG/ALT corner chips. Right: blue altitude tape with centre window, VS scale (×100 fpm, green dot) and red hatching below 0 ft. Bottom: HSI compass arc with the digital heading window (e.g. `001 MAG`), GPS altitude in metres (e.g. `37 M`), QNH −/+ buttons and the **ALT SRC** source box. A small FPS readout sits at the bottom-left for diagnostics. Since fix12 there is also a **recorder indicator** at the top-left, on the line below the date and to the right of the source flag: `[SD RDY]` ready, `[* REC]` blinking red/white while recording, `[KML...]` in amber while the post-stop KML conversion runs, `[NO SD]` with no card, and green `WIFI: 192.168.4.1` while the file manager is on (priority Wi-Fi > REC > KML > NO SD > RDY). `[SD RDY]` means the CSV is fully on the card **and** the KML conversion has finished (Section 4.2).

**Source priority (since fix10)** is listed in the table above. The top-bar flag and the ALT SRC box always report the true altitude source: `GPS` (green), `ESPNOW` (green), or `DEMO` (orange — only while the demo generator really feeds the tape). GPS altitude is geometric and is **not** offset by QNH (QNH corrects the baro source only). If the GPS fix is lost for more than 10 s the source falls back to the demo generator and the DEMO flag returns; during a brief dropout (<10 s) the tape holds the last good value.

---

## 4. 操作说明 / Operation

### 4.1 中文

**BOOT 物理键（姿态归零 / cage）：**

- **轻按（< 1.5 s）**：把当前姿态校准为零点。屏幕闪示 `ATT ZERO SET`。典型用法：板子平放（面板约定下平放读数为俯仰 −90、全地面）时轻按 BOOT，即可把平放姿态设为水平参考。
- **长按（≥ 2 s）**：清除归零，回到绝对姿态，屏幕闪示 `ATT ABSOLUTE`。
- 归零在向量空间实现（捕获融合后的天空向量作参考），只存于 RAM，重启失效。注意：上电/复位瞬间按住 BOOT 仍会进入 ROM 下载模式（硬件行为，不变）。
- 开机后约 1.5 秒内请保持板子静止（陀螺零偏标定）。

**侧键（GPIO15，板上标 PWR）——飞行记录与文件管理：**

- **单击**：开始 / 停止 SD 录制。因需与双击区分，REC 在松手后约 0.35 秒才触发，此延迟为设计预期。细节见 4.2 节。
- **双击**（350 ms 窗口内连按两下）：开 / 关 Wi-Fi 文件管理，见 4.2 节。
- **⚠ 绝不要长按这颗键。** 它与板子的硬件电源锁存电路共用：按住约 2 秒，硬件会直接断电 / 重启（实机证实）。固件原先的「长按 2 秒开 Wi-Fi」手势已在 fix12.2 移除——现在按住多久都不会触发任何功能（800 ms 以上的按压视为无效，也不触发 REC）。

**触控按钮：** 左下 HDG −/+ 调航向标（点按 ±1°，长按 ±10°）；右下 QNH −/+ 调气压基准（点按 ±1 hPa，长按 ±5 hPa，高度按 27.3 ft/hPa 相对 1013.25 hPa 修正，仅作用于气压源）。

**串口控制台：** USB 连接，115200 波特率，提示符 `pfd>`（Windows：`python -m serial.tools.miniterm COM9 115200`，退出 Ctrl+]）。

| 命令 / Command | 说明 / Description |
|---|---|
| `status` | 输出全部数据源与数值（主诊断命令）/ dump all sources and values (main diagnostic) |
| `gpsdump` | 转储约 512 字节 GPS UART 原始流为文本（解析器不停）/ dump ~512 raw GPS UART bytes as text |
| `settime YYYY-MM-DD HH:MM:SS` | 设置 RTC / set the RTC |
| `qnh [1013.9]` | 读 / 设 QNH（hPa）/ get/set QNH in hPa |
| `hdg [305]` | 读 / 设航向标（度）/ get/set heading bug in degrees |

**`status` 字段速查：**

| 字段 / Field | 含义 / Meaning |
|---|---|
| `attitude: pitch/roll/heading (bug) src=` | 姿态角、航向标、姿态来源（IMU / ESPNOW）|
| `imu raw (chip frame)` | 芯片坐标系原始加速度（g）/ 陀螺（dps），\|a\| 应 ≈ 1.00 静止时 |
| `heading hold:` | 静止航向保持状态（off / ACTIVE）与当前陀螺零偏（芯片系，dps）；保持中零偏会被在线重估、数值与开机值不同即其在工作的证据 |
| `still diag:` | 静止检测窗口统计：\|a\| 均值、最差轴加速度标准差 asd（g）、最差轴陀螺标准差 gsd（dps）、quiet 标志与已连续静止时长（ms）；保持不 engaged 时看此行定位是哪道门在拦 |
| `att zero:` | 归零状态：none / ACTIVE（含参考天空向量与 hdg0）|
| `baro: alt / vs / QNH src=` | 当前显示高度、VS、QNH 与高度来源（GPS / ESPNOW / DEMO）|
| `perf: fps= …` | 实测帧率与分段耗时：canvas att（姿态画布）/ tapes（刻度带）/ refresh / flush（copy 拷贝 + xfer 传输）/ strips 每刷条数 / flush/s / handler busy |
| `gps: alive fix sats gs course rmc_valid gga rmc bytes baud last_age` | 模块存活、定位质量、卫星数、地速、航迹、RMC 有效、GGA/RMC 句计数、**原始接收字节数**、**当前波特率（自动扫描/锁定值）**、最后句子年龄 |
| `gps pos / gps_alt / utc` | 经纬度、GPS 高度（米）、GPS UTC |
| `espnow: live frames` | ESP-NOW 是否有新鲜帧（2 s 内）与累计帧数 |
| `clock: … src=` | 当前时钟与来源（GPS / RTC）；`imu_ok` 为 IMU 健康标志 |
| `sd:` | SD 卡：mounted 与 free / total（MB，由 esp_vfs_fat_info 得出）|
| `rec:` | 记录器：idle / recording / CONVERTING KML，当前文件名与已录行数 |
| `wifi:` | Wi-Fi 文件管理：off / AP on |
| `battery:` | 电池电压与 SOC %（ADC2 / GPIO17）|
| `mem:` | 内部 RAM 余量与最大连续空闲块（字节）；最终版空闲约 72 KB、最大块 31,744 B |

### 4.1 English

**BOOT button (attitude cage):** a **short press (< 1.5 s)** sets the current attitude as the zero reference (screen flashes `ATT ZERO SET`) — e.g. cage the board flat on the desk to make the flat pose read level. A **long press (≥ 2 s)** clears the zero back to absolute attitude (`ATT ABSOLUTE`). The zero is a vector-space gravity reference held in RAM only. Holding BOOT during power-on/reset still enters ROM download mode (hardware behaviour). Keep the board still for ~1.5 s after boot (gyro bias calibration).

**Side key (GPIO15, labelled PWR):** a **click** starts/stops SD recording (it fires ~0.35 s after release — the double-click window — by design); a **double-click** toggles the Wi-Fi file manager. **Never hold this key:** it shares the board's hardware power-latch circuit, and holding it for ~2 s cuts power / reboots the board (hardware-verified). The original long-press gesture was removed in fix12.2; holding the key now fires nothing. Details in Section 4.2.

**Touch buttons:** HDG −/+ (bottom-left) adjusts the heading bug (tap ±1°, long-press ±10°); QNH −/+ (bottom-right) adjusts the baro setting (tap ±1 hPa, long-press ±5 hPa; altitude shifts 27.3 ft/hPa relative to 1013.25 hPa, baro source only).

**Serial console:** USB, 115200 baud, prompt `pfd>` (Windows: `python -m serial.tools.miniterm COM9 115200`, exit Ctrl+]). Commands and the `status` field glossary are in the bilingual tables above. Most useful diagnostics: `gps bytes=` counts raw UART bytes before parsing (bytes climbing but `gga=`/`rmc=` stuck at 0 means the stream is garbled — wrong baud), `gps baud=` shows the auto-baud scan/lock result, and `perf:` breaks the frame time into canvas, refresh and flush (copy + transfer) so any FPS regression is attributable.

### 4.2 中文 — SD 飞行记录与 Wi-Fi 文件管理（fix12 系列）

**录制：** MicroSD 在开机时挂载到 `/sdcard`（挂载失败不致命，指示显示 `[NO SD]`、按 REC 会闪示 `[NO SD]`）。单击侧键开始录制，文件名为 `/flight_logs/FLIGHT_YYYYMMDD_HHMMSS.csv`（GPS UTC，无 GPS 时用 RTC）；再单击停止。采样 **10 Hz**，19 列格式如下（时间带毫秒，由 1 Hz NMEA 之间用 esp_timer 插值）：

| 列 / Column | 含义 / Meaning |
|---|---|
| `Millis` | 开机毫秒计数 / ms since boot |
| `Date` `Time` | GPS UTC 日期与时间（HH:MM:SS.mmm）/ GPS UTC date & time |
| `Fix` | 0 无 / 1 仅时间 / 2 2D / 3 3D（由 GSA 解析；无新鲜 GSA 时回退：GGA 有效 ⇒ 3，否则时间有效 ⇒ 1）|
| `Sats` `HDOP` | 卫星数 / 水平精度因子（GSA）|
| `Lat` `Lon` `Alt_m` | 纬度 / 经度（度）/ GPS 高度（米）|
| `Speed_kmh` `Course_deg` | 地速（RMC 节 × 1.852）/ 地面航迹（度）|
| `Roll_deg` `Pitch_deg` `Heading_deg` | 姿态与航向（度）|
| `AccX_g` `AccY_g` `AccZ_g` | 飞机系加速度：AccX = −a_z（纵向，前 +）、AccY = a_x（横向，右 +）、AccZ = a_y（垂向，水平静止 +1 g）|
| `GLoad` | \|a\| 总过载 |
| `Bat_V` | 电池电压（ADC 缓存值，约 1 Hz）|

**停止顺序（fix12.3 定案）：** 停止时先 `fflush` + `fclose` —— CSV 在这一刻已完整落在卡上；随后指示变为琥珀色 `[KML...]`，后台任务把 CSV 转成同名 `.kml`，**转完才回到 `[SD RDY]`**。转换失败同样会解除 `[KML...]`（回 RDY 或 NO SD），不会卡死。

**KML 导出：** KML 2.2，琥珀色航迹线带 `<extrude>1</extrude>` + `<altitudeMode>absolute</altitudeMode>`（向地面拉出半透明琥珀色幕墙）；绿色 **Takeoff / Start** 地标（起始时间 + 高度）；红色 **Touchdown / End** 地标（结束时间、最大高度、最大地速、总记录点数）。只有 Fix ≥ 2 的行进入航迹。同一转换器也供网页端的 To KML 按钮使用，全局一次只跑一个转换。

**Wi-Fi 文件管理：** 双击侧键开启：ESP-NOW 暂停（这是落地后的地面功能），电台重启为 AP+STA（信道 1），热点 SSID **`My-Flight-Data`**、密码 **`12345678`**，浏览器打开 **http://192.168.4.1** 或 **http://amoled241.local**。页面为深色航空风，含：实时状态片（电池电压 + SOC、GNSS 定位 + 卫星数、记录器状态、SD 剩余 MB）；`/flight_logs` 文件表（复选框 + 全选，文件日期取自 FLIGHT_ 文件名时间戳）；**Download Selected** 批量顺序下载；每个 CSV 在对应 `.kml` 缺失时有 **To KML** 按钮；单个/批量**删除需经红色确认框**。再双击关闭：服务器、mDNS、AP 依次停，电台回到 STA 信道 1，ESP-NOW 恢复接收。只提供 `/flight_logs` 内的 `.csv` / `.kml`，文件名严格校验。**下载方式（fix12.6 起）：** 文件先整体读入 PSRAM，再以**单次响应、带精确 Content-Length、body 不分块**的方式发出（串口日志逐次记录文件名、大小与实际发送字节数）；仅当文件大到无法整体暂存时才回退为旧的分块发送。**使用建议：请用浏览器直连板子一次性下载，不要经过网盘中转或下载加速器**——实测中转环节曾把一份分块传输的 KML 污染成原始抓包式混合物，Google Earth 在第 1 行第 0 列即报错（见第 7 节）。

### 4.2 English — SD Flight Recorder & Wi-Fi File Manager (fix12 series)

**Recording.** The MicroSD mounts at boot as `/sdcard` (a mount failure is not fatal: the indicator shows `[NO SD]` and a REC press flashes `[NO SD]`). A side-key click starts recording to `/flight_logs/FLIGHT_YYYYMMDD_HHMMSS.csv` (GPS UTC, RTC fallback); a second click stops. Sampling is **10 Hz** with the 19-column format tabulated above (timestamps carry milliseconds, interpolated from esp_timer between the 1 Hz NMEA updates; Fix comes from the GSA sentence with a GGA fallback; AccX = −a_z longitudinal, AccY = a_x lateral, AccZ = a_y vertical at +1 g in level rest; GLoad = |a|; Bat_V is the cached ~1 Hz ADC value).

**Stop sequence (fix12.3).** On stop, the CSV is `fflush`ed and `fclose`d first — at that moment the data is completely on the card. The indicator then shows amber `[KML...]` while a background task converts the CSV to a same-name `.kml`, and **only returns to `[SD RDY]` when the conversion has finished**. A failed conversion also clears `[KML...]` (back to RDY or NO SD); it can never wedge.

**KML export.** KML 2.2: an amber track line with `<extrude>1</extrude>` + `<altitudeMode>absolute</altitudeMode>` (a translucent amber curtain down to the ground), a green **Takeoff / Start** placemark (start time + altitude) and a red **Touchdown / End** placemark (end time, max altitude, max ground speed, total recorded points). Only Fix ≥ 2 rows enter the track. The same converter backs the web To KML button; one conversion runs at a time.

**Wi-Fi file manager.** Double-click to turn it on: ESP-NOW pauses (a post-landing ground function), the radio restarts as AP+STA on channel 1 — SSID **`My-Flight-Data`**, password **`12345678`** — and the page is at **http://192.168.4.1** or **http://amoled241.local**. The dark aviation-style page shows live status chips (battery V + SOC, GNSS fix + sats, recorder state, SD free MB) and the `/flight_logs` file table (checkboxes + select-all; dates come from the FLIGHT_ filename timestamp): **Download Selected** (sequential), a per-CSV **To KML** button while the `.kml` is missing, and single/batch **delete behind a red confirmation dialog**. Double-click again to turn it off: server, mDNS and AP stop, the radio returns to STA channel 1 and ESP-NOW resumes. Only `.csv` / `.kml` files inside `/flight_logs` are served, with strict filename validation. **Downloads (since fix12.6)** are staged whole in PSRAM and sent as a **single response with an exact Content-Length and a raw, un-chunked body** (each download is logged with its name, size and bytes actually sent); the handler falls back to the old chunked streaming only for a file too large to stage. **Advice: download directly in a browser, in one step — do not route downloads through cloud-drive relays or download accelerators**: in the field, a relay corrupted one chunked KML download into a raw-capture-like mixture that Google Earth rejected at line 1, column 0 (see Section 7).

### 4.3 中文 — 航向保持（fix11，门限 fix12.5 定案）

**问题：** 板上没有磁力计，重力观测不到航向，陀螺零偏的任何残差都会直接积分进航向。最初的故障是：开机零偏标定只是任务启动后 1.5 秒的无门控平均（手持污染），且此后永不更新——实机出现过静止时航向以约 +2°/s 匀速增长、循环打转。

**机制：** IMU 循环用尾随 1 秒窗口做静止检测（最终门限）：

| 门 / Gate | 门限 / Threshold |
|---|---|
| \|a\| 均值 / mean \|a\| | 0.94–1.06 g |
| 加速度逐轴标准差 / accel stddev per axis | < 0.020 g |
| 陀螺逐轴标准差（原始值）/ raw gyro stddev per axis | < 2.0 dps |
| 幅值门 / magnitude gate | 零偏修正后 \|gyro\| 的 EMA < 4 dps（静止持续 6 秒后放宽到 < 12 dps）——防把匀速慢转误判为静止 |
| 冲击释放 / jolt release | \|a\| 跑出 0.90–1.10 g 或 \|gyro\| > 15 dps 时一个采样内释放 |

判为静止时：**冻结航向积分**（发布的航向恒定），并以 τ = 8 秒指数平均在线重估陀螺零偏；重估严格门控于静止，永远不会追赶真实转动。转动约 90° 再放下的情形：释放即时、放稳后新航向稳定保持。已知取舍：绕重力轴慢于约 4°/s 的匀速转动，对任何纯陀螺设计都与零偏不可区分。

**实机验证（2026-11-26）：** 航向 206 秒恒为 001（漂移 0°）；零偏由开机值在线收敛到约 (−4.96, −0.99, +0.09) dps。`status` 的 `heading hold:` 行显示状态与当前零偏，`still diag:` 行给出窗口统计。注意：fix11 初版的门限（|a| 0.97–1.03 等）在这台板子上从未 engaged——本机静止 |a| 均值是 **0.969**，正好低于 0.97 的下沿；fix12.5 放宽门限并加了 diag 行后才打通（见第 7 节）。

### 4.3 English — Heading Hold (fix11; gates finalised in fix12.5)

**Problem.** With no magnetometer, gravity cannot observe yaw, so any gyro-bias residual integrates directly into the heading. The original fault: the boot bias calibration was an ungated 1.5 s average taken right after task start ( easily polluted by handling) and was never updated afterwards — on hardware the heading climbed at ≈ +2°/s, wrapping continuously, with the board sitting perfectly still.

**Mechanism.** The IMU loop detects stillness over a trailing 1 s window (final gates in the table above): mean |a| 0.94–1.06 g, per-axis accel stddev < 0.020 g, per-axis raw-gyro stddev < 2.0 dps, plus a bias-corrected |gyro| magnitude gate (< 4 dps EMA, relaxing to < 12 dps after 6 s of quiet) that stops a smooth constant-rate rotation from being mistaken for stillness; a jolt (|a| outside 0.90–1.10 g or |gyro| > 15 dps) releases the hold within one sample. While still, **heading integration is frozen** and the gyro bias is re-estimated online (exponential average, tau = 8 s), gated strictly to stillness so it can never chase real rotation. Accepted corner case: a dead-level rotation about gravity slower than ~4°/s is indistinguishable from bias for any gyro-only design.

**Hardware verification (2026-11-26).** Heading constant at 001 for 206 s (0° drift); the bias converged online from its boot values to ≈ (−4.96, −0.99, +0.09) dps. `status` shows the state and current bias on the `heading hold:` line and the window statistics on `still diag:`. Note: the original fix11 gates (|a| 0.97–1.03 etc.) never engaged on this unit — its resting |a| mean is **0.969**, just below the 0.97 edge; fix12.5 widened the gates and added the diag line (see Section 7).

---

## 5. 刷机与构建 / Flashing & Building

### 5.1 中文

**警告：刷机前先备份原厂固件。** 用 esptool 读出整片 16 MB Flash 并校验文件大小恰为 16,777,216 字节，这是出问题时唯一的退路：

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 read-flash 0x0 0x1000000 C:\amoled241-backup\factory-16mb.bin
```

**日常更新（只刷应用，不要擦除）：**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

**全量刷机布局**（首次或恢复时，`firmware/bin/` 内含全套）：

| 文件 / File | 偏移 / Offset | 说明 / Note |
|---|---|---|
| `bootloader.bin` | 0x0 | 引导程序 / bootloader |
| `partition-table.bin` | 0x8000 | 分区表（应用分区 8 MB）/ partition table |
| `shadow_prism_241.bin` | 0x10000 | 应用（当前 fix12.6）/ application |

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 shadow_prism_241.bin
```

**从源码构建**（ESP-IDF v6.0.1，目标 esp32s3）：

```sh
. ~/esp/esp-idf-v6/export.sh
idf.py set-target esp32s3
idf.py build
```

依赖经 Espressif 组件注册表获取：`lvgl/lvgl` 9.6.0 与 `espressif/esp_lcd_sh8601`（RM690B0 与 SH8601 共用 QSPI 命令协议，固件以 SH8601 驱动 + RM690B0 初始化表驱动面板）；FT6336 / QMI8658 / PCF85063 / LC76G 均为手写驱动。源码快照见 `firmware/source/`。

### 5.1 English

**Back up the factory firmware first** (command above; verify the dump is exactly 16,777,216 bytes). Day-to-day updates are **app-only at 0x10000 with no erase** (command above). The full-flash layout is bootloader @ 0x0, partition table @ 0x8000, application @ 0x10000 (all three files are in `firmware/bin/`). Build from source with ESP-IDF v6.0.1 (`idf.py set-target esp32s3 && idf.py build`); dependencies come from the Espressif component registry (LVGL 9.6.0; the RM690B0 panel is driven through the SH8601 driver with an RM690B0 init table, as the two controllers share the QSPI command protocol), and the FT6336 / QMI8658 / PCF85063 / LC76G drivers are hand-written. The source snapshot is in `firmware/source/`.

---

## 6. ESP-NOW 遥测协议 / ESP-NOW Telemetry Protocol

### 6.1 中文

外部传感器节点通过 ESP-NOW（Wi-Fi STA 模式，信道 1，广播即可，一期无配对握手）以 10–20 Hz 发送一个固定 **40 字节** 紧凑结构体（小端序，定义于 `main/espnow_rx.h`）。接收端在收到帧后 **2 秒** 内视其为「live」。字段如下：

| 偏移 / Offset | 类型 / Type | 字段 / Field | 说明 / Description |
|---|---|---|---|
| 0 | uint32 | `magic` | 固定 0x50524644（'PRFD'）/ fixed magic |
| 4 | uint8 | `version` | 协议版本 = 1 / protocol version |
| 5 | uint8 | `gps_fix` | 发送端 GPS：0 无 / 1 2D / 2 3D |
| 6 | uint8 | `sats` | 发送端 GPS 卫星数 / sender satellites |
| 7 | uint8 | `reserved` | 保留 / reserved |
| 8 | float | `pitch_deg` | 俯仰（机头上为正）/ nose-up positive |
| 12 | float | `roll_deg` | 滚转（右翼下为正）/ right-wing-down positive |
| 16 | float | `heading_deg` | 航向 0..360 |
| 20 | float | `baro_alt_ft` | 气压高度（英尺，以 1013.25 hPa 为基准）/ baro altitude, ft |
| 24 | float | `vs_fpm` | 垂直速度（英尺/分）/ vertical speed |
| 28 | float | `gs_kt` | 地速（节）/ ground speed |
| 32 | uint8 | `utc_hh` | UTC 时 / hour |
| 33 | uint8 | `utc_mm` | UTC 分 / minute |
| 34 | uint8 | `utc_ss` | UTC 秒 / second |
| 35 | uint8 | `pad` | 填充 / padding |
| 36 | uint32 | `seq` | 发送端帧计数 / sender frame counter |

### 6.1 English

An external sensor node sends one fixed **40-byte** packed struct (little-endian, defined in `main/espnow_rx.h`) over ESP-NOW — Wi-Fi STA mode, channel 1, broadcast is fine, no pairing handshake in phase 1 — at 10–20 Hz. A frame counts as "live" for **2 s** after reception. The field table above is bilingual; sign conventions: pitch nose-up positive, roll right-wing-down positive, barometric altitude referenced to 1013.25 hPa.

---

## 7. 故障排查 / Troubleshooting

### 7.1 中文

以下条目全部来自本项目的真实开发历史（症状 → 根因 → 修复）：

| 症状 / Symptom | 根因 / Cause | 修复 / Fix |
|---|---|---|
| 屏幕全黑、开机日志 abort 重启循环 / black screen, abort loop | 对 esp_lcd_sh8601 调用 `esp_lcd_panel_swap_xy`，该驱动此接口恒返回 NOT_SUPPORTED，被 ESP_ERROR_CHECK 触发 abort | 横屏改走初始化表内 MADCTL 0x36 = 0x60 (MX\|MV)，16 px 偏移随轴换到 gap (0,16)，颜色 RGB565_SWAPPED（fix1）|
| 整幅画面对角剪切（如斜体字）/ diagonal shear | LVGL 局部刷新在 MV 寻址下逐窗错位：驱动按原样编程 CASET/RASET，不做坐标变换 | 改为整宽条带刷屏（现为按失效 Y 区间的全宽条带）（fix2 起）|
| 卡在开机网格测试图、顶部渗入一条 UI / stuck on grid self-test | 首帧第 1 条自 PSRAM 帧缓冲以 80 MHz QSPI DMA 时触发驱动的 PSRAM DMA 下溢标志，第 2 条命令回收撞上该标志返回 INVALID_STATE 且 in-flight 计数错位，刷屏在驱动内死等，LVGL 空转并饿死 I2C/USB | 每条先 memcpy 到内部 RAM 跳板缓冲再 DMA；信号量/回调在自检后才注册；flush_ready 单一出口必达（fix4）|
| 姿态动态方向反 / attitude moves the wrong way | 姿态参考帧按「手持盒子」约定（上边 = 机头），与面板仪表约定不符 | 面板帧定案：机头 = 屏幕内 −Z，俯仰 = atan2(−s_z, s_y)；上边朝自己倾 = 机头上 = 天空变多（fix7）|
| 航向数字窗数字只显示上半截 / heading digits clipped | LVGL 默认主题给普通对象加 16 px 内边距，航向窗未豁免，数字被顶出窗外 | 该窗 pad 清零并复位标签位置（fix8）|
| GPS 一直 NO GPS、gga/rmc 恒为 0，但 bytes 在涨 / GPS zero sentences, bytes climbing | LC76G 实际波特率为 **115200** 而非默认 9600，9600 下收到的是乱码流、无一句能通过 XOR 校验 | 固件自动波特率扫描（4800→38400→115200→9600，首个校验通过句即锁定）；用 `gpsdump` 可看原始流（fix9）|
| GPS bytes = 0 完全无数据 / no GPS bytes at all | 模块未供电或 TX 未落到 GPIO44（注意整插头也不能排除两家针序对调）| 查模块电源灯、TX→GPIO44 / RX→GPIO43、3V3 与共地 |
| 只有 4 FPS / only 4 FPS | LVGL DIRECT 对每个不相交失效区各调一次刷屏、旧回调每次整帧推送（一帧多次整刷）；约 25 个标签每周期无条件 set_text 触发重绘 | 只刷失效 Y 区间、条带 50→100 行、双跳板流水线、标签变更门控；实机 15.1 FPS（fix10）|
| 串口终端连不上 / 打不开（pyserial ClearCommError）| 卡死的固件会把板端 USB 一并拖死；且接电池时拔 USB 不断电，楔死状态保持 | 拔 USB **并断开电池**，等约 10 秒，只插 USB，开终端后按 RST |
| GPS 定位正常但静止时航向匀速增长循环 / heading climbs at rest with GPS fixed | 开机零偏是 1.5 秒无门控平均（可被手持污染）且永不更新，残差（本机约 2 dps）被航向积分读成慢转；静止时 GPS 航迹按规格不用 | fix11 静止保持：静止检测 → 冻结航向积分 + τ=8 s 在线重估零偏（见 4.3 节）|
| 航向保持从不 engaged（hold 恒 off、bias 与开机值一字不差、航向仍以约 −1.8°/min 漂移）/ hold never engages | 静止门限压线：本机静止 \|a\| 均值 **0.969**，低于初版 0.97 的下沿；当时哪道门在拦从外部不可见 | fix12.5：门限放宽（\|a\| 0.94–1.06、asd <0.020 g、gsd <2.0 dps），并新增 `still diag:` 行让每道门实时可见；放宽后 206 秒航向漂移 0° |
| 刷 fix12 后开机走到 console 处 abort 无限重启 / boot abort loop at console start | 内部 RAM 不足：新组件（FATFS/HTTP/mDNS）+ 三个新任务的内部栈吃掉余量，控制台 REPL 的 8192 字节任务建不出来，ESP_ERROR_CHECK 触发 abort | fix12.1：控制台栈改 4096 且三处检查改记日志续跑（永不致命）；recorder/sidekey/battery 任务栈移 PSRAM |
| 停录后没有 KML、指示直接回 [SD RDY]、日志 `KML task spawn failed` / no KML after stop | kml 转换任务用普通 xTaskCreate，6144 字节内部 RAM 栈分配不到（fix12.3 的转换计数按设计回滚，所以连 [KML...] 都不出现）| fix12.4：kml 任务栈改 PSRAM（xTaskCreateWithCaps）|
| 双击开 Wi-Fi 即 panic 重启，日志 `wifi:alloc eb len=752 type=4 fail` 后 LoadProhibited / AP start panics | 同根：内部 RAM 耗尽——显示刷屏跳板缓冲单个 100 行条占 120,000 字节内部 DMA RAM，Wi-Fi 驱动连 752 字节 beacon 缓冲都分不到，随后解引用空指针 | fix12.4：跳板条高 100 → 50 行（60,000 字节，释放约 60 KB；FPS 代价约 1 帧，最终约 14 FPS）；`status` 加 `mem:` 行留痕 |
| 长按侧键（PWR）约 2 秒板子断电/重启 / holding the side key powers the board off | 该键与硬件电源锁存电路共用，按住即触发硬件断电，固件的长按计时抢不过硬件 | fix12.2：长按手势彻底删除，Wi-Fi 开关改**双击**；按住不触发任何功能（见 4.1 节警告）|
| SD 卡正常但显示/状态里 free = 0 MB / SD free reads 0 MB | IDF 的 FATFS VFS 层根本没有实现 statvfs，`statvfs()` 恒失败、回退为 0 | fix12.1：改用 `esp_vfs_fat_info()`（FatFs f_getfree）|
| 网页端下载的 KML 被 Google Earth 在第 1 行第 0 列报 "not well-formed" / manager-downloaded KML rejected by Google Earth at line 1 col 0 | 传输链污染、非生成器问题：该文件经网盘中转到达 PC，内容实为原始抓包式混合物（带分块帧的文件列表 JSON 重复数百遍、原始 IP 包、mDNS 碎片、内存指针转储），仅末尾约 430 字节是真 KML；板端 `kml.c` 以同规模 10,045 行在主机复验，输出 272,732 字节 XML 良构。我方诱因：旧 `/download` 为裸分块传输、无 Content-Length，客户端无预期大小可核对，中转/加速环节易搞坏 | fix12.6：`/download` 改整体暂存 PSRAM 后单次 `httpd_resp_send`（显式 Content-Length、原始 body、发送字节核对）；使用上请浏览器直连一次性下载、不经网盘中转/下载加速器（见 4.2 节）|

### 7.1 English

All entries above come from this project's real development history. In brief: the black screen was an unsupported `swap_xy` call aborting at boot (solved by configuring landscape through the MADCTL entry in the init table); the diagonal shear came from partial-window flushing under MV addressing (solved by full-width strip flushing); the stuck-on-grid wedge was a PSRAM-DMA fail flag desynchronising the panel-IO transfer accounting (solved by bouncing every strip through internal RAM); the inverted attitude was a frame-convention error — the panel frame (nose = −Z into the screen) is now definitive; the clipped heading digits were LVGL's default 16 px theme padding on the readout box; "GPS zero sentences with bytes climbing" means the module is not at 9600 baud — **this LC76G runs at 115200** — and the firmware's auto-baud scan locks onto the first checksum-valid sentence; and 4 FPS was structural waste (several full-frame pushes per visual frame plus unconditional label redraws), fixed in fix10 (15.1 FPS measured). The fix11/fix12-era entries share two themes: the stationary heading drift and its stillness-gate near-miss (Section 4.3), and internal RAM — three separate failures (console REPL task creation aborting the boot, the KML task failing to spawn, the Wi-Fi driver failing a 752-byte beacon allocation and dereferencing NULL) all traced to internal-RAM exhaustion, with the 120,000-byte display bounce buffer as the largest single consumer; the final build keeps ~72 KB internal free. Separately: never hold the PWR side key (hardware power latch, Section 4.1), and SD free space comes from `esp_vfs_fat_info()` because the IDF FATFS VFS layer has no `statvfs` at all. Finally, a KML downloaded through the file manager once arrived at the PC (via a cloud-drive relay) as a raw-capture-like mixture — repeated file-list JSON with chunk framing, a raw IP packet, mDNS scraps and pointer dumps, with only the last ~430 bytes genuine KML — and Google Earth rejected it at line 1, column 0; the generator was exonerated by a host-side re-validation at the same 10,045-row scale (272,732-byte well-formed KML), and fix12.6 hardened `/download` with an exact Content-Length and a single raw response (Section 4.2).

---

## 8. 版本历史 / Version History

| 版本 / Version | 说明 / Summary |
|---|---|
| v1（首版整刷包）| 一期固件首版：PFD 界面 + IMU 姿态 + RTC + ESP-NOW 接收框架 + LC76G 驱动。实机黑屏（见第 7 节）/ first full-flash package; black screen on hardware |
| fix1 | 横屏改 MADCTL 初始化表配置、偏移随轴换位、RGB565_SWAPPED、红色自检帧 / landscape via init-table MADCTL, swapped colour format, red self-test frame |
| fix2 | DIRECT 全帧缓冲 + 整宽条带刷屏（治斜切）；刻度标签字符串池（治标签全同）；航向归一化 / full-frame strips cure the shear; label string pool; heading normalised |
| fix3 | 刷屏改信号量同步逐条推送 + 500 ms 看门狗（尝试解卡死，未中根因）/ semaphore-synchronised flush + watchdog (attempt; root cause missed) |
| fix4 | **显示管线定案**：内部 RAM 跳板缓冲 DMA、自检后注册回调、flush_ready 单一出口——卡死根治 / internal-RAM bounce buffer; the wedge is cured |
| fix5 | IMU 轴映射重做（芯片→飞机系旋转）+ 天空向量融合；新增 BOOT 姿态归零 / IMU axis remap + sky-vector fusion; BOOT cage added |
| fix6 | 陀螺俯仰通道符号翻转 + 极区滚转保持（其陀螺翻转后被 fix7 证明多余并回退）/ gyro pitch sign flip + pole guard (flip later reverted by fix7) |
| fix7 | **面板约定定案**：俯仰提取改 atan2(−s_z, s_y)、回退 fix6 陀螺翻转——姿态验收通过 / panel frame convention; attitude accepted |
| fix8 | 航向数字窗裁切修复（主题内边距）；GPS 原始字节计数 `bytes=` / heading-window clip fixed; GPS raw byte counter |
| fix9 | `gpsdump` 原始流转储 + 自动波特率扫描，锁定 115200——GPS 打通 / raw dump + auto-baud scan locks 115200; GPS works |
| fix10 | 高度源优先级 ESP-NOW > GPS > 演示、标志如实显示；FPS 结构优化（失效 Y 区间刷、100 行条带、双跳板、标签门控）实机 15.1 FPS——**一期验收关闭** / data-driven source flag; FPS optimisation, 15.1 FPS measured — **phase 1 closed** |
| fix11 | 静止航向保持：1 秒窗静止检测（\|a\| 0.97–1.03、标准差门 + 幅值门）→ 冻结航向积分并以 τ=8 s 在线重估零偏；status 新增 heading hold 行。仿真通过，但门限在实机上从未 engaged（见 fix12.5）/ stationary heading hold; simulation passed, gates never engaged on hardware |
| fix12 | 按用户手册新增 SD 飞行记录（侧键单击 REC、10 Hz CSV 19 列、停录自动转 KML）与 Wi-Fi 文件管理（长按开 AP My-Flight-Data、amoled241.local、网页下载/删除/To KML）；GSA 解析；status 新增 sd/rec/wifi/battery 行。实机开机在 console 处 abort 循环 / SD recorder + Wi-Fi file manager; boot abort loop on hardware |
| fix12.1 | 内部 RAM 修复①：控制台改不致命（4096 栈 + 记日志续跑）、recorder/sidekey/battery 任务栈移 PSRAM；SD 容量改 esp_vfs_fat_info（治 0 MB free）。记录功能实测正常 / non-fatal console, PSRAM stacks, SD info fix; recording verified |
| fix12.2 | 侧键手势：**长按删除**（与硬件电源锁存冲突、按住必断电重启），Wi-Fi 开关改**双击**；单击 REC 延迟约 0.35 s 为预期 / long press removed (hardware power latch), double-click toggles Wi-Fi |
| fix12.3 | 指示语义定案：停录后显示琥珀色 [KML...]，转换完成才回 [SD RDY]（落盘 fflush+fclose 本就有保证）；status rec 行显示 CONVERTING KML / [KML...] until conversion finishes, then [SD RDY] |
| fix12.4 | 内部 RAM 修复②③：显示跳板缓冲 100 → 50 行（释放约 60 KB）、kml 任务栈移 PSRAM；status 加 mem 行。实机验证：KML 正常转出、双击开 AP 无 panic、FPS 约 14 / bounce buffer halved, KML stack to PSRAM; KML + AP verified, ~14 FPS |
| fix12.5 | 静止门放宽（\|a\| 0.94–1.06、asd <0.020 g、gsd <2.0 dps）+ status 新增 still diag 行。**实机验收：航向 206 秒恒 001、漂移 0°，零偏在线收敛——fix11 关闭** / stillness gates widened + diag line; heading hold verified, 0° drift over 206 s |
| fix12.6 | `/download` 加固：文件整体暂存 PSRAM 后单次 `httpd_resp_send` 发出（显式 Content-Length、原始 body、发送字节核对与逐次日志），过大才回退分块。起因：一份经网盘中转的 KML 下载被传输链污染、Google Earth 第 1 行第 0 列报错（生成器已以 10,045 行主机复验排除）。**决定性验证（浏览器直连重下同一 KML 并在 Google Earth 打开）待实机确认** / /download hardened with Content-Length single-response sends after a relay-corrupted KML download; generator exonerated at 10,045 rows on host; decisive direct re-download check pending |

---

## 9. 已知限制与后续 / Limitations & Roadmap

### 9.1 中文

- **航向无绝对参考**：板上无磁力计。静止时由航向保持冻结（实测 206 秒漂移 0°，见 4.3 节）；运动时仅在地速 > 3 kt 时由 GPS 航迹修正，其余时间靠陀螺积分，长时间仍可缓慢漂移。绕重力轴慢于约 4°/s 的匀速转动与零偏不可区分（纯陀螺设计的固有取舍）。
- **Wi-Fi 文件管理是地面功能**：开启期间 ESP-NOW 接收暂停，关后恢复；请勿在飞行中开启。
- **最终版约 14 FPS**：fix12.4 为内部 RAM 余量把刷屏跳板条高减半，代价约 1 帧（见第 7 节）。
- **无板载气压计**：气压高度只能来自 ESP-NOW 外部节点；无节点时用 GPS 高度（几何高度，与气压高度存在系统差异）或演示数据。
- **GPS 高度是几何高度**，不受 QNH 修正；GPS 垂直速度由高度微分得出，噪声大于气压 VS。
- **姿态参考系为面板约定**：平放朝天读数为俯仰 −90（全地面），台架平放演示请用 BOOT 归零。
- 触控为轮询读取；GPS 为 1 Hz NMEA；ESP-NOW 一期无配对/加密。

**后续方向（未开工）：** ESP-NOW 外部传感器盒（气压计 + 磁力计）——提供真气压高度/VS 与磁航向，消除漂移；之后可考虑二期功能（进近指引、告警等）。

### 9.1 English

- **Heading has no absolute reference**: there is no magnetometer on the board. At rest the heading hold freezes it (0° drift over 206 s measured, Section 4.3); while moving it is only corrected by GPS course (GS > 3 kt) and otherwise integrates the gyro, so slow drift over long periods remains possible. A dead-level rotation about gravity slower than ~4°/s is indistinguishable from bias (an inherent gyro-only trade-off).
- **The Wi-Fi file manager is a ground function**: ESP-NOW reception pauses while it is on and resumes when it is switched off; do not enable it in flight.
- **The final build runs at ~14 FPS**: fix12.4 halved the flush bounce-buffer strip height for internal-RAM headroom, costing ~1 FPS (Section 7).
- **No onboard barometer**: barometric altitude can only come from an ESP-NOW node; without one, the tape uses GPS altitude (geometric — systematically different from barometric) or demo data.
- **GPS altitude is geometric** and not QNH-corrected; GPS vertical speed is differentiated from it and noisier than baro VS.
- **Attitude uses the panel convention**: lying flat, screen up, reads pitch −90 (all ground) — use the BOOT cage for flat bench demos.
- Touch is polled; GPS is 1 Hz NMEA; ESP-NOW phase 1 has no pairing/encryption.

**Roadmap (not started):** an ESP-NOW external sensor box (barometer + magnetometer) for true barometric altitude/VS and magnetic heading; possible phase-2 features afterwards (approach guidance, alerts, etc.).

---

*手册源文件 / Manual source: `docs/source/manual.md` · 界面预览 / UI preview: `docs/pfd_preview.png` · 引脚与接线 / Pins & wiring: `hardware/pins-and-wiring.md`*
