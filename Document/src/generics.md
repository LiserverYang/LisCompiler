# 泛型与 trait

<!-- grammar_name: generics, search_name: 泛型,trait 约束,单态化,Self -->

泛型声明以类型参数表示一组具体的类型或函数。类型参数可用于函数、结构体、枚举、trait、方法和实现。

## 类型参数和约束

```ebnf
generic_parameters = "<" generic_parameter { "," generic_parameter } ">"
generic_parameter = identifier [ ":" trait_bound { "+" trait_bound } ]
trait_bound = qualified_name [ "<" type_list ">" ]
```

一个类型实参必须满足相应参数的全部约束。`T: Trait<A>` 要求该具体类型实现以 `A` 实例化的 trait。实现体上的约束同样适用于经该实现调用的方法。

## 实参的提供与推断

- 自由函数调用可写 `f<i32>(value)`，也可从值实参推断。`f` 的返回类型通常不参与推断。不同实参对同一类型参数给出的推断必须一致。
- 泛型结构体的构造表达式可从字段值推断类型。调用泛型类型的静态方法时，可用 `Type<i32>::method(...)` 提供类型实参。
- 泛型枚举可从载荷推断类型。`Option::None` 等无载荷变体所需的类型信息见[变体构造](./match.md)。
- 方法的接收者可为容器传递已知的类型实参。调用所需实参仍无法确定时须报错。

```lis
struct Box<T> { pub item: T }

fn take<T>(box: Box<T>) -> T { ret box.item; }

fn main() -> i32 {
    let inferred = take(Box { item: 20 });
    let explicit = take<i32>(Box { item: 22 });
    ret inferred + explicit - 42;
}
```

## Self 与方法解析

`Self` 在 trait 的签名中代表实现该 trait 的类型，在实现内部代表接收该实现的类型。检查方法签名时，将 trait 签名中的 `Self` 替换为实现类型。

在类型参数 `T` 上调用方法时，从 `T` 的约束中查找方法。多个约束提供同名候选而无法唯一解析时须报错。泛型运算可由相应算子 trait 提供，也可在允许该运算的 `Numeric` 或 `Integer` 约束下使用。具体实例须支持该运算。对应 trait 见[运算符](./operators.md)。

## 内置标记 trait

`Numeric` 和 `Integer` 由基本类型提供实现。整数实现两者，浮点和 `char` 实现 `Numeric`。`Copy` 的实现约束见[类型](./types.md)。
