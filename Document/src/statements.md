# 语句与控制流

<!-- grammar_name: statements, search_name: 语句,let,if,while,for,match,ret -->

```ebnf
block = "{" { statement } "}"
statement = block | let_statement | assignment | return_statement
          | if_statement | while_statement | for_statement | match_statement
          | "break" ";" | "continue" ";" | expression ";"
```

块引入作用域，按源码顺序执行其中的语句。返回值必须由 `ret` 指定。单独的分号不构成语句。表达式语句求值并丢弃结果，非 Copy 所有值在丢弃时被消费。

## 局部绑定

```ebnf
let_statement = "let" [ "mut" ] identifier [ ":" type ] [ "=" expression [ "else" expression ] ] ";"
```

局部绑定默认不可变。`mut` 允许对绑定及其可写部分赋值。绑定必须具有可推断或显式声明的类型。局部声明不得遮蔽可见变量或形参。非 Copy 绑定必须在声明时初始化，Copy 绑定遵守[定值规则](./ownership.md#定值)。

`let x = expr else fallback;` 对标准库 `Option<T>` 或 `Result<T, E>` 按值解包。成功时将载荷初始化为 `x`。遇到 `None` 或 `Err` 时才计算 `fallback`，该表达式须提供 `T` 类型的值或发散。

## 赋值

```ebnf
assignment = expression ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" ) expression ";"
```

目标须为可写位置或受支持的可写下标。普通赋值要求右值符合目标类型。目标位置所拥有的旧值在成功求得新值后、写入前清理。对部分移动或未定值的位置赋值需满足[所有权规则](./ownership.md)。复合赋值见[运算符](./operators.md#复合赋值)。

## 返回和条件

```ebnf
return_statement = "ret" [ expression ] ";"
if_statement = "if" expression statement [ "else" statement ]
```

`ret expr;` 求值并交出结果，执行本次函数调用的作用域清理，再返回调用点。`ret;` 用于 `void` 函数。`void` 函数执行完函数体时正常返回。

声明了返回值的函数必须在每条可达路径上返回相应类型的值或发散。如果存在可达路径直接走到函数体末尾，编译器报 E3001。例如，`fn f(flag: bool) -> i32 { if flag { ret 1; } }` 的假分支缺少返回。没有可达退出路径的 `while true` 循环可以作为发散路径。

`if` 条件必须为 `bool`。条件为真时执行首个分支，为假时执行存在的 `else` 分支。值选择可写为[匹配表达式](./match.md)。

## 循环

```ebnf
while_statement = "while" expression statement
for_statement = "for" identifier "in" [ "move" ] expression statement
```

`while` 在每次迭代前计算 `bool` 条件。条件为假时退出。

`for` 恰求值一次迭代表达式，取得迭代器。迭代器的 `next(self: &mut Self) -> Option<T>` 返回 `Some(value)` 时，以该值绑定本次迭代变量并执行循环体。返回 `None` 时退出。

| 迭代表达式 | 获取迭代器 |
|---|---|
| `for x in place` | 共享借用该位置并调用 `iter()`。例如 `Vec<T>` 的迭代项为 `&T`。 |
| `for x in move place` | 取得该位置的值作为迭代器。对非 Copy 值执行移动。 |
| `for x in expression`（右值） | 由表达式结果直接提供迭代器，例如 `range(0, 5)`。 |

借用集合期间不得对集合执行冲突操作。已绑定且只提供 `next()` 的迭代器可用 `for x in move it`。已绑定的引用可写 `for x in *r` 以迭代所引用的位置。

`break;` 退出最内层循环，`continue;` 转到其下一次迭代。二者只能用于循环内，并清理所退出的作用域。

## match 语句

使用块作为全部匹配臂的 `match` 是语句，末尾无需分号。判别对象与模式须满足[枚举与模式匹配](./match.md)的相应规则。
