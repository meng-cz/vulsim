> 声明必须遵循 [统一参数表](0-declarations.md)：位置参数在前，命名参数在后，事务 ARG/RESP 序列放在最后；维度只用 `dims=[...]`。旧宏和同义属性已移除。

# VUL / VulCPP LLM 极简规则表

优先遵守本表；需要细节再查其他 md 文件或示例项目。

VUL 源文件只使用 `.uh/.vul/.utb`（小写）。搜索时使用 `rg -g '*.uh' -g '*.vul' -g '*.utb'`，不要仅使用 C++ 文件类型过滤。工具源码、运行时及生成代码仍是 C++，保留原扩展名。

## 1. 项目与文件

- VulCPP 用 C++ 宏描述周期同步硬件行为；普通模块必须近似可综合：无 I/O、无动态分配、无运行期全局状态、无指针算术。Main 是仿真入口，可用标准库、I/O、全局变量和测试逻辑。
- 常见文件：项目根 `header/` 目录放全局类型/常量；或在根目录使用 `header.uh` 单文件；每个硬件模块一个同名 `.vul`；一个或多个 `Main.utb` 做仿真/单测。
- 普通模块通常写：

```cpp
#pragma once
#include <defhelper.hpp>
#include "header.uh"
```

- Main 通常写：

```cpp
#include <defhelper.hpp>
#include <run.hpp>
#include "header.uh"
TOP("./Top.vul");
PROJECT(".");
```

- `TOP(path)` 指顶层硬件模块；`PROJECT(path)` 指项目根，也可在模块实现文件顶层声明一次，相对路径基于该文件目录。若 Main 已声明，`vulsimgen -m Main.utb` 即可；可用 `-t/-p/-l/-o` 覆盖。

## 2. header 与局部定义

- 按 `-p/--project` → Main 中的 `PROJECT`（如有）→ Top 模块文件中的 `PROJECT` → Top 文件所在目录的优先级查找项目 header。命令行相对路径基于当前工作目录，`PROJECT` 相对路径基于声明所在文件的目录。路径不存在、没有 header 或 `header/` 内没有 `.uh` 时继续尝试下一项；全部未找到时输出警告并跳过 header 解析。已找到的 header 若存在形式冲突、循环 include 或声明错误，仍然报错。最终选中的项目目录也用于子模块查找和资源复制；全部未找到 header 时使用最高优先级的已有目录。
- 候选项目根的 `header/` 和 `header.uh` 不能同时存在。`header/` 中所有 `.uh` 按 `#include` 拓扑排序解析，被 include 者先解析；循环报错。
- 项目级 header 只放全局共享定义：`CONFIG`、`STRUCT`、`ENUM`、`ALIAS`、`HELPER`。这些定义对所有模块可见，即使模块没有 include 它。
- 全局 `CONFIG` 和 bundle（`STRUCT/ENUM/ALIAS*`）共用同一命名域，不允许重名或覆盖。
- 硬件模块/Main 内也可写这些宏，但只作为模块局部定义。
- `CONFIG(name, expr)` 是 `int64_t` 编译期表达式；支持整数、已定义配置、括号、算术/位运算/比较/逻辑/三元。`@X` 与 `clog2(X)` 表示 `log2ceil(X)`。禁止循环依赖。
- `STRUCT(Name) { fields... };` 字段可用标准整数、`bool`、`Int<W>`、其他 struct/enum/alias。
- `ENUM(Name) { A = 1, B, C = 7 };` 类似 `enum class`，可显式赋值。
- `ALIAS(Name, Type);`、`ALIAS(Name, Type, dims=[N]);`、`ALIAS(Name, Type, dims=[N0, N1]);`。
- `HELPER { ... }` 可写自封闭的inline辅助函数，禁止声明运行期变量/常量。

## 3. 硬件模块宏

- 参数/辅助定义：

```cpp
PARAMETER(name, default_expr);
HELPER() { /* helper functions/types only; no runtime state */ }
```

- 状态/组件：

