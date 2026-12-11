# Lis Language Standard Compiler Lis语言标准编译器

这个项目实现了 lis 语言的编译器以及运行时标准库；广义地说，实现了 lis 语言。

## Lis 语言

Lis 采用 Rust 风格的所有权与借用模型，并提供 C 互操作和内存映射设备访问。编译器支持多模块程序、泛型与 trait、枚举模式匹配，以及标准库的集合和 I/O。

- [Lis 语言规范](Document/src/introduce.md)定义源程序规则、可观察行为及目标接口。[目录](Document/src/SUMMARY.md)
- [标准库参考](Document/src/stdlib.md)列出模块、签名、返回值及错误条件。
- [实现范围](Document/src/limitations.md)记录参考编译器的目标与边界。
- [多文件示例](Examples/word_count/main.lis)演示导入、字节串和哈希表。

在仓库根目录运行 `mdbook build Document`，HTML 输出到 `Document/book/`。查阅发布版本时使用同一版本的文档、编译器和标准库。

## lis compiler 编译器

整个项目最核心的就是编译器，整个编译器差不多三万多行（不包含第三方库的情况下），
从词法分析、语法分析、语义分析、中间代码生成，使用 LLVM 作为后端，
实现了生命周期检查、借用检查、泛型、模块系统等高级语言功能，我认为是编译原理的生动实践，
同时如果你有编写编译器的志向，阅读我的代码应该是不错的，因为踩过的坑我基本都踩过了一遍，
这些我会放在个人博客里面讲解。

### 编译运行

项目没有使用 Makefile 或 CMake，使用的是我自己的一个编译系统 **LisBuilder**
（独立仓库 `github.com/LiserverYang/LisBuilder`，以子模块挂在 `./Build/`）。首次构建前运行
`git submodule update --init`。编译入口在 `./build.py`，
编译系统用 python 编写，我的设计理念就是足够的模块化和足够的好用。

```bash
# 常规构建（增量正确；测试随构建运行）
python3 build.py --llvm-position F:/LLVM/ --build-type Debug --enable-tests --threads 16

# 全量重建
python3 build.py --llvm-position F:/LLVM/ --build-type Debug --enable-tests --threads 16 --clean

# 运行示例（lisc.exe 依赖 MinGW 运行时 DLL，需 MinGW bin 在 PATH）
./Build/Binaries/lisc.exe Examples/print.lis && g++ -o a.exe a.o && ./a.exe
```

源码构建使用带 ARM、AArch64 和 RISC-V 后端的 LLVM 20，并用 `--llvm-position` 指定其安装位置。

ESP32-C3 可从 [ESP-IDF 闪灯示例](Examples/esp32c3_blink/README.md) 开始。Lis 生成 RV32 目标文件，
由 ESP-IDF 构建固件。示例启动时验证 `Vec`、`String` 和串口输出，再调用 GPIO 接口并用 FreeRTOS 延时。

### Linux 快速试用

在 Ubuntu 24.04 上，从 GitHub Actions 的 **Check, Build and Test** 成功运行记录中下载
`lis-linux-x64`，解压下载的 ZIP 后，在仓库根目录执行下面的命令。压缩包带有 `lisc`、
`lisls` 和两者共用的 `lstdlib`。

```bash
sudo apt-get install libllvm20 g++
mkdir -p lis-bin
tar -xzf lis-linux-x64.tar.gz -C lis-bin
./lis-bin/lisc Examples/print.lis --out print.o
g++ print.o -o print
./print
```

首行应为 `hello world`。从源码构建时，先初始化 `Build` 子模块，再安装 `llvm-20-dev`
和 `requirements.txt` 中的 Python 依赖，运行
`python3 build.py --llvm-position /usr/lib/llvm-20 --build-type Debug --enable-tests`。

`--format` 一键格式化代码（clang-format 20），CI 有格式检查。更多使用方式运行
`python3 build.py --help` 查阅。

### 源码结构

所有的编译器有关代码都放在了 `./Source/Compiler` 目录下，所有标准库放在了
`./Source/Std/` 目录下。`./Source/Main` 是入口文件。

`./Source/Compiler` 有两个子文件夹，public 用于存放头文件，private 用于存放源码文件，
同目录下还有一个 `Compiler.build.py`，它用来配置编译时的参数（Source 目录下其他
文件夹也都符合这个架构）。各子文件夹的含义：

- Core：编译器核心组件（Pass、Pipeline、SourcePosition、Context、模块注册表）
- Lexer：词法分析，含 Token 定义
- Logger：诊断日志（GCC 风格源码上下文）
- Parser：语法分析，含 AST 定义与 import 模块加载
- IR：最大的文件夹，HIR/MIR/LLVM IR 的定义与构建器、语义分析、泛型单态化
- Analysiser：类型、符号表、作用域
- Argparser：自研命令行参数解析器
- Tests：gtest（词法/语法/借用/运行时端到端/FFI/IR 事实），测试源按 TU 并行编译、测试按物理核分片并行跑；运行时用例在进程内 MCJIT 执行，会 abort 的用例走子进程

这个项目的模块化做的很清晰，你看一眼文件夹的名字就会知道这个模块在干什么，
建议你从 `./Source/Compiler/Private/Core/CompilePipeline.cpp` 这个文件入手，会知道
整个编译器的流程，因为 `Main` 模块下的主函数只是简单的把 Pipeline 启动了而已。

### 编译器架构

采用了类似 rust 的路线：源代码（string）经 Lexer 解析为 TokenStream，经 Parser 生成
AST（Parser 会递归加载 `impt` 的模块文件），HIRBuilder 把 AST 转化为 HIR，
HIRSemanticAnalyzer 做类型检查、脱糖与语义补全（推断返回类型、泛型参数），
MIRBuilder 生成 MIR，MIRBorrowCheck 检查移动、定值和借用，MIRMonomorphization 单态化泛型，
LLVMIRBuilder 生成 LLVM IR，
Emitter 输出目标文件。

### 标准库

构建将 `Source/Std/` 复制到编译器旁的 `lstdlib/`。模块通过 `impt` 显式导入。

~~~lis
impt io { print, println };

fn main() {
    print("hello world");
    println();
}
~~~

接口、所有权和错误条件见[标准库参考](Document/src/stdlib.md)。

### 编译器的报错

借鉴了 gnu gcc 风格，带错误码与源码上下文：

```
./Examples/example.lis:73:18: info: useless cast from 'int32' to 'int32'.
    73 |     let x: i32 = fib(4) as i32;
       |                  ^~~~~~~~~~~~~
```

lis 语言更多是我个人的一个编译原理实战，所以很多细节有待打磨。不过作为一个编译器的
入门项目我觉得已经足够拿上台面：完整的编译管线、Rust 式安全模型、模块系统、FFI、一千四百多个
测试——作为一个大型工程来说，不论是语言的设计还是编译的实现都还有很大的空间，
更多的限制是我的精力，因为整个编译器由我一个人开发，享受我的代码吧！
