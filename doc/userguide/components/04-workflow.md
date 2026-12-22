# 04. 预制件作者工作流

[返回预制件文档索引](../10-components.md)

从一个能运行的寄存器开始。以下命令在仓库根目录执行，独立安装时把 `build/` 换成工具所在目录。

~~~bash
work=$(mktemp -d)
build/vulcomp new Stage -o "$work/Stage"
build/vulcomp check "$work/Stage"
build/vulcomp test "$work/Stage" --type 'T=Int<37>' --cycles 12
build/vulcomp diff "$work/Stage" --type 'T=Int<37>' --seed 37 --cycles 12 \
  --report "$work/diff.json"
build/vulcomp pack "$work/Stage" --verify -o "$work/Stage.vulcomp"
~~~

默认模板生成下列文件。

| 作者要维护的内容 | 文件和修改方法 |
| --- | --- |
| 公开规格 | 在 `interface.vul` 修改参数、导出类型和事务声明。可在 `manifest.json` 补充时序约定和实现规则 |
| 行为 | 在 `behavior.vul` 写状态和 `SERVICE_IMPL`、`QUERY_IMPL` 的方法体。签名继承自公开规格 |
| 验证 | 在 `tests/Main.utb` 定义输入和期望值。配套 `tests/Top.vul` 将实际类型导出给测试台，变更数据类型时继续复用 |

新增端口后，运行 `build/vulcomp stub "$work/Stage" --diff` 检查改动，用 `--update` 合并，再用 `--check` 验证骨架已同步。新增逻辑及测试语义由作者补齐。更多模板、握手继承和冲突处理见[骨架与增量更新](05-stubs.md)。

