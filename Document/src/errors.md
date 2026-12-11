# 诊断索引

<!-- grammar_name: errors, search_name: 错误,错误码,诊断 -->

本附录列出参考编译器 `lisc` 的诊断族。诊断通常带有源码位置及形如 `error[E3002]` 的编号。具体措辞和编号属于参考实现。

| 段 | 范围 | 阶段 |
|---|---|---|
| E1xxx | 1001–1004 | 词法 |
| E2xxx | 2001–2018 | 语法 |
| E3xxx | 3001–3024 | 名称、类型、所有权与目标接口 |
| E4xxx | 4001–4007 | 借用检查 |
| E5xxx | 5001–5005 | 枚举 / match |
| E6xxx | 6001–6003 | 错误传播（`?` / Result） |

## E1xxx 词法

| ID | 消息 |
|---|---|
| 1001 | Unclosed string literal |
| 1002 | Unclosed char literal |
| 1003 | Unknown character |
| 1004 | Unclosed block comment |

## E2xxx 语法

| ID | 消息 |
|---|---|
| 2001 | Unexpected finish |
| 2002 | Expected an identifier |
| 2003 | Multiple-defined struct |
| 2004 | Expected `{` |
| 2005 | Undefined struct |
| 2006 | Expected `}` |
| 2007 | Expected `(` |
| 2008 | Expected `)` |
| 2009 | Expected `:` |
| 2011 | Expected keyword |
| 2012 | Expected `;` |
| 2013 | Expected `=` |
| 2014 | Expected type |
| 2015 | Expected expression |
| 2016 | Invalid literal type（也用于数字字面量溢出） |
| 2017 | Multiple-defined trait |
| 2018 | nesting is too deep (limit N); simplify the expression, or raise the limit with --max-depth |

E2010 保留。参考实现可在一次编译中报告多处语法错误。

## E3xxx 语义

| ID | 消息（示例） |
|---|---|
| 3001 | Semantic error（通用） |
| 3002 | Type mismatch |
| 3003 | Undefined identifier（模块错误也归此码：cannot find module 'x' / circular import: module 'x' / module 'x' has no member 'y' / selective import of 'y' conflicts with an existing name） |
| 3004 | cannot assign to immutable variable 'x'（及字段/元素变体）；对共享裸指针 `*T` 的写入是 cannot assign through a shared raw pointer. |
| 3005 | use of moved value: 'x'（含 partially moved / moved inside loop 变体） |
| 3011 | use of uninitialized value: 'x'（读取/借用/移动未定值的 `let x;` 绑定） |
| 3012 | cannot declare 'x' without an initializer: 'T' is not a Copy type, so the binding could be released while uninitialized |
| 3013 | the heap primitive '__alloc' can only be called from the standard library (it is the compiler's unsafe core; user code goes through stdlib types such as String) |
| 3014 | indexing the raw pointer '*mut int8' is only allowed inside the standard library: it is unchecked C pointer arithmetic（`__deref`/`__deref_mut` 同码） |
| 3015 | field 'v' of 'S' is private; add 'pub', or access it inside a method of that type |
| 3016 | cannot move out of 'P': the type implements Drop, so its fields are released together by its own destructor（非 Copy 字段不可移出实现 `Drop` 的类型；Copy 字段与整值移动不受限） |
| 3017 | cannot move out of 'r.s': it is behind the reference '&mut P', so the value is only borrowed here and the referent still owns it（非 Copy 字段不可穿过引用移出；Copy 字段读取、引用本身的移动不受限） |
| 3018 | recursive type 'A' has infinite size: it contains itself by value / a field names the type itself by value（自引用的结构体/枚举/泛型；穿过指针或引用不受限） |
| 3019 | C 接口或文件模块缺少 FFI 能力 |
| 3020 | 类型、变参实参或重复声明的签名不符合 C 接口 |
| 3021 | C 布局属性或字段类型无效 |
| 3022 | 导出声明或导出符号无效 |
| 3023 | volatile 属性、设备映射或取引用操作无效 |
| 3024 | 寄存器块被当作值使用 |

E3006–E3010 保留。E2016 也报告数字字面量的定型与范围错误。

## E4xxx 借用检查

| ID | 消息 |
|---|---|
| 4001 | cannot borrow 'x' as mutable because it is already borrowed |
| 4002 | cannot borrow 'x' because it is already borrowed as mutable / cannot read 'x' because it is borrowed as mutable |
| 4003 | cannot assign to 'x' because it is borrowed |
| 4004 | cannot move out of 'x' because it is borrowed |
| 4005 | cannot borrow moved value 'x' |
| 4006 | cannot borrow 'x' as mutable because it is not mutable |
| 4007 | cannot return reference to 'x': it does not live long enough / cannot return struct: reference field 'f' does not live long enough |

## E5xxx 枚举 / match

| ID | 消息 |
|---|---|
| 5001 | unknown enum / enum 'X' has no variant 'Y' |
| 5002 | variant 'v' expects N payload argument(s), got M |
| 5003 | match scrutinee must be an enum (got '...') |
| 5004 | match is not exhaustive: variant 'v' is not covered (add an arm or a '_' wildcard) |
| 5005 | variant 'v' pattern expects N binding(s), got M |

## E6xxx 错误传播

| ID | 消息 |
|---|---|
| 6001 | the '?' operator requires a 'Result' value, got 'T' |
| 6002 | the '?' operator requires the enclosing function to return 'Result<_, E>' (it returns 'T') |
| 6003 | the error type of '?' ('A') does not match the function error type ('B') |

## 其它

- 「useless cast from 'A' to 'B'」以 `info` 级别输出（非致命）。
- `#[i_know]` 抑制的窄化转换以 `warning` 输出。
