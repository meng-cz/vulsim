# 02. 在工程中使用预制件

[返回预制件文档索引](../10-components.md)

## 在工程中使用

`vulsimgen` 和 `vulrtlgen` 均接受以下可重复参数。相对路径以命令的当前目录为基准。

| 参数 | 含义 |
| --- | --- |
| `-c <path>`、`--component <path>` | 导入一个单文件 .vul、预制件目录或 `.vulcomp` 文件 |
| `-C <dir>`、`--component-lib <dir>` | 递归搜索库目录下含 `manifest.json` 的子目录和 `.vulcomp` 文件，可按优先级重复指定 |

库根目录放置 [vul-library.json](../../../example-component/vul-library.json) 可启用包目录以外的单文件发现。

例如，`-C ./local -C ./vendor` 先查找本地库，再查找供应商库。要直接使用某个包目录，请用 `-c` 指向它。

工具解析参数时按清单里的 `module` 建立索引。库中无法解析的清单、版本不支持、模块名非法的条目会被跳过。此时只读取清单，压缩包无需完整解压。工具从顶层沿当前选定版本的 `CHILD_INSTANCE` 查找用到的包，再加载其公开头文件、接口和实现信息。未使用的包不会引入全局符号，也不会因缺少实现文件导致生成失败。

- 同一实际路径只算一个包。一个库内的不同包同名时，工具在解析参数时立即报错，即使工程没有用到该模块。
- 多个库提供同名模块时，仅在工程用到该模块时警告一次。警告列出选用和忽略的包路径。工具使用命令行中最先提供该模块的库。如果选中的包加载失败，工具会报错。
- 显式指定的 `-c` 包与其他不同路径的包同名，或包名与项目模块名冲突时，工具仍会报错。

```cpp
CHILD_INSTANCE(OffsetRelay, relay, dims=[2], PARAM(OFFSET)=5, PARAM(LANE)=COORD(0));
```

参数默认值、覆盖、坐标绑定、子实例数组、`USE_CHILD_SERVICE`、`USE_CHILD_QUERY` 和 `CONNECT_*` 沿用普通子模块规则。顶层模块使用工程中的 `.vul` 文件。预制件在仿真中可以包含包内子模块。

在仓库根目录运行以下命令可分别验证行为仿真和 RTL 仿真。

```sh
build/vulsimgen -m example/component_relay/Main.utb \
    --component example-component/OffsetRelay -o build/relay-sim
bash build/relay-sim/run.sh

build/vulrtlgen -m example/component_relay/Main.utb \
    --component-lib example-component -o build/relay-rtl
bash build/relay-rtl/run.sh
```

两边都打印 `component relay: 15 26 15 26`。仅提供仿真实现的 `SimCounter` 可搭配 `example/component_sim_only/Main.utb` 运行。

## 查询和配置

入门可先跟随[从空工程开始使用和验证预制件](01-examples.md)。这里用同一个 FIFO 解释配置、实现选择和结果。以下命令从仓库根目录运行，使用独立安装包时将 `build/` 换成安装目录路径。

```bash
build/vulcomp list -C example-component --json
build/vulcomp info FIFO -C example-component --json
build/vulcomp inspect FIFO -C example-component --type T=uint32_t --param DEPTH=16 --json
build/vulcomp configure FIFO -C example-component --param ENABLE_FLUSH=true --option MODE=FALL_THROUGH
build/vulcomp explain FIFO -C example-component --backend rtl --json
build/vulcomp validate FIFO -C example-component --backend rtl
```

- `list` 显示候选来源及顺序。`info` 查看清单、参数声明和内容摘要。两者都不执行生成器。
- 默认情况下，`configure` 和 `inspect` 展开配置和公开接口。`configure -o FILE` 保存原始表达式，使用 `--config FILE` 载入。给 `configure` 或 `explain` 提供 `--main` 或 `--instance` 时会展开真实工程。使用 `--header path/types.uh` 提供项目自定义类型。动态接口可能调用已授权的 `describe`，预览不会运行实现生成器。没有实现文件时也能检查静态接口。
- `sources` 区分默认值和显式实参，`derived` 给出派生值，`exports` 列出公开类型和值，`type_table` 描述传递引用、位移、符号和数组。深度 16 的 FIFO 导出 5 位 Count。端口维度 `[]` 表示标量，`[1]` 表示一元素数组。ASYNC 需要从连线推断时，`complete` 为假，缺少的字段列在 `spec.incomplete`。
- `explain` 增加按优先级排列的 `rules`、选中项和排除原因。`validate` 还会选择和展开实现、核对接口、私有子模块和依赖。显式选 `--backend sim` 或 `--backend rtl`，默认 sim。RTL 可加 `--circt`、`--release`。指定手写或生成 SV 时需安装 Verilator，工具对实际参数和接线做展开检查。
- `--json` 输出单行 JSON，`--report FILE` 在成功及失败时更新报告。失败时退出码非零，用 `--keep-on-failure` 保留现场。一般诊断使用 `error.code` 和 `error.message`。常见错误有实参 E_ARG、约束 E_CONSTRAINT、推导 E_BIND、接口 E_INTERFACE、选择 E_PROVIDER、依赖 E_DEPENDENCY、递归 E_CYCLE、符号 E_SYMBOL、执行 E_GENERATOR 和时序 E_TIMING。