```cpp
REGISTER(name, type); // 默认零复位
REGISTER(name, type) { reset_assignments } // 可选部分覆盖
REGISTER(name, type, ports=portnum) { reset_assignments }
REGISTER(name, type, ports=portnum, dims=[size]) { reset_loop_or_assignments }
WIRE(name, type) { init_each_cycle }
QUEUE(name, type, depth);
QUEUE(name, type, depth, enq_width=enqwidth, deq_width=deqwidth);
PRIORITYQUEUE(name, key, depth, read_ports=2, order=max_first);
PRIORITYMAP(name, key, value, depth, write_ports=2, mode=write_first);
IDPOOL(name, size, alloc_ports=2, free_ports=1, policy=round_robin);
LINKEDLIST(name, type, depth, head_read_ports=2, tail_write_ports=2);
SET(name, key, ways=2, sets=4);
MAP(name, key, value, read_ports=2, write_ports=1);
SYNCSET(name, key, mode=read_first);
SYNCMAP(name, key, value, mode=write_first);
BRAM(name, datatype, size, read_ports=readports, write_ports=writeports);
BRAM(name, datatype, size, mode=1rw);
ROM(name, datawidth, size, read_ports=readports, init=path/without/quotes);
```

- 事务/查询/时钟：

```cpp
REQUEST(name, ARG(T) a, RESP(U) r);
REQUEST(name, handshake=true, ARG(T) a, RESP(U) r);        // 返回 bool
REQUEST(name, dims=[N], ARG(T) a);               // 阵列化 request，用 name<i>(...)
REQUEST(name, handshake=true, dims=[N], ARG(T) a);
SERVICE(name, ARG(T) a, RESP(U) r) { ... }
SERVICE(name, ready=cond, ARG(T) a, RESP(U) r) { ... }
SERVICE(name, priority=priority, ARG(T) a) { ... }
SERVICE(name, priority=priority, ready=cond, ARG(T) a) { ... }
SERVICE(name, dims=[N], ARG(T) a) { /* IDX 为当前阵列下标 */ }
SERVICE(name, ready=cond, dims=[N], ARG(T) a) { ... }
QUERY(name, RetType) { return value; }
TICK_IMPL() { ... }
```

- `ARG` 只读；`RESP` 只写，进入服务逻辑时值未定义，不要读取。
- `handshake=true` 的事务有 valid-ready 握手：request 调用返回 `bool`，只有 ready 为真时 service 逻辑执行。
- `SERVICE` 的 `ready` 条件 必须无副作用，不写寄存器/组件，不做 I/O。
- `SERVICE(..., priority=...)` 仅在必须约束服务与 tick 执行顺序时用；优先用多写端口寄存器或模块拆分避免顺序依赖。priority 值越小越靠后执行，负值低于 Tick，正值高于 Tick。
- `QUERY` 只读、无副作用、不参与 `CONNECT_*`；只能观测当前稳定状态、子 `QUERY`、组件 query。

## 4. 状态语义

- 所有寄存器、队列、BRAM 写入都是 next-cycle 语义：本周期调用 `setnext/enqnext/deqnext/readreq/write/req`，`sim_nextcycle()` 后才提交。不要依赖同周期立即生效。
- `REGISTER(...);` 可省略复位块；空块等价。复位对象先递归置零，再执行用户赋值，未赋值字段、数组元素和位段保持 0，枚举数值也为 0（不是首成员）。此规则同时用于仿真初始值、`sim_reset()`、RTL 复位和 `resetnext()`；普通局部变量仍须读前定义。
- 读寄存器当前值：基础类型可隐式读或 `.get()`；结构体/数组字段必须先 `.get()`：

```cpp
uint32_t x = counter;
uint32_t y = counter.get();
uint32_t a = status.get().field;   // 不写 status.field
```

- 写寄存器：`reg.setnext(v);`。同一寄存器同一写端口每周期最多一次；重复写 debug 下 assert，release 下未定义。
- 单端口寄存器的 next 值是保持型：某周期不写时，下次提交仍提交旧候选值。推荐每周期显式计算 next 并统一写：

```cpp
TICK_IMPL() {
    auto next = count.get();
    if (inc) next = next + 1;
    if (clr) next = 0;
    count.setnext(next);
}
```

- 多来源同周期写同一状态，用 `REGISTER(reg, T, ports=P)` 或 `REGISTER(reg, T, ports=P, dims=[N])`：`reg.setnext<0>(v)` 优先级高于 `setnext<1>`；同一端口仍最多一次。
- `REGISTER(arr, T, ports=P, dims=[N])`：读 `arr[i]`，写 `arr.setnext<p>(i,v)`；同一下标同一端口每周期最多一次。
- `WIRE` 是当前周期临时变量，每周期按块重置，可在 service/tick 中读写；不跨周期保存。

