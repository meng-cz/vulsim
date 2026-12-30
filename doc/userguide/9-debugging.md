# 9. VulCPP 波形追踪与调试

本章命令在 FULL 构建的 `build/` 目录或独立安装包根目录执行。

在运行 `vulsimgen` 时可以通过命令行参数启用波形追踪功能，通过字符串匹配指定的实例名和信号名，将选中的信号波形记录到 `trace.vcd` 文件中。如：

```bash
./vulsimgen -t example/prodcon/TopModule.vul -m example/prodcon/Main.utb --trace "top::cons.*"
```

或是：

```bash
echo "top::cons.*" > trace_config.txt
./vulsimgen -t example/prodcon/TopModule.vul -m example/prodcon/Main.utb -T trace_config.txt
```

上述命令将在运行时记录 `top::cons` 实例的全部寄存器和事务。

## 1. 波形匹配字符串

波形匹配字符串的基本格式为 `实例路径.信号路径`。其中实例路径用 `::` 分层（如 `top::u1::alu`），信号路径用 `.` 分层（如 `state.valid`）。

解析时按第一个 `.` 分割：左边是实例匹配规则，右边是信号匹配规则。若不写 `.`，则表示“该实例下所有信号”，例如 `top::cons` 等价于 `top::cons.*`。

特殊的，若匹配字符串仅为 `*`，则等价于 `*.*`，即追踪所有实例的所有信号。

独立的 `*` 匹配一层或多层路径。普通分层的名称必须完全相等。如实例规则 `top::*` 既能匹配 `top::cons`，也能匹配 `top::a::cons`；信号规则 `state.*` 既能匹配 `state.valid`，也能匹配 `state.pipe.ready`。但通配符不能跨越实例-信号分界匹配，例如 `top.*.valid` 不能匹配 `top::cons.state.valid`，必须写成 `top::*.*.valid`。

对于数组信号，可以仅使用名称来匹配所有数组元素，例如 `regfile` 可以匹配 `regfile[0]`、`regfile[1]` 等等；也可以使用 `regfile[3]` 来精确匹配 `regfile[3]` 这个元素。

常见写法示例：`top::cons.*` 表示追踪 `top::cons` 实例下所有层级的信号路径；`top::*.*` 表示追踪 `top` 下任意深度子实例中的所有信号；`top::cpu.regfile.*` 表示追踪 `top::cpu` 实例中 `regfile` 下所有层级子信号；`*.valid` 匹配任意实例中名为 `valid` 的顶层信号。`*.*.valid` 匹配至少嵌套一层的 `valid` 字段。

### 阵列化子实例的匹配

对于阵列化子实例，可以在**实例路径**中直接写索引：

```text
top::mesh[0][0].datareg
top::mesh[*][0].datareg
top::lane[2].datareg
```

这里需要注意：
- 索引写在实例路径一侧，因此层级分隔符仍然必须使用 `::`
- 信号路径一侧仍然使用 `.`
- 例如应写 `top::mesh[*][0].datareg`，而不能写成 `top.mesh[*][0].datareg`

如果在阵列实例上**没有写索引**，则表示匹配该阵列实例类对应的**全部单元**：

```text
top::mesh.datareg
top::lane.datareg
```

上例分别表示：
- 追踪 `mesh` 阵列中所有节点的 `datareg`
- 追踪 `lane` 阵列中所有节点的 `datareg`

如果写了索引，则索引维数必须与实例声明维数一致，每一维可以是：
- 一个精确常量索引，如 `0`、`2`
- 通配符 `*`，表示该维任意合法索引

例如：
- `top::mesh[0][0].datareg`：仅匹配二维阵列中坐标为 `[0][0]` 的节点
- `top::mesh[*][0].datareg`：匹配第 1 列的所有节点
- `top::lane[2].datareg`：仅匹配一维阵列中索引为 `2` 的节点

非法示例：
- `top.mesh[*][0].datareg`
  这会报错，因为实例路径使用了 `.` 而不是 `::`
- `top::mesh[0].datareg`
  这会报错，因为 `mesh` 是二维阵列，但这里只写了 1 维索引

### 事务调用波形

追踪 `REQUEST`、`SERVICE` 或 `USE_CHILD_SERVICE` 别名时，可选整个端口，也可只选具体字段。以下命令同时观察生产者发起的请求和消费者收到的服务调用。

```bash
./vulsimgen -m example/prodcon/Main.utb -o ./prodcon-trace \
    --trace 'top::prod.send,top::cons.recv,top::cons.sum'
./prodcon-trace/run.sh
```