调用方可以定义一个部分绑定的别名，再从具体实例读取公开符号。更多约束和可选端口示例见[模块声明](../3-module.md)。

```cpp
MODULE_ALIAS(WordFIFO, FIFO, TYPE(T)=Int<37>, OPTION(MODE)=NORMAL);
CHILD_INSTANCE(WordFIFO, queue, PARAM(DEPTH)=16);
ALIAS(CountT, TYPEOF(queue, Count));
CONFIG(QueueSize, VALUEOF(queue, Size));
REGISTER(last_count, CountT);
```

## 用测试台验证实际配置

`test` 默认运行行为仿真，可用 `--backend rtl` 运行原生 RTL，或用 `--circt` 运行 CIRCT RTL。`diff` 依次运行三个后端，逐行比较测试台打印的 `EVENT ` 记录。`--no-circt` 可用于本地双后端调试。工具从包清单读取测试台，也接受 `--main path/Main.utb`。测试会编译运行包内代码，只对已审阅的包执行。

每个后端都要实际展开目标包的公开实例。只导入包、同名私有模块或测试台自行打印事件都无法满足这项检查。工具在启动驱动前核对模块、包来源和摘要。`diff` 还会比较各后端对应实例的路径和语义摘要。用 `--report result.json` 保存 `digest`、`release`、每个后端实际命中的实现、实例路径、参数、类型布局、派生值和事件数。缺少目标或配置不一致报 `E_BIND`，缺少差分事件或事件不一致报 `E_TIMING`。实例存在本身不能保证测试执行过每个服务，测试台应检查每个关键输出。

`--release` 让各后端以 `target.release=true` 选择实现并调用生成器。行为模型用 `-O3` 编译并保留测试断言。RTL 工具使用发布模式生成硬件，临时附带 Verilator 驱动和文件列表以执行测试。发布模式会去掉调试专用查询，请让测试台使用正式端口。交付纯 RTL 时仍用 `vulrtlgen --release`。

### 表达式和自定义类型

以下两条命令用同一个 75 位结构体配置 FIFO。预览使用[工程头文件](../../../example/component_v1/typed_fifo/header.uh)中的 `DispatchOp`。测试时可以直接引用[调用方](../../../example/component_v1/typed_fifo/Top.vul)的类型别名 `Item` 和参数 `LANES`。用单引号保护含空格、运算符或尖括号的实参。

```bash
sample=example/component_v1/typed_fifo
build/vulcomp inspect FIFO -C example-component --header "$sample/header.uh" \
    --type T=DispatchOp --param 'DEPTH=2 + bitwidth(T) / 25' \
    --option MODE=FALL_THROUGH --param 'ENABLE_FLUSH=WIDE && MODE == FALL_THROUGH'
build/vulcomp diff FIFO -C example-component --main "$sample/Main.utb" \
    --type T=Item --param 'DEPTH=LANES + bitwidth(T) / 25' \
    --option MODE=FALL_THROUGH --param 'ENABLE_FLUSH=WIDE && MODE == FALL_THROUGH' \
    --release --report build/typed-fifo.json
```

- `--header` 可重复指定，按依赖顺序补充 `.uh`。工程自动发现的头文件先解析，同一个文件只读一次。独立的 `inspect`、`configure`、`explain`、`validate`、`generate` 只看公开头和显式提供的头文件。
- `test` 和 `diff` 中的 `--param`、`--type`、`--option` 覆盖目标包**所有匹配实例**的同名实参，包括别名预绑定和默认值。未覆盖项沿用源码。可用 `--instance 'top.lane[1].q'` 限定单个实例，其他实例保留原有配置。类型或条件端口变化后，父模块连线和测试台仍须满足具体接口。工具不会替你改写事务或期望值。
- 实参在各自调用方的编译期作用域求值。先查调用方的声明，再查本次显式给出的其他绑定，可前向引用。循环依赖报 `E_CYCLE`，重复指定报 `E_ARG`。例如 `--type 'T=Int<DEPTH + 1>' --param 'DEPTH=4 * 9'` 绑定 37 位类型。未显式传入的子模块默认值在子模块内求值，调用方通过 `VALUEOF`、`TYPEOF` 读取公开导出。
- 生成器接收求值后的整数、布尔、选项名以及带字段、偏移和维度的类型表。表达式源码和宿主 C++ 内存布局不参与硬件位宽计算。上述两次绑定应得到同一 `semantic_key`，深度为 5，测试台写入、读出各 5 次并逐字段检查。
- `--seed` 和 `--cycles` 经环境变量 `VUL_SEED` 和 `VUL_CYCLES` 传入。随机测试应记录逻辑路径、有效沿、握手和有效数据，将无效载荷归一化，并维护独立记分板。