## 5. 子模块与连接

[预制件](10-components.md)和普通模块共用 `CHILD_INSTANCE`。先用 `vulcomp inspect 名称 -C 库目录 --json` 查看参数、导出和端口。类型可传 `TYPE(T)=Int<W+1>` 或项目声明的结构体 `TYPE(T)=DispatchOp`。值和选项可传 `PARAM(DEPTH)=2*LANES`、`PARAM(ENABLE_FLUSH)=W>32`、`OPTION(MODE)=NORMAL`。只读派生量不可覆盖。用 `TYPEOF(inst, Name)` 与 `VALUEOF(inst, Name)` 读取显式导出，数组实例必须写明坐标。可选端口的声明、实现与调用都用相同配置下的 `WHEN` 守护。

`vulcomp test` 和 `diff` 须实例化指定包。`--param`、`--type`、`--option` 默认应用于该包全部实例，可用 `--instance top.pending` 限定。测试台要与配置后的接口匹配，可通过 `TYPEOF(top, Name)` 获取实际类型。`--header` 可补充工程头，`--release` 可验证发布实现。`SERVICE_IMPL` 和 `QUERY_IMPL` 可以继承已声明的接口，握手实现必须提供 ready 条件。使用 [check、test 和 diff](components/04-workflow.md) 分别检查编译、行为和跨后端事件。静态接口可[生成泛型骨架](components/05-stubs.md)，动态接口的骨架只对应指定配置。

```cpp
CHILD_INSTANCE(Module, inst, optional_param_overrides...);
CHILD_INSTANCE(Module, arr, dims=[N0], optional_param_overrides...);
CHILD_INSTANCE(Module, mesh, dims=[N0, N1], optional_param_overrides...);
```
- optional_param_overrides 是 `PARAM(name)=常量表达式` 或 `PARAM(name)=COORD(dim)`，用于覆盖子模块默认参数，COORD 用于在阵列化子实例中将参数绑定为阵列坐标。

- 连接：

```cpp
CONNECT_CR_CS(child, child_req, child2, child2_serv);
CONNECT_CR_S(child, child_req, parent_serv);
CONNECT_CR_R(child, child_req, parent_req);
CONNECT_S_CS(parent_serv, child, child_serv);
```

- 连接双方事务名称可不同，但 `ARG/RESP` 类型、数量和 ready/非 ready 语义必须匹配；子模块 `REQUEST` 不应悬空。
- 父模块直接调用子 service/query：

```cpp
USE_CHILD_SERVICE(inst, serv, alias, ARG(T) a, RESP(U) r);
USE_CHILD_QUERY(inst, query, alias, RetType);
alias(...);
RetType v = alias();
```

- 阵列化实例索引：`lane[0]`、`mesh[i][j]`。规则连接中 `$`/`?` 是源侧循环变量；源侧只能单独作维度，如 `mesh[$][?]`，目的侧可写表达式，如 `mesh[$+1][?-1]`，越界连接自动忽略。
- `*` 用于模块边界或 `USE_CHILD_SERVICE` 的通配维度；`USE_CHILD_QUERY` 同样支持多个通配维度，维度叠加到返回值的 `std::array` 上：

```cpp
USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_in, ARG(uint32_t) data);
mesh_in<0>(1);
CONNECT_CR_S(mesh[*][WID-1], right_out, output);
```

## 6. Main 仿真模块

- Main 使用 `GLOBAL(){...}` 中的普通 C++ 变量保存仿真状态。
- Main 的事务方向与 Top 相反，且名称/参数匹配：Top 的 `REQUEST` 对应 Main 的 `SERVICE`；Top 的 `SERVICE` 对应 Main 的 `REQUEST`。
- Main 可声明顶层 query：`QUERY(status, Status);`，无代码块，仿真中直接 `status()`。
- Main 可用标准库、`printf`、`std::exit`、文件 I/O 等。
- 仿真函数：

```cpp
SIMULATION() {
    sim_reset();       // 可选
    request_to_top(...);
    sim_nextcycle();   // 执行一拍行为/事务并提交 next 状态
    sim_exit();        // 可选退出
}
```

