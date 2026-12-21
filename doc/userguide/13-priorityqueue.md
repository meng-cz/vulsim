# 13. PRIORITYQUEUE / PRIORITYMAP 多端口优先队列与优先级映射

这两种组件都按优先级取出队首。只需保存键时用 `PRIORITYQUEUE`，还要给每个键附带一个值时用 `PRIORITYMAP`。例如，可以直接把事件作为键，按其截止时间调度，也可以把优先级作为键，附带一个任务槽号。

| 组件 | 入队请求 | 上周期成功读取的结果 |
| --- | --- | --- |
| `PRIORITYQUEUE` | `pushnext(key)` | `key()` |
| `PRIORITYMAP` | `pushnext(key, value)` | `key()`、`value()` |

两者都允许重复键。每次成功入队都会增加一项，同优先级的项按入队顺序取出。若需要按指定键查找或覆盖已有值，请使用 [MAP 或 SYNCMAP](11-map.md)。

## 13.1 组件定义

```cpp
// 保存事件编号，优先取最小编号。
PRIORITYQUEUE(ids, Int<12>, 8, order=min_first);

// 优先级相同的任务可以有不同的槽号。
PRIORITYMAP(ready, uint8_t, uint32_t, 8, read_ports=2, write_ports=2);

// 用截止时间排序，读取时仍得到完整的事件。
STRUCT(Event) {
    uint16_t due;
    uint32_t job;
};
PRIORITYQUEUE(events, Event, 5, KeyHash(uint16_t, key.due),
              order=min_first, mode=write_first);
PRIORITYMAP(messages, Event, Int<128>, 5, order=min_first,
            hash=KeyHash(uint16_t, key.due));
```

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `name`、`key` | 必填 | 实例名和键类型 |
| `value` | 仅 `PRIORITYMAP` 必填 | 附带的值类型，可使用结构体 |
| `depth` | 必填 | 容量，允许为 1 或非二次幂 |
| `read_ports`、`write_ports` | 各 1 | 查看与出队共用读端口，入队使用写端口 |
| `priority_bits` | 排序键的完整位宽 | 只使用排序键的低若干位作比较 |
| `order` | `max_first` | 取最大值，设为 `min_first` 时取最小值 |
| `mode` | `read_first` | 先读后写，设为 `write_first` 时先写后读 |
| `hash` | 整数键本身 | `hash=KeyHash(整数类型, 表达式)`，可省略 `hash=` |

容量、端口数和位宽支持编译期整数表达式。容量和端口数须为 32 位有符号整数范围内的正数。完整参数顺序见[声明参数表](0-declarations.md)。

## 13.2 原始键和排序键

原始键是传给 `pushnext` 的对象，`key()` 返回这个对象的完整内容。排序键是组件内部用于比较的无符号整数。

1. 内置整数、`Int<N>` 及其标量别名默认使用自身位模式。其他键类型必须提供 `KeyHash`。
2. `KeyHash` 的第一个参数是内置整数、`Int<N>` 或它们的标量别名。第二个参数是使用只读变量 `key` 的单行、无副作用的 C++ 表达式。生成 RTL 时表达式须符合 RTLZZ 支持的语法。
3. 表达式结果先转换为声明的类型，再按无符号位模式比较。默认使用全部位，包括超过 64 位的排序键。指定 `priority_bits` 时，取值范围为 1 到排序键的位宽。
4. 截位只影响比较。例如，键 9 和 1 在 `priority_bits=3` 时同级，先入队的先取出，读回的键仍分别为 9 和 1。

上例中的 `events` 只比较 `due`。两个事件的截止时间相同，即使 `job` 不同，也只按先后顺序出队。`messages` 还会返回与该事件对应的 128 位值。选择哈希表达式时应使其数值顺序符合调度需求。

## 13.3 端口与时序

周期 N 发起请求，周期 N+1 读取结果和更新后的长度。读写端口分别从 0 编号，`P` 为编译期常量，省略 `<P>` 等价于 `<0>`。每个端口每周期最多发一个请求，可以多次查询上周期的结果。

| 接口 | 作用 |
| --- | --- |
| `pushnext<P>(key)` 或 `pushnext<P>(key, value)` | 分别向优先队列或优先级映射请求入队 |
| `accepted<P>()` | 上周期写端口 P 是否成功入队 |
| `peeknext<P>()` | 请求查看队首，保留该项 |
| `popnext<P>()` | 请求取出并删除队首 |
| `valid<P>()` | 上周期读端口 P 是否读到一项 |
| `key<P>()` | 读到的原始键 |
| `value<P>()` | 读到的附带值，仅 `PRIORITYMAP` 提供 |
| `size()`、`empty()`、`full()` | 当前已提交的项数、是否为空、是否已满 |
| `clrnext()` | 取消本周期所有请求，下周期清空队列和端口结果 |

