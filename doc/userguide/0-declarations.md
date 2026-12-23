# VULC++ 声明 API 参数表

声明宏使用唯一的全大写名称，属性使用唯一的小写键。下表给出固定顺序；带默认值的参数可省略，其余必填。固定参数可以显式命名。

位置参数只能构成固定顺序的前缀；第一次命名后只能继续命名。跳过中间参数需要命名后续参数，不能使用空参数占位。命名参数之间无顺序要求。重复赋值（包括位置与命名重复）、未知键、空值、超出位置数量均报错。

```cpp
REGISTER(counter, uint32_t, 2);
REGISTER(counter, uint32_t, ports=2);
REGISTER(name=counter, ports=2, type=uint32_t);
```

## 固定顺序与默认值

| 宏 | 参数顺序 |
|---|---|
| `CONFIG`、`PARAMETER`、`BOOL_PARAMETER` | `name, value` |
| `TYPE_PARAMETER` | `name, type`，可省略默认类型，届时实例化必须指定类型 |
| `OPTION_PARAMETER` | `name, default, item1, ...`，位置式声明，默认项须在允许集合中 |
| `DERIVED`、`EXPORT_VALUE` | `name, value`，只读 |
| `EXPORT_TYPE` | `name, type`，只读 |
| `REQUIRE` | `expr, message` |
| `WHEN` | `expr`，后接声明块 |
| `MODULE_ALIAS` | `name, module`，末尾可绑定类型、选项和数值参数 |
| `STRUCT`、`ENUM` | `name` |
| `ALIAS` | `name, type, dims=[]` |
| `REGISTER` | `name, type, ports=1, dims=[]` |
| `WIRE` | `name, type` |
| `REQUEST` | `name, handshake=false, dims=[]`，末尾业务参数序列 |
| `SERVICE` | `name, handshake=false, dims=[], priority=0, ready=statement`，末尾业务参数序列 |
| `QUERY` | `name, type, debug=false` |
| `SERVICE_IMPL` | `name`，继承握手服务时还需 `ready=条件` |
| `QUERY_IMPL` | `name`，继承已声明查询的类型和调试属性 |
| `CHILD_INSTANCE` | `module, name, dims=[], clock_div=1, clock_domain=继承父时钟, clock_phase=0`，末尾参数覆盖和坐标绑定 |
| `USE_CHILD_SERVICE` | `instance, service, alias, dims`，末尾业务参数序列；dims 可省略以推断通配形状 |
| `USE_CHILD_QUERY` | `instance, query, alias, type, dims`；dims 可省略以推断返回值的通配形状 |
| `BRAM` | `name, type, size, read_ports=1, write_ports=1, mode=generic` |
| `ROM` | `name, data_width, size, read_ports=1, init` |
| `QUEUE` | `name, type, depth, enq_width=1, deq_width=1` |
| `ASYNCQUEUE` | `name, type, depth, enq_width=1, deq_width=1, enq, deq`，末两项为可选本地别名，也可以写成 `enq_alias` 和 `deq_alias` |
| `ASYNCENQ`、`ASYNCDEQ` | `name, type, width`，省略类型或宽度时从连接推导 |
| `PRIORITYQUEUE` | `name, key, depth, read_ports=1, write_ports=1, priority_bits, order=max_first, mode=read_first, hash=KeyHash(...)`，省略 `priority_bits` 时使用排序键的完整位宽 |
| `PRIORITYMAP` | 同 `PRIORITYQUEUE`，在 `key` 后增加必填的 `value` 类型 |
| `IDPOOL` | `name, size, alloc_ports=1, free_ports=1, policy=lowest, mode=free_first` |
| `LINKEDLIST` | `name, type, depth, read_ports=1, write_ports=1, mode=read_first, head_read_ports, head_write_ports, tail_read_ports, tail_write_ports, head_mode, tail_mode, end_priority=head_first`，各端专属属性可省略 |
| `SET` | `name, key, ways=1, sets=1, policy=fifo, hash=KeyHash(...), read_ports=1, write_ports=1` |
| `MAP` | `name, key, value, ways=1, sets=1, policy=fifo, hash=KeyHash(...), read_ports=1, write_ports=1` |
| `SYNCSET` | 同 `SET`，在 `read_ports` 前增加 `mode=read_first` |
| `SYNCMAP` | 同 `MAP`，在 `read_ports` 前增加 `mode=read_first` |
| `CONNECT_CR_CS` | `srcchild, srcreq, dstchild, dstserv` |
| `CONNECT_CR_S` | `srcchild, srcreq, dstserv` |
| `CONNECT_CR_R` | `srcchild, srcreq, dstreq` |
| `CONNECT_S_CS` | `srcserv, dstchild, dstserv` |
| `PIPELINE` | `name, latency, decomp=0`，decomp 取 0 或 1，末尾 IREG／OREG／IVALID／OVALID／REQUEST 声明序列。含请求且无写回时可省略 latency |
| `STAGED_PIPELINE` | `name`，末尾可接多个 IREG、多个 OREG 和至多一个 OVALID。IREG 仅支持单写者，不接受 ports |
| `STAGE` | `name`，定义一个级的行为块 |
| `PIPEVAR` | `name, type`，位于两个相邻级之间，只能用分号结尾 |
| `STATE` | `name, type`，位于级体开头，可带静态初值块 |
| `PIPELINE` 内的 `REQUEST` | `name, stage`，引用本模块已有的请求，级数从 1 开始 |
| `IREG` | `name, type, ports=1`，禁止 dims |
| `OREG` | `name, type`，禁止 ports、dims 和复位块 |
| `IVALID` | `name, ports=1`，固定 bool 标量、零初始化 |
| `OVALID` | `name`，固定 bool 标量、零初始化 |
| `VERSION`、`USE_VERSION` | `name` |
| `TOP`、`PROJECT` | `path` |