打开 `./prodcon-trace/trace.vcd`，在 `logic.top.prod.send` 下查看各字段。实例层级在命令中用 `::`，在 VCD 中用嵌套作用域。合成的 `logic` 根作用域不写入匹配规则。

| 字段 | 未调用 | 握手拒绝 | 正常完成 |
| --- | --- | --- | --- |
| `__call__` | 0 | 1 | 1 |
| `__return__`，仅握手事务有此字段 | 0 | 0 | 1 |
| `ARG` 的声明名，例如 `d` | 0 | 调用时的值 | 调用时的值 |
| `RESP` 的声明名 | 0 | 调用返回时的实际值 | 调用返回时的实际值 |

握手拒绝时，`RESP` 仍可能携带组合逻辑输出。追踪器会读取调用返回时的值。若某条路径不写 `RESP`，请在调用前给响应变量设置明确的初值。

普通事务返回 `void`，输出数据使用 `RESP` 的名字。结构体和数组按整数叶字段展开。例如 `top.ask.answer.tag` 只选择 `answer` 中的 `tag`，`top.push[*][0].__call__` 只选择二维端口第 0 列的调用标记。`top.push[1][0]` 选择该端口的全部字段。省略下标会选中所有坐标，显式下标须写全维数。批量调用逐坐标记录。转发两端使用各自的参数名。查询端口 `QUERY` 不属于事务。

每次全局 `sim_commit()` 产生一个采样点，寄存器显示本周期提交后的值，事务显示本周期的调用。局部时钟停拍时，寄存器保持，事务回零。`sim_reset()` 丢弃本周期尚未提交的事务，复位值在下次提交时可见。VCD 只写变化，连续两拍调用时 `__call__` 可连续保持为 1。

多条匹配规则取并集。命令行用逗号分隔，文件每行一条，可用 `#` 或 `//` 写行尾注释。规则没有匹配到任何信号时，生成器报告对应的规则。

## 2. 断点

当启用了波形追踪后，可以进一步为仿真加入断点。断点在运行时基于**已被 trace 的具体信号路径和值**进行判断，命中后暂停仿真，并允许用户导出最近若干周期的波形。

### 2.1 命令行参数

断点功能依赖波形追踪，因此必须与 `--trace` 或 `-T/--tracefile` 一起使用。

可用参数如下：
- `--break "EXPR"`：直接在命令行中给出一个断点表达式
- `-B, --breakfile FILE`：从文件中读取断点表达式，文件中每一行代表一个断点
- `--breakcycles N`：在断点模式下缓存最近 `N` 个周期的波形，必须大于 0，默认值为 `64`

示例：

```bash
./vulsimgen -t example/systolic2d/Top.vul -m example/systolic2d/Main.utb \
    --trace "top::mesh.datareg" \
    --break "(top::mesh[0][0].datareg == 1) && (top::mesh[1][0].datareg == 10)"
```

或：

```bash
cat > break.txt <<'EOF'
(top::cons.cycle == 1)
(top::cons.cycle == 2)
EOF

./vulsimgen -t example/prodcon/TopModule.vul -m example/prodcon/Main.utb \
    --trace "top::cons.*" \
    -B break.txt
```

如果没有启用 trace，却给出了 `--break` 或 `--breakfile`，生成时会直接报错。

### 2.2 断点表达式格式

一个断点包含一个或多个条件，用 `&&` 连接。条件可以是事务调用，或一个已追踪的整数叶字段与常量的比较。支持 `==`、`!=`、`<`、`<=`、`>` 和 `>=`。例如下面的断点会在发送数据达到 3 且握手被拒时暂停。

```bash
./vulsimgen -m example/prodcon/Main.utb -o ./prodcon-break \
    --trace 'top::prod.send,top::cons.sum' \
    --break 'top::prod.send.d >= 3 && top::prod.send.__return__ == 0'
./prodcon-break/run.sh
```

- `--break 'top::prod.send'`、`--break 'top::prod.send.__call__'` 和 `--break 'top::prod.send.__call__ == 1'` 等价，均要求追踪调用标记。显式比较 `__call__ == 0` 可检查空闲周期。
- `ARG`、`RESP` 和握手返回值在发生调用时参与比较，包括握手被拒绝的周期。例如，`top.ask.answer.tag == 3 && top.ask.__return__ == 1` 只在握手成功时检查响应标签。即使只追踪单个字段，空闲周期的零也不会误触发 `字段 == 0`。
- 顶层信号可写 `top.count`。子实例须用 `::`，数组须指定具体坐标，如 `top::mesh[0][1].load.x`。断点不允许使用 `*`、信号间比较或结构体整体比较。
- 常量支持十进制、二进制和十六进制，如 `10`、`0b1010`、`0x0A`。有符号字段支持负数，十进制数须在类型范围内，二进制和十六进制还可表示该宽度的补码位串。`Int<N>` 按无符号值比较。越界常量在生成阶段报错。

