# 4. VulCPP Main 模块定义

Main 是仿真入口，通过 `TOP` 和 `PROJECT` 选择顶层模块与工程目录。所有声明使用与硬件模块一致的参数规则，见 [声明 API 参数表](0-declarations.md)。

## 工程绑定与参数

```cpp
TOP(path="./Top.vul");
PROJECT(path=".");
PARAMETER(name=WIDTH, value=32);
```

路径相对于 Main 文件所在目录解析。`TOP` 和 `PROJECT` 各只能声明一次；两者也可使用位置参数，如 `TOP("./Top.vul")`。Main 中的 `PARAMETER` 覆盖顶层同名模块参数。

Main 也可以设置[顶层泛型参数](3-module.md#多层传参)。假设项目头文件声明了 `Packet` 和布尔常量 `WIDE`，可以在 Main 中写：

```cpp
TYPE_PARAMETER(P, Packet);
PARAMETER(SCALE, 3);
BOOL_PARAMETER(ENABLED, WIDE && bitwidth(P) > 16);
OPTION_PARAMETER(MODE, FAST);
```

表达式可引用头文件常量、类型以及 Main 显式给出的其他实参。未提供的参数由顶层模块按自己的默认声明求值。`OPTION_PARAMETER` 在 Main 中只需给出一个候选名，允许集合由顶层模块定义。Main 的端口和仿真代码使用项目头文件中的实际类型，例如 `ARG(Packet)`。

`defhelper.hpp` 和 `run.hpp` 用于编辑期声明，不进入最终生成代码。项目全局类型与配置由项目 header 提供。标准库头文件可用于仿真代码。

使用 `vulrtlgen -m` 生成测试台后，可在输出目录运行 `./run.sh`。原生 RTL 和 CIRCT RTL 使用相同的 C++ 驱动，建议使用 Verilator 5.020。若本机有多个版本，请用 `verilator --version` 和 `verilator --getenv VERILATOR_ROOT` 确认可执行文件和头文件来自同一套安装。

## 发布硬件 RTL

`vulrtlgen -r`（`--release`）输出 SystemVerilog 源码、预制件使用的 RTL 头文件，以及选中实现的 `files` 中列出的 `.hex` 和 `.mem` 数据文件。使用 `-m` 时仍会读取 Main 中的工程绑定和参数，但发布目录中没有仿真 Main、C++ 头文件、运行脚本或调试文件。原生和 CIRCT 后端遵循相同规则。

以 [prodcon 测试台](../../example/prodcon/Main.utb) 为例，在 FULL 构建的 `build/` 目录或独立安装包根目录执行。

```sh
work=$(mktemp -d)
./vulrtlgen -m example/prodcon/Main.utb --release -o "$work/release"
test -s "$work/release/sim/top.sv"
```

此例的顶层文件为 `$work/release/sim/top.sv`。目录名 `sim` 来自 Main 的实例层级。发布时，生成器会将 VUL 模块声明的 [ROM 初值](6-bram.md) 写入 RTL。使用[预制件](10-components.md)时，生成器在终端列出编译顺序和包含路径。

## REQUEST 与 SERVICE

Main 的 `REQUEST` 调用顶层同名 `SERVICE`；Main 的 `SERVICE` 接收顶层同名 `REQUEST`。签名、握手属性和事务维度必须匹配。

```cpp
REQUEST(start, ARG(uint32_t) value);
REQUEST(read, handshake=true, RESP(uint32_t) value);

SERVICE(report, ARG(uint32_t) value) {
    printf("report=%u\n", value);
}

SERVICE(result, ready=true, RESP(uint32_t) value) {
    value = 42;
}
```

参数只读方向用 `ARG`，响应只写方向用 `RESP`；业务参数置于全部属性之后。握手服务必须提供无副作用的 `ready` 条件，不能读取尚未写出的 RESP 值。Main 中的 SERVICE 提供实现代码块。

在 Main 中调用模块服务时，普通事务可以立即返回响应。`TICK_IMPL` 和流水线发出的请求等到 `sim_execute()` 执行时才触发 Main 中的服务。构造测试台和调用 `sim_reset()` 时不会提前处理首周期的请求。使用 `sim_nextcycle()` 时，它会先执行 `sim_execute()`，再用 `sim_commit()` 提交本周期的状态更新。

同一实例的 Tick 或同一流水线级依次调用多个请求时，Main 按调用顺序执行对应的服务。请求经子模块转发或通过另一个服务间接调用时也遵循这一顺序。Main 中各个 SERVICE 的声明顺序不影响结果。

Main 和模块中的 SERVICE 遵循相同的调用限制。每个具体端口每周期最多调用一次，握手被拒绝也计作一次。启用断言的 C++ 仿真按数组下标分别检查，在提交或复位时清除调用标记。

握手成功后，本周期内的再次求值会保留本次握手结果和响应。例如，服务在接受请求后用完最后一个可用名额，本次调用仍返回 true。

事务阵列统一使用 `dims=[...]`，显式坐标调用和批量 REQUEST 调用规则与模块一致。

## QUERY

Main 中 `QUERY` 必须是无代码块声明，并与顶层同名 QUERY 返回类型一致：

```cpp
QUERY(name=status, type=Status);
```

生成代码将 `status()` 转发到顶层实例的同名查询函数。顶层模块中标记了 `debug=true` 的查询也可在 Main 中照常声明和调用，无需重复标记。发布 RTL 时是否省略该查询由模块定义决定。

Main 的 `ARG`、`RESP` 和 `QUERY` 签名可以通过 `TYPEOF(top, 名字)` 引用顶层模块公开导出的类型。编译器在顶层参数绑定和实例展开之后解析这些引用。这里的 `top` 固定指顶层实例，导出项须由顶层模块声明。要引用子实例的类型，可在顶层用 `EXPORT_TYPE(VulTestPayload, TYPEOF(dut, VulDataType))` 转发，再在 Main 中按如下方式使用。

```cpp
REQUEST(push, ARG(TYPEOF(top, VulTestPayload)) data);
QUERY(value, TYPEOF(top, VulTestPayload));
```

在测试代码中可用 `decltype(value())` 推导样本类型。完整示例见[预制件泛型测试台](components/05-stubs.md)。

## GLOBAL 与 SIMULATION

`GLOBAL()` 中的声明会进入生成的 TestMain 类体。建议显式初始化计数器。类常量应使用 `static constexpr uint32_t stopAt = 1200;`，只有 `constexpr` 的非静态数据成员不符合 C++ 要求。为便于跨后端比对，不要在同一调用的多个实参中推进共享随机数状态。先按顺序求值，再传入局部变量。记录和核对字段的步骤见[逐事务调试](9-debugging.md#5-跨后端逐事务核对和载荷回放)。

使用 `GLOBAL() { ... }` 声明跨周期保存的仿真变量，变量采用普通 C++ 声明；使用 `SIMULATION() { ... }` 定义仿真入口，入口返回即结束仿真。

```cpp
GLOBAL() {
    uint32_t cycles = 0;
}

SIMULATION() {
    sim_reset();
    start(7);
    sim_nextcycle();
    ++cycles;
}
```

- `sim_nextcycle()` 推进一个周期，处理事务交互并提交状态更新。
- `sim_reset()` 将寄存器递归置零，再执行用户可选复位块。
- `sim_exit()` 结束仿真。

Main 可使用输出、文件 I/O 等普通仿真操作。基础位置写法可获得 C++ IDE 类型辅助；上述显式命名写法由 vul 解析检查。旧端口与分离服务实现宏已移除。
