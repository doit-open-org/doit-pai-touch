# DOIT Pai Touch 小智语音助手

面向 DOIT Pai Touch 的 ESP-IDF 示例。主控 ESP32-S3 通过 [esp_xiaozhi 0.2.0](https://components.espressif.com/components/espressif/esp_xiaozhi/versions/0.2.0) 接入小智，板载 JL701 通过 RPC701 提供本地唤醒、麦克风上行和扬声器播放。触屏可完成 Wi-Fi 配网、查看对话字幕和结束对话。

## 购买

- [独立站购买](https://www.doiting.com/product/jimitu-smart-ai-learning-camera-for-kids-open-sdk-for-custom-ai-backend-integration/)
- [淘宝购买](https://item.taobao.com/item.htm?id=1109076078243&spm=a213gs.v2success.0.0.670c4831z7Tl3s)

## 联系我们

技术交流、硬件定制及商业合作，请发送邮件至：[lihonggang@doit.am](mailto:lihonggang@doit.am)。

## 编译与烧录

已在 ESP-IDF v6.2-beta1、16 MiB Flash 和 8 MiB 八线 PSRAM 的设备上验证。项目已指定目标芯片为 `esp32s3`。首次构建需要联网下载 [锁定版本的依赖](dependencies.lock)。

在项目根目录运行以下命令。按本机安装位置修改 ESP-IDF 路径，按设备实际串口修改 `PORT`。

```sh
source "$HOME/esp/esp-idf/esp-idf-v6.2-beta1/export.sh"
PORT=/dev/ttyACM4
idf.py build
idf.py -p "$PORT" -b 921600 flash
idf.py -p "$PORT" monitor
```

**首次从其他固件迁移前，请备份原机 Flash。** 上面的 `flash` 会写入引导程序、分区表和应用，替换原有启动流程。后续分区表和引导程序不变时，可仅执行 `idf.py -p "$PORT" app-flash`。用 `Ctrl+]` 退出串口监视器。

[分区表](partitions.csv) 沿用 ESP-IDF 默认的单应用布局。固件约 2.64 MiB，因此将默认的 1 MiB 应用分区扩大到 4 MiB。设备直接启动 `factory`，没有救援分区和 OTA 槽位。

| 分区 | 偏移 | 大小 | 内容 |
| --- | --- | --- | --- |
| `nvs` | `0x9000` | 24 KiB | 网络凭据与设备身份 |
| `phy_init` | `0xf000` | 4 KiB | 射频初始化数据 |
| `factory` | `0x10000` | 4 MiB | 小智应用 |

## 首次使用

1. **联网**。设备会尝试连接已保存的网络。首次使用可在屏幕选择 2.4 GHz Wi-Fi，输入密码后点「连接」。切换网络时点首页右上角的 Wi-Fi。已保存的网络可留空密码重连。
2. **激活**。如果屏幕出现激活码，在[小智控制台](https://xiaozhi.me)添加设备。绑定后设备会自动重新获取服务配置。
3. **对话**。看到「小智已就绪」后，说「你好小智」或点「开始对话」。看到「请说话」即可提问。每次播报结束后会继续聆听。点「结束对话」会取消本轮回复并返回「小智已就绪」，可再次唤醒。进入配网页或长时间无回应也会关闭语音通道。

也可以在网络列表选择「用手机配网」。手机连上屏幕显示的 `PaiTouch-XXXX` 热点，在浏览器打开 [192.168.4.1](http://192.168.4.1) 并提交网络信息。临时热点是开放网络，请在可信环境使用，未提交时约 5 分钟后自动关闭。

待机时由 JL701 在本地识别唤醒词，进入对话后才向云端发送麦克风数据。可用唤醒词取决于 JL701 固件，启动日志中的 `Wake word` 会列出本机支持的词。

## 项目结构

| 路径 | 职责 |
| --- | --- |
| [main/app_main.cc](main/app_main.cc) | 初始化存储、硬件、Wi-Fi 和小智服务 |
| [main/app/](main/app/) | `chat` 管理激活与对话，`speaker` 解码与播放，`ui` 绘制 LVGL 界面 |
| [main/board/](main/board/) | [板级接口](main/board/board.h)和[引脚配置](main/board/pins.h)，下分音频与显示驱动 |
| [main/wifi/](main/wifi/) | 网络扫描、凭据保存、自动重连和手机配网页 |
| [components/rpc701/](components/rpc701/) | JL701 串口协议库，`include` 提供公共接口，`src` 实现收发和事件处理 |
| [tests/](tests/) | 在电脑上运行的对话、音频、显示和 Wi-Fi 测试 |

RPC701 的 [协议定义](components/rpc701/protobuf/rpc_messages.proto) 和配套的 protobuf-c 生成代码一同入库，编译时无需额外安装协议生成器。应用通过板级接口使用 RPC701，不依赖外部板级工程。

## 硬件与排查

| 模块 | 接口 | GPIO |
| --- | --- | --- |
| JL701 | UART2，2 Mbaud | TX 17，RX 18 |
| JD9853 | SPI2，80 MHz | MOSI 38，SCLK 47，CS 48，DC 40，复位 21，TE 39，背光 41 |
| CST826 | I²C1，地址 `0x15` | SDA 45，SCL 42，复位 46 |

- **无法对话**。先检查串口是否依次出现 `Wi-Fi connected` 和 `Transport connected`。若点屏能对话但语音唤醒无效，检查 `JL701 audio ready` 与 `Wake word` 日志。
- **开机后首次播放**。[JL701 握手](main/board/audio/jl701_audio_link.cc)时先把播放音量调到 0%，读回确认后发送 320 ms 全零 PCM，让解码器在静音时启动。恢复并核对 55% 音量后，串口会显示 `JL701 output primed`。这一步在开机或链路重建时执行，正常约需半秒。每次对话的首段语音仍保留至少 60 ms 静音和 [40 ms 淡入](main/app/soft_start.h)。
- **排查开机弹响**。完全断电再上电，分别留意开机预热、第一次回答和第二次回答。如果在预热时也能听到弹响，需进一步检查 JL701 的 DAC 偏置和功放使能时序。音量读回值只能确认软件设置，无法反映扬声器端的电压变化。
- **播放不连续**。[播放任务](main/app/speaker.cc)将 Opus 解码为 16 kHz 单声道 PCM，目标预缓冲为 240 ms，每 10 ms 向 JL701 发送 160 个采样。查看 `speaker` 中的最大发送间隔 `max gap`、重新缓冲次数 `rebuffer` 和本地处理错误数 `errors`。
- **显示或触摸异常**。[显示驱动](main/board/display/)将原生 240 × 296 屏幕旋转为 296 × 240 横屏，触摸使用逆变换。双核分块旋转、双输出缓冲和 TE 同步用于减少撕裂。检查 `scanout` 的 TE 超时和 DMA 错误计数。

## 主机测试

在装有 Python 3、Clang 和 AddressSanitizer、UndefinedBehaviorSanitizer 运行库的 Linux 上执行以下命令，无需连接开发板。

```sh
python3 tests/run.py
```

测试覆盖结束对话、迟到的回复事件、再次唤醒、音频淡入与跨包连续性、RGB565 旋转、局部刷新、触摸坐标、4 行和 8 行 DMA 分块恢复，以及模拟 Wi-Fi 环境下的扫描、凭据、重连和配网流程。可用环境变量 `CXX` 指定支持 C++20 和上述运行库的编译器。
