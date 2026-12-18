# GL8_J1850

ESP32 上的 GL8 GM Class 2 / J1850 VPW 实验项目。支持被动监听、Wi-Fi 仪表、LittleFS 分段记录及 OBD 诊断测试。

使用 PlatformIO 的 esp32dev 环境运行 `pio run`。GPIO25 接收，GPIO26 发送，必须经过匹配的外部收发电路。请勿直接把车辆总线接到 GPIO。

默认热点 GL8_InfoCenter 无密码，控制和日志接口未鉴权。仅限受控环境测试。油耗换算尚未标定，实车主动发送尚未验证通过。

安装 pyserial 后可用 `python tools/dump_logs.py --port COM3 --output capture_logs` 导出，按实际串口调整。使用 `python tools/parse_j1850_bin.py capture_logs/j1850_00.bin` 解析。extract_and_clear_logs.py 会清空设备日志。

lib/J1850VPW 基于 [VoodooMods](https://github.com/voodoomods/J1850-VPW-ESP32-Interface-GM-Class2) 和 [Stepan Matafonov](https://github.com/matafonoff/J1850-VPW-Arduino-Transceiver-Library) 的工作，包含本项目的发送回读诊断修改。许可见该目录下的 LICENSE。