- Main 统一使用 `REQUEST`、`SERVICE`；握手用 `handshake=true`／`ready=条件` 声明，旧端口与分离实现宏不再接受。

## 7. Int<W> 任意宽度整数

- 用 `Int<BitWidth>` 描述硬件位向量，`BitWidth > 0`。默认无符号解释；`.sint()` 只改变后续转换/比较/乘法/右移解释，不改变 bit。
- 构造/赋值会按目标宽度截断或扩展；`to<T>()` 导出标准整数。
- 静态位选：`x.at<Hi,Lo>()`、`x.at<Idx>()`；动态位选：`x.pick<W>(idx)`、`x.pick(idx)`。Slice/bit ref 可作左值；不同宽赋值请显式构造目标宽度。
- 拼接/重复/归约：`Cat(a,b,...)` 高位到低位拼接；`Repeat<N>(x)`；`ReduceOr/And/Xor(x)`。
- 运算位宽：`+ -> Int<max(A,B)+1>`，`- -> Int<max(A,B)>`，`* -> Int<A+B>`，移位结果保持左侧宽度。
- `& | ^ == !=` 通常要求等宽无符号 `Int/Ref`；`< <= > >=` 可混合 `.sint()`。当前无 `/`、`%`。

## 8. 队列、链表、集合、映射与编号池

- `QUEUE(q,T,D)`：`enqready()`、`enqnext(v)`、`deqvalid()`、`front()`、`deqnext()`、`clrnext()`。
- 调用前先检查：`enqready()` 为真才能 `enqnext`；`deqvalid()` 为真才能 `front/deqnext`。
- 每周期最多一次 `enqnext`、一次 `deqnext`、一次 `clrnext`；重复 debug assert，release 未定义。
- `front()` 不出队；`deqnext()` 不返回数据且下周期才生效。
- 提交顺序：clear 最先；然后 dequeue；然后 enqueue。`enqready()` 不考虑本周期尚未提交的 dequeue。
- `QUEUE(q, T, D, enq_width=EW, deq_width=DW)`：`enqreqdy()` 返回本周期可入队数；`deqvalid()` 返回可出队数；`front(num)` 返回长度 `DW` 的数组且只有前 `deqvalid()` 项有效；`enqnext(values,num)`、`deqnext(num)` 前保证 num 合法。

### [分频时钟域与 ASYNCQUEUE](15-asyncqueue.md)

- `CHILD_INSTANCE(Node, u, clock_div=N)` 默认在第 N、2N 等上游周期执行。`clock_phase=P` 选择周期号除以 N 余 P 的边沿，0 ≤ P < N。N 大于 1 时子模块只能有 QUERY、ASYNCENQ、ASYNCDEQ 端口。
- `clock_domain=io` 使用独立时钟源，同样限制端口。此时 `clock_div` 相对 io 计数。分频或显式选择时钟源的实例由全局时钟调度，事务优先级限制在各自子树内。Main 中用 `sim_nextcycle(CLK_root | CLK_io)` 表示同时到沿。
- ASYNCQUEUE 在任一端到沿时全局提交一次。异源传输和容量返回各需随后两个目的端有效沿同步。跨独立域的 QUERY 仅用于观测。
- 接口声明 `ASYNCENQ(tx, type=T)` 或 `ASYNCDEQ(rx)`。类型和宽度可从队列推导。
- 实现域声明 `ASYNCQUEUE(q, T, 8, enq_width=2, deq=take)`，用 `CONNECT_ASYNCQUEUE(u.tx, q.enq)` 绑定写端。本地仅能通过别名调用。每端独占，禁止用户清空或复位。转接用 `CONNECT_ASYNCQUEUE(u.tx, tx)`。
- `ready()` 和 `valid()` 是周期开始时的可用数量。每端每拍最多一次操作。写入用 `tx.enq(data, num)` 或 `tx.enq(data, mask)`，数量不得超过 ready。仅在 valid 非零时调用 `take.deq()`，一次取走 valid 个。多路数据用定长数组。

### [PRIORITYQUEUE / PRIORITYMAP](13-priorityqueue.md)