### 2.3 断点文件的语义

若使用 `--breakfile`，则文件中：
- 每一行表示**一组断点**
- 行内各子句用 `&&` 连接
- 行与行之间按“或”逻辑连接

也就是说：

```text
(top::cons.cycle == 1)
(top::cons.cycle == 2) && (top::cons.sum == 0)
```

等价于：

```text
((top::cons.cycle == 1)) || ((top::cons.cycle == 2) && (top::cons.sum == 0))
```

### 2.4 断点与 trace 的关系

断点只允许引用**本次生成时会被 trace 的信号**。

例如：
- 若 `--trace "top::mesh.datareg"`，则可以在断点中引用 `top::mesh[0][0].datareg`
- 若没有 trace 到 `top::mesh[0][0].datareg`，则该断点会在生成时被判定为非法

这意味着：
- 断点校验发生在 `vulsimgen` 生成阶段，而不是运行后
- 断点引用的路径必须与生成出来的真实 traced 信号路径一一对应

### 2.5 运行时暂停与交互

当断点命中时，仿真会暂停，并在标准输入输出上提示用户选择：
- `d`：导出当前缓存的最近若干周期波形到一个 VCD 文件
- `c`：继续仿真
- `q`：退出仿真

若选择 `d`，程序会继续询问导出文件名：
- 直接回车时，使用默认文件名 `break_<cycle>.vcd`
- 也可以手动输入任意输出路径

### 2.6 波形缓存行为

未启用断点时：
- 所有 traced 波形按通常方式写入 `trace.vcd`

启用断点时：
- 运行时不会持续把全部波形写到 `trace.vcd`
- 而是只在内存中缓存最近 `--breakcycles` 指定数量的周期
- 当断点命中并选择导出时，把这段缓存写出为一个独立的 VCD 文件

因此，断点模式更适合：
- 长时间运行但只关心命中前后若干周期
- 避免在全程记录大体量 VCD 时带来的空间开销

### 2.7 暂停逻辑

多组 OR 断点采用如下规则：
- 每一组断点都按**独立边沿触发**
- 整体上按 OR 组合决定是否暂停
- 用户选择 `continue` 后，只抑制**当前仍为真**的那些组
- 被抑制的组必须先变假，之后才会重新武装
- 重新武装后，需要再次从“假变真”才会再次触发暂停

可以把它理解为：
- 每一行断点都有自己的“上升沿检测器”
- 某一行已经命中且用户选择继续后，只要这一行条件一直保持为真，就不会反复停下
- 但其他尚未命中过、或已经重新变假再变真的行，仍然可以独立触发新的暂停

例如：

```text
(top::cons.cycle == 1)
(top::cons.cycle == 2)
```

运行时会在：
- `cycle == 1` 时暂停一次
- 用户继续后，在 `cycle == 2` 时再暂停一次

而对于持续为真的条件，例如：

```text
(top::mesh[0][0].datareg == 1) && (top::mesh[1][0].datareg == 10)
```

如果该条件从某个周期开始连续多个周期都保持为真，则：
- 第一次变真时会暂停
- 用户选择 `continue` 后，只要该条件没有重新变假，就不会在后续周期反复暂停

## 3. 从 RTL 信号反查 VUL 源码

用普通模式生成 RTL，保留输出目录里的调试文件。

```bash
./vulrtlgen -m example/prodcon/Main.utb -o ./prodcon-debug
./vul-signal-tracer -r ./prodcon-debug -s example/prodcon \
    -m Producer_sim_top_prod -n send__vld__
```

首行给出模块、信号和 SV 声明行。后续每行给出一个源码文件、行号、列号和对应的原文。例如 `send__vld__` 可以查到 `Producer.vul` 中的 `REQUEST(send, ...)`、`if (send(cycle))` 和所在的 `TICK_IMPL()`。行列从 1 开始。位置以原始声明或代码片段的起点为准，列号可能指向行首。

