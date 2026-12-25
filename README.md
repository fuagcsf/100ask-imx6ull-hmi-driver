# i.MX6ULL HMI 外设驱动

100ask i.MX6ULL 14x14 开发板（Linux 4.9.88）上的 HMI 外设驱动和板级设备树。

- GT911 电容触摸：I2C2 地址 0x5d，线程化中断，Input 多点触控协议 B
- GPIO 按键：user1（GPIO5_IO01）、user2（GPIO4_IO14），workqueue 去抖，支持休眠唤醒
- 串口：UART1 调试控制台、UART3 RS485（SP3485）、UART6
- 7 寸 1024×600 RGB LCD（LCDIF）+ PWM1 背光

## 仓库结构

```
device-tree/imx6ull-hmi.dts      板级设备树（基于内核 100ask_imx6ull-14x14.dts）
drivers/touchscreen/gt9xx_hmi.c  GT911 触摸驱动
drivers/input/gpio_keys_hmi.c    GPIO 按键驱动
drivers/serial/imx_uart_dma.c    基于内核 imx.c 的 HMI 串口驱动（RS485 使能 + TX DMA 修复）
```

## 编译

环境：100ask i.MX6ULL SDK，交叉编译器 `arm-buildroot-linux-gnueabihf-`（Buildroot 2020.02，gcc 7.5.0）。

```sh
export ARCH=arm
export CROSS_COMPILE=arm-buildroot-linux-gnueabihf-
export PATH=$PATH:/home/book/100ask_imx6ull-sdk/ToolChain/arm-buildroot-linux-gnueabihf_sdk-buildroot/bin
export K=/home/book/100ask_imx6ull-sdk/Linux-4.9.88
```

### 设备树

```sh
cp device-tree/imx6ull-hmi.dts $K/arch/arm/boot/dts/
```

在 `$K/arch/arm/boot/dts/Makefile` 的 `dtb-$(CONFIG_SOC_IMX6UL)` 列表里加一行（放在 `100ask_myir_imx6ull_mini.dtb \` 后面，Tab 开头、行尾反斜杠）：

```
	imx6ull-hmi.dtb \
```

不要追加到文件末尾——末尾的 `always := $(dtb-y)` 在追加行之前已经展开，不会编到。

```sh
make -j$(nproc) dtbs
# 只编这一个：make arch/arm/boot/dts/imx6ull-hmi.dtb
```

产物是 `arch/arm/boot/dts/imx6ull-hmi.dtb`。

### 驱动

```sh
cp drivers/touchscreen/gt9xx_hmi.c $K/drivers/input/touchscreen/gt9xx/
cp drivers/input/gpio_keys_hmi.c   $K/drivers/input/keyboard/
cp drivers/serial/imx_uart_dma.c   $K/drivers/tty/serial/
```

Kconfig 增加：

```
# drivers/input/touchscreen/gt9xx/Kconfig
config TOUCHSCREEN_GT9XX_HMI
	tristate "Goodix GT9xx touchscreen"
	depends on I2C && OF

# drivers/input/keyboard/Kconfig
config KEYBOARD_GPIO_HMI
	tristate "HMI GPIO keys"
	depends on OF && GPIOLIB
	select INPUT
```

Makefile 增加 / 修改：

```
# drivers/input/touchscreen/gt9xx/Makefile
obj-$(CONFIG_TOUCHSCREEN_GT9XX_HMI) += gt9xx_hmi.o

# drivers/input/keyboard/Makefile
obj-$(CONFIG_KEYBOARD_GPIO_HMI) += gpio_keys_hmi.o

