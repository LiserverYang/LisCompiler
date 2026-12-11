# 声明、模块与名称

<!-- grammar_name: declarations, search_name: 声明,struct,enum,trait,impl,fn,import,模块 -->

模块是由同一个源文件定义的顶层声明集合。顶层项包括导入、结构体、枚举、trait、实现、函数、全局变量及 [C 接口声明](./ffi.md)。局部绑定的规则见[语句](./statements.md)。

## 模块与导入 impt

```ebnf
import_statement = "impt" module_path [ "as" identifier | "{" identifier_list "}" ] ";"
module_path = identifier { "." identifier }
identifier_list = identifier { "," identifier }
qualified_name = identifier { "::" identifier }
```

| 导入形式 | 可使用的名称 |
|---|---|
| `impt lib.nums;` | `nums::member` |
| `impt lib.nums as n;` | `n::member` |
| `impt lib.nums { add, K };` | `add` 与 `K`，以及 `nums::add` 与 `nums::K` |

模块的名称空间彼此隔离。选择性导入可引入函数、类型、trait 和全局值。目标成员必须存在，引入的裸名不得与本模块的名称冲突。导入图中的循环是编译错误。标准库模块也通过 `impt` 引入。

参考实现把点分模块路径映射为目录和 `.lis` 文件，依次查找标准库目录、`-I` 目录及主文件所在目录。同一编译单元中，先注册模块声明再解析对它们的引用。

## 结构体 struct

```ebnf
struct_declaration = "struct" identifier [ generic_parameters ] "{" [ field_list ] "}"
field_list = field { "," field } [ "," ]
field = [ "pub" ] identifier ":" type
```

结构体的字段名在类型内必须唯一。字段默认只允许在定义该类型的方法中读取、写入或初始化。`pub` 将字段公开给其他上下文。可见性限制也适用于其他模块。构造规则见[表达式](./expression.md)。结构体不得直接或间接按值包含自身。

## 枚举 enum

```ebnf
enum_declaration = "enum" identifier [ generic_parameters ] "{" variant_list "}"
variant_list = variant { "," variant } [ "," ]
variant = identifier [ "(" type_list ")" ]
```

枚举变体名在枚举中必须唯一。变体可声明位置载荷。构造与解包规则见[枚举与模式匹配](./match.md)。

## trait 与 impl

```ebnf
trait_declaration = "trait" identifier [ generic_parameters ] "{" { trait_method } "}"
trait_method = "fn" method_signature ";"
implementation = "impl" [ generic_parameters ] type [ "for" type ] "{" { method_definition } "}"
method_definition = "fn" method_signature block
```

`impl Type` 定义固有方法。`impl Trait for Type` 为类型实现 trait。实现须提供 trait 要求的方法，参数和结果须与替换 `Self` 后的签名一致。同一个类型和 trait 的重复实现是编译错误。泛型约束见[泛型](./generics.md)。

## 函数与方法

```ebnf
function_declaration = "fn" identifier [ generic_parameters ] "(" [ parameter_list ] ")" [ "->" type ] block
parameter_list = parameter { "," parameter }
parameter = identifier ":" type
method_signature = identifier [ generic_parameters ] "(" [ receiver [ "," parameter_list ] | parameter_list ] ")"
                   [ "->" type ]
receiver = "self" [ ":" type ]
```

省略结果类型表示 `void`。形参须声明类型。函数以块作为函数体。首个参数为 `self` 的方法通过接收者调用。`self` 或 `self: T` 按值接收，`self: &T` 共享借用，`self: &mut T` 独占借用。无接收者的方法通过 `Type::method` 调用。

```lis
struct Counter { count: i32 }

impl Counter {
    fn starting_at(n: i32) -> Counter { ret Counter { count: n }; }
    fn next(self: &mut Self) -> i32 {
        self.count += 1;
        ret self.count;
    }
}

fn main() -> i32 {
    let mut counter = Counter::starting_at(41);
    ret counter.next() - 42;
}
```

## 全局变量

普通全局变量写为 `let name [: type] = literal;`，具有模块级存储并且可变。初始化器须为字面量，包括语法允许的带负号数字。全局存储的清理规则见[所有权](./ownership.md)。[设备映射声明](./mmio.md)具有显式类型及独立的初始化规则。

## 程序入口

生成宿主可执行程序时，入口模块通常提供 `fn main()` 或 `fn main() -> i32`。参考实现将 `void` 入口正常结束映射为退出状态 0。返回 `i32` 的入口向宿主环境提供该状态。库模块和由外部启动代码链接的模块可以只定义其所需的入口函数。

## 属性

| 属性 | 适用对象 |
|---|---|
| `#[i_know = "说明"]` | 包含显式窄化转换的语句。见[运算符](./operators.md)。 |
| `#[link_name = "symbol"]` | C 导入或导出函数。 |
| `#[link(name = "library")]` | 所在源文件的外部链接依赖。 |
| `#[repr(C)]`、`#[repr(C, packed)]` | 声明 C 兼容布局的结构体。 |
| `#[volatile]` | 具有 C 布局的设备寄存器块类型。 |
| `#[volatile(address)]`、`#[volatile(sym = "symbol")]` | 声明设备位置的模块级变量。 |
