# Lis Language Support (VSCode)

Lis 语言的 VSCode 扩展，提供语法高亮、诊断、跳转定义、悬停、补全和内联类型提示。

## 构建

```bash
npm install
npm run compile
```

## 安装(开发)

1. 确认 `lisls.exe` 在 PATH,或在 VSCode 设置 `lis-lang.lislsPath` 指向它
   (LisCompiler 构建产物 `Build/Binaries/lisls.exe`,其旁需有 `lstdlib/`)。
   **Windows 注意**:lisls.exe 由 MinGW 编译,依赖 MinGW 运行时 DLL ——
   `C:\MinGW\bin` 需在 VSCode 进程的 PATH 中(系统环境变量)。
2. 打开本目录,按 F5 启动扩展开发宿主,或
   `npx @vscode/vsce package` 打包后，从 VS Code 扩展菜单选择「从 VSIX 安装」。

## 功能

- **语法高亮**：扩展安装后，右下角的语言模式应显示 **Lis**。高亮涵盖声明名、函数调用、十六进制、带分隔符的数字、注释及属性。语言服务未启动时也可以高亮。
- **实时诊断**：在后台检查当前内容，诊断包含类型、移动、借用和未初始化读取错误。连续编辑时只发布当前版本的分析结果。
- **跳转定义**（Ctrl+点击 / F12）和**悬停**（类型签名）。
- **内联类型提示**：省略类型标注的 `let` 在变量名后显示推断结果，例如 `: i32` 或 `: Option<i32>`。提示由主题着色，保存在文件里的源码不受影响。用 VS Code 的 `editor.inlayHints.enabled` 设置控制显示。
- **补全**：按当前文件、作用域和已输入的前缀筛选。键入 `对象.` 时，显示该变量类型的公开字段和实例方法。把语句写到一半时，可继续用最近一次成功解析得到的符号。

打开任意 `.lis` 文件即激活。
