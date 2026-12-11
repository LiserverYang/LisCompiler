# 内置函数

<!-- grammar_name: builtins, search_name: 内置函数,panic,assert,堆,to_string -->

内置函数在使用点可直接解析。参考编译器保留内置名称与部分运行库符号供代码生成使用，程序不得用这些名称定义同名函数。符合 [FFI 规则](./ffi.md) 的外部声明可以绑定 C 运行库符号。

## 进程终止

| 签名 | 行为 |
|---|---|
| `panic(msg: CStr) -> never` | 向标准错误写入以 `panicked: ` 开头的消息，然后终止进程。 |
| `assert(cond: bool) -> void` | 条件为假时报告断言位置并终止进程。 |
| `assert(cond: bool, msg: CStr) -> void` | 条件为假时也报告消息。调用的实参按通常规则求值。 |

条件为真时断言正常完成。参考实现的断言失败、panic 和数组越界使用 `abort()` 终止进程，终止前尝试刷新标准输出。这些终止路径不进行正常的作用域清理。

## C 字符串

| 签名 | 行为 |
|---|---|
| `str_len(s: CStr) -> i32` | 返回首个 NUL 前的字节数，长度须可由 `i32` 表示。 |
| `str_cmp(a: CStr, b: CStr) -> i32` | 以 C 字符串的无符号字节顺序比较。结果以负值、零、正值区分小于、等于和大于。 |

## 数值与字符转为 String

`to_string_i32`、`to_string_i64`、`to_string_f64`、`to_string_bool` 和 `to_string_char` 分别接受对应的基本类型，并返回拥有内容的 `String`。整数输出十进制，布尔值输出 `0` 或 `1`。浮点和字符按目标 C 运行库的 `%f` 与 `%c` 规则格式化。

## 标准库内部原语

本节记录参考实现提供给标准库的接口。堆原语、裸指针索引和指针转引用受到标准库作用域限制。调用方负责长度、对齐、生命周期与分配器配对等前置条件。堆分配失败时不保证返回可用缓冲区。

| 原语 | 接口 |
|---|---|
| `__alloc(n)`、`__alloc<T>(n)` | 申请 `n` 字节，返回 `*mut i8` 或 `*mut T`。 |
| `__sizeof(value)` | 返回该值类型在目标上的分配尺寸，类型为 `i32`。参数不求值。 |
| `__drop(place)` | 就地清理该位置仍拥有的值。 |
| `__free(p)`、`__memcpy(dst, src, n)`、`__strlen(p)` | 调用目标 C 运行库提供的堆与字节操作。 |
| `__deref(p)`、`__deref_mut(p)`、`__cstr(p)` | 由受信任的裸指针建立引用或 C 字符串借用。 |
| `__read_byte()`、`__stdin_error()` | 读取输入字节、检查流错误。读到 EOF 或出错时 `__read_byte` 返回 `-1`。 |
| `__write(buf, n)`、`__flush()` | 返回写入字节数或刷新状态。 |
| `__set_stream_binary(stream)`、`__file_is_null(handle)`、`__replace_file(from, to)` | 提供标准库的二进制流设置、句柄检查与文件替换。 |

应用程序的输出和输入接口见[标准库 io](./stdlib.md#io)。