| 参数 | 含义 |
|---|---|
| `-r` / `--rtl-dir` | `vulrtlgen` 的输出目录。工具递归查找 `*.sv.signals`。注意 `vulrtlgen -r` 本身表示发布模式，会省略索引。 |
| `-s` / `--src-dir` | 与生成时同版本的 VUL 源码目录。移动源码后按完整路径分量从末尾匹配，同名文件有多个同等匹配时会报错。 |
| `-m` / `--module` | SV 的 `module` 声明名，包括生成器添加的实例或参数变体后缀。 |
| `-n` / `--signal` | 区分大小写的声明名。查询数组时用整个数组名，结果合并各元素的来源。 |

也可以使用位置参数 `RTL目录 源码目录 模块名.信号名`。例如下面两次查询分别查找跨模块连接和流水线内的运算。

```bash
./vul-signal-tracer ./prodcon-debug example/prodcon TopModule_sim_top.prod_send_d__
./vulrtlgen -m example/pipeline_decomp/Main.utb -o ./mac-debug
./vul-signal-tracer ./mac-debug example/pipeline_decomp \
    Top_sim_top.__vul_pipeline_mac.s8_norm_mul_5_v0
```

流水线内的信号可写成 `__vul_pipeline_<名称>.<信号名>`。省略作用域时优先匹配模块顶层信号，多个流水线里有同名信号时会列出候选。优化选项或编译器版本可能改变内部名字，请使用本次输出中的实际名字。

### 结果如何解释

- 同一运算经过拆分可以对应多条 RTL 信号，公共子表达式合并后一个信号也可以对应多个源位置。查询结果包含定义、声明、内联调用点及有关的操作数位置。它们用于定位代码，不表示所有语句在同一周期执行。
- 框架和资源连线可以查到对应的声明或连接语句。
- 若生成的临时量缺少直接位置，工具会标明从直接使用者推导的结果或仅能定位到外围流水线声明的结果。没有对应 VUL 语句的全局 `clk`、`rstn` 可以仅有 RTL 行号。运行库和预制件中直接复制的手写 SV 内部信号没有 VUL 索引。
- `*.logic.cpp.dbgmap` 和 `*.sv.dbgmap` 记录生成行到源位置的映射，`*.sv.dbg` 保留 RTLzz 报告，`*.sv.signals` 保存每个声明的全部候选位置。旧版本或 `--release` 输出需要重新生成。工具不检查源码内容是否已修改。
- 查询成功返回 0。查无信号、匹配不唯一、没有源码位置或无法读取全部源码时返回 1，参数错误返回 2。

在 RTLzz 能提供源位置且生成器保留了行映射时，编译错误会附带原始 VUL 行、服务或流水级，以及生成的 `.logic.cpp` 位置。固定流水线的复位探测可能只定位到声明。VUL 子实例名和寄存器名若与 SystemVerilog 保留字或已占用信号冲突，生成器会分配替代名，并通过 `// VUL_SV_NAME` 注释保留映射。非发布版的 `.signals` 也能用原名反查。

## 4. 分级流水线的调度与停顿分析

两种生成器的 `--explain` 选项将显式分级流水线所在时钟域的调度信息打印到标准输出。它不会改变优先级、插入停顿或修改硬件接口。每条 action 记录根动作、同步调用及优先级。wire 行给出普通连线的读写者、实例内顺序与优先级。

| 提示 | 检查内容 | 如何处理 |
| --- | --- | --- |
| `W_WIRE_LATE` | 所有已识别的写者都排在读者之后。读者会看到连线默认值 | 核实是否有意读取默认值，检查服务优先级及 Tick 所在时钟域 |
| `W_SP_REPLAY` | 在 `isstalled() == true` 的可达路径上，事务能调到外部回调或可能修改存储的服务 | 沿显示的调用链检查写入。每项只能执行一次的操作可放在 `if (s.isstalled()) s.stall();` 之后。多拍操作可用 STATE 记住已接受的部分 |

提示用于辅助排查。服务可能有内部谓词，写操作按常见存储 API 名称识别。主动轮询、幂等操作、统计计数及有意跨拍更新可能合法。没有提示也不能保证所有副作用都被发现。

```bash
work=$(mktemp -d)
./vulsimgen -m example/staged_pipeline/Main.utb -o "$work/sim" \
  --explain --trace top.scale > "$work/schedule.log"
"$work/sim/run.sh"
python3 ./vul_pipeline_profile.py "$work/sim/trace.vcd" --explain "$work/schedule.log"
```

此例在 [writeback 级](../../example/staged_pipeline/Top.vul) 请求被拒时调用一次 `writeback.stall()`。统计表中 `top.scale.writeback` 的 `stall_site` 为 1，首次出现于波形时间 3，累计和最长连续时长均为 1。对应[测试台](../../example/staged_pipeline/Main.utb)从 0 起算的第 2 拍。

