<div align="center">

# inkdesk

**桌上的电子墨水信息牌固件** —— 天气 · 待办 · 农历 · 相册

![SoC](https://img.shields.io/badge/SoC-ESP32--S3-E7352C?style=flat-square)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1-1D9ED9?style=flat-square)
![Language](https://img.shields.io/badge/language-C-666666?style=flat-square)
![Display](https://img.shields.io/badge/display-800x480%204--gray-111111?style=flat-square)

[功能](#功能) · [硬件](#硬件) · [快速开始](#快速开始) · [首次使用](#首次使用) · [目录结构](#目录结构) · [开发](#开发) · [已知限制](#已知限制)

</div>

## 概述

inkdesk 是 Seeed reTerminal E1001（ESP32-S3R8 + 7.5" 800×480 单色电子纸，UC8179 控制器）的自定义固件：一块放在桌上的低频刷新信息牌。纯 C，基于 ESP-IDF v6.1，不依赖 Arduino。

设备绝大部分时间在深睡。一次完整的唤醒周期：

```
唤醒（定时 / 按键）→ 连 Wi-Fi → SNTP 对时（回写 RTC）→ 拉天气 → 整帧刷屏 → 深睡
```

默认 10 分钟一轮，间隔、时段、页面全部可在网页面板配置。镜像约 2.1 MB（其中点阵字库 0.9 MB），factory 分区 4 MB。

## 功能

### 信息牌（主页）

- 今日天气 + 三日预报 + 空气质量；底栏显示电量 / 充电状态 / SD 卡剩余容量
- 待办清单：最多 8 条，完成项实心勾选框 + 删除线，数据存 NVS，离线照常显示
- 农历与二十四节气本地计算（1900–2099，节气按太阳视黄经），不依赖网络
- 点阵字库 14 / 16 px 正文 + 26 / 62 px 粗体数字，编译进固件（覆盖 GB2312，缺字跳过）

### 天气详情页

- 62 px 大温度 + 天气图标 + 速览三格（体感 / 今日范围 / 明日范围）
- 「未来 24 小时」：自动摘要句（如「18–21 时降水概率最高 60%，出门带伞」）+ 温度曲线 + 降水概率柱；逐小时拉取失败或数据不足时同位降级为三日趋势
- 8 格指标：风 / 湿度 / 气压 / 能见度 / 紫外线 / 露点 / 云量 / 距日落
- 逐小时数据只在本次唤醒要显示该页时才拉取，节省 API 配额

### 电子相册

- 照片四级灰阶全屏轮播，来源 SD 卡 `photos/` 或机身 gallery 分区（约 28 MB，约 290 张），播放源可选（自动 = SD 优先无卡退机身 / 仅 SD / 仅机身）
- 面板页直接上传：浏览器内裁剪（cover / contain + 缩放平移）、伽马 / 自动对比度、实时四级灰阶预览（Floyd–Steinberg 抖动），所见即所得；支持缩略图浏览与单张删除
- `.ink` 原生格式（2bpp，与帧缓冲同布局），固件读文件直拷帧缓冲，零解码
- 翻页保留当前照片，定时刷新 / KEY0 换下一张，切换间隔面板可调

### 刷新计划

- 三种模式：**全天定时**（默认，昼夜按间隔刷新）/ **活跃时段**（工作日、周末各最多 8 段，如工作日 `07:00–08:30 + 18:30–23:00`、周末 `09:00–22:30`；时段外直接睡到下一段开始，可跨午夜、跨天）/ **仅手动**（不定时唤醒，出差度假用）
- KEY0 短按在任何模式下都是「临时看一眼」的出口；RTC 时间不可信时活跃时段退回普通间隔

### 配网与配置面板

- Wi-Fi 配网：SoftAP Captive Portal，屏幕显示 AP 名与配网页二维码，扫码（或连 AP 后浏览器开 `http://192.168.4.1`）选网络填密码
- 长按 左+右 进入配置模式：已联网时只开 HTTP 服务，屏幕印带一次性令牌的 URL **大号二维码**，手机扫码直达，地址文字印在旁边兜底；连不上自动退到开放 AP `inkdesk-cfg-XXXX`，DNS 劫持连上即弹页
- 设备面板（`components/settings/panel.html`，手机 / 桌面自适应）：待办在线编辑、QWeather Key / Host / 坐标、刷新间隔与计划、相册上传与管理、网络（改 Wi-Fi 凭据）、系统（时区 / NTP / 低电量阈值）
- 各分区独立提交，POST 缺失字段保留 NVS 当前值；待办保存不重启，其余保存后重启生效
- 面板窗口有活动心跳（有人在用就不会被关），硬上限 60 分钟（低电量 10 分钟）只兜底忘关的标签页
- 安全模型：每次进配置模式生成一次性 8 位令牌，屏幕 URL 与表单提交都带 `?t=<令牌>`，未鉴权请求一律 403 且不回显令牌；API Key 以掩码显示（首尾各 4 位），原样提交视为未修改

### 板级支持

- PCF8563 RTC（SNTP 对时回写，深睡保持页码）、SHT40 温湿度、电池 ADC（16 次采样平均）
- SY6974B 充电芯片只读接入：充电时底栏显示「充电中 / 已充满」，避免失真的电压百分比
- 板载蜂鸣器（无源，LEDC 2.7 kHz）：按键唤醒响一声，进 / 出配置模式双响，定时唤醒不响

## 硬件

| 部件 | 器件 / 规格 | 固件用法 |
| --- | --- | --- |
| SoC | ESP32-S3R8（8 MB PSRAM） | 目标芯片在顶层 CMakeLists 固定 |
| 屏幕 | 7.5" 800×480 单色电子纸，UC8179 | 四级灰阶，整帧刷新 |
| RTC | PCF8563 | I2C，SNTP 对时回写 |
| 温湿度 | SHT40 | I2C |
| 充电管理 | SY6974B | I2C1，只读充电状态 |
| 存储 | microSD（FAT）+ 28 MB gallery flash 分区 | 相册照片 |
| 按键 | KEY0 = GPIO3，右 = GPIO4，左 = GPIO5 | 左 / 右为 RTC GPIO，ext1 唤醒 |
| 蜂鸣器 | GPIO45，无源 | LEDC 2.7 kHz |

## 快速开始

### 环境

- [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v6.1（release-v6.1）
- 目标芯片已在顶层 `CMakeLists.txt` 固定为 esp32s3，无需 `set-target`

### 本机构建与烧录

```bash
. ~/.espressif/tools/activate_idf_v6.1.sh   # 或你的 ESP-IDF 激活方式
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

> [!NOTE]
> 如果 `build/` 或 `sdkconfig` 是其他目标芯片留下的，先 `rm -rf build sdkconfig` 再构建，否则可能报 ADC 校准之类的莫名错误。

## 首次使用

1. **配网**：烧录后第一次开机没有 Wi-Fi 凭据，自动进入配网——屏幕显示 AP 名与配网页二维码，扫码（或连 AP 等自动弹出 / 手动开 `http://192.168.4.1`），选网络填密码。
2. **配置**：长按 左+右 1.5 s 进入配置模式，在面板页填 QWeather API Key、坐标、刷新间隔等，保存后自动重启。
3. **完成**：回到主页，等下一次定时刷新，或 KEY0 短按立即刷。

> [!IMPORTANT]
> 固件不内置 Key / Host / 坐标 / 时区，烧录或 `erase-flash` 后要先长按 左+右 进面板配一次。设备只使用自己写入的 NVS（配置存 `wx` / `sys`，待办存 `todo`，Wi-Fi 凭据存 `wifi` 命名空间），从其他固件迁移请先 `idf.py erase-flash` 再烧录。

> [!TIP]
> 刷新间隔默认 10 分钟（面板可配 1–1440）。间隔越短天气越新，但每次唤醒都会重连 Wi-Fi、做 TLS 握手并整屏刷新，耗电与 API 调用量随之增加：电池供电建议 30 分钟以上。

### 按键速查

| 操作 | 行为 |
| --- | --- |
| KEY0 短按 | 立即唤醒，强制一次完整联网刷新 |
| KEY0 唤醒后持续按住 1.5 s | 跳过重连直接进配网（换路由器 / 改 Wi-Fi 名后的显式入口） |
| 单按 左 / 右 | 翻页（主页 → 天气 → 相册）并走一次完整刷新；页码存 RTC 内存，深睡不丢、掉电回主页 |
| 长按 左+右 1.5 s | 进入 / 退出配置模式（进入后先松开一次，退出长按才生效） |
| 冷启动按住任意键 ≥ 1 s | 面板自检（按键唤醒不触发） |

## 目录结构

```
main/               装配 + 唤醒/深睡调度
components/
  epd/              UC8179 驱动，与面板参数解耦（参数由 models/ 提供）
  wifi/             Wi-Fi 连接管理 + SoftAP 配网门户（captive portal，含 DNS 劫持）
  settings/         设备面板网页（panel.html 模板 + token 渲染）+ 纯逻辑 schedule.c（刷新计划）
  weather/          天气子系统：provider 注册表 + 配置加载/保存 + QWeather 实现
  todo/             待办列表：纯逻辑编解码 + NVS 单 blob 存取
  album/            电子相册：.ink 容器 + 双存储目录枚举加载 + 续编号 + 播放配置
  gfx/              canvas + 点阵字渲染（字体二进制编译进 .rodata）
  qr/               迷你 QR 编码器（byte 模式 ECC-M V1-4，配网页二维码用）
  ui/               页面渲染，只画帧缓冲，不碰面板与电源
  calendar/         农历换算 + 二十四节气（纯逻辑）
  charger/          SY6974B 充电芯片寄存器接入
  model/            按 INKDESK_MODEL 选择 models/<机型>/ 下的源码参与编译
models/e1001/       机型相关：board（引脚/外设）panel（面板参数）layout（排版常量）
test/host/          主机端单测 + 页面预览渲染（不依赖 ESP-IDF）
```

换机型 = 新增 `models/<name>/` + `idf.py -DINKDESK_MODEL=<name> build`，通用组件不动。排版常量集中在 `models/e1001/layout.h`，页面代码不写死分辨率。

## 开发

### 主机端单测

与硬件无关的纯逻辑都有主机端单测（Web 转义、表单解析、天气配置校验、农历 / 节气、待办编解码、相册容器 / 续编号 / BMP 展开、刷新计划、QR 金样对拍、充电寄存器编码），不需要开发板：

```bash
cmake -S test/host -B build/host
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

`test_qweather_parse` 需要组件管理器拉取的 cJSON（不入库，`idf.py build` / `reconfigure` 后可用）；未拉取时该目标自动跳过，不影响其余单测。

### 页面预览渲染

主机端跑固件同一份页面代码，输出与真机刷屏逐像素一致：

```bash
cmake -S test/host -B build/host && cmake --build build/host --target render_page
./build/host/render_page build/preview.pbm                # 主页（today，默认）
./build/host/render_page build/wx.pbm \
    components/gfx/fonts/font_cjk.bin wx                  # 天气详情页
# 页面可选: today | wx | wx_off | config_sta | config_ap | provision
#           | album | album_bad | album_photo <file.ink>
python3 -c "from PIL import Image; Image.open('build/preview.pbm').save('build/preview.png')"
```

### 代码风格与约定

```bash
clang-format -i $(git ls-files '*.c' '*.h')
```

- 规则见 `.clang-format`（4 空格、100 列、函数大括号换行）；波形 LUT 与 DNS 应答字节数组用 `clang-format off` 保护
- 初始化期失败（Wi-Fi / HTTP 服务 / 面板无法工作）返回错误或 abort，让设备重启重试；运行期失败降级并记日志，不阻塞刷屏
- 有返回值的调用必须处理：`ESP_RETURN_ON_ERROR`、`ESP_ERROR_CHECK`，确实可以忽略时用 `(void)` 或注释说明
- 跨任务共享的计数 / 时间戳用 C11 原子（`stdatomic.h`），不用裸 `volatile`

CI（`.github/workflows/ci.yml`）：每次推送跑主机端单测 + ESP-IDF 固件构建。

## 硬件注意事项（实测）

> [!IMPORTANT]
> microSD 与面板共用 SPI：刷屏前必须 `SD_EN=1` 给 SD 槽上电、`SD_CS=1` 取消选卡，否则 SD 侧半供电经 ESD 二极管钳位共用线——短命令能过、整帧数据流被破坏，表现为「初始化都应答但屏幕不出图」。`board_init()` 已处理这个顺序，改 SPI 相关代码时别破坏它。

- 像素极性 **1 = 黑**；BUSY **低 = 忙**
- OTP 波形不可用，必须寄存器 LUT（PSR=0x3F），初始化序列见 `components/epd/epd.c`
- 面板 VDD 常供，只能靠 `0x07 0xA5` 深睡；唤醒后必须重走初始化
- 左 / 右键（GPIO5 / 4）是 RTC GPIO，用 ext1 `ANY_LOW` 唤醒；单按会短暂唤醒约 2 s，2 s 内没凑成双键长按就直接回睡，不刷屏不联网
- 蜂鸣器所在 GPIO45 是启动 strapping 脚，板上电路保证上电为低；`board_init()` 配好 LEDC 后才开始驱动

## 已知限制

- 深睡后 PSRAM 与面板 RAM 都失效，**每次唤醒都是整帧全刷**；窗口局刷只在同一次唤醒内成立。10 分钟间隔约每天 144 次全刷（全天定时模式），耗电明显高于 30 分钟；面板刷新寿命不是瓶颈
- SD 卡只在唤醒时探测一次，睡眠中插卡要到下次唤醒才反映到底栏；只支持 FAT / FAT32，目前只读取容量，没有文件读写
- 电量是电池电压估算（无库仑计），曲线按 Seeed 官方 ESPHome 示例标定（满电约 4.15 V = 100%）；充电末端和负载变化会让显示值浮动几个百分点，屏幕也只在唤醒时更新
- 深睡定时器用片内 RC 时钟，跨多天的长睡眠醒来时刻可能漂移几分钟；醒来后按 RTC 重新对表，窗口开始时刻自动收敛
- 按键提示音在 `app_main` 第一条语句触发，但从按下到响仍有约 200–300 ms 固定延迟（ROM / bootloader 启动，已开启唤醒跳过镜像校验）；即按即响需 light sleep 或硬件触发
- 配置页是明文 HTTP 且没有登录，一次性令牌只把「能连到设备」与「能改配置」分开；API Key 明文存 NVS（未启用加密）。维护窗口结束即关闭，不要当成安全的远程管理入口
- STA 模式要求手机 / 电脑与设备在同一局域网，路由器开客户端隔离时面板可能打不开（可长按 左+右 退出配置模式重试）
- 没有 OTA，刷新固件走 USB
