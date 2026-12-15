# 12. LINKEDLIST 多端口双向链表

`LINKEDLIST` 适合需要从两端添加和取出任务的场景。每个实例有一个固定容量的节点池。头尾共享节点，删除后节点可以在同一提交点复用。模块通过端口读写节点的值，节点编号和链指针由组件维护。

**读、删除和插入都是同步请求。** 周期 N 发出请求，周期 N+1 才能看到对应的读结果、写入确认和新长度。读取当前长度不占用节点读端口。

## 12.1 组件定义

```cpp
// 两端各一个读端口、一个写端口，容量为 8。
LINKEDLIST(jobs, uint32_t, 8);

// 链头两读一写，链尾一读两写。
LINKEDLIST(pool, Int<12>, 15, head_read_ports=2, tail_write_ports=2,
           head_mode=read_first, tail_mode=write_first, end_priority=tail_first);

// 只从尾部插入、从头部取出。读写端口分别从 0 编号。
LINKEDLIST(fifo, uint16_t, 16, head_write_ports=0, tail_read_ports=0);

// 只使用头部，两写一读，写优先。
LINKEDLIST(stack, uint32_t, 4, tail_read_ports=0, tail_write_ports=0,
           head_write_ports=2, mode=write_first);
```

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `name`、`type`、`depth` | 必填 | 实例名、节点值类型、节点总数。容量至少为 1，支持非二次幂 |
| `read_ports`、`write_ports` | 各 1 | 两端分别继承的读、写端口数。例如 `read_ports=2` 为每端各配两个读端口 |
| `head_read_ports`、`head_write_ports` | 继承 | 只覆盖头部端口数 |
| `tail_read_ports`、`tail_write_ports` | 继承 | 只覆盖尾部端口数 |
| `mode` | `read_first` | 两端默认模式，也可选 `write_first` |
| `head_mode`、`tail_mode` | 继承 | 分别覆盖头、尾模式 |
| `end_priority` | `head_first` | 同一阶段内的端点顺序，也可选 `tail_first` |

容量和端口数支持编译期整数表达式。端口数可为 0，表示关闭该组端口。两端合计至少保留一个读端口和一个写端口。容量和两类端口总数各须能用 32 位有符号整数表示。命名属性的书写顺序不影响覆盖关系。配置两端不同的端口数时，建议显式写出端名。

## 12.2 端口与读写接口

`P` 为编译期端口号，省略 `<P>` 即使用 `<0>`。四组端口分别从 0 开始编号，不能访问已关闭或超出范围的端口。

| 操作 | 头部接口 | 尾部接口 |
| --- | --- | --- |
| 请求查看节点，保留节点 | `peek_head_next<P>()` | `peek_tail_next<P>()` |
| 请求取出并删除节点 | `pop_head_next<P>()` | `pop_tail_next<P>()` |
| 上周期该读端口是否读到节点 | `head_valid<P>()` | `tail_valid<P>()` |
| 上周期读到的值 | `head_value<P>()` | `tail_value<P>()` |
| 请求插入一个节点 | `push_head_next<P>(v)` | `push_tail_next<P>(v)` |
| 上周期该写端口是否插入成功 | `head_accepted<P>()` | `tail_accepted<P>()` |

同一端的查看和删除共用读端口，每个读端口每周期最多发一个请求。插入使用独立写端口，每个写端口每周期最多请求一次。上周期的结果可以重复查询，也可以在发出本周期的新请求后再查。

例如，以下代码每周期从链尾插入任务 7，同时请求从链头取出任务。默认模式为读优先。第一周期读空，第二周期取出任务，第三周期才得到有效的任务编号。

```cpp
LINKEDLIST(tasks, uint32_t, 8);

TICK_IMPL() {
    tasks.push_tail_next<0>(7);
    tasks.pop_head_next<0>();
    bool valid = tasks.head_valid<0>();
    uint32_t id = tasks.head_value<0>();
    // valid 为真时，id 是上周期从链头取出的任务编号。
}
```

- 读操作执行时链表为空，`valid` 为假，返回零初始化值。删除失败不会改变链表。
- 插入执行时链表已满，`accepted` 为假，已有节点保持不变。调用方可保留待插入值并重试。
- 未发请求的端口下周期返回无效或未接受。用有效位区分空读和读到数值 0。
- `size()` 返回当前已提交的节点数，`empty()` 和 `full()` 分别返回空、满状态。它们不预判本周期的其他请求。
- `clrnext()` 优先于本周期全部端口请求。下周期链表为空，所有结果无效。复位也会清空节点和端口状态。

## 12.3 冲突顺序

每个周期在提交点按三个阶段处理，调用顺序不改变结果。

1. 在 `read_first` 的端点上执行查看和删除。
2. 在两端执行插入。
3. 在 `write_first` 的端点上执行查看和删除。

每个阶段内，`head_first` 先处理全部头端口，`tail_first` 先处理全部尾端口。同端按端口号从小到大执行。每次操作都会看到本次提交中排在它之前的操作。例如，链表有两个节点时，链头读端口 0 和 1 同时请求删除会依次取走两个节点。若两者都只查看，则读到相同的头节点。两个头部写端口分别成功插入 A、B 后，端口 1 插入的 B 位于端口 0 插入的 A 前面。

下表假设链表容量为 1，同周期在头部请求 `pop` 和 `push(B)`。结果均在下一周期可见。

| 初始状态 | 头部模式 | 读结果 | 写入确认 | 最终状态 |
| --- | --- | --- | --- | --- |
| 空 | `read_first` | 无效 | 成功 | B |
| 空 | `write_first` | B | 成功 | 空 |
| A | `read_first` | A | 成功 | B |
| A | `write_first` | A | 失败 | 空 |

若头尾同时删除唯一节点、两端均为读优先，则由 `end_priority` 决定哪端成功。若头部读优先、尾部写优先，头部删除在第一阶段执行，尾部删除在第三阶段执行。这时即使设置了 `tail_first`，第一阶段仍先执行。

## 12.4 任务调度示例与回归测试

[WorkList.vul](../../example/work_list/WorkList.vul) 将紧急任务插在头部、普通任务插在尾部。本地执行单元从头部取任务，空闲执行单元从尾部取任务。任务编号 0 表示空闲。

`accepted` 的第 0 位和第 1 位分别确认上周期的紧急任务和普通任务是否成功插入。[测试程序](../../example/work_list/Main.utb) 演示争抢最后一个任务、满表拒绝以及重试。

在仓库根目录构建工具后运行以下命令。

```bash
build/vulsimgen -m example/work_list/Main.utb -f -o build/work_list-sim
build/work_list-sim/run.sh
build/vulrtlgen -m example/work_list/Main.utb -f -o build/work_list-rtl
build/work_list-rtl/run.sh
```

[逐周期回归](../../regression/linkedlist/Main.utb) 用 `std::deque` 核对四种配置的返回值、确认位和长度。可将上面的入口替换成 `regression/linkedlist/Main.utb`。使用 `vulrtlgen --circt` 可以验证 CIRCT 路径。

硬件实现按端口顺序计算下一个状态。增加并发端口会增加组合逻辑，较大容量和较多端口的设计应结合综合时序评估。