# drivers/tty/serial/Makefile
obj-$(CONFIG_SERIAL_IMX) += imx_uart_dma.o
```

`make menuconfig` 里打开 `TOUCHSCREEN_GT9XX_HMI`、`KEYBOARD_GPIO_HMI`，关闭原厂 `TOUCHSCREEN_GT9XX`、`KEYBOARD_GPIO`（compatible 相同，不能同时启用）；`SERIAL_IMX` / `SERIAL_IMX_CONSOLE` 保持打开。

```sh
make -j$(nproc) zImage
```

## 烧写

boot 分区放新的 `zImage`（先备份原文件）和 `imx6ull-hmi.dtb`，U-Boot 中：

```
setenv fdt_file imx6ull-hmi.dtb
saveenv
reset
```

## 验证

```sh
cat /proc/device-tree/model
dmesg | grep -iE 'gt9xx|gpio-keys|ttymxc'
cat /proc/bus/input/devices
```

`event1` = hmi-gpio-keys，`event2` = gt9xx_hmi；`ttymxc0` / `ttymxc2` / `ttymxc5` = UART1 / UART3 / UART6。

已实测：单指/双指触摸、点击 Qt 界面、KEY_1/KEY_2、长按、去抖、休眠唤醒（USER2）、背光 0~8 级、调试串口、报点率 146.9 Hz（10 s 连续滑动）、24h 连续老化（S-01，见下）、RS485 115200/460800 双向短报文（U-02/U-03）、U-04 100 轮方向切换、U-05 460800 4 KB 长报文双向、U-06 1 MiB 双向 DMA 收发与 CPU 实测（见下）。

未实测：RS485 1500000、ESD；921600 仅板→PC 正常、PC→板乱码（根因未定，见下）；CPU 占用基线对比（触摸）未做。

### 24h 连续老化（S-01）

2026-12-22 20:38 ～ 2026-12-23 20:41 在 100ask i.MX6ULL 板上运行 `tests/soak_24h.sh`（每 60s 采样，日志 `/root/hmi_soak.log`）：

| 项目 | 数据 |
|------|------|
| 启动基线 | uptime=552s，gt9xx 中断=907，oops=0 |
| 最后周期记录 | elapsed=86395s，uptime=86947s（86947−552=86395，期间无重启） |
| 结束状态 | gt9xx_irq=7392，MemFree≈301.8MB，load≈0，oops=0 |
| 结论 | 两实例均跑满 86400s 并打印 `=== DONE ===`，24h 无 oops/panic |

说明：本次是持续通电 + 正常触摸/按键操作 + 用户态每分钟监测；未接 RS485，未做自动输入压力注入；板上两个脚本实例（PID 540/570）同时写同一日志、日志行交错。板端 RTC 未设置，日志日期显示 1970，判读以 uptime/elapsed 为准。

### 串口 / RS485（U-02～U-06，2026-12-24 ~ 2026-12-25）

- 4.9.88 的 imx.c 不解析 `rs485-*`，且缺 `uart-has-rtscts` 会被 `imx_rs485_config()` 清 `SER_RS485_ENABLED`（原配置 `TIOCGRS485` 读回 `flags=0x12 ENABLED=0`）。
- 修正：`&uart3` 加 `rts-gpio = <&gpio5 0 GPIO_ACTIVE_LOW>;`、`uart-has-rtscts;`、`rs485-rts-delay = <0 0>;`，删除 `rs485-rts-active-high`；`imx_uart_dma.c` probe 中读 `linux,rs485-enabled-at-boot-time` 置 `SER_RS485_ENABLED`（`imx_uart_dma.c:2206-2208`）。
- 实测：115200 与 460800 8N1 短报文双向通过（U-02/U-03 ✅）。板 `/dev/ttymxc2` ↔ PC 端 USB-RS485 + COMDBG v1.1；PC→板需先 `stty -F /dev/ttymxc2 460800 raw -echo -crtscts`，因为默认 tty canonical 行缓冲要等换行，而 COMDBG 的 String 发送不自动补 `\n`（不是驱动问题）。
- 921600 对照：板→PC 正常，PC→板乱码（Hex/0x55 前导无效、空闲无噪声）。临时把 `&uart3` 设 `dma-names = "", "tx";` 关闭 RX DMA 走 PIO 后仍复现且无 DMA 报错 → 排除 RX DMA。此前曾暂判为 PC 端 USB-RS485 转换器在 921600 下的发送限制，但转换器手册第 3 页标称 RS485/RS232 模式 300bps~1Mbps（自动侦测；TTL 3.3V 档上限 512Kbps），921600 在标称范围内，该归因不成立，根因未定；诊断后 dts 已还原。
- **2026-12-25 补测（FINAL）**：
  - **U-04 方向切换 ✅**：100 轮 B1..B100 / P1..P100（200 次方向切换），PC `U04_PC_OK=100`、板 `U04 PASS 100/100 rounds`。
  - **U-05 460800 长报文 ✅**：4 KB 双向 SHA256 一致（板→PC `338f4068…304e`；PC→板 0..255×16 图样 `c8f5d034…f193`）。921600 PC→板仍乱码（根因未定）；1500000 未测。
  - **U-06 DMA ✅**：首测发现 DMA 大批量数据错乱（板→PC 多 672 B、约每 4096 B 重复一段；PC→板只收 579629 B）。按上游 v4.14.200 与 514ab34dbad6 / 186654149264 修复 TX DMA：删除 `tsk_dma_tx` workqueue，`imx_transmit_buffer()` DMA 期间不再 PIO 双写、直接调 `imx_dma_tx()`；DMA 下 `imx_start_tx()` 不使能 `UCR4_TCEN`，`dma_tx_callback()` 续传或在发完时置 TCEN。修复后 U06A 板→PC 1 MiB SHA `95eeb855…cc8c64c` == PC 收、EXTRA_LEN=0；U06B PC→板 1 MiB SHA `fbbab289…7fab7c83` == 板收、EXTRA_LEN=0。
  - **CPU**：`/proc/stat` 2 s 基线 busy=38.83%，U06A 传输 23.44 s 平均 busy=42.05%（净增约 3.2 个百分点，含 Qt/mxapp2）。
  - **冷重启回归**：重启后 hmi-gpio-keys、gt9xx_hmi probe 正常，按键 evbug 正常（QML 界面未绑定按键）。

## 说明

- `gt9xx_hmi.c`、`gpio_keys_hmi.c` 是按原厂驱动思路重写的精简版，不含 cfg 下发、ESD、固件升级、手势、sysfs 禁用键等特性。
- `imx_uart_dma.c` 基于内核 `drivers/tty/serial/imx.c` 原文，在 HMI 文件中做了 RS485 开机使能与 TX DMA 修复（同步 `imx_dma_tx()`、TCEN 时机、PIO 双写），共 2482 行；内核原树中的 imx.c 未改，详见文件头注释。
- 只在 100ask i.MX6ULL 14x14 + Linux 4.9.88 上验证过。

GPL-2.0，见 LICENSE。