若要用 Python 按配置生成实现，选用 `new --template generator`。推荐在 `generate.py` 返回由寄存器、事务实现和查询实现组成的 `VulModule`。接口仍可写在 `interface.vul` 中。端口名或数量需要程序计算时，再用 `@describe` 返回 `VulInterface`。具体写法见[用 Python 对象构造接口和实现](09-protocol-v1.md#python-sdk)。

## 分层验证

`validate` 默认检查到展开层，适合开发时快速反馈。`check` 默认编译清单支持的 sim、rtl 目标。两者都接受 `--level`，`--compile` 等价于 `--level compile`。

| 层级 | 实际证据 |
| --- | --- |
| `schema` | 加载包、依赖和参数表，检查清单字段。静态浏览不会执行生成器 |
| `interface` | 求值参数和约束，冻结公开布局，要求接口完整。动态接口需要授权 describe |
| `elaboration` | 选择实现并检查层次和连接。独立校验会按展开后的定义检查嵌套 C++ 模型适配器和外部 SV |
| `compile` | 生成真实仿真工程或 RTL 与 Verilator 驱动，编译并链接，跳过测试执行 |
| `behavior` | 运行实际测试台并检查其退出状态，等价的单后端入口为 `test` |
| `equivalence` | 运行多个后端，对齐目标实例和语义摘要，逐条比较非空事件流，独立入口为 `diff` |

编译层默认生成临时父模块和空测试台，用于发现未声明函数、模板实例化和链接错误。需要项目上下文、特定异步连接或真实测试代码时，请用 `--main path/Main.utb` 替换临时父模块。例如下面的命令还会编译测试台中的断言。

~~~bash
build/vulcomp validate TaggedRegister -C example-component --level compile \
  --main example-component/TaggedRegister/tests/Main.utb --all-backends
~~~

`--backend sim` 选择仿真，`--backend rtl` 选择原生 RTL，`--circt` 选择 CIRCT RTL。显式的 sim 与 CIRCT 组合会报错。`--all-backends` 可检查全部三路，`--no-circt` 跳过 CIRCT。可用 `--release` 选择发布实现。`diff` 默认比较三路，选定单一路径时使用 `test`。行为执行成功只能说明测试台通过，事件比较的范围也仅限实际刺激和观测点。

## 泛型测试台与矩阵

[TaggedRegister](../../../example-component/TaggedRegister/README.md) 使用一个测试台覆盖宽整数和用户定义的嵌套结构体。Main 可通过 `TYPEOF(top, Item)` 引用顶层导出的实际类型，并用 `decltype(value())` 获取查询的返回类型。

~~~cpp
const auto expected = vul_test::sample<decltype(value())>(vul_test::seed(), i);
push(expected);
sim_nextcycle();
VUL_EXPECT_EQ(value(), expected);
VUL_EVENT("top.dut.output", i + 1, value());
~~~

| 测试接口 | 约定 |
| --- | --- |
| `vul_test::seed()`、`vul_test::cycles()` | 默认 37、1000，通过命令行和矩阵注入 |
| `vul_test::sample<T>(seed, index)` | 按种子和索引确定性生成整数、任意位宽 Int、合法枚举、数组或全局 STRUCT 的字段。对有业务约束的数据应补充定向样本 |
| `VUL_EXPECT_EQ(actual, expected)` | 比较返回值，支持结构体逐字段编码，失败输出源码位置和两侧值 |
| `VUL_EXPECT_LATENCY(start, end, delay)` | 检查有效沿编号之差。分频或跨域测试由作者指定观测时钟 |
| `VUL_EVENT(path, cycle, ...)` | 记录逻辑路径、有效沿和多个观测值。结构体按声明顺序、宽整数按低字在前编码，不含宿主机填充字节 |
| `VUL_TRANSFER(path, cycle, valid, ready, ...)` | 始终记录握手状态，只有双方握手成功时才记录载荷 |

这些接口用于 TestMain，保持对原有 `EVENT ` 文本行的支持。同一周期输出多条记录时，各后端必须使用相同的稳定顺序。

~~~bash
build/vulcomp diff TaggedRegister -C example-component --matrix -j2 \
  --report build/tagged-results.json --keep-on-failure
~~~

`--matrix` 默认读取包内 `tests/matrix.json`，也可以指定外部文件。下面的配置会组合两种类型和两个标签宽度，每组运行两个种子。

~~~json
{
  "types": {"T": ["Int<37>", "TestPacket"]},
  "parameters": {"TAG_BITS": [3, "1 + bitwidth(T) / 8"]},
  "seeds": [37, 38],
  "cycles": 16,
  "backends": ["sim", "rtl"]
}
~~~

- `parameters`、`types`、`options` 的数组按笛卡尔积组合。`cases` 可指定额外的命名用例，例如 `[{"name":"short","parameters":{"TAG_BITS":3},"seeds":[42]}]`。每个用例都叠加到上层组合，同名值由用例覆盖。命令行绑定、种子和周期优先。
- `-j N` 设置并行配置数，默认 1。相同绑定、目标列表和周期数合并，保留名称和种子。每个配置的每条后端路径只编译一次，不同种子使用独立进程。结果按输入顺序输出。
- 失败时继续执行其他配置。报告的 `cases` 记录原始 `inputs`、实际实例和 `runs`，顶层 `providers` 汇总命中的实现。失败项包含 `reproduce`，可保存为单独的矩阵并配合原始包、工程和目标参数重跑。
- 参数表达式、类型、选项和项目头文件可以通过 `configure -o` 保存。详见[参数求值追踪和单实例覆盖](03-bindings.md)。

## 失败诊断和发布

`--json` 输出完整 JSON。`--report FILE` 用临时文件原子替换上次报告。失败时退出码非零，查看 `status`、`error.code`、`error.message`、`stage` 和 `validation`。未执行的层标记为 `NOT_RUN`。兼容性和 IDE 检查分别使用 `changes`、`diagnostics` 报告多个问题。

- 编译报错时，`diagnostics` 使用生成器提供的行号表回指 VUL 或 UTB，同时保留 `generated` 位置。没有映射的第三方文件保留编译器位置。
- `--keep-on-failure` 保留 `work_dir`，其中可检查生成代码、构建日志、绑定报告、按种子区分的运行日志或生成器请求。矩阵失败目录还含 `reproduce.json`。成功自动清理，排查完成后自行清理保留的目录。
- `pack --dry-run` 检查所有声明的文件并列出归档内容，不发布文件。摘要和打包使用同一有序文件清单，跳过 `--cache` 指向的缓存目录和包根的 `.vulcomp-stubs.json`。其余文件都会发布，请检查私有数据和构建产物。
- `pack` 先用消费端加载临时归档，确认摘要相同后再发布。目标必须在包外且不存在。`--verify` 还会从归档编译支持的目标，按需传入 `--backend`、项目头、依赖和生成器授权。发布前应另跑实际行为和差分验证。
- 生成器、行为模型和测试台都会在本机执行代码。对可信包使用 `--trust`，配置文件不保存授权。强类型 SDK、请求重放、版本迁移和编辑器接入见[生成器与开发工具](08-dev.md)。
