# 内存映射设备访问

<!-- grammar_name: mmio, search_name: volatile,寄存器,内存映射,MMIO -->

内存映射设备将指定地址解释为设备存储。Lis 使用属性指定存储地址，并将对设备位置的读写视为可观察的 volatile 访问。

## 声明

| 形式 | 含义 |
|---|---|
| `#[volatile]` | 标记寄存器块类型。用于具备 `#[repr(C)]` 布局的非空、非泛型结构体。 |
| `#[volatile(address)]` | 在模块级将名称绑定到绝对地址。地址使用无符号整数记号，须适合目标地址宽度和设备对齐。 |
| `#[volatile(sym = "symbol")]` | 在模块级将名称绑定到链接器提供的符号位置。 |

内存映射变量必须声明类型，且不得有初始化器。可用类型为寄存器块、定宽整数或浮点数。此声明不分配也不初始化设备存储。

```lis
#[repr(C)]
#[volatile]
struct Registers {
    pub mode: i32,
    pub data: i32,
}

#[volatile(sym = "DEVICE")]
let device: Registers;

impl Registers {
    fn write(self: &mut Self, value: i32) { self.data = value; }
}

fn update(value: i32) {
    device.mode = 1;
    device.write(value);
}
```

符号由目标链接环境提供。寄存器块的成员顺序、偏移和访问宽度必须符合设备契约。

## 读写与借用

访问由设备映射引入的位置，或访问穿过 volatile 寄存器块的成员，使用 volatile 读写。效果通过寄存器块引用及方法接收者保留。独立标量寄存器及普通类型的块字段禁止形成会丢失 volatile 属性的引用。寄存器块只作为位置或引用使用，禁止按值构造、复制、移动和析构，并且不能实现 `Copy` 或 `Drop`。

一次读改写包含一次读与一次写。volatile 访问不提供原子性或跨设备的内存顺序保证。中断、并发、访问宽度及设备需要的屏障由目标程序负责。别名地址也须由调用方协调，例如让两个链接符号指向同一设备位置时，借用检查器无法据此合并名称。

## 目标工具链

参考实现用 `--target` 选择目标并输出目标文件，链接脚本、启动代码和硬件配置由目标环境提供。对于绝对地址，程序必须使用目标有效的设备地址。对于符号地址，链接产物须按目标要求提供该符号。