`HELPER()`、`INTERFACE()`、`TICK_IMPL()`、`GLOBAL()`、`SIMULATION()` 无参数。各宏的允许作用域与原有规则一致；测试入口与模块使用相同的声明参数规则。

## 维度、事务、子实例和内置组件

- 维度必须写成 `dims=[N0,N1,...]`。显式空列表 `[]` 表示标量；数组维度必须是正整数常量表达式。省略普通声明的 dims 表示标量；省略子接口引出的 dims 则按通配实例推断。
- 事务业务参数使用 `ARG(T) x`、`RESP(T) y`，位于所有属性之后，按源码顺序形成调用签名。可以不提供任何业务参数。
- `handshake` 接受 `true/false` 或 `1/0`。SERVICE 的 `ready=条件` 隐含握手；与显式 `handshake=false` 冲突。握手 SERVICE 实现必须有 ready 条件，前置声明不能有 ready。
- 在前置声明、`INTERFACE()` 或预制件公开接口之后，可用 `SERVICE_IMPL` 和 `QUERY_IMPL` 提供实现块。只允许继承当前配置中生效的同名声明，不能再次指定签名。见[继承接口与更新骨架](components/05-stubs.md)。
- `QUERY` 的 `debug` 接受 `true/false` 或 `1/0`。设为 `true` 时，`vulrtlgen --release` 省略该查询的输出端口和实现。C++ 仿真和普通 RTL 生成保留该查询。
- `CHILD_INSTANCE` 与 `MODULE_ALIAS` 支持 `PARAM(name)=表达式`、`TYPE(name)=类型`、`OPTION(name)=选项`。坐标绑定使用 `PARAM(name)=COORD(dim)`。同一形参只允许赋值一次，包括通过别名固定的值。
- `TYPEOF(instance, Name)` 访问导出类型，`VALUEOF(instance, Name)` 访问导出值，数组实例须带具体下标。`bitwidth(T)` 计算 VUL 打包位宽。详见[泛型参数与导出](3-module.md#模块的泛型参数与导出)。
- [PRIORITYQUEUE / PRIORITYMAP](13-priorityqueue.md) 按无符号排序键取最大或最小项。排序键默认使用完整的整数键或 `KeyHash` 结果，`priority_bits` 可指定参与比较的低位数。同级按入队顺序取出。
- [IDPOOL](14-idpool.md) 分配和归还 `[0, size)` 内的编号。支持 `lowest`、`round_robin` 两种策略及 `free_first`、`alloc_first` 两种复用时序。
- [LINKEDLIST](12-linkedlist.md) 两端分别继承默认端口数与读写模式，可单独覆盖。端口数设为 0 会关闭对应端口组，两端合计至少保留一读一写。
- [SET / MAP 系列](11-map.md) 和两种优先级组件的 `hash=KeyHash(整数类型, 单行表达式)` 可简写为 `KeyHash(整数类型, 单行表达式)`。内置整数、`Int<N>` 及其标量别名可省略哈希，其他键须指定哈希。
- BRAM 的 mode 只接受 `generic`、`1rw`；1rw 模式要求 read_ports 和 write_ports 求值后均为 1。

```cpp
REQUEST(fetch, handshake=true, dims=[2,3], ARG(uint32_t) address, RESP(uint32_t) data);
SERVICE(fetch, ready=true, dims=[2,3], ARG(uint32_t) address, RESP(uint32_t) data) {
    data = address;
}
CHILD_INSTANCE(Node, lane, dims=[4], PARAM(WIDTH)=32, PARAM(ROW)=COORD(0));
BRAM(memory, uint32_t, 1024, mode=1rw);
```

QUERY 不接受阵列属性，也没有模板坐标调用。带 INTERFACE 的模块必须在接口块内声明 QUERY，再由所选实现提供同名、同返回类型的实现。USE_CHILD_QUERY 的通配维度只叠加到返回类型上，例如 T 在 [2,3] 形状下返回 `std::array<std::array<T,3>,2>`，调用为普通 `alias()`；已有数组返回类型保留在更内层。详见模块和阵列化章节。

运行期资源方法、事务调用坐标与连接端点索引规则保持原有语义。

[显式分级流水线](3-module.md#311-显式分级流水线-staged_pipeline)仅用于模块实现。按 STAGE 声明顺序分级，自动管理有效位，不接受 IVALID、latency、decomp 或嵌套 REQUEST。PIPEVAR 和 STATE 均不接受 ports 或 dims。端点的命名参数规则与固定延迟流水线相同。

固定延迟 PIPELINE 仅用于模块实现。IREG／OREG 只接受非数组类型（包括解析类型别名后的类型），不接受 dims（包括空列表）；结构体可以含数组字段。OREG 不接受 ports，即使 ports=1 也非法。只有 IREG 可带复位块。普通流水线的 valid 必须成对且唯一。含请求的流水线允许单独使用 IVALID，省略 latency 时取最大的 stage，声明 OREG 或 OVALID 时必须指定 latency。端点半寄存器 API、周期计数及输出复位限制见 [流水线块](3-module.md#310-流水线块-pipeline)。

## 迁移规则

| 已移除写法 | 替代声明 |
|---|---|
| 数组类型别名变体 | `ALIAS(..., dims=[...])` |
| 多写端口／数组寄存器变体 | `REGISTER(..., ports=N, dims=[...])` |
| 握手 REQUEST 变体 | `REQUEST(..., handshake=true)` |
| 握手／优先级 SERVICE 变体 | `SERVICE(..., ready=条件, priority=P)` |
| 子实例数组变体 | `CHILD_INSTANCE(..., dims=[...])` |
| 子服务 PORT 引出变体 | `USE_CHILD_SERVICE(...)` |
| 单口 BRAM 变体 | `BRAM(..., mode=1rw)` |
| 多端口 QUEUE 变体 | `QUEUE(..., enq_width=E, deq_width=D)` |
| `array=N`、`ARRAY(N)`、`dim=N`、裸维度追加 | `dims=[N]` |
| `portnum`、`readports`、`writeports` | `ports`、`read_ports`、`write_ports` |
| `enqwidth`、`deqwidth`、`init_path` | `enq_width`、`deq_width`、`init` |
| 子实例裸参数 `WIDTH=32` | `PARAM(WIDTH)=32` |

连接继续使用四个 `CONNECT_*` 宏，每个宏支持上述命名规则。旧端口声明和拆分 SERVICE 条件／逻辑的宏已移除，使用 REQUEST 或完整 SERVICE 声明／实现。

## C++ IDE 辅助支持

`defhelper.hpp` 只服务于编辑期，最终生成工具不使用其中的宏展开。基础支持范围如下：

- 位置式配置、参数、结构体、枚举、标量别名、WIRE 和 QUERY。
- STAGED_PIPELINE 的位置式端点、级控制和 STATE 操作。编辑器的 C++ 预处理无法为前级预声明后写的 PIPEVAR，也不检查级间方向。以生成器的绑定和诊断为准。
- 泛型参数与导出支持位置式声明。编辑器对必填类型、跨实例导出、条件块和位宽使用占位声明，实际类型、条件和位宽以生成工具或 `vulcomp inspect` 为准。
- 标量 REGISTER，可带位置式写端口数和可选复位块。
- REQUEST 的标量业务参数；握手值可省略或使用位置式 `true/false/1/0`，握手调用返回 bool，普通调用返回 void。
- SERVICE 的基础业务签名和逻辑块；不支持带 ready 等属性的完整编辑期类型检查。
- 位置式 BRAM、QUEUE、ROM 资源对象，其中 ROM 需提供读端口数和字符串路径。
- 基础子实例、带业务签名的子服务引出、QUERY 引出、四种连接及仿真入口。

例如下面写法可由普通 C++20 编译器进行类型检查：

```cpp
REGISTER(counter, uint32_t, 2);
REQUEST(read, true, RESP(uint32_t) value);
QUEUE(q, uint32_t, 8, 2, 3);
BRAM(memory, uint32_t, 1024, 1, 1, 1rw);
ROM(lookup, 32, 16, 1, "lookup.hex");
```

标准 C++ 预处理器不能从任意 `name=identifier` 中提取声明标识符；方括号也不能保护多维列表中的逗号。因此任意显式命名声明与完整多维方括号声明由 vul 检查，本次不提供源码转换或 IDE 插件。子服务引出在辅助头中使用 bool 返回占位，准确握手属性以子模块声明和 vul 检查结果为准。