- `PRIORITYQUEUE` 用 `pushnext<P>(key)` 入队，`PRIORITYMAP` 用 `pushnext<P>(key, value)`。下周期查 `accepted<P>()`。
- `peeknext<P>()` 查看，`popnext<P>()` 出队，两者共用读端口。下周期 `valid<P>()` 为真时查 `key<P>()`，仅 `PRIORITYMAP` 另有 `value<P>()`。
- 非整数键必须提供 `KeyHash(整数类型, 单行表达式)`。按键或哈希的无符号位模式排序，可用 `priority_bits` 选择低位。返回完整键。默认 `max_first`，可选 `min_first`，重复键与同级项先入先出。
- 默认 `read_first`，可选 `write_first`。同类请求按端口编号递增执行。

### [IDPOOL](14-idpool.md)

- `allocnext<P>()` 申请编号，下周期 `allocated<P>()` 为真时读取 `id<P>()`。`freenext<P>(id)` 归还，下周期查 `freed<P>()`。`available()` 返回当前空闲数。
- 默认 `lowest` 选择最小空闲编号，可选 `round_robin`。默认 `free_first` 允许当周期复用，`alloc_first` 延迟一周期。只能归还原已占用的编号，同号并发归还时低号端口优先。

### [LINKEDLIST](12-linkedlist.md)

- `LINKEDLIST(name, T, depth, read_ports=1, write_ports=1)` 两端各自继承端口数，用 `head_read_ports`、`head_write_ports`、`tail_read_ports` 和 `tail_write_ports` 单独覆盖。
- `peek_head_next<P>()` 和 `pop_head_next<P>()` 共用读端口。下周期用 `head_valid<P>()` 和 `head_value<P>()` 取结果。`push_head_next<P>(v)` 下周期用 `head_accepted<P>()` 确认。尾部将 `head` 换为 `tail`。
- 根据 `head_mode` 和 `tail_mode` 先执行读优先端的读和删除，再插入，最后执行写优先端的读和删除。同阶段按 `end_priority` 和端口号递增顺序执行。`clrnext()` 取消同周期所有请求。

### [SET / MAP](11-map.md)

- `SET(name, key, ways=1, sets=1, policy=fifo)` 只存键，`MAP` 在 key 后增加 value 类型。内置整数、`Int<N>` 及其标量别名以外的键须提供 `KeyHash(整数类型, 单行表达式)`，表达式用 `key`。
- `read(k)` 当周期返回命中位，组合映射先发起读请求再取值。带 `SYNC` 前缀时调用 `readnext(k)`，下周期用 `hit()`。映射用 `value()` 取值。
- `read_ports` 和 `write_ports` 都是正整数常量，默认各 1。接口的模板参数指定端口号，省略时为 0。例如 `readnext<1>(k)` 对应下一周期的 `hit<1>()` 和 `value<1>()`。
- 每个读端口一周期最多发起一次读。每个写端口每周期在 `writenext<P>(k[, v])`、`erasenext<P>(k)`、`clrnext<P>()` 中最多调用一次。写端口按编号递增提交，同键写入以高号端口为准。

## 9. BRAM / ROM

- `BRAM(name, T, size, read_ports=R, write_ports=W)`：多读多写同步 RAM；`size` 是元素数，地址位宽自动 `log2ceil(size)`，要求 `size > 1`。
- 每读端口：`readreq<p>(addr)` 本周期发地址，下一周期 `readdata<p>()` 有效；每端口每周期最多一次 `readreq`。
- 每写端口：`write<p>(addr,data)` 下周期提交；每端口每周期最多一次。
- 同周期同地址读写读到写前旧值；多写端口同地址时端口号大的最终生效。
- `BRAM(name, T, size, mode=1rw)`：共享端口 `req(addr, data, write_en)`；上一周期读请求 `write_en=false` 后，本周期 `readdata()` 才有效；每周期最多一次 `req`。
- `ROM(name, datawidth, size, read_ports=R, init=path/without/quotes)`：同步读，只读文件初始化；路径参数不加双引号。支持 `$readmemh` 风格 hex token、`@addr`、`0x`、`_`、`//`/`#` 注释。

## 10. 生成代码禁忌与惯用法

