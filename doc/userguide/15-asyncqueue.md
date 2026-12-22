# 15. 分频时钟、独立时钟域与 ASYNCQUEUE

VUL 支持独立时钟源和每个源内的整数分频。下面的例子让生产者每两拍执行一次，消费者每三拍执行一次。二者共用父模块中的队列。

```cpp
// Top.vul
CHILD_INSTANCE(Producer, src, clock_div=2);
CHILD_INSTANCE(Consumer, dst, clock_div=3);
ASYNCQUEUE(fifo, uint32_t, 5, enq_width=3, deq_width=2);
CONNECT_ASYNCQUEUE(src.tx, fifo.enq);
CONNECT_ASYNCQUEUE(fifo.deq, dst.rx);
```

## 15.1 子实例时钟

`clock_div` 在父模块的常量作用域中求值，范围为 1 到 4294967295，缺省值为 1。它可以和 `dims`、`PARAM(...)` 一起使用。一次数组声明的所有元素使用相同倍率。连接数组元素时使用具体坐标，例如 `CONNECT_ASYNCQUEUE(lane[1].rx, fifo.deq)`。

从复位释放后的第 1 个上游周期开始计数。倍率为 N、相位为 P 时，满足 `周期号 % N == P` 的上游边沿触发计算和提交。`clock_phase` 是在父模块中求值的整数常量表达式，范围为 0 到 N−1。默认相位 0 对应第 N、2N、3N 等周期。相位以有效上游边沿计数，停钟时不推进。

```cpp
CHILD_INSTANCE(Worker, a, clock_domain=io, clock_div=3, clock_phase=1);
CHILD_INSTANCE(Worker, b, clock_domain=io, clock_div=3, clock_phase=2);
```

在 `io` 的第 1、4、7 拍执行 a，在第 2、5、8 拍执行 b。父实例使用其他时钟时不影响这两个实例的执行。未到期时，继承这一时钟的子树内的寄存器、普通队列和流水线均保持原状态。延迟为 3 的流水线按照所在域的 3 个周期计时。子实例再分频时，倍率相乘。例如父模块相对根时钟分频 2，子实例相对它分频 3，子实例在根周期 6、12、18 等执行。

`clock_div > 1` 或声明了 `clock_domain` 的子实例只允许声明 `ASYNCENQ`、`ASYNCDEQ` 和 `QUERY` 端口。参数声明不受影响。不能将普通 `REQUEST` 或 `SERVICE` 引出分频边界。该子树内同域模块之间仍可正常调用事务。父模块可以用 `USE_CHILD_QUERY` 观测子模块的当前状态，读操作不会推进子时钟。多个域同时执行时都读取提交前的状态。

全局 `sim_reset()` 或 RTL 的 `rstn` 会清空队列和流水线在途状态，并把各级分频相位重置。队列没有用户复位、清除或普通事务接口。

## 15.2 队列、端口和别名

```cpp
ASYNCQUEUE(name, type, depth, enq_width=1, deq_width=1);
ASYNCENQ(tx, type=uint32_t);
ASYNCDEQ(rx);
```

- `ASYNCQUEUE` 放在模块实现域。深度按元素计，允许非二次幂，取值为 1 到 2147483647。实际容量还受目标平台资源限制。每侧宽度独立取值 1 到 255。
- `ASYNCENQ` 和 `ASYNCDEQ` 是访问队列的模块端口。使用 `INTERFACE()` 时将声明放在接口中，无须另写实现体。可以指定 `type`、`width`，省略时通过连接推导。显式声明须与最终队列对应端完全匹配。跨模块传递的结构体等类型必须在共享的 `.uh` 文件中定义。
- 每个队列只有一个入队端和一个出队端。每一端都要绑定一个子实例端口或一个本地别名。禁止一端多接、别名与连线共占一端、将普通事务接到队列，以及在代码中直接调用队列名。
- 本地生产者可以写 `ASYNCQUEUE(q, T, 8, enq=put)`，再把 `q.deq` 接给子实例。本地消费者则使用 `deq=take`。也可两者同时指定。`enq_alias`、`deq_alias` 是等价的属性名。别名只在声明模块内可见。
- `CONNECT_ASYNCQUEUE(child.port, target)` 的两项可以交换。`target` 是本模块队列的一端或本模块同方向的异步端口。也可以写成 `CONNECT_ASYNCQUEUE(child, port, target)` 或 `CONNECT_ASYNCQUEUE(child, port, queue, enq)`。一个端口被转接给子实例后不能再在本模块调用。所有端口最终都要接到队列。两个子实例之间交换数据时需要在共同祖先处放置队列。

