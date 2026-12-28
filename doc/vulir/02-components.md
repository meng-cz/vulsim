# 02 设计组件与声明节点

[目录](README.md) · [上一章](01-model.md) · [下一章](03-operations.md)

本章按用途列出 VULIR 0.1 的 57 种 `Node.kind`。从 VulCPP 迁移时，先按宏名找到对应行，再把字符串属性和结构字段分别填入 [`Node`](../../src/vulir/model.hpp)。

- 每个节点都要有 `kind` 和全篇唯一的 `id`。表中只列各类节点专用的字段。
- **必填属性**和**可选属性**都是 `attrs` 的键，内存值为字符串。[交换格式 v2](10-exchange.md#代码对象) 将 `attrs.ready` 和 `hash.expr` 写为代码对象。表达式保留原文，例如 `attrs["ports"] = "N+1"`。默认值可省略。
- **结构字段**是 `Node` 的直接成员。字段名后的 `?` 表示可省略，`—` 表示该栏无字段。列表按声明顺序填写。下表描述完成语法检查的声明，编辑中的草稿可暂缺某些字段，详见[检查与诊断](04-validation.md)。

允许位置中的**平铺**指没有 `interface` 的模块声明区，**接口**指 `interface.decls` 或 `component_interface` 单元的声明区，**实现**指接口后的默认实现或 `version.decls`。**模块**合指平铺和实现。**模块顶层**仅指 `module` 单元的直属 `decls`。

## 常量、参数和导出

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `config` | `CONFIG` | 头文件、模块 | `name`、`value` | — | — | 定义编译期常量。 |
| `derived` | `DERIVED` | 模块、接口 | `name`、`value` | — | — | 根据其他声明计算只读值。 |
| `parameter` | `PARAMETER` | 平铺、接口 | `name`、`default` | — | — | 声明整数形参和默认表达式。 |
| `bool_parameter` | `BOOL_PARAMETER` | 平铺、接口 | `name`、`default` | — | — | 声明布尔形参，保留布尔表达式。 |
| `type_parameter` | `TYPE_PARAMETER` | 平铺、接口 | `name` | `default` | — | 省略默认类型时，实例化必须提供类型。 |
| `option_parameter` | `OPTION_PARAMETER` | 平铺、接口 | `name`、`default` | — | `items` | 候选名非空且不重复，默认项须在其中。 |
| `export_value` | `EXPORT_VALUE` | 平铺、接口 | `name`、`value` | — | — | 供调用方通过 `VALUEOF` 读取。 |
| `export_type` | `EXPORT_TYPE` | 平铺、接口 | `name`、`type` | — | — | 供调用方通过 `TYPEOF` 引用。 |
| `require` | `REQUIRE` | 模块、接口 | `expr`、`message` | — | — | 约束不成立时报错，消息填解码后的正文。 |

模块中的 `PARAMETER`、`BOOL_PARAMETER` 把 VulCPP 的 `value` 写入 `attrs["default"]`，`TYPE_PARAMETER` 的默认类型也用 `default`。测试台中同名的四类参数宏给顶层传实参，写入 `Unit.actuals`，各自的 `form` 为 `int`、`bool`、`type`、`option`。测试台只需给出选中的选项名。

## 类型声明

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `alias` | `ALIAS` | 头文件、模块 | `name`、`type` | — | `dims`? | 定义标量或数组别名，维度从外向内排列。 |
| `struct` | `STRUCT` | 头文件、模块 | `name` | — | `members` | 按布局顺序存放 `Member`，每个成员可单独带维度。 |
| `enum` | `ENUM` | 头文件、模块 | `name` | — | `enum_items` | 至少一个 `EnumItem`。首项默认 0，后续缺省项取前值加 1。 |

`struct` 和 `enum` 的成员名称各自在所属类型内唯一。枚举项省略 `value` 与显式填写 `"0"` 有不同含义。C++ 模型用 `enum_items` 存放枚举项，用 `items` 存放选项名。

## 条件和版本

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `when` | `WHEN` | 模块、接口、分级流水线的 `decls` | `expr` | — | `decls` | 子声明继承所在作用域，条件成立时按原位置展开。 |
| `interface` | `INTERFACE` | 模块顶层首项 | — | — | `decls` | 集中声明公开参数、导出和端口。 |
| `use_version` | `USE_VERSION` | 模块顶层，紧跟接口 | `name` | — | — | 按版本名选择一个实现。 |
| `version` | `VERSION` | 模块顶层，位于版本选择之后 | `name` | — | `decls` | 每个同级版本名唯一，子声明属于实现。 |

没有 `use_version` 时，`interface` 后直接放实现声明。多版本模块按 `interface`、`use_version`、一个或多个 `version` 排列，选中的名称必须匹配。所有版本和关闭的 `when` 分支都要通过结构与语法检查。实例展开只使用选中的声明。

## 子实例和时钟

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `module_alias` | `MODULE_ALIAS` | 模块 | `name`、`module` | — | `bindings` | 为模块起别名并预先绑定部分参数，不创建实例。 |
| `instance` | `CHILD_INSTANCE` | 模块 | `module`、`name` | `clock_domain`、`clock_div`、`clock_phase` | `dims`?、`bindings` | 引用模块名或模块别名。一条声明可表示整个实例数组。 |

`bindings` 可为空。每个 `Binding` 的 `form` 取 `param`、`type`、`option` 或 `coord`。例如 `PARAM(ROW)=COORD(0)` 写成 `Binding{"ROW", "coord", "0"}`，值表示从零开始的轴号。沿别名链已经绑定的形参不能重复绑定。

省略 `clock_domain` 时继承父时钟，显式指定 `root` 时以顶层时钟为源独立调度。`clock_div` 默认 1，`clock_phase` 默认 0，须满足 `0 ≤ clock_phase < clock_div`。显式选择时钟源或分频大于 1 的边界只允许异步端口和查询，详见[分频时钟与独立时钟域](../userguide/15-asyncqueue.md)。

## 事务、查询和连接

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `request` | `REQUEST` | 平铺、接口、测试台 | `name` | — | `fields`、`handshake`?、`dims`? | 声明请求端口，无行为块。 |
| `service` | `SERVICE` | 模块、接口、测试台 | `name` | `priority`、`ready` | `fields`、`handshake`?、`dims`?、`body`? | 声明或实现服务，默认优先级为 0。 |
| `service_impl` | `SERVICE_IMPL` | 模块 | `name` | `ready` | `body` | 继承生效的同名服务签名及优先级。 |
| `query` | `QUERY` | 模块、接口、测试台 | `name`、`type` | — | `debug`?、`body`? | 声明或实现无参查询，发布 RTL 可省略调试查询。 |
| `query_impl` | `QUERY_IMPL` | 模块 | `name` | — | `body` | 继承同名查询的返回类型及调试属性。 |
| `use_child_service` | `USE_CHILD_SERVICE` | 模块 | `port`、`alias` | — | `child`、`fields`、`dims`? | 把子实例服务引出为本模块可调用的别名。 |
| `use_child_query` | `USE_CHILD_QUERY` | 模块 | `port`、`alias`、`type` | — | `child`、`dims`? | 引出子实例查询，通配维度叠加在返回类型外层。 |
| `connect` | `CONNECT_CR_CS`、`CONNECT_CR_S`、`CONNECT_CR_R`、`CONNECT_S_CS` | 模块 | `mode` | — | `from`、`to` | 两端均用 `Endpoint`，方向由模式决定。 |

- `fields` 可为空。`ARG`、`RESP` 分别写入角色 `arg`、`resp`，保留两者交错的声明顺序。
- 平铺模块允许前置声明和带 `body` 的完整实现。接口里的服务与查询只能声明，进入实现区后必须带 `body`。测试台的服务必须带 `body`，查询必须省略 `body`。测试台请求对应顶层服务，测试台服务对应顶层请求。
- `handshake`、`debug` 是可选布尔成员，默认均为假。服务实现的 `ready` 是运行时条件，隐含握手，与显式 `handshake=false` 冲突。握手服务的实现必须提供 `ready`，前置声明不得指定。
- 普通声明省略 `dims` 时为标量。两种 `use_child_*` 省略它时按通配形状推断，显式空列表表示要求标量。`Child.indices` 每轴写一个选择器，例如 `mesh[$][?]` 对应 `Child{"mesh", {"$", "?"}}`。详见[阵列连接](../userguide/8-arrayization.md)。

`Endpoint.port` 填端口名。指向子实例时还要填 `Endpoint.child`，指向本模块时省略它。

| 连接用途 | VulCPP | `attrs["mode"]` | `from` | `to` |
| --- | --- | --- | --- | --- |
| 子模块间调用 | `CONNECT_CR_CS` | `cr_cs` | 子实例请求 | 子实例服务 |
| 子模块调用本模块 | `CONNECT_CR_S` | `cr_s` | 子实例请求 | 本模块服务 |
| 向上转发请求 | `CONNECT_CR_R` | `cr_r` | 子实例请求 | 本模块请求 |
| 向下转发服务 | `CONNECT_S_CS` | `s_cs` | 本模块服务 | 子实例服务 |

## 寄存器、存储器和队列

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `register` | `REGISTER` | 模块 | `name`、`type` | `ports` | `dims`?、`reset`? | 写端口默认 1 个，`setnext` 的结果在提交后可见。 |
| `wire` | `WIRE` | 模块 | `name`、`type` | — | `init`? | 每周期开始时恢复默认值，周期内读写。 |
| `bram` | `BRAM` | 模块 | `name`、`type`、`size` | `read_ports`、`write_ports`、`mode` | — | 默认 `generic`，选用 `1rw` 时读写端口均须为 1。 |
| `rom` | `ROM` | 模块 | `name`、`data_width`、`size`、`init` | `read_ports` | — | `attrs["init"]` 引用 `asset` 导入槽，环境提供资源绑定。 |
| `queue` | `QUEUE` | 模块 | `name`、`type`、`depth` | `enq_width`、`deq_width` | — | 同步队列，两端宽度默认各为 1。 |
| `async_queue` | `ASYNCQUEUE` | 模块 | `name`、`type`、`depth` | `enq_width`、`deq_width`、`enq`、`deq` | — | 异步队列，`enq`、`deq` 指定本地调用别名。 |
| `async_enq` | `ASYNCENQ` | 平铺、接口 | `name` | `type`、`width` | — | 入队端口，省略的类型和宽度从连接推断。 |
| `async_deq` | `ASYNCDEQ` | 平铺、接口 | `name` | `type`、`width` | — | 出队端口，省略的类型和宽度从连接推断。 |
| `connect_async` | `CONNECT_ASYNCQUEUE` | 模块 | — | — | `left`、`right` | 两端各用一个 `AsyncRef`，绑定或转接异步端口。 |

`wire.init` 和 `register.reset` 存放 `Code`。ROM 的同名 `init` 存放在属性表中。存储器的读写端口数和异步队列两端宽度默认均为 1。

异步连接的一端为子实例端口，填写 `child` 和 `port`。另一端可为本模块端口，只填 `port`，也可为队列端，填 `queue` 和 `side`，后者取 `enq` 或 `deq`。左右顺序可换。队列的每端只能由一个本地别名或一条连接占用。VulCPP 中的 `enq_alias`、`deq_alias` 统一写入 `enq`、`deq`。

## 集合、优先级组件和链表

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `set` | `SET` | 模块 | `name`、`key` | `ways`、`sets`、`policy`、`read_ports`、`write_ports` | `hash`? | 按键判断成员是否存在。 |
| `map` | `MAP` | 模块 | `name`、`key`、`value` | `ways`、`sets`、`policy`、`read_ports`、`write_ports` | `hash`? | 按键查找关联值。 |
| `sync_set` | `SYNCSET` | 模块 | `name`、`key` | `ways`、`sets`、`policy`、`read_ports`、`write_ports`、`mode` | `hash`? | 同步读集合，可选择读写模式。 |
| `sync_map` | `SYNCMAP` | 模块 | `name`、`key`、`value` | `ways`、`sets`、`policy`、`read_ports`、`write_ports`、`mode` | `hash`? | 同步读映射，可选择读写模式。 |
| `priority_queue` | `PRIORITYQUEUE` | 模块 | `name`、`key`、`depth` | `read_ports`、`write_ports`、`priority_bits`、`order`、`mode` | `hash`? | 根据排序键选择出队项。 |
| `priority_map` | `PRIORITYMAP` | 模块 | `name`、`key`、`value`、`depth` | `read_ports`、`write_ports`、`priority_bits`、`order`、`mode` | `hash`? | 按优先级取出键和关联值。 |
| `id_pool` | `IDPOOL` | 模块 | `name`、`size` | `alloc_ports`、`free_ports`、`policy`、`mode` | — | 在 `[0, size)` 范围内分配和回收编号。 |
| `linked_list` | `LINKEDLIST` | 模块 | `name`、`type`、`depth` | `read_ports`、`write_ports`、`head_read_ports`、`head_write_ports`、`tail_read_ports`、`tail_write_ports`、`mode`、`head_mode`、`tail_mode`、`end_priority` | — | 头尾分别继承或覆盖通用端口数和模式。 |

- `key`、`value` 填类型。`hash` 使用 `KeyHash`，保存整数类型和引用 `key` 的单行表达式。内置整数、`Int<N>` 及其标量别名可省略哈希，其他键类型需指定。
- 集合和映射的 `ways`、`sets` 默认均为 1，替换策略 `policy` 可选 `fifo`（默认）、`lru`、`mru`。优先级组件的 `order` 可选 `max_first`（默认）、`min_first`，省略 `priority_bits` 时按完整排序键比较。
- 编号池的 `policy` 可选 `lowest`（默认）、`round_robin`，`mode` 可选 `free_first`（默认）、`alloc_first`。本组其余支持 `mode` 的组件可选 `read_first`（默认）、`write_first`。
- 通用端口数默认均为 1。链表的 `end_priority` 可选 `head_first`（默认）、`tail_first`。单端端口数设为 0 可关闭相应端口组，两端合计至少保留一读一写。

## 流水线、端点和级内状态

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `pipeline` | `PIPELINE` | 模块 | `name` | `latency`、`decomp` | `endpoints`、`body` | 固定延迟，`decomp` 取 0 或 1，默认 0。 |
| `staged_pipeline` | `STAGED_PIPELINE` | 模块 | `name` | — | `endpoints`、`decls` | 按级声明顺序执行，自动管理有效位。 |
| `stage` | `STAGE` | `staged_pipeline.decls` | `name` | — | `states`、`body` | 一个级的行为，级内状态单独列出。 |
| `pipevar` | `PIPEVAR` | `staged_pipeline.decls` | `name`、`type` | — | — | 在相邻有效级之间传递数据。 |
| `state` | `STATE` | `stage.states` | `name`、`type` | — | `reset`? | 对应级体开头的状态声明，留在本级时可更新。 |
| `ireg` | `IREG` | 两类流水线的 `endpoints` | `name`、`type` | `ports` | `reset`? | 输入寄存器。仅固定延迟流水线可指定写端口数。 |
| `oreg` | `OREG` | 两类流水线的 `endpoints` | `name`、`type` | — | — | 输出寄存器，禁止复位块。 |
| `ivalid` | `IVALID` | `pipeline.endpoints` | `name` | `ports` | — | 布尔输入有效位。 |
| `ovalid` | `OVALID` | 两类流水线的 `endpoints` | `name` | — | — | 布尔输出有效位。 |
| `request_at` | `PIPELINE` 内的 `REQUEST` | `pipeline.endpoints` | `name`、`stage` | — | — | 引用已有请求，级号从 1 开始。 |

所有端点都禁止 `dims`，包括显式空列表。固定延迟流水线中 `ireg`、`ivalid` 的写端口数默认为 1。端点中的 `REQUEST` 在解析时记作 `PIPELINE_REQUEST`，同一条流水线只能引用同名请求一次。

- **固定延迟流水线**没有 `request_at` 时，必须指定 `latency`，且至少各有一个 `ireg`、`oreg`。有效位同时省略或各一个。含请求时允许仅保留 `ivalid`。只有含请求且没有 `oreg` 和 `ovalid` 时才可省略 `latency`，此时取最大请求级号。
- **显式分级流水线**允许零个或多个 `ireg`、`oreg` 和至多一个 `ovalid`。按 `when` 条件选择后，`decls` 至少保留一个 `stage`，且首尾均为 `stage`。每个 `pipevar` 由左侧最近的级写入、右侧最近的级读取。

## 行为与测试台

| 节点种类 | VulCPP | 允许位置 | 必填属性 | 可选属性 | 结构字段 | 用途 |
| --- | --- | --- | --- | --- | --- | --- |
| `tick` | `TICK_IMPL` | 模块 | — | — | `body` | 每个有效周期执行的更新逻辑。 |
| `helper` | `HELPER` | 头文件、模块 | — | — | `body` | 声明全局或模块内的辅助函数等。 |
| `global` | `GLOBAL` | 测试台 | — | — | `body` | 声明测试台成员，可跨周期保存变量。 |
| `simulation` | `SIMULATION` | 测试台 | — | — | `body` | 每个测试台恰好一个，入口返回时结束仿真。 |

行为块以 `Code` 保存花括号内的文本。`Code{""}` 表示显式空块，与省略代码块有区别。`TOP`、`PROJECT` 由前端用于确定入口和工程范围，不占用声明节点。

可对照[声明参数表](../userguide/0-declarations.md)、[节点定义](../../src/vulir/kinds.cpp)、[作用域定义](../../src/vulir/kinds.hpp)和[检查实现](../../src/vulir/validate.cpp)核对具体约束。

[目录](README.md) · [上一章](01-model.md) · [下一章](03-operations.md)