- 普通硬件模块中不要写 `printf`、文件 I/O、随机数、线程、动态分配、STL 容器运行期状态。数组类型用 `ALIAS(..., dims=[...])` 或固定 `std::array` 类型。
- 不要在一个周期从多个分支重复写同一寄存器/队列/BRAM端口；先算临时 next，再调用一次。
- 不要读未被握手保护的 queue/BRAM 数据；不要读取 `RESP` 入参旧值。
- 不要依赖 service/tick 的隐式执行顺序；需要仲裁时显式用 `REGISTER(..., ports=N)`、service priority 或拆模块。
- 结构体寄存器更新常用模式：

```cpp
MyReg n = reg.get();
n.valid = true;
n.data = data;
reg.setnext(n);
```

- 输出事务常传当前周期旧状态；若要输出更新后的值，先计算临时变量并同时用于输出和 `setnext`。

## 11. Trace / Break 调试

- `vulsimgen --trace "top::inst.signal"` 或 `-T trace_config.txt` 生成 VCD。无 `.` 时等价追踪该实例所有信号；`*` 匹配一层或多层。
- 实例层级用 `::`，信号层级用 `.`：如 `top::cpu.regfile`、`top::*.*`。
- 阵列实例可写 `top::mesh[0][0].datareg`、`top::mesh[*][0].datareg`；省略索引表示所有单元。
- `--trace 'top::prod.send'` 记录整笔事务。`send.__call__` 表示发生调用，`send.__return__` 表示握手结果，ARG 和 RESP 按声明名展开。未调用时所有字段清零，握手拒绝时仍记录 RESP 在调用返回时的实际值。
- `--break 'top::prod.send'` 检查调用。整数字段支持与常量作 `== != < <= > >=` 比较，参数和返回值在发生调用时参与比较。
- 断点必须启用 trace：`--break "(top::x.sig == 0x10) && (...)"` 或 `-B file`；断点左侧必须是已 trace 的精确信号路径，不允许 `*`。右侧支持十进制、`0b`、`0x`。

## 12. 最小模板

`header.uh`

```cpp
#pragma once
#include <defhelper.hpp>

CONFIG(W, 32);
STRUCT(Packet) {
    Int<W> data;
    bool valid;
};
```

`Top.vul`

```cpp
#pragma once
#include <defhelper.hpp>
#include "header.uh"

REGISTER(cnt, Int<W>) { cnt = 0; }
REQUEST(out, ARG(Int<W>) value);

QUERY(value, Int<W>) { return cnt; }

TICK_IMPL() {
    Int<W> next = cnt + 1;
    out(cnt);
    cnt.setnext(next);
}
```

`Main.utb`

```cpp
#include <cstdio>
#include <defhelper.hpp>
#include <run.hpp>
#include "header.uh"

TOP("./Top.vul");
PROJECT(".");

GLOBAL() { uint64_t cycle = 0; }
SERVICE(out, ARG(Int<W>) value) {
    std::printf("%lu: %u\n", cycle, value.to<uint32_t>());
}
QUERY(value, Int<W>);

SIMULATION() {
    for (cycle = 0; cycle < 10; ++cycle) {
        sim_nextcycle();
    }
}
```

## QUERY 声明和通配规则

- 有 INTERFACE 时，所有 QUERY 必须先声明在 INTERFACE 内，并在默认实现或所选 VERSION 中提供同名、同返回类型的实现。QUERY 不接受 dims、ARG/RESP 或模板坐标。
- `QUERY(name, T, debug=true)` 只在 `vulrtlgen --release` 时省略。普通查询和功能逻辑不能依赖调试查询或它的子实例别名。
- `USE_CHILD_QUERY(instance, query, alias, T, dims=[...])` 的 T 是子 QUERY 的元素返回类型。无通配保持 T；多个通配依次在 T 外层嵌套 std::array。dims 省略时从通配形状推断，显式指定时必须逐维相同。
- 使用 `auto values=alias(); values[i][j]` 访问通配 QUERY 快照；禁止旧的 `alias<...>()` 写法。子返回类型已有的数组维度在更内层保留，每次调用返回独立值副本。

## STAGED_PIPELINE

