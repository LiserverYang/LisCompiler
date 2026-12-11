# 标准库

<!-- grammar_name: stdlib, search_name: 标准库,Option,Iterator,String,math,char,Range,import -->

标准库按模块提供接口。每个程序通过 `impt` 引入其直接使用的模块或成员，遵守[模块与导入规则](./declarations.md#模块与导入-impt)。接口表中的实例方法省略了接收者。签名中的 `T`、`E`、`K`、`V` 代表相应类型实参。

| 模块 | 功能 |
|---|---|
| `io`、`file`、`fmt` | 标准流、文件字节流和显示接口 |
| `option`、`result` | 可选值和可恢复的错误 |
| `drop`、`iterator` | 析构和迭代协议 |
| `string`、`vec` | 拥有其缓冲区的字节串和向量 |
| `map`、`set`、`hashmap`、`hash` | 有序容器、哈希容器和哈希约束 |
| `math`、`chars` | 数值、算子 trait 与 ASCII 字符工具 |
| `ffi` | 跨 C 接口的分配器 |

## io

### 文本输入和输出

| 接口 | 契约 |
|---|---|
| `print<T: Display>(x: T)` | 按值接收，输出 `Display::show` 所产生的内容。 |
| `println()` | 输出一个换行并刷新标准输出。 |
| `flush()` | 尝试刷新标准输出。 |
| `read_i32()`、`read_i64()`、`read_f64()` | 跳过前导空白，读取带可选正负号的数字前缀，浮点支持小数和十进制指数。耗尽时返回 0。 |
| `read_word() -> String` | 跳过前导空白，返回其后的连续非空白字节。 |
| `read_line() -> String` | 从当前读取位置读到 LF 或输入结束，保留空格，忽略 CR，结果不含 LF。 |
| `read_rest() -> String` | 读取剩余字节，包括换行。 |
| `try_read_i32()`、`try_read_i64()`、`try_read_f64()`、`try_read_word()` | 跳过前导空白后检查输入是否耗尽，返回 `Option`。 |
| `try_read_line() -> Option<String>` | 输入已耗尽时返回 `None`，空行返回 `Some` 空串。 |

数字读取不验证剩余的非数字后缀。例如读取 `12x` 的整数部分，得到 12，`x` 在输入中保留。没有数字的前缀可能返回 0。需要验证文本时，程序可先读取完整词语再检查其内容。文本读取接口用尽流的判定不区分 EOF 与读取错误。

### 字节 I/O

| 接口 | 契约 |
|---|---|
| `read_byte() -> Result<ByteRead, IoError>` | 返回 `Byte(i8)`、`Eof` 或 `Err(Read)`。例如字节 `0xFF` 表示为 `i8` 的 `-1`。 |
| `write_bytes(bytes: &Vec<i8>) -> Result<i32, IoError>` | 写出全部字节，包括 NUL。成功返回字节数，短写返回 `Write`，此前写出的字节可能已经可见。 |
| `flush_checked() -> Result<i32, IoError>` | 成功返回 0，失败返回 `Flush`。 |
| `set_stdin_binary()`、`set_stdout_binary()` | 返回 `Result<i32, IoError>`。在相应流上的 I/O 开始前调用。Windows 上关闭 C 运行库的文本转换，其他目标直接返回成功。 |

文本与字节读取共用预读状态。`IoError` 也用于 `file`。终端输入模式由操作系统配置。

## file

`read_file(path: CStr) -> Result<Vec<i8>, IoError>` 以二进制方式读入整个文件，空文件得到空向量。空路径、打开失败、读取失败、超过读取长度上限与关闭失败分别对应 `InvalidPath`、`Open`、`Read`、`TooLarge` 和 `Close`。参考实现的长度上限为 1,073,741,824 字节。

`write_file(path: CStr, bytes: &Vec<i8>) -> Result<i32, IoError>` 成功时返回保存的字节数。它独占创建同目录的 `<path>.lis-save`，在成功写入并关闭后替换目标。创建、写入、关闭或替换失败时分别返回 `CreateTemp`、`Write`、`Close` 和 `Replace`。已有同名临时文件和原目标在创建冲突时保留。写入、关闭或替换失败时会尝试移除本次创建的临时文件。保存采用文件替换语义，权限、链接关系等元数据与断电持久性由目标文件系统及调用者处理。

路径由目标 C 运行库解释。Windows 使用窄路径接口。使用此模块编译时需要 `--allow-ffi`。

```lis
impt file { read_file, write_file };
impt io { IoError };
impt result { Result };

fn copy_file(from: CStr, to: CStr) -> Result<i32, IoError> {
    let bytes = read_file(from)?;
    ret write_file(to, &bytes);
}
```

## fmt

`Display` 声明 `fn show(self: &Self);`。整数、浮点、布尔、`char`、`CStr` 和 `String` 提供实现。用户类型可以提供自己的显示行为。`io::print` 的形参按值接收，打印非 Copy 值会消费该值。需要重复输出 `String` 且只需 C 字符串视图时，可以打印 `s.to_cstr()`。

## option 与 result

| 模块 | 类型与接口 |
|---|---|
| `option` | `Option<T>` 包含 `Some(T)` 或 `None`。`is_some` 和 `is_none` 检查变体。`unwrap_or(o, default)` 在 `None` 时返回默认值。`and(a, b)` 在 `a` 为 `Some` 时返回 `b`，`or(a, b)` 在 `a` 为 `None` 时返回 `b`。 |
| `result` | `Result<T, E>` 包含 `Ok(T)` 或 `Err(E)`。`is_ok` 和 `is_err` 检查变体。`unwrap_or(r, default)` 在 `Err` 时返回默认值。`Result` 支持[错误传播](./expression.md#错误传播)。 |

两种类型的 `unwrap()` 和 `expect(msg: CStr)` 都按值接收枚举，并返回成功载荷。失败时终止进程，`expect` 使用调用者提供的消息。表中自由函数按值接收实参，默认值与备用枚举按正常的调用规则求值。同名的 `unwrap_or` 可用模块限定名区分。

## drop 与 iterator

`Drop` 声明 `fn drop(self);`，用于[作用域退出和覆盖时的清理](./ownership.md)。

`Iterator<T>` 声明 `fn next(self: &mut Self) -> Option<T>;`。`range(start: i32, end: i32)` 按升序产生半开区间 `[start, end)`，开始位置大于等于终点时迭代为空。`sum`、`count`、`first`、`last`、`nth` 和 `product` 按值接收 `Iterator<i32>`。空迭代器的和为 0、积为 1。`nth` 使用从零开始的索引，缺少对应元素时返回 `None`。

## String

`String` 拥有可增长的字节序列。长度、比较、哈希和显示均按字节处理，包括内嵌 NUL。缓冲区另外保存终止 NUL，供 C 字符串视图使用。

| 接口 | 契约 |
|---|---|
| `String::new() -> String` | 构造空串。 |
| `String::from_lit(s: CStr) -> String` | 复制首个 NUL 前的字节。 |
| `to_cstr() -> CStr` | 借用接收者的 NUL 终止缓冲区。对接收者的移动或修改须等借用结束。 |
| `push_char(c: char)` | 追加字符值的低 8 位。 |
| `push_str(other: CStr)` | 追加 `other` 首个 NUL 前的字节。 |
| `index(i: i32) -> Option<char>` | 读取索引处的字节，越界返回 `None`。 |
| `len() -> i32`、`cap() -> i32`、`is_empty() -> bool` | 内容字节数、包括终止字节空间的容量、是否为空。 |
| `compare(other: &String) -> i32` | 比较字节序列，分别用负值、零和正值表示顺序。 |

缓冲区由 `Drop` 释放。分配失败不保证得到可用缓冲区。

## Vec

`Vec<T>` 按顺序拥有其元素。通过消费迭代交出的元素由接收方负责，清空或析构仅处理向量仍拥有的元素。

| 接口 | 前置条件及行为 |
|---|---|
| `Vec<T>::new() -> Vec<T>` | 构造空向量，应提供类型实参。 |
| `Vec<T>::from_elem(value: T, n: i32)`、`resize(n: i32, value: T)` | 要求 `T: Copy`。以副本填充至指定长度，缩短时截断。 |
| `len()`、`cap()`、`is_empty()` | 剩余元素数、容量、是否为空。 |
| `push(value)`、`pop() -> Option<T>` | 追加元素、取出最后一个元素。为空时 `pop` 返回 `None`。 |
| `insert(i, value)`、`remove(i) -> Option<T>` | 按索引插入或取出。插入要求 `0 <= i <= len()`，超出时终止。取出越界时返回 `None`。 |
| `clear()` | 析构剩余元素，保留缓冲区容量。 |
| `at_ref(i) -> &T`、`at_mut(i) -> &mut T` | 借用元素，越界时终止。借用有效期间，接收者受相应借用约束。 |
| `iter()`、`iter_mut()` | 顺序交出共享或可变元素引用的迭代器。 |
| `get(i) -> Option<T>` | 要求 `T: Copy`。复制元素，越界返回 `None`。 |
| `v[i]`、`v[i] = x` | 要求 `T: Copy`。读取或写入，越界时终止。 |

向量的索引、长度和 `pop` 以仍拥有的元素为准。`for x in v` 按顺序共享借用；`for x in v.iter_mut()` 按顺序取得可变引用；`for x in move v` 按顺序消费。

```lis
impt vec { Vec };
fn main() -> i32 {
    let mut values = Vec<i32>::new();
    values.push(20);
    values.push(20);
    for item in values.iter_mut() { *item += 1; }

    let mut total = 0;
    for item in move values { total += item; }
    ret total - 42;
}
```

## 有序容器

`Map<K, V>` 将唯一的键映射到值。`Set<K>` 保存唯一的键。两者的键须实现 `Ord` 和 `PartialOrd`，比较方法须给出一致的全序。迭代按键升序。

| Map 方法 | 行为 |
|---|---|
| `new()`、`len()`、`is_empty()`、`clear()` | 创建、查询或清空。 |
| `insert(k, v) -> Option<V>` | 插入或替换，原先存在时返回旧值。 |
| `get_ref(&k) -> Option<&V>`、`get_mut(&k) -> Option<&mut V>` | 借用相应值。 |
| `contains_key(&k) -> bool`、`remove(&k) -> Option<V>` | 检查键是否存在或取走值。 |
| `iter()` | 产生 `EntryRef<K, V>`，其 `key` 和 `value` 为借用。 |
| `count_less(&k) -> i32`、`rank(&k) -> i32` | 严格小于 `k` 的键数，以及该计数加一。 |
| `kth(i) -> Option<&K>` | 取得第 `i` 小的键，索引从 1 开始。 |
| `pred(&k) -> Option<&K>`、`succ(&k) -> Option<&K>` | 严格前驱和后继。 |
| `check_invariants() -> bool` | 检查参考容器的内部一致性。 |

`Set` 提供 `new`、`len`、`is_empty`、`insert`、`contains`、`remove`、`clear`、`iter` 与 `check_invariants`。`insert` 返回是否新增了键，`remove` 返回是否删除了键，迭代器交出键的借用。

```lis
impt map { Map };
fn main() -> i32 {
    let mut scores = Map<i32, i32>::new();
    let other = 9;
    scores.insert(other, 20);
    scores.insert(4, 22);
    let smallest = *scores.kth(1).unwrap();
    let low = *scores.get_ref(&smallest).unwrap();
    let high = *scores.get_ref(&other).unwrap();
    ret low + high - 42;
}
```

## 哈希容器

`hashmap` 提供 `HashMap<K, V>` 与 `HashSet<K>`。键须实现 `hash::Hash` 和 `PartialEq`。比较相等的键必须具有相同的哈希。支持相应的插入、替换、借用、删除和迭代操作，迭代顺序未指定。保留元素引用期间须遵守对容器的借用约束。

## math 与 chars

`math` 提供 `Copy`、`Numeric`、`Integer` 与[算子 trait](./operators.md#运算符重载)，以及 `min`、`max`、`clamp`、`abs`、`fabs`、`gcd`、`lcm`、`ipow`、`is_even`、`is_odd`、`sign`、`deg_to_rad`、`rad_to_deg` 和 `lerp`。

| 浮点接口 | 契约 |
|---|---|
| `PI`、`TWO_PI`、`HALF_PI` | `f64` 圆周率常量。 |
| `sqrt(x)` | 平方根，负数时终止。 |
| `trunc`、`floor`、`ceil`、`round`、`fract` | 在中间结果可由 `i64` 表示的有限输入上取整或求小数部分。半数按远离零处理。 |
| `sin`、`cos`、`tan` | 弧度三角函数。 |
| `exp`、`log`、`log2`、`log10`、`pow`、`atan`、`atan2(y, x)`、`asin`、`acos`、`sinh`、`cosh`、`tanh` | 使用目标 C 数学库的定义域与结果。 |

`chars` 的 `is_digit`、`is_alpha`、`is_alphanumeric` 与 `is_whitespace` 使用 ASCII 分类。`digit_to_int(c)` 返回十进制数字值，其他输入返回 0。

## ffi

`lis_alloc(bytes: i32) -> *mut i8` 和 `lis_free(p: *mut i8)` 为 C 代码提供配对的缓冲区分配与释放接口。`String`、`Vec<T>` 提供 `into_raw()` 和 `from_raw(data, len, cap)`，由调用方遵循[C 所有权契约](./ffi.md#所有权与并发)。
