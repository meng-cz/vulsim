# 01. 从空工程开始使用和验证预制件

[返回预制件文档索引](../10-components.md)

先搭一个小电路。深度为 1 的 FIFO 接收整数，成功出队时由 DelayLine 保存这次返回的数据。用 5 拍输入就能看到空队旁路、满队拒绝和同拍替换。随后用随库提供的测试台检查不同深度、类型、延迟和存储配置。

## 1. 准备一个空目录

假设已经构建命令行工具。从仓库根目录启动 Bash，在同一个终端依次执行下面的命令。运行三个后端需要 Python 3、[Clang++ 18](../1-intro.md#13-构建与运行仿真)、make、Verilator 和 `circt-opt`。

```bash
TOOLS="$PWD/build"
LIB="$PWD/example-component"
SAMPLES="$PWD/example/component_v1"
WORK=$(mktemp -d)
cd "$WORK"
mkdir demo
"$TOOLS/vulcomp" list -C "$LIB" --json
```

如果使用独立安装目录，从安装目录根部开始，将第一行改为 `TOOLS="$PWD"`。这里用绝对路径指向工具和组件库，自己的工程和生成结果都放在 `$WORK` 下。重新演练时可以创建新的空目录。

`-C` 会按名字查找包。示例库根目录有 [vul-library.json](../../../example-component/vul-library.json)，所以 `list` 里也能看到 [DelayLine.vul](../../../example-component/DelayLine.vul) 和 [RegFile.vul](../../../example-component/RegFile.vul) 这两个单文件模块。

## 2. 先看接口，再接线

```bash
"$TOOLS/vulcomp" inspect FIFO -C "$LIB" --param DEPTH=16 --option MODE=FALL_THROUGH --json
```

在 JSON 中查找 `derived.COUNT_WIDTH` 和 `exports.types.Count.width`。它们都是 5，因为占用数要表示从 0 到 16 的全部 17 种状态。接下来把深度改成 1，用 `TYPEOF(q, Count)` 直接读取实例的计数类型。刚才的 `inspect` 只预览配置，不会改写工程。

将下面的内容保存为 `demo/Top.vul`。

```cpp
CHILD_INSTANCE(FIFO, q, PARAM(DEPTH)=1, OPTION(MODE)=FALL_THROUGH);
CHILD_INSTANCE(DelayLine, saved);

USE_CHILD_SERVICE(q, cycle, offer, ARG(bool) in_valid, ARG(uint32_t) data,
                  ARG(bool) out_valid, RESP(bool) in_ready,
                  RESP(bool) out_ready, RESP(uint32_t) item);
USE_CHILD_QUERY(q, count, occupancy, TYPEOF(q, Count));
USE_CHILD_SERVICE(saved, push, remember, ARG(uint32_t) data);
USE_CHILD_QUERY(saved, output, observed, uint32_t);

SERVICE(step, ARG(bool) push, ARG(uint32_t) data, ARG(bool) pop,
        RESP(bool) accepted, RESP(bool) returned) {
    bool can_in = false, can_out = false;
    uint32_t item = 0;
    offer(push, data, pop, can_in, can_out, item);
    accepted = push && can_in;
    returned = pop && can_out;
    if (pop && can_out) remember(item);
}
QUERY(used, uint32_t) { return occupancy().to<uint32_t>(); }
QUERY(last, uint32_t) { return observed(); }
```

`CHILD_INSTANCE` 创建实例。`USE_CHILD_SERVICE` 把子模块的服务引入当前模块，第三个参数是本地函数名。因此 `offer(...)` 调用 `q.cycle`，`remember(item)` 调用 `saved.push`。只读查询用 `USE_CHILD_QUERY` 引入。这里 `in_valid` 和 `out_valid` 都由调用者提供，分别表示请求入队的 `push` 和请求出队的 `pop`。

### FIFO 的两种调用方法

[公开接口](../../../example-component/FIFO/interface.vul) 同时提供联合事务与独立事务。**同一拍选择一种方法**。

| 调用方法 | 调用方怎样判断成功 | 队满时同时请求出队和入队 |
| --- | --- | --- |
| `cycle` | 一次提交两个方向的请求。入队看 `push && can_in`，出队看 `pop && can_out` | 出队成功即可接受新元素，返回旧队首 |
| `enq`、`deq` | 各自的布尔返回值表示握手结果。同拍调用时按先入队后出队的顺序 | `enq` 先看到队满，会被拒绝。需要同拍替换时使用 `cycle` |

`NORMAL` 模式下，空队列当拍入队的元素要到下一拍才能取出。`FALL_THROUGH` 模式允许当拍旁路。只有出队成功时，`item` 才有效。若给实例增加 `PARAM(ENABLE_FLUSH)=true`，还会出现 `flush` 服务。先调用 `flush` 再发起本拍请求，两个方向都会被拒绝，提交时清空队列。复位优先于冲刷。条件接线可参考 [FIFO 的 Lane.vul](../../../example-component/FIFO/tests/Lane.vul)。

## 3. 用五拍输入检验行为

保存以下内容为 `demo/Main.utb`。测试台的 `REQUEST(step)` 对应顶层的 `SERVICE(step)`。调用 `step` 后就可以检查本拍的握手结果。`sim_nextcycle()` 提交状态，随后查询得到新占用数和最近一次成功出队的数据。

```cpp
#include <cstdio>
#include <cstdlib>
TOP("Top.vul");
REQUEST(step, ARG(bool) push, ARG(uint32_t) data, ARG(bool) pop,
        RESP(bool) accepted, RESP(bool) returned);
QUERY(used, uint32_t);
QUERY(last, uint32_t);

SIMULATION() {
    sim_reset();
    const unsigned expected[] = {10, 10, 10, 20, 40};
    for (unsigned t = 0; t < 5; ++t) {
        bool accepted = false, returned = false;
        step(t != 4, 10 * (t+1), t == 0 || t >= 3, accepted, returned);
        sim_nextcycle();
        printf("EVENT root cycle=%u top.q in=%u out=%u used=%u last=%u\n",
               t, accepted, returned, used(), last());
        if (accepted != (t != 2 && t != 4) || returned != (t == 0 || t >= 3) ||
            used() != (t >= 1 && t <= 3) || last() != expected[t]) std::exit(1);
    }
}
```

```bash
"$TOOLS/vulsimgen" -m demo/Main.utb -C "$LIB" -l "$TOOLS/vullib" -o sim
bash sim/run.sh
```

这个小工程没有全局类型，生成时可以忽略缺少项目头文件的提示。逐行核对输出中以 `EVENT` 开头的记录。

| 输入拍 | 请求 | `in` | `out` | 提交后 `used` | 提交后 `last` | 原因 |
| ---: | --- | ---: | ---: | ---: | ---: | --- |
| 0 | 入 10、出 | 1 | 1 | 0 | 10 | 空队旁路 |
| 1 | 入 20 | 1 | 0 | 1 | 10 | 20 留在队中 |
| 2 | 入 30 | 0 | 0 | 1 | 10 | 队满拒绝，两个实例都保持 |
| 3 | 入 40、出 | 1 | 1 | 1 | 20 | 取出 20，40 入队 |
| 4 | 出 | 0 | 1 | 0 | 40 | 取出 40，队列为空 |

保持源码不变，指定刚写好的测试台，比较 C++ 仿真、原生 RTL 和 CIRCT RTL。

```bash
"$TOOLS/vulcomp" diff FIFO -C "$LIB" --main demo/Main.utb --json
```

成功时应看到 `"status": "PASS"`、`"backends": ["sim", "rtl", "circt"]` 和 `"events": 5`。这里单个测试台内的断言检查是否满足预期行为，`diff` 还会逐行比较三个后端的 `EVENT` 记录。

### 用自己的结构体做差分测试

[结构体示例](../../../example/component_v1/typed_fifo/header.uh)把操作标记、程序计数器和 37 位载荷合成 75 位的 `DispatchOp`。调用方把它命名为 `Item`，并从 `LANES` 计算深度。可以在一次测试中覆盖这些绑定。

```bash
"$TOOLS/vulcomp" diff FIFO -C "$LIB" --main "$SAMPLES/typed_fifo/Main.utb" \
    --type T=Item --param 'DEPTH=LANES + bitwidth(T)/25' \
    --param 'ENABLE_FLUSH=WIDE && DEPTH > 1' --option MODE=FALL_THROUGH \
    --release --report typed-fifo.json
```

这次应得到 10 条事件。检查 `typed-fifo.json` 的 `instances`，每个后端都应有 `sim::top::pending`，`DEPTH` 为 5，`types.T.width` 为 75，仿真命中 `fast`，两条 RTL 路径命中 `flush`。更多规则见[配置作用域与测试](02-usage.md#表达式和自定义类型)。

## 4. 运行随库提供的测试

以下命令各自使用固定种子 37 和 1000 个随机周期。部分测试会补充定向序列、排空流水线，或在一拍内记录多个通道，所以事件数会大于周期数。若本地缺少 CIRCT，可临时给 `diff` 加 `--no-circt`，结果只覆盖仿真和原生 RTL。

### 单文件模块与 FIFO

单文件示例的测试台在 [example/component_v1](../../../example/component_v1/README.md)，通过 `--main` 指定。`FIFO` 包在清单中声明了测试入口，省略 `--main` 即可改用[完整 FIFO 测试台](../../../example-component/FIFO/tests/Main.utb)。

```bash
"$TOOLS/vulcomp" diff DelayLine -C "$LIB" --main "$SAMPLES/delay/Main.utb" --seed 37 --cycles 1000 --json
"$TOOLS/vulcomp" inspect RegFile -C "$LIB" --json
"$TOOLS/vulcomp" diff RegFile -C "$LIB" --main "$SAMPLES/regfile/Main.utb" --seed 37 --cycles 1000 --json
"$TOOLS/vulcomp" diff FIFO -C "$LIB" --seed 37 --cycles 1000 --json
```

- [DelayLine 的父模块](../../../example/component_v1/delay/Top.vul) 用 `MODULE_ALIAS` 把 `T` 固定为项目结构体，两个实例独立保存数据，同时验证默认类型和 `Int<37>`。
- [RegFile 的父模块](../../../example/component_v1/regfile/Top.vul) 通过 `TYPEOF(rf, Address)` 获得 7 位地址。默认 128 项，8 路读、4 路写。同拍读到旧值，多个写口访问同一项时编号最小者生效。
- [FIFO](../../../example-component/FIFO/README.md) 一次测试深度 1、3、16、32，分别组合两种模式和冲刷开关。默认仿真使用 C++ 模型，RTL 使用手写 SV。给最后一条命令加 `--vendor nativevul` 可以改测共享 VUL 实现。

### 生成式归约树和分 Bank 存储

[ReductionTree](../../../example-component/ReductionTree/README.md) 与 [BankedMemory](../../../example-component/BankedMemory/README.md) 都有静态接口，预览不需要生成实现。先阅读包内的 [归约树生成脚本](../../../example-component/ReductionTree/generate.py) 和 [存储生成脚本](../../../example-component/BankedMemory/generate.py)。`--trust` 允许工具在本机执行所指目录中的生成器，只应授权已经审阅的代码。

```bash
"$TOOLS/vulcomp" inspect ReductionTree -C "$LIB" --param N=3 --param L=2 --json
"$TOOLS/vulcomp" diff ReductionTree -C "$LIB" --trust "$LIB/ReductionTree" --seed 37 --cycles 1000 --json
"$TOOLS/vulcomp" inspect BankedMemory -C "$LIB" --json
"$TOOLS/vulcomp" diff BankedMemory -C "$LIB" --trust "$LIB/BankedMemory" --seed 37 --cycles 1000 --json
```

**ReductionTree** 的 3 路 16 位无符号输入共占 48 位，结果需要 18 位。可参考[父模块的两种接法](../../../example-component/ReductionTree/tests/ReductionLane.vul)。当 `L=0` 时，`reduce` 通过 `RESP` 立即给出结果。当 `L=2` 时，第 n 拍提交的输入要到第 n+2 拍才能通过 `valid()`、`sum()` 查询。完整用例组合 1、3、16、32 路与 0、2、3 拍延迟。给归约树的 `diff` 命令加 `--vendor generatedsv` 可以让 RTL 后端使用生成的 SV。

**BankedMemory** 默认容量为 2048 × 512 位，即 128 KiB。字地址低 3 位选 Bank，高 8 位选行。每个 Bank 每拍最多接受一读一写，读写独立轮询。调用方只把获授权的请求记作成功，未获授权的请求需要重试。同址读写返回新值。复位后存储内容未定义，读取前须先写入。[测试台](../../../example-component/BankedMemory/tests/Main.utb) 在授权后两拍核对读通道、标签和全部数据位。

### 动态接口 GeneratedCounter

[GeneratedCounter](../../../example-component/GeneratedCounter/README.md) 的参数表可以直接从清单读取。设置 `LOOKAHEAD=3` 后，[生成脚本](../../../example-component/GeneratedCounter/generate.py) 的 `describe` 回调会给当前值查询 `count` 增加三个预测查询 `ahead1`、`ahead2`、`ahead3`。先用 `info` 查看参数，审阅脚本后再授权预览和生成。

编写此类生成器时，推荐用 [Python SDK](09-protocol-v1.md#python-sdk) 向 `VulInterface` 添加 `VulQuery` 对象。在 `generate` 阶段遍历 `spec.queries`，每个查询只需补上结果表达式。查询名称和类型由接口统一管理。

```bash
"$TOOLS/vulcomp" info GeneratedCounter -C "$LIB" --json
"$TOOLS/vulcomp" inspect GeneratedCounter -C "$LIB" --trust "$LIB/GeneratedCounter" --param LOOKAHEAD=3 --json
"$TOOLS/vulcomp" diff GeneratedCounter -C "$LIB" --trust "$LIB/GeneratedCounter" --seed 37 --cycles 1000 --json
```

测试台同时检查默认实例与三路预测实例，包括 32 位计数回绕和运行中复位。如果遇到 `E_TIMING`，先看首个差异的实例路径和周期，保持种子不变重新运行对应命令。还可查阅[参数求值](03-bindings.md)、[包结构与清单](07-packages.md)和[后端实现](06-implementations.md)。