在 `--trace` 中写完整管线名可选中该管线所有级的控制信号。对子实例数组可以写 `'top::outputs[*].link'`。普通寄存器、边界数据和事务仍按独立路径选择。`stall_site` 是 32 位 SIM 调试信号，0 表示本次没有执行本级的 `stall()`，正整数按本级调用点依次编号。重新生成后应使用同一次生成的调度日志。该信号可与既有断点组合使用。

统计脚本输出 TSV。first 为首次出现的 VCD 时间，cycles 和 longest 分别为累计时长与最长连续时长，同一个停顿点也会显示源文件和行号。计数单位为 SIM 的波形时间步，从首个时间戳到最后一次波形记录。多时钟场景下不能直接等同为各域的本地周期数。blocked 只统计执行中的阻塞级，可能与显式调用停顿的时间重合。

## 5. 跨后端逐事务核对和载荷回放

使用 `--journal` 为两类 TestMain 驱动插入记录逻辑。以下命令用同一个分级流水线测试台做仿真记录、原生 RTL 核对和 CIRCT RTL 回放。日志路径使用绝对路径，以免受运行脚本切换目录影响。三次均应输出 `STAGED registered PASS`。

```bash
work=$(mktemp -d)
main=example/staged_pipeline/Main.utb
./vulsimgen --journal -m "$main" -o "$work/sim"
./vulrtlgen --journal -m "$main" -o "$work/rtl"
./vulrtlgen --journal --circt -m "$main" -o "$work/circt"
VUL_RECORD="$work/events.tsv" "$work/sim/run.sh"
VUL_CHECK="$work/events.tsv" "$work/rtl/run.sh"
VUL_REPLAY="$work/events.tsv" "$work/circt/run.sh"
```

- `VUL_RECORD` 写入指定文件，会覆盖同名文件。每行包含从 0 开始的提交拍号、事件或字段名、按端口位宽输出的二进制值。结构体和数组按字段展开。复位单独记录，累计拍号不回退。
- `VUL_CHECK` 保留本路输入并核对事件与值。首次差异、文件截断、尾部多余记录或位宽不符会报 `E_JOURNAL`，包含拍号与行号，进程以非零状态退出。相邻纯查询按字段名稳定排序，允许编译器对不同的只读实参采用不同求值顺序。
- `VUL_REPLAY` 从日志恢复 TestMain 发出的请求参数、已接受回调的响应载荷和多时钟执行掩码。继续核对事务顺序、握手、DUT 产生的数值、查询结果、复位和提交。拒绝的事务没有响应载荷。原测试台仍然执行，必须能产生相同的调用序列和握手决策。日志不替代宿主文件、随机数状态、参考模型或回调自身的副作用。
- 一次运行只能设置其中一个环境变量。未设置时不读写日志。需要核对结尾时应让测试台正常返回，避免在测试台中直接调用 `exit(0)`。生成发布版纯 RTL 无需此选项。

若随机输入不一致，先检查是否在一次函数调用中多次取用同一有状态随机源。分别写入局部变量再构造命令可固定取值次序。

## 6. 定延迟流水线接入可停顿流水线

固定延迟的生产者在下游拒绝时仍会返回。若完成队列深度为 D，应在发射时预留槽位，向下游成功移交时释放。以下代码示意使用拍首余量，`issue` 为上游已接受的发射脉冲。队列返回时只消耗已预留的空间。

```cpp
uint32_t next = reserved.get();
bool issue = commands.deqvalid() && next < DEPTH;
if (issue) {
    launch(true, commands.front());
    commands.deqnext();
    ++next;
} else {
    launch(false, Command{});
}
if (productValid()) completed.enqnext(product());
if (completed.deqvalid() && post.can_push()) {
    post.pushnext(completed.front());
    completed.deqnext();
    --next;
}
reserved.setnext(next);
```

定延迟生产者的 IVALID 每拍都要设置，无发射时显式写假。在测试台中，每拍提交后调用 `vul_test::check_pipeline_credits<8>(cycle, issued, returned, drained, reserved)`。模板参数为队列深度。计数器在同一次复位时归零，仅在对应交接完成时增加，测试期间不得回卷。检查条件为 `drained <= returned <= issued`、`reserved == issued - drained` 和 `reserved <= 8`。失败时 `E_PIPE_CREDITS` 会同时打印五个量和深度。