以下模块把父层接入的读端转交给更深一层的子实例。即使该模块自身也被分频，只有最内层实际执行的周期才可能取走数据。

```cpp
INTERFACE() { ASYNCDEQ(rx); }
CHILD_INSTANCE(Consumer, sink, clock_div=3);
CONNECT_ASYNCQUEUE(sink.rx, rx);
```

## 15.3 调用与周期语义

`ready()` 和 `valid()` 返回 `uint8_t` 计数，可以重复读取。设周期开始时队列中有 S 个元素。

| 方法 | 含义 |
|---|---|
| `tx.ready()` | 本拍最多可写入 `min(enq_width, depth - S)` 个元素 |
| `tx.enq(data, num)` | 写入前 num 个元素。省略 num 表示写入整个批次 |
| `tx.enq(data, mask)` | 当实参为 `Int<enq_width>` 时，按置位通道从低到高压紧写入，位 0 对应 data[0] |
| `rx.valid()` | 本拍最多可读出 `min(deq_width, S)` 个元素 |
| `rx.deq()` | 返回并取走本拍的全部有效元素，最早入队者在通道 0 |

宽度为 1 时数据参数或返回值为 T，宽度大于 1 时为 `std::array<T, 对应宽度>`。读取数组后只使用下标小于 `valid()` 的元素。数量参数使用 `uint8_t`。例如整数 5 表示数量 5，`Int<3>(5)` 表示只取第 0、2 路。

```cpp
// Producer.vul
INTERFACE() { ASYNCENQ(tx, type=uint32_t); }
TICK_IMPL() {
    if (tx.ready() >= 2) {
        std::array<uint32_t, 3> data = {11, 22, 33};
        tx.enq(data, Int<3>(5));  // 依次写入 11 和 33
    }
}
```

```cpp
// Consumer.vul
INTERFACE() { ASYNCDEQ(rx); }
REGISTER(sum, uint32_t);
TICK_IMPL() {
    uint8_t n = rx.valid();
    if (n) {
        auto batch = rx.deq();
        uint32_t s = sum.get() + batch[0];
        if (n == 2) s += batch[1];
        sum.setnext(s);
    }
}
```

同一端每个有效周期最多调用一次 `enq` 或 `deq`，包括数量为 0 的入队调用。写入数超过 `ready()`、空队列出队或重复调用均为未定义行为。默认 C++ 仿真使用断言，定义 `NDEBUG` 后断言关闭。RTL 普通模式在有效边沿检查，以 `--release` 生成时关闭这些检查。只读的 `QUERY` 中可以观测计数，不能入队或出队。

同周期读写互不借用容量。满队列即使本拍出队，`ready()` 仍为 0。空队列即使本拍入队，`valid()` 仍为 0。以下是本节开头示例在最初六拍的行为。

| 根周期 | 生产者 | 消费者 | 提交后占用 |
|---|---|---|---|
| 1 | 等待 | 等待 | 0 |
| 2 | 写入 11、33 | 等待 | 2 |
| 3 | 等待 | 取走 11、33 | 0 |
| 4 | 写入 11、33 | 等待 | 2 |
| 5 | 等待 | 等待 | 2 |
| 6 | 写入 11、33 | 取走第 4 拍的数据 | 2 |

## 15.4 全局提交与独立时钟源

`clock_domain` 是一个全局时钟源名，以英文字母开头，后续可用字母、数字、单下划线。相同名字复用同一时钟，`root` 表示顶层原有的 `clk`。省略时继承父实例的实际时钟。显式指定时，从所选时钟源重新开始计数，父实例的停钟和分频不会阻止它运行。若同时指定 `clock_div`，分频相对所选源进行。

```cpp
CHILD_INSTANCE(Producer, src, clock_domain=io);
CHILD_INSTANCE(Receiver, dst, clock_domain=cpu, clock_div=2);
ASYNCQUEUE(stream, uint32_t, 5, enq_width=3, deq_width=2);
CONNECT_ASYNCQUEUE(src.tx, stream.enq);
CONNECT_ASYNCQUEUE(dst.rx, stream.deq);
```

RTL 顶层增加 `clk_io` 和 `clk_cpu` 输入。生成器统一规划时钟树，上游时钟、分频倍率和相位均相同的实例共用一个分频器。低电平透明锁存器在高电平期间保持门控使能。分频器复位时打开门。整个设计使用同一 `rstn`，复位期间所有独立源都需要提供有效上升沿，不能只复位队列的一侧。

simgen 和 Verilator 测试台均使用 64 位掩码表示一个时隙内发生上升沿的源，含根时钟最多 64 个。独立源的常量由生成器提供，请使用名称，不要依赖位编号。包含独立源的工程可以这样驱动时钟。

