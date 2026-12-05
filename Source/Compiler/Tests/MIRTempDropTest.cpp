#include "RuntimeTestFixture.hpp"

TEST_F(RuntimeTest, ComparisonPreservesMovesInsideItsOperands)
{
    emitOptLevel_ = 0;
    expectRunProc(R"lis(
let drops = 0;
struct Tracked { pub value: i32 }
impl Drop for Tracked {
    fn drop(self) { drops = drops + 1; }
}

fn consume(item: Tracked) -> i32 {
    ret item.value;
}

fn main() -> i32 {
    {
        let item = Tracked { value: 7 };
        if consume(item) != 7 { ret 1; }
    }
    ret drops - 1;
}
)lis",
        0);
}

TEST_F(RuntimeTest, EarlyResultErrorDropsOnlyInitializedValues)
{
    emitOptLevel_ = 0;
    expectRunProc(R"lis(
let drops = 0;
struct Tracked { pub value: i32 }
impl Drop for Tracked {
    fn drop(self) { drops = drops + 1; }
}

enum Source { Immediate, Fallible }

fn make(fail: bool) -> Result<Tracked, i32> {
    if fail { ret Result::Err(9); }
    ret Result::Ok(Tracked { value: 7 });
}

fn choose(source: Source, fail: bool) -> Result<Tracked, i32> {
    let keep = Tracked { value: 5 };
    let value = match source {
        Immediate => Tracked { value: 8 },
        Fallible => make(fail)?
    };
    ret Result::Ok(value);
}

fn relay(value: Tracked) -> Result<Tracked, i32> {
    ret Result::Ok(value);
}

fn nested(fail: bool) -> Result<Tracked, i32> {
    let keep = Tracked { value: 5 };
    let value = relay(make(fail)?)?;
    ret Result::Ok(value);
}

fn main() -> i32 {
    match choose(Source::Fallible, true) {
        Err(code) => { if code != 9 { ret 1; } },
        Ok(_) => { ret 2; }
    }
    if drops != 1 { ret 3; }
    {
        let value = choose(Source::Fallible, false).unwrap();
        if value.value != 7 || drops != 2 { ret 4; }
    }
    if drops != 3 { ret 5; }
    {
        let value = choose(Source::Immediate, true).unwrap();
        if value.value != 8 || drops != 4 { ret 6; }
    }
    if drops != 5 { ret 7; }

    match nested(true) {
        Err(code) => { if code != 9 { ret 8; } },
        Ok(_) => { ret 9; }
    }
    if drops != 6 { ret 10; }
    {
        let value = nested(false).unwrap();
        if value.value != 7 || drops != 7 { ret 11; }
    }
    ret drops - 8;
}
)lis",
        0);
}

TEST_F(RuntimeTest, LaterOperandErrorDropsEarlierOwnedValues)
{
    emitOptLevel_ = 0;
    expectRunProc(R"lis(
let drops = 0;
struct Tracked { pub value: i32 }
impl Drop for Tracked {
    fn drop(self) { drops = drops + 1; }
}
struct Pair { pub item: Tracked, pub extra: i32 }
enum Packet { Ready(Tracked, i32) }

fn check(fail: bool) -> Result<i32, i32> {
    if fail { ret Result::Err(9); }
    ret Result::Ok(4);
}

fn consume(item: Tracked, extra: i32) -> i32 {
    ret item.value + extra;
}

fn via_call(fail: bool) -> Result<i32, i32> {
    let item = Tracked { value: 3 };
    ret Result::Ok(consume(item, check(fail)?));
}

fn via_struct(fail: bool) -> Result<Pair, i32> {
    let item = Tracked { value: 3 };
    ret Result::Ok(Pair { item: item, extra: check(fail)? });
}

fn via_enum(fail: bool) -> Result<Packet, i32> {
    ret Result::Ok(Packet::Ready(Tracked { value: 3 }, check(fail)?));
}

fn main() -> i32 {
    match via_call(true) {
        Err(code) => { if code != 9 { ret 1; } },
        Ok(_) => { ret 2; }
    }
    if drops != 1 { ret 3; }
    if via_call(false).unwrap() != 7 || drops != 2 { ret 4; }

    match via_struct(true) {
        Err(code) => { if code != 9 { ret 5; } },
        Ok(_) => { ret 6; }
    }
    if drops != 3 { ret 7; }
    {
        let pair = via_struct(false).unwrap();
        if pair.item.value != 3 || pair.extra != 4 || drops != 3 { ret 8; }
    }
    if drops != 4 { ret 9; }

    match via_enum(true) {
        Err(code) => { if code != 9 { ret 10; } },
        Ok(_) => { ret 11; }
    }
    if drops != 5 { ret 12; }
    match via_enum(false).unwrap() {
        Ready(item, extra) => { if item.value != 3 || extra != 4 || drops != 5 { ret 13; } }
    }
    ret drops - 6;
}
)lis",
        0);
}
