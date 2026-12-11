# 枚举与模式匹配

<!-- grammar_name: match, search_name: 枚举,模式匹配,match,变体 -->

一个枚举值包含一个当前变体及该变体的载荷。变体标签和载荷的内部布局由实现选择，不能作为 C 布局使用。

## 变体构造

`Enum::Variant(a, b)` 构造带载荷的变体。`Enum::Variant` 构造无载荷变体。载荷的数量及类型须符合变体声明。泛型实参可由载荷推断；无载荷变体需要已经确定的类型信息，例如 `fn none() -> Option<i32> { ret Option::None; }`。脱离此类上下文的 `let x = Option::None;` 无法确定实参。

## match

```ebnf
match_form = "match" expression "{" arm { [ "," ] arm } [ "," ] "}"
arm = pattern "=>" ( expression | block )
pattern = "_" | identifier [ "(" binding_list ")" ]
binding_list = binding { "," binding }
binding = identifier | "_"
```

判别对象必须是枚举值、共享枚举引用或可变枚举引用。判别对象求值一次。匹配须覆盖每个变体，可用最后一个 `_` 臂覆盖余下变体。载荷模式的绑定数须与变体声明一致。绑定的作用域限于对应臂。

值形式的全部臂使用表达式。结果须具有兼容类型，发散臂不提供结果。语句形式的全部臂使用块。相邻匹配臂可以用逗号分隔。

## 载荷的取得

| 判别对象 | 载荷绑定 |
|---|---|
| `E` | 按值。Copy 载荷被复制，其他载荷移入臂内绑定。 |
| `&E` | 共享借用 `&T`。 |
| `&mut E` | 独占借用 `&mut T`。 |

在按值匹配中，被忽略的仍拥有载荷按[析构规则](./ownership.md)清理。在按引用匹配中，载荷保留在原枚举中。对载荷的借用遵守[引用有效性](./borrow.md)。

```lis
impt option { Option };

fn main() -> i32 {
    let mut number = Option::Some(41);
    match &mut number {
        Some(value) => { *value += 1; },
        None => {},
    }
    ret match number { Some(value) => value - 42, None => 1 };
}
```