```cpp
sim_reset();
sim_nextcycle(CLK_io);                 // 只有写端到沿
sim_nextcycle(CLK_root | CLK_cpu);    // cpu 第 1 拍，读端还未执行
sim_execute(CLK_cpu | CLK_io);        // cpu 第 2 拍，读写端同时执行
sim_commit();                         // 提交同一个快照上的两侧操作
sim_nextcycle(0);                     // 所有源停钟
sim_nextcycle();                      // 所有源各推进一拍
```

测试台可以按周期、相位或外部事件决定每次传入的掩码。相同时刻的边沿必须放在同一个掩码中。每个时隙只能调用一次计算和一次提交。顶层普通事务由根时钟驱动，应配合含 `CLK_root` 的时隙使用。只使用默认源的工程保留无参数接口。

时钟边界在事务建图前划分。全局调度器在 `sim_execute` 开头一次性计算所有时钟的有效边沿，并在 `sim_commit` 中沿用这份结果，最后推进分频计数器。显式指定 `clock_domain` 的实例和分频倍率大于 1 的实例都由全局调度器直接调用。即使 `clock_domain=root` 与父时钟相同，也单独调度。只指定 `clock_div=1` 且省略时钟源时仍继承父时钟。

父级事务调用图和更新顺序不包含这些独立调度的子实例。每个边界内部仍然根据普通事务和服务优先级排列本地 Tick 与继承时钟的子模块，流水线的延迟也只按该域的有效边沿推进。父模块继续负责创建和复位子实例。

队列没有执行阶段。生成器沿连接和转接链找到两端实际调用者，本地别名使用声明实例的时钟。全局调度器先计算所有到沿的实例，再提交状态。只要写端或读端到沿，队列就尝试提交一次。双方同拍时也只提交一次。两端均未到沿时整个队列保持。队列声明位置决定存储归属，不参与选择提交时刻。即使队列声明在停钟模块中，其他时钟域的端点也能继续工作。

## 15.5 跨时钟域传输的可见时序

同源的两个端点使用共同源时钟和各自的有效脉冲，遵循 15.3 的周期语义。不同源即使恰好同时到沿，也使用双时钟 FIFO。每个槽位有一个写标记和一个读确认，分别经过目的域的两级同步器。读写指针始终留在本地。写入的数据在确认返回前保持稳定，读写许可仅统计从当前指针开始连续就绪的槽位。这样可以在一次操作中传输多个元素，也能支持非二次幂深度。

数字仿真按理想采样建模。写入后，在**此后第二个读端有效沿提交后**，`valid()` 才能反映新数据，最早在第三个读端有效沿消费。出队返回容量的规则相同。与传输同时发生的对端边沿不计入这两次采样。即使本拍没有调用 enq 或 deq，也必须在对应端到沿时推进同步状态。simgen 以累计传输数量表示连续槽位的同步进度，每次提交只采样边沿前的对端状态。

| 事件 | 深度 1 的队列提交后 ready | 提交后 valid |
|---|---|---|
| 初始 | 1 | 0 |
| 写入，读端同时到沿 | 0 | 0 |
| 下一个读沿 | 0 | 0 |
| 第二个读沿 | 0 | 1 |
| 第三个读沿出队 | 0 | 0 |
| 出队后第一个写沿 | 0 | 0 |
| 出队后第二个写沿 | 1 | 0 |

`QUERY` 提供原始状态观测，不自带同步器。独立域之间只用它做调试嗅探，驱动目标域状态的数据应经过队列。物理实现时须映射门控时钟资源，约束派生时钟、同步器和数据保持路径，保证复位在各域安全释放，并执行 CDC 和时序检查。数字仿真不模拟亚稳态及由此引入的额外采样延迟。

## 15.6 可运行案例

[异步预制件](components/06-implementations.md#异步时钟域预制件) 展示如何在 `interface.vul` 公开两类异步端口，以及如何为它们编写原生 SV 端口。

[独立时钟案例](../../example/cdc/Main.utb) 使用三个时钟源，包含根时钟停顿、双边同时到沿、随机间隔、队列背压和传输中复位。将下面命令的 `example/asyncqueue` 替换为 `example/cdc` 即可运行，使用新的输出目录。

[完整案例](../../example/asyncqueue/Top.vul) 包含嵌套分频、3 写 2 读、带掩码入队和双向数据传递。测试台以独立的软件队列逐周期检查顺序、背压、结果与复位。

```bash
build/vulsimgen -m example/asyncqueue/Main.utb -o build/async-demo-sim
build/async-demo-sim/run.sh
build/vulrtlgen -m example/asyncqueue/Main.utb -o build/async-demo-rtl
build/async-demo-rtl/run.sh
```