- 读请求执行时队列为空，或该端口未发读请求，下一周期 `valid()` 为假，键和值均为零初始化值。
- 入队请求执行时队列已满，或该端口未发写请求，下一周期 `accepted()` 为假。入队失败时已有项保持不变。
- `size()`、`empty()` 和 `full()` 不预判本周期的请求。复位后队列为空，所有端口的结果无效。

下面的例子使用第 13.1 节定义的 `events` 和 `ready`，每周期都发出相同的请求。

```cpp
TICK_IMPL() {
    Event e = {};
    e.due = 10;
    e.job = 7;
    events.pushnext(e);
    events.popnext();
    bool ok = events.valid();
    Event previous = events.key();

    ready.pushnext<1>(9, 21);
    ready.pushnext<0>(9, 20);
    ready.popnext<0>();
    bool issued = ready.valid<0>();
    uint8_t rank = ready.key<0>();
    uint32_t slot = ready.value<0>();
}
```

第一周期两个队列都为空。`events` 采用写优先，第二周期 `ok` 为真，`previous.job` 为 7。`ready` 采用读优先，第二周期 `issued` 为假。第三周期第一次得到有效的 `slot`，值为 20。

## 13.4 同周期冲突

同类端口按编号从小到大执行，与源码调用顺序无关。两个读端口依次执行查看、出队时会读到同一项。若两者都出队，后一个端口从剩余项中选择。两个写端口同时提交相同优先级时，低号端口提交的项排在前面。

容量为 1 时，同周期请求出队并插入 B 的结果如下。

| 初始状态 | 模式 | 读结果 | 入队确认 | 最终状态 |
| --- | --- | --- | --- | --- |
| 空 | `read_first` | 无效 | 成功 | B |
| 空 | `write_first` | B | 成功 | 空 |
| A | `read_first` | A | 成功 | B |
| A | `write_first` | A | 失败 | 空 |

## 13.5 RTL 存储布局

生成器在写端口用组合逻辑计算排序键。使用完整整数键直接排序时，排序键本身就能还原原始键。指定 `KeyHash` 或截位时，组件另外保存完整原始键。若有附带值，则和需要保留的原始键一起构成每项的附加数据。

深度大于 1 且附加数据比槽号更宽时，RTL 将附加数据保存在独立槽位中，排序时只移动排序键与槽号。较短的附加数据直接随排序键保存。两种布局的端口时序相同。

例如，深度为 5、原始键为 72 位、值为 128 位、排序键为 8 位时，每个槽位保存 200 位数据，排序数组每项只需 8 位排序键和 3 位槽号。增加深度和端口数仍会增加比较和选择逻辑的开销。

## 13.6 调度示例与回归测试

- [按截止时间调度](../../example/deadline_queue/Deadlines.vul) 用 `PRIORITYQUEUE` 保存事件，按截止时间排序。[测试程序](../../example/deadline_queue/Main.utb) 检查同级先入先出、满队列拒绝与重试。
- [任务槽位调度](../../example/priority_dispatch/Dispatch.vul) 用 [IDPOOL](14-idpool.md) 分配槽号，再用 `PRIORITYMAP` 保存优先级与槽号。[测试程序](../../example/priority_dispatch/Main.utb) 检查槽号回收与复用。

在仓库根目录构建工具后运行以下命令。

```bash
build/vulsimgen -m example/deadline_queue/Main.utb -f -o build/deadline-sim
build/deadline-sim/run.sh
build/vulrtlgen -m example/deadline_queue/Main.utb -f -o build/deadline-rtl
build/deadline-rtl/run.sh
```

将命令中的入口换成 `example/priority_dispatch/Main.utb`，即可运行任务槽位调度示例。使用 `vulrtlgen --circt` 可以验证 CIRCT 路径。

以下回归各运行 30,000 个周期，逐周期核对结果，并在最后检查尚未返回的请求。

- [双读双写回归](../../regression/priorityqueue/Main.utb) 按入队顺序保存记录，每次读取时查找优先级最高的项，检查端口顺序、截位后的同级顺序和返回的完整键。
- [宽键与哈希冲突回归](../../regression/prioritymap/Main.utb) 检查 72 位排序键、128 位附带值，以及哈希相同的不同键在集合与映射中的查找结果。
- [任务调度回归](../../regression/priority_dispatch/Main.utb) 用 `std::priority_queue` 核对出队顺序，检查每个成功分配的槽号在任务出队后都能回收。
