# 06. 预制件接口与后端实现

[返回预制件文档索引](../10-components.md)

预制件的公开接口决定调用方看到的参数和端口。[清单](07-packages.md#格式-1-的有序实现)可以为仿真和 RTL 选择同一份可综合 VUL，或分别选用 C++ 模型和 SystemVerilog。下文先以 [OffsetRelay](../../../example-component/OffsetRelay/manifest.json) 的独立仿真实现为例。新建 VUL 实现时还可以[从接口继承签名](05-stubs.md#实现服务和查询)。

## 公开接口与仿真实现

`interface.vul` 顶层使用无实现体的 `PARAMETER`、`REQUEST`、`SERVICE`、`QUERY`、`ASYNCDEQ` 和 `ASYNCENQ` 声明公开接口。属性和类型沿用[声明 API](../0-declarations.md)。握手 SERVICE 在接口中声明 `handshake=true`，仿真方法在实现中提供 `ready` 条件。

```cpp
PARAMETER(OFFSET, 1);
PARAMETER(LANE, 0);
REQUEST(relay, ARG(uint32_t) data);
SERVICE(push, handshake=true, ARG(OffsetRelayWord) word);
QUERY(snapshot, OffsetRelayWord);
```

入口仿真文件直接编写实现，公开端口和参数统一声明在 `interface.vul`。仿真根模块使用清单指定的入口文件和模块名，同名的其他 `.vul` 文件无法替换入口。工具按普通 `INTERFACE()` 规则校验实现的名称和签名，并从 `.vul` 逻辑推导出站 REQUEST 调用关系。迁移旧的 `cpp-source` 包时，提供 VULC++ 入口并删除接口中的 `REQUEST_CALLER`。

```cpp
CHILD_INSTANCE(RelayAdder, adder, PARAM(INCREMENT)=OFFSET+LANE);
USE_CHILD_SERVICE(adder, add, add_offset, ARG(uint32_t) value, RESP(uint32_t) result);
REGISTER(current, uint32_t);

SERVICE(push, ready=word.value != 0, ARG(OffsetRelayWord) word) {
    uint32_t result = 0;
    add_offset(word.value, result);
    current.setnext(result);
    relay(result);
}

QUERY(snapshot, OffsetRelayWord) {
    return OffsetRelayWord{current.get()};
}
```

包内 `CHILD_INSTANCE` 按选中实现的 `files` 查找 `.vul` 文件。自动发现模式会搜索入口所在目录及其子目录。内部模块按文件名解析，同一实现内重名和递归实例化会报错。包内模块可以采用普通 `INTERFACE()` 写法。ROM 初始化资源从当前包中查找，复制到输出目录的 `components/<模块名>/` 下。

`vulsimgen` 为根模块及包内子实例生成标准 `.decl.hpp` 和 `.impl.hpp`。生成的构建脚本使用普通仿真入口编译。在 OffsetRelay 的旧式清单中，`simulation` 入口及其私有层级只参与仿真。RTL 的模块边界由 `interface.vul` 给出，实现由 `rtl` 条目指定。

## 在仿真中使用 C++ 辅助代码

每个实现有一个仿真入口。OffsetRelay 示例将辅助 `.hpp` 和 `.cpp` 与 `.vul` 一同放在 `sim/`。自动发现模式递归查找仿真入口所在目录下的 `.hpp` 和 `.cpp`，将这些文件复制到 `components/<模块名>/` 并保留包内相对路径。`build.sh`、`run.sh`、`release.sh` 和 `debug.sh` 都会编译并链接发现的每个 `.cpp`。

根模块及包内子模块可在文件顶层用无条件的 `#include "相对路径.hpp"` 引用当前实现的头文件。工具先按当前 `.vul` 文件所在目录解析，再按包根目录解析，并将引用写入对应的生成 `.decl.hpp`。头文件由 C++ 编译器处理，可为行为实现提供普通 C++ 类型和函数。VULC++ 接口及硬件资源类型仍按 VULC++ 规则声明。出站 REQUEST 调用写在 `.vul` 行为中，以便调度器分析。

## C++ 行为模型与周期契约

`cpp_model` 只面向 sim。参见 [FIFO 清单](../../../example-component/FIFO/manifest.json) 与 [FifoModel 模板](../../../example-component/FIFO/sim/FIFO.hpp)。`class` 指定模板名，工具为各配置生成静态 Spec，包含类型、参数、选项及派生常量。每个物理实例拥有独立模型。方法默认与端口同名，可用 `methods` 改名。

- `reset()` 清空状态。握手服务先调用只读的 `端口名_ready(ARG...)`。接受后调用服务方法，按接口顺序传入参数，RESP 由引用写回。端口数组在首位传展平索引。查询读取已提交状态，服务只暂存下一状态，`commit()` 在本域有效沿提交。门控期间不提交。
- 实现级 `dependencies` 必须给出 `state` 为 `committed`、`calls` 和 `combinational`。例如 `"calls":{"load":["send"]}` 只向 load 方法末尾传入 send 回调。可用 `tick` 指定自主调用。含出站 REQUEST 的 SV 也须给出调用和组合依赖摘要。`combinational` 按输出名列出可能依赖的输入名。跨实例检查会报告组合环的端口链。涉及异步端口或数组 REQUEST 的 C++ 模型通过 VUL 包装层接入。
- 外部 SV 组件的 Tick 请求在 `sim_execute()` 期间触发测试台回调。若写请求取决于同拍的读响应，按硬件调用顺序声明 `"calls":{"tick":["read_value","write_value"]}`，并用 `"combinational":{"write_value":["read_value"]}` 记录组合依赖。不要依赖测试台服务的声明顺序或通配符 `"*"` 来指定先后。
- 需要同拍仲裁的模型可声明 `"arbitration":{"port":"cycle"}`。工具将该服务的全部 ARG 交给 `collect`，再让 `decide` 写回全部 RESP。FIFO 用这一接口支持满队时同拍出队并替换。分开的 enq、deq 按调用顺序判断，满队时先调用的 enq 不会预知稍后的 deq。
- 包级 `timing` 可声明 `ii`、`capacity`、`latency`、`ordering`、`stall`、`query`、`reset`、`flush`、`gating` 等。`"latency":{"issue->responses":"READ_LATENCY"}` 表示第 n 个本域有效沿接受后，结果在第 n+L 个有效沿可见。多拍返回通过后续端口或带有效标志的查询给出。握手按 valid 且 ready 接受。预览中的 `timing_evidence` 区分未知、声明、数值范围检查。运行 `diff` 产生实际事件比对结果。工具无法从任意 C++ 或 SV 源码证明行为契约，作者须维护相应测试。

## 异步时钟域预制件

[AsyncRelay](../../../example-component/AsyncRelay/interface.vul) 在独立时钟源的二分频域处理请求，输入、输出分别连接一个 [ASYNCQUEUE](../15-asyncqueue.md)。以下声明直接写在 `interface.vul` 的顶层。

```cpp
PARAMETER(OFFSET, 1);
ASYNCDEQ(rx, type=uint32_t, width=2);
ASYNCENQ(tx, type=uint32_t, width=3);
QUERY(processed, uint32_t);
```

[父模块](../../../example/component_async/Top.vul) 负责选择时钟并提供队列。同一个预制件可以在不同实例中使用不同的时钟源。指定 `clock_domain` 或 `clock_div > 1` 时，公开接口只允许参数、QUERY 和异步端口。

```cpp
CHILD_INSTANCE(AsyncRelay, worker, clock_domain=io, clock_div=2, PARAM(OFFSET)=17);
ASYNCQUEUE(commands, uint32_t, 5, deq_width=2, enq=send);
ASYNCQUEUE(replies, uint32_t, 3, enq_width=3, deq=receive);
CONNECT_ASYNCQUEUE(worker.rx, commands.deq);
CONNECT_ASYNCQUEUE(worker.tx, replies.enq);
```

[仿真实现](../../../example-component/AsyncRelay/sim/AsyncRelay.vul) 在 `TICK_IMPL` 中直接读取 `rx.valid()` 和 `tx.ready()`，确认输出空间足够后才取走输入并发送结果。无需重复声明异步端口，也无需手动推进时钟或同步标记。跨域 QUERY 只用于观察。

[SystemVerilog 实现](../../../example-component/AsyncRelay/rtl/AsyncRelay.sv) 的 `clk` 接收实例的实际时钟。每个端口有前缀 `__vul_async_port_<端口名>_`，下表给出信号后缀和相对预制件的方向。B 表示单个元素的打包位宽，W 表示该端口的通道数。

| 后缀 | 位宽 | ASYNCDEQ | ASYNCENQ |
|---|---|---|---|
| `count` | 8 | 输入，可读元素数 | 输入，可写元素数 |
| `fire` | 1 | 输出，本拍取走全部有效元素 | 输出，本拍按 mask 写入 |
| `data` | B × W | 输入 | 输出 |
| `mask` | W | 无 | 输出，位 0 选择第 0 路 |

第 0 路位于数据总线最低 B 位。预制件在自己的有效时钟沿完成传输。空读、写入数量超过可写数量均为非法操作。手写 SV 时请保证端口位宽与最终连接一致，尤其是从队列推导类型和宽度的接口。跨时钟域的同步由外部队列完成。

在仓库根目录运行以下命令可验证双向传输。给 `vulrtlgen` 增加 `--circt` 可验证另一条 RTL 路径。

```sh
build/vulsimgen -m example/component_async/Main.utb -c example-component/AsyncRelay -o build/relay-async-sim
bash build/relay-async-sim/run.sh
build/vulrtlgen -m example/component_async/Main.utb -C example-component -o build/relay-async-rtl
bash build/relay-async-rtl/run.sh
```

## SystemVerilog 实现

RTL 入口中的顶层模块名必须与该项的 `module` 一致，省略时使用包的公开模块名，端口包括 `clk`、低有效 `rstn` 和公开接口对应的信号。旧式清单的 RTL 参数与 VULC++ 接口中的 `PARAMETER` 同名，由父模块传入每个实例求值后的参数。接口信号遵循与普通生成模块相同的规则。

| 信号 | SERVICE 方向 | REQUEST 方向 |
| --- | --- | --- |
| `<port>__vld__` | 输入 | 输出 |
| `<port>__rdy__`（握手端口） | 输出 | 输入 |
| `<port>_<ARG 名>__` | 输入 | 输出 |
| `<port>_<RESP 名>__` | 输出 | 输入 |

QUERY 为输出 `<port>__query__`。结构体字段按声明顺序从低位向高位打包。事务数组用展开后的非打包数组维度表示，索引与 VULC++ 展平规则一致。辅助 SystemVerilog 模块名应在整个综合工程中唯一。

普通 RTL 后端和 `--circt` 均直接例化包中模块。自动发现模式递归查找 RTL 入口所在目录下的 `.sv`、`.svh` 和 `.vh`，并复制到 `components/<模块名>/`。

普通模式在输出根目录生成 `components.f`，供 Verilator 脚本自动读取。文件中用 `+incdir+` 指定包根目录。自动发现模式先按包内路径排序列出辅助 `.sv`，再列出入口源码。

`--release` 模式将同样的包含路径和源码顺序打印到终端。除 RTL 源码和头文件外，发布目录还会保留命中实现显式列出的 `.hex` 和 `.mem` 数据文件。数据文件按包内路径复制，不加入源码编译列表。运行综合工具时，从输出根目录按打印顺序加入预制件源码，再加入其余工程 RTL。例如，`OffsetRelay` 需要将 `components/OffsetRelay` 加入包含路径，编译 `components/OffsetRelay/rtl/OffsetRelay.sv`。
