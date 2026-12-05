# Lis 在 ESP32-C3 上闪灯

ESP-IDF 的 `app_main` 先运行 [Lis 标准库自检](main/runtime_check.lis)，再初始化 GPIO 并调用
Lis 导出的 `lis_blink_cycle`。自检让 `Vec<i32>` 扩容并求和，拼接一个堆上的
`String`，然后通过标准输出打印结果。
Lis 调用 ESP-IDF 的 `gpio_set_level` 切换电平，并通过 C 函数使用 FreeRTOS 延时。

## 构建

在 ESP-IDF 5.5 环境中打开此目录。使用能生成 RISC-V 目标文件的 `lisc`，并保留同目录下的 `lstdlib`。
如果编译器在 PATH 上，可以直接执行 `idf.py build`。也可以传入编译器绝对路径。

```sh
idf.py -D LISC_EXECUTABLE=/absolute/path/to/lisc build
```

Windows 上可传入 `-D LISC_EXECUTABLE=F:/LisCompiler/Build/Binaries/lisc.exe`。
项目默认选择 ESP32-C3，CMake 以 `riscv32-esp-elf` 为目标，用 RV32IMC 和 ILP32
调用约定编译 `blink.lis`，再由 ESP-IDF 链接固件。构建得到 `build/lis_esp32c3_blink.bin`。

将 Lis 接入其他 ESP-IDF 组件时，可以复用本示例的 CMake 编译参数。使用 Lis 标准 I/O
时，把 [esp_idf_stdio.c](main/esp_idf_stdio.c) 加入固件一次。它通过 ESP-IDF 的
`<stdio.h>` 取当前任务的标准流。[ESP-IDF 标准 I/O 文档](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/stdio.html)

## 上板

示例默认驱动 **GPIO4**。确认它在你的板上空闲后，将普通 LED 和 330 Ω 左右的限流电阻串联在 GPIO4 和 GND 之间，
LED 阳极朝 GPIO。使用其他 GPIO 时，在 `idf.py menuconfig` 的 **Lis blink example** 菜单改配置。
板载的可寻址 RGB LED 需要专用驱动。

```sh
idf.py -p COM5 flash monitor
```

将 `COM5` 换成实际串口，例如 Linux 上的 `/dev/ttyUSB0`。启动后串口应先显示
`Lis runtime OK, sum = 45`。GPIO 每隔 500 ms 切换一次电平，第一轮闪灯结束后会显示
`Lis completed a blink cycle on GPIO 4`。

## 模拟验证

安装 Espressif 的 ESP32-C3 QEMU 后，可运行 `idf.py qemu --qemu-extra-args "-nic none"`。
使用 ESP-IDF v5.5.6 构建的固件已在模拟器中输出了上述两条日志。
