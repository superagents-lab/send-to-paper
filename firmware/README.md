# PaperS3 Reader — 设备固件

M5Stack PaperS3 上的稍后读阅读器。开机秒开缓存列表 → 触摸选文 → 墨水屏分页阅读 → 标记已读；空闲休眠显示当日黄历。

- **框架**：Arduino（ESP32-S3）via PlatformIO
- **显示/触摸**：M5Unified + M5GFX（自动识别 PaperS3 墨水屏 + GT911 触摸，新版无需 epdiy）
- **字体**：STHeiti 黑体生成的抗锯齿 VLW 字库（缺失时回退内置 efont）

## 配置

```bash
cp src/config.example.h src/config.h   # 已 gitignore
```

`src/config.h`：`WIFI_SSID`/`WIFI_PASS`（你的 2.4G Wi-Fi）、`SERVER_BASE`（默认 `https://papers3.fatwang2.com`）、
`READER_TOKEN`（与服务端一致）、`SLEEP_AFTER_MINUTES`（无操作几分钟后深睡，0=不睡）。

> 仓库里的 `config.h` 已预置正确的 `SERVER_BASE`/`READER_TOKEN`，只需填 Wi-Fi。

## 编译与烧录

```bash
pio run                 # 编译
pio run -t upload       # 烧录（USB-C 连接）
```

> ⚠️ 设备空闲 `SLEEP_AFTER_MINUTES` 分钟后深睡，USB 串口会消失、无法烧录。
> 烧录前先**单击侧键唤醒**，或**长按侧键进下载模式**（背面红灯闪）。

串口日志不能用 `pio device monitor`（需 TTY），用仓库脚本：`python3 /tmp/read_serial.py`（注意每次会复位设备）。

## 抗锯齿中文字库（VLW）

正文用从系统 STHeiti 黑体生成的抗锯齿 VLW 字库，放在独立的 `font` 原始 flash 分区，**内存映射读取（零 RAM）**；
分区为空时自动回退内置点阵 efont。覆盖 ASCII + GB2312（约 6763 汉字）+ 常用标点符号。

**换字体/字号时重做**：
```bash
python3 tools/generate_vlw.py          # 生成 data/font.vlw（默认 STHeiti 34px，约 6.8MB）
pio run -t upload                      # 烧 app（含分区表）
python3 ~/.platformio/packages/tool-esptoolpy/esptool.py \
  --chip esp32s3 --port /dev/cu.usbmodemXXXX --baud 1500000 \
  write_flash 0x410000 data/font.vlw   # 字库刷到 font 分区
```
改字体：`tools/generate_vlw.py` 的 `FONT_PATH`/`PIXEL`；改字号：`src/main.cpp` 顶部 `*_PX` 常量。

## 操作

**列表页**
- 点文章 → 进入阅读（先「打开中…」即时反馈）
- **侧键 → 联网同步**（右上角状态行：同步中… → ● 已更新 时间 / × 同步失败）。开机不自动同步，秒开即可读。
- 底部两行：今日 / 累计 阅读时长 + 字数

**阅读页**（顶部一条：左「< 列表」返回，右「已读 √」标记已读）
- 点左 1/3：上一页 | 点右 2/3：下一页 / 末页则标记已读
- 侧键：下一页 | 阅读进度自动记忆

**休眠**：空闲 `SLEEP_AFTER_MINUTES` 分钟 → 深睡，屏幕显示**当日黄历**（墨水屏零耗电常显），按侧键唤醒。

## 硬件 / 分区

PaperS3 = ESP32-S3R8（8MB 八线 PSRAM）+ 16MB Flash。官方平台无专用板型，用同款硅片的
`m5stack-cores3` 画像编译（八线 PSRAM = `qio_opi`），运行时 `M5.begin()` 让 M5GFX 自动识别面板/触摸。

自定义分区表 `partitions_papers3.csv`：单 app(4MB) + `font` 原始分区(7.5MB) + LittleFS(~4.4MB，存缓存/统计)。

## 已实现

- 离线优先缓存（LittleFS）：列表 / 正文 / 阅读进度；**开机秒开、断网可读**
- Wi-Fi 看书时关闭、温和重连（不 eraseap，避免路由器拒绝频繁重连）；离线标记已读下次同步补传
- 抗锯齿 VLW 中文字库（flash mmap，零 RAM）
- 阅读统计（今日/累计 时长+字数）、阅读进度记忆、任意页快速标已读
- 同步状态可见（局部快刷右上角，不整屏闪）
- 黄历休眠屏（同步时拉 `/api/almanac` 缓存）
- 同步时清理"已在别处读完"的孤儿缓存

## 已知限制

- TLS 用 `setInsecure()` 跳过证书校验（个人设备够用；要严格可改固定根证书）
- 翻页/列表为整屏刷新（仅状态行做了局部刷新）
- 字库覆盖 GB2312；生僻字/繁体可能缺字（显示空白）
- 开机不自动同步（手动按侧键）；设备无 RTC 校时，"今日"按最近一次同步返回的日期界定