- [显式分级流水线](3-module.md#311-显式分级流水线-staged_pipeline)用 `STAGED_PIPELINE(p, IREG(x, T), OREG(y, U), OVALID(done)) { ... }`，所有端点可省略。至少一个 `STAGE(s) { ... }`，不写 latency、decomp、IVALID 或请求级数。
- `PIPEVAR(word, T);` 只能放在相邻级之间。前级只写，后级只读。跨多级须逐级转交。首级读 IREG，末级写 OREG，外部读 OREG 和 OVALID。所有可能推进的路径都要完整定义输出，包括普通 return 和握手失败后的 RESP。
- 老级先执行。受阻的存活级也执行。`s.isstalled()` 查询下游或整线阻塞，`s.stall();` 立即退出并留位，`s.flush();` 立即杀年轻项、关闭入口并继续执行。外部的 `p.stall();` 停止移动，`p.flush();` 清空并跳过整线。
- `STATE(age, uint32_t) { age = 7U; }` 放在级体开头，默认零。IREG 和 STATE 初值块的 return 只结束当前初始化。get 只读拍首，setnext 单写且只在留位时生效。推进、取消、空槽和复位回到初值。
- 声明 IREG 时用 `SERVICE(submit, ready=p.can_push(), ARG(T) data) { p.pushnext(data); }`，单写者整组送入。依赖本拍回调时使用[内部生产者](../../example/staged_pipeline/Producer.vul)。无 IREG 时首级每拍尝试生产，取不到数据需显式停顿。
- 每个具体事务端口每拍最多尝试一次，拒绝后本拍不再重试，成功后停顿不会撤销副作用。批量 RESP 按槽检查接受位并补写未成功的字段。消费前可用 `if (s.isstalled()) s.stall();`，或用 STATE 保存响应。

## PIPELINE

- `PIPELINE(name, latency, IREG(...), OREG(...), IVALID(...), OVALID(...)) { ... }` 只在模块实现中使用。普通计算流水线至少各有一个 IREG 和 OREG。输入在边沿 k 生效，输出在边沿 k+latency 生效。
- 在端点前写 `decomp=1` 可让 RTLZZ 尝试拆分宽乘法、加减法和 AddCarry。此配置取 0 或 1，默认 0。它保留 latency、请求级数和 valid 时序，单级流水线不拆分。
- 用 `vulrtlgen -d DIR` 或 `--config-dir DIR` 读取 [DIR/pipeline-delays.json](pipeline-delays.md)，缺省使用可执行文件旁的 config。vulsimgen 预留同名选项，当前不读取延迟配置。
- IREG 可设 ports 和复位块，外部只写。OREG 禁止 ports 和复位块，外部只读。均禁止 dims 和数组类型，允许结构体含数组。内部输入只读，OREG 必须在所有路径赋值。仅可使用端点、类型、配置常量、纯帮助函数和本流水线声明的请求。
- 在模块中声明请求签名，在端点列表用 `REQUEST(name, stage=N)` 引用。每个请求由一条流水线独占。流水线请求不参与模块更新顺序推导，不得依赖流水线与其他服务或 TICK 的相对执行顺序。N 为 1 到 latency 的常量，调用周期从边沿 k+N−1 开始。含请求时可无 IREG 和 OREG。无 OREG、OVALID 时可省略 latency，取最大 N。
- 请求直接写在流水线函数体内，不能放入局部 lambda。循环中可调用请求，同一端口每周期至多调用一次，握手被拒绝也计数。嵌套调用先求实参，再执行外层请求。每个具体端口只允许一处调用，批量调用占用全部端口，`if constexpr` 舍弃的分支不计。
- 同一笔输入可跳过请求，实际调用级数须单调不减，同级请求按代码顺序执行。握手失败返回 false，不能使用失败响应。流水线始终推进，不重试。simgen 在全部有效请求都位于第一级且无延迟写回时直接执行，否则用 C++20 协程等待调用级和写回级，并检查逆序。rtlgen 固定事务端口级数，禁止从后级向前级传值。非发布版 RTL 在末级检查逆序。
- IVALID、OVALID 可成对声明或同时省略，含请求时还可单独声明 IVALID。均为 bool 标量，只有 IVALID 可设 ports。内部可读 IVALID，不可访问 OVALID。未写入的 IVALID 保持，脉冲需明确写 false。空拍不发请求，OVALID 为 false 时不要依赖输出数据。
- 普通计算流水线由输入初值推导输出和内部复位值。含请求的流水线复位时清空在途任务并清零输出，不调用请求。无 IVALID 时复位后每周期接收输入。
