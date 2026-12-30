# 主项目回归测试

**开发中每次修改后运行 `lite`，每个版本提交前运行 `full`。** 在仓库根目录执行 [regression.sh](../regression.sh)。脚本会先用 CMake 配置并构建工具，依赖安装见 [README](../README.md#依赖)。

| 命令 | 使用时机 | 检查范围 |
| --- | --- | --- |
| `bash regression.sh` | 每次修改后 | 默认遍历全部回归工程，检查生成、接口和代表性行为 |
| `bash regression.sh full` | 每个版本提交前 | 运行所有工程的全部已选后端，执行完整诊断、集成和长周期测试 |
| `bash regression.sh --help` | 查询参数 | 显示用法，不构建工程 |

也可显式指定 `lite`、`--lite` 或 `--full`。一次只能选择一个级别。两个级别都按 `regression/*.py` 收集专项，按 `regression/*/Main.utb` 收集工程。每个专项算一项，每个工程按后端各算一项，默认启用 C++ 仿真、原生 RTL 和 CIRCT RTL。更深层的测试台和其他文件名由相应专项或 [VULIR 矩阵](#直接构建服务生成与离线重放)收集。

本地尚未配置 CIRCT 时，可以使用 `bash regression.sh --no-circt` 或 `bash regression.sh full --no-circt`。该选项同时跳过 Python 专项中的 CIRCT 检查。版本提交前请在配置好全部后端的环境中运行 `bash regression.sh full`。

## C++ 编译器

工具链自身由 CMake 选择编译器。回归脚本直接编译 C++、构建外部客户端、运行生成的仿真和 Verilator 工程时，默认使用 `clang++-18`。若安装在其他位置，可在运行回归前执行 `export VUL_CXX="/opt/llvm-18/bin/clang++"`。`VUL_CXX` 仅用于指定 Clang++ 18 的路径，不应换用其他编译器或版本。未设置或留空时使用默认值，找不到时直接报错。详见[编译器路径](../README.md#c-编译器路径)。

单独运行 Python 专项时，建议使用绝对路径，以便在临时目录中调用编译器。构建工具后可运行 [`python3 regression/tools/test_cxx.py`](tools/test_cxx.py) 检查原生 RTL 和 CIRCT 的 Verilator 构建。若本机缺少 CIRCT，可在命令前加 `VUL_REGRESSION_CIRCT=0`。

## 并发与互斥

`lite` 和 `full` 共用并发上限 **`VUL_REGRESSION_JOBS`，未设置时固定为 4**。仅接受正整数，空值、零、负数和非数字会在构建前报错。上限不随 CPU 数量变化。要临时调整一次运行的上限，可执行 `VUL_REGRESSION_JOBS=2 bash regression.sh full`。设为 `1` 可串行排查问题。

脚本先按上限 `J` 构建工具，再由[调度器](tools/lite.py)按同一上限[预留名额](tools/parallel.py)。专项收到的 `VUL_REGRESSION_JOBS` 是本项配额，退出后归还。普通任务占一个名额，内部 Make 和 CMake 默认单作业。工具内部的辅助线程不计入并发数。

| 优先调度的专项 | lite 配额 | full 配额 |
| --- | --- | --- |
| VULIR-Static | J ≤ 4 时占 1 个名额，J ≥ 5 时占 2 个名额 | J 的一半向上取整，最多 4 |
| 显式分级流水线 | 扣除 Static 配额后，至少 1、最多 2 | 同 lite |
| 服务与 BuildSnapshot | 1 | J 的一半向上取整，最多 4 |

J 为 1 时全部串行。J 大于 1 时，组件验收取 J 的一半向上取整，至少 2 个名额。流水线延迟配置最多占 2 个名额。分级流水线按用例并发，输出目录按用例和后端隔离。Static 先执行矩阵，再执行扩展检查，最后在 `full` 中把本项配额交给隔离构建。日志分阶段报告耗时，分级流水线的命令累计时间含并发重叠。

同一工作树中，主仓库与 RTLzz 的回归脚本从配置前到测试结束共用 `build/.regression.lock`。无论同级重跑、交叉启动 `lite` 和 `full`，还是使用 `--no-circt`，后启动的回归都会立即返回非零状态，不排队、不改写已有日志。进程退出后系统释放锁，无需删除锁文件。手工构建和单独复现用例也请避开正在运行的回归。

可用 `python3 regression/tools/test_parallel.py` 在临时目录检查 1、4、16 个名额下的任务调度、目录隔离、委托与失败传播，以及回归锁冲突。该测试使用模拟构建命令，不会改写工作树的构建产物。

## Verilator 环境

主仓库与 RTLzz 的 `lite` 和 `full` 均以 **Verilator 5.020** 为稳定回归基线。切换版本后，在运行回归的同一终端检查工具和头文件，避免 `PATH` 指向新版本而 `VERILATOR_ROOT` 仍指向旧版本。

```bash
command -v verilator
verilator --version
verilator --getenv VERILATOR_ROOT
realpath "$(verilator --getenv VERILATOR_ROOT)/include/verilated_types.h"
```

宽端口驱动从 `VlWide<N>` 推导 32 位字数。原生 RTL 在相加前将 `AddCarry` 的两个加数及进位对齐到结果位宽。回归保留默认位宽告警和错误退出行为。

## 1. lite 开发回归

`lite` 覆盖全部回归工程。修改声明、公共类型或接口后，即使出错的工程与当前开发的功能无关，也能在日常回归中发现生成和编译问题。

| 路径 | lite | full |
| --- | --- | --- |
| C++ 仿真 | 所有工程编译运行。下行列出的 RTL 仿真工程也用生成的 `run.sh`，其余用 `-O0` 编译 `main.cpp` | 所有工程使用生成的 `run.sh`，冒烟工程增加随机和穷举输入 |
| 原生 RTL、CIRCT RTL | 冒烟、流水线空泡、流水线回调、显式分级流水线、宽算术拆分、分频阵列、时钟调度和跨域转接工程运行仿真。其余工程用 Verilator 生成模型，按模型头文件检查实际驱动的端口和类型 | 所有工程编译、链接并运行 Verilator 模型，检查周期行为 |
| Python 专项 | 执行所有入口。分级流水线按共享错误码选 RTL 代表，向导核对副本后运行一次完整样本与错误检查 | 执行所有入口。分级流水线检查全部反例和独立发布，向导在两处分别完整执行 |
| 两套 VULIR 矩阵 | 选 prodcon、apiinline_proxy、typed_fifo，运行 prodcon | 递归收集所有测试台，服务矩阵运行 prodcon，Static 运行全部适用组合并做物理隔离 |

## VULIR 专项

[工程模型和生成检查](vulir.py)随两级回归运行。构建后可从仓库根目录单独执行 `python3 regression/vulir.py`，需要 Clang++ 18、Verilator 和 make。接口说明见 [VULIR 工程接口](../doc/vulir/README.md)和[计数器的状态与输出](../doc/vulir/06-example.md)。完整程序和分层构建见 [VULIR 接入指南](../doc/development/vulir.md)。

| 测试程序 | 检查内容 |
| --- | --- |
| [vulir_editor](vulir_editor.cpp) | 仅链接模型，检查投影与深度、补丁的缺省和空值、结构顺序、复制映射及来源、条件歧义、连接与实例编辑、版本切换和批次回滚。可在 MODEL 配置运行 `cmake --build build-model --target vulir_editor --parallel 2 && build-model/vulir_editor`。另覆盖工厂异常重试、字段定义、详细批次、结构改名、诊断、草稿、显式装入及索引失效。另检查 ROM 资源槽与代码写入、入口捕获、命令参数定位、草稿字节与诊断路径。真实 prodcon 的惰性和已装入引用查询在 `vulir_tests` 中覆盖。 |
| [vulir_rename](vulir_rename.cpp) | 在同一个 Project 改名，原 C++ 记录事务，改名后 C++、原生 RTL、CIRCT 逐一核对。prodcon 核对 20 次提交和 10 行输出，[阵列短序列](array/Rename.utb) 核对 14 次提交和逐格结果。`--no-circt` 跳过 CIRCT。 |
| [vulir_reader](vulir_reader.cpp) | 只链接文本前端和模型，检查符号表达式、未选分支和 UTF-16 坐标。 |
| [vulir_native](vulir_native.cpp) | 直接链接 RTL 后端，手工构造没有源文件的设计并生成 RTL，检查头文件常量、类型、辅助代码位置和跨文件重名。[校验用例](vulir_validation.cpp) 核对格式与语法的边界、错误码、嵌套节点路径、ID 和异常接口。[特化用例](vulir_specialize.cpp) 核对绑定、局部类型、数组坐标、条件选择和 Tick 顺序与位置。 |
| [vulir_tests](vulir_tests.cpp) | 检查改名撤销、重解析匹配、原型复用、数组坐标、队列别名、外部来源键与本地 ID 冲突、连接下标、签名及测试台端口的语义错误定位以及示例、组件和回归工程的节点覆盖，对每个节点执行删除、查询、撤销、重做和来源恢复检查。移除源码信息后验证版本选择、接口预览、组件实现、跨时钟连接、[结构字段](vulir_fields.cpp)和[两类流水线](vulir_pipelines.cpp)。 |
| [vulir_project](vulir_project.cpp) | 直接链接两个后端，核对 `Editable`、`Valid`、`Buildable` 在草稿重载、切换入口、可达性约束、切换后端、配置失败、撤销和重做时的判定。[操作用例](vulir_operations.cpp) 验证自定义命令、独立工程、子树编辑、来源恢复、失败回滚与撤销重做。[生成用例](vulir_generation.cpp) 仅凭返回的字节与可执行文件名重建两份工程，并检查后端出错时不会返回部分文件。 |

脚本运行重建的 C++ 工程和 Verilator 工程，检查 8 位计数器均读出 `254 255 0 1`。它还比较文本与手工设计生成的计数器 RTL，比较前仅统一逻辑文件在临时目录中的路径。最后运行 prodcon 和混合 ARG/RESP 示例，逐拍检查握手、提交和响应结果。

### 编辑器基准

[编辑器基准](vulir_bench.cpp)单独运行。每种规模启动一个进程，分别测量末节点读取、反查、单项修改和批量修改十项。每项预热一次，取 21 次测量的中位数，时间单位为纳秒。进程峰值驻留内存以 KiB 计。索引失效规则见[编辑器工作区](../doc/vulir/09-workspace.md#重复查询和索引失效)。

```bash
cmake --build build --parallel 4 --target vulir_bench
build/vulir_bench 1000
build/vulir_bench 10000
```

### VulCPP 转换与独立读回

在 FULL 构建后执行 `python3 regression/vulcpp2ir.py`。两级回归都会运行[转换专项](vulcpp2ir.py)，日志在 `build/regression/{lite,full}/vulcpp2ir.py.log`。脚本逐个启动 CLI，等待进程退出后再由[文档读取器](vulir_document_reader.cpp)校验和重编码。另一个[对照程序](vulcpp_reference.cpp)直接比较读回对象与转换库返回的内存文档，覆盖有序子树、ID、来源和可选字段。

单元和工程扫描都会统计 `body`、`reset`、线网 `init`、`attrs.ready` 和 `hash.expr`，检查所有子列表中的代码表示。遇到新的字段或子列表时，脚本会切换代码表示，核对 v1、v2 混合输入读回后与默认导出的字节一致。单独运行 `build/vulir_document_reader --codec` 可检查三种写出策略和 UTF-8 边界。

| 编号 | 检查内容 |
| --- | --- |
| A01 | 在临时源码树中只保留文档层、转换库及基础依赖，用 FRONTEND 构建工具，核对链接命令及 FULL 安装副本。MODEL、CORE 裁剪另外运行 `python3 regression/vulcore_consumer/profiles.py`。 |
| A02 | 递归扫描 `example`、`example-component`、`regression` 下的单元，覆盖 57 种声明，另测未选分支、接口角色、UTF-16 坐标、缺省与显式空值。 |
| A03 | 递归遍历 `example` 和 `regression` 下全部 `*.utb`，检查头文件依赖、顶层和本地模块顺序。工程目录依次取测试台的 `PROJECT`、顶层的 `PROJECT`、顶层所在目录。测试台未声明 `PROJECT` 时，再显式传入 `-t` 核对转换结果。移走 prodcon 源码后核对 5 个单元和 2 条连接。 |
| A04 | 检查[固定样本](../doc/vulir/example.vulir.json)、旧草稿升级、首次规范化后的稳定性、非法代码载荷与重复键的诊断路径、重复导出、同名冲突、失败时保护原文件、smoke ROM 资源槽和 GeneratedCounter 生成器零调用。 |
| A05 | [独立后端程序](vulir_import.cpp)直接从文档构建工程，对照原始 prodcon 的分析视图。分别运行 C++、原生 RTL、CIRCT RTL，逐条比较事务记录，核对 20 次提交和 10 行输出。独立运行时可用 `VUL_REGRESSION_CIRCT=0` 跳过 CIRCT。 |

### 直接构建、服务生成与离线重放

[服务矩阵](design_routes.py)与 [Static 矩阵](vulir_static.py)需要 [FULL 工具链](../doc/development/vulir.md#安装与直接生成)。两者[共用工程发现、选择和变体定义](tools/design_routes.py)。`lite` 检查 prodcon、apiinline_proxy 的 ROM 和 typed_fifo 的预制件，`full` 递归遍历 `example`、`regression` 下的全部 `*.utb`，包括子目录和非 `Main.utb` 入口。每个矩阵按工程并发，工程内各变体和后端串行，同一矩阵内的 MainWide 和 MainNarrow 不同时构建。两套矩阵各自生成直接构建基准、离线读回并比较，互不依赖。

服务矩阵日志在 `build/regression/{lite,full}/design_routes.py.log`。直接运行 `regression/design_routes.py` 默认选 lite 工程，下列 `tools/` 入口默认选全部工程，`--case` 可重复指定。

```bash
python3 regression/tools/design_routes.py --jobs 4 --report build/design-routes.json
python3 regression/tools/design_routes.py --case example/ooo_backend/test/MainWide.utb --compile
python3 regression/tools/design_routes.py --case example/prodcon/Main.utb --case example/component_relay/Main.utb --run
```

每例使用独立临时目录。`vulcpp2ir` 退出后，脚本移走源码副本，逐后端启动 `vulbuild --ir`。接着分别启动两个 `vulserver` 进程，一个加载恢复的 VulCPP 工程，另一个在源码再次移走后加载 VULIR。每个进程只加载一次，依次生成 C++、原生 RTL、CIRCT RTL，并为每个目标导出快照。脚本核对快照 ID 和目标，在服务退出后只保留快照，删除生产端临时目录。每个快照都由新的 `vulbuild --snapshot` 进程从独立工作目录、HOME 和 TMPDIR 重放。单独运行时可设 `VUL_REGRESSION_CIRCT=0` 跳过 CIRCT。

带 ROM 的工程通过文档中的资源槽绑定同目录的 `.hex` 文件。组件示例使用 `example-component` 的副本。`component_sim_only` 分两次运行。主矩阵给三个后端显式绑定[单文件实现](../example/component_v1/SimCounter.vul)。报告中的 `simulation_package` 单独使用[仅支持仿真的原包](../example-component/SimCounter/manifest.json)，要求直接构建和两种服务加载均在生成 RTL 时返回 `E_PROVIDER`，不产生输出。服务须在同一会话中继续完成仿真生成和快照导出。脚本还核对两个快照的离线仿真工程与直接构建的结果。

脚本检查生成文件清单、执行位和内容。同一输入重放时，调试文件中的源码路径和流水线延迟配置的目录会变化，比较前只统一这些路径。跨 VulCPP 与 VULIR 比较时，交换文档未携带 `Environment.sources`，因此 `.dbgmap` 只核对表头，`.signals` 核对信号名和 RTL 行号。缺少源码坐标可能使 `pipeline` 变为 `source` 或 `source` 变为 `use`，同一输入的生成与重放仍要求这些标记和坐标一致。

默认额外检查 prodcon 的服务错误恢复、输出目录保护和三路运行的 10 行预期输出。`--compile` 对每例从 VULIR 快照重放的各后端结果分别编译、链接一次。`--run` 包含编译，直接执行生成程序，单次限时 90 秒，比较标准输出并报告首个差异行。每例输出一行 JSON，按步骤标明 `PASS`、`FAIL` 或前置失败造成的 `BLOCKED`。运行记录包含退出码、统一输出目录路径后的字节数及 SHA-256。任一步未通过时脚本返回非零。`--report` 可另存以工程路径为键的 JSON 报告。`--jobs` 默认沿用 `VUL_REGRESSION_JOBS`，未设置时为 4。

### VULIR-Static 独立生成

[静态快照专项](vulir_static.py)使用 FULL 构建，随 `lite` 和 `full` 自动运行。单独运行默认检查全部工程和扩展用例，物理隔离另行执行。从仓库根目录按需逐项运行。

```bash
python3 regression/vulir_static.py --run --report build/vulir-static.json
python3 regression/vulir_static.py --case example/component_variants/Main.utb --run
python3 regression/vulir_static.py --checks-only
VUL_REGRESSION_LEVEL=lite python3 regression/vulir_static.py
```

Static 矩阵从同一份 Draft 按路线执行直接生成、`vulbuild --ir … --emit-static` 正式冻结和 [`vulir2static` 独立捕获](../doc/vulir/13-staticizer.md)。前两者默认读取包内文本，独立捕获显式绑定预转换单元。候选与正式包逐项核对 ID、清单、所有文件字节和执行位，不归一化。

脚本删除含草稿、绑定、包、ROM、配置和运行库的临时工程。新进程在空工作目录加载候选，移除快照副本后才调用后端。对照直接生成的工程逐文件检查输出路径、执行位和内容。Static 不要求源码坐标，采用服务矩阵跨输入比较的调试文件规则，另排除可选的 `component-debug/` 源码副本。锁文件、组件编译顺序、时序和 ROM 参与比较。

单独运行默认编译运行 prodcon、array1d、typed_fifo、component_variants、cdc 和 pipeline_requests，核对三路标准输出及 prodcon 的十行预期结果。`--run` 扩大到每个选中工程。`--matrix-only` 或 `--case` 只跑矩阵，可重复 `--case` 筛选工程。`--checks-only` 单跑扩展用例。`--jobs` 默认沿用 `VUL_REGRESSION_JOBS`，未指定时为 4。设置 `VUL_REGRESSION_CIRCT=0` 时跳过 CIRCT。

- `lite` 检查 prodcon、apiinline_proxy、typed_fifo，编译运行 prodcon，另测样本、私有资源、反例、观测、FIFO 绑定和正式发布。
- `full` 自动对全部工程执行相当于 `--run` 的检查，还覆盖私有模块、动态请求和 A01–A04 物理隔离。单独加 `--run` 不启动物理隔离。要复现完整专项，执行 `VUL_REGRESSION_LEVEL=full python3 regression/vulir_static.py`。此级别的 `--checks-only` 也会执行物理隔离。

报告按后端汇总 `PASS`、`FAIL`、`N/A`、`SKIP`。每行记录 `candidateId`、`publishedId`、禁用入口计数、执行过的运行结果或异常。`component_sim_only` 主矩阵与多路线回归一样显式绑定单文件实现，原包结果另列在 `simulation_package`，两种 RTL 路线须在直接构建、冻结和独立捕获时均拒绝并报告 `E_PROVIDER`，才记为不适用。失败时可查看 `build/regression/{lite,full}/vulir_static.py.log`，用 `--case` 或 `--checks-only` 复测。

| 验收 | 检查内容 |
| --- | --- |
| S01–S04 | [规范样本](vulir_static/sample.py)和[原生内存工程](vulir_static/producer.cpp)的 Counter、未选分支、数组状态、特化、组件文件、端口、流水线动作、回调和异步时钟。具体断言见[清单检查](vulir_static/static_checks.py)。 |
| S05–S06 | [独立消费者](vulir_static/consumer.cpp)以相同内存快照重复生成，核对两种 sink、输出保护和临时目录。[扩展用例](vulir_static/static_fixtures.py)检查 release、驱动开关、私有资源、生成器授权、冷热缓存与跨目录 ID。[驱动头用例](vulir_static/driver_headers.py)对照源码、Draft、显式绑定和离线输出，验证 `__has_include` 对仿真头和 Verilator 模型头的探测、宏、嵌套包含、可选头封存及未用绑定拒绝，移走原文件后编译运行。 |
| S06–S08 | [损坏与编解码](vulir_static/negative.py)检查重算 ID 后的结构错误和诊断位置。[观测用例](vulir_static/observations.py)对照普通构建和独立消费的事务记录、波形、断点及复位。 |
| S09–S10 | 检查 CLI 参数互斥。组合消费者只链接 `vulstatic`，核对链接命令中的 VUL 库集合，用 `nm -C` 排除包装符号后检查前端、分析和捕获入口。[链接器包装](vulir_static/call_guards.py)覆盖 22 个跨目标文件调用点，任一命中即失败。Linux 构建此目标需要 `nm`、`c++filt` 和支持 `--wrap` 的链接器。 |
| A05 | [组件绑定](vulir_static/units.py)检查五种角色、缺失或过期的绑定、错误实现和私有 ROM。扩展用例通过 [`--export-missing-unit`](../doc/vulir/13-staticizer.md#动态接口和生成实现) 从零份绑定开始转换动态单元，核对请求键、冷热缓存及授权，另用 FULL 对照正式包。 |
| A06–A07 | [发布检查](vulir_static/publication.py)核对一次分析、候选零生成、正式发布一次读回和试生成、普通构建一次生成。注入生成失败并检查目录保护，另测版本选择、过期资源和结构错误。 |

**S05 驱动头复现** 可运行 `python3 regression/vulir_static.py --checks-only`。各路径均检查生成结果、私有头、文件内容和执行位。`lite` 每路按默认选项编译运行显式绑定的离线产物（`bound-out`）。完整检查按后端分两组，源码（`reference`）和 Draft 快速编译，`bound-out` 和独立候选（`candidate-out`）使用默认构建。组内命令、环境和编译输入一致时只编译运行前者，否则分别执行。快速编译不读的 `.dbgmap`、`.signals` 仍单独比对。

**三层物理隔离（A01–A04 及 A05 动态组件）** 可在 FULL 构建后单独运行。下面将 `DIR` 设为证据目录的父目录。

```bash
DIR=build/regression/static-isolation
python3 regression/vulir_static/isolation.py --jobs 16 --work "$DIR"
```

[isolation.py](vulir_static/isolation.py) 按[源码清单](vulir_static/profiles.py)分别构造 FRONTEND、MODEL、CORE、STATICIZER、READER、STATIC_SIM 和 STATIC_RTL 的独立源码树，以 `-O0` 构建并核对目标、编译清单、链接、动态依赖和符号。两个单后端均禁用 LibXml2 包查找。读包和离线生成客户端的符号表不得出现 Draft 的 `checkSyntax` 或 `validateSourceUnit`。

外部 [Core 客户端](vulir_static/assess.cpp)检查 `Editable`、`Valid` 和无后端时的 `IR_UNSUPPORTED`。CORE 和 STATICIZER 都通过 [`PRIVATE`、`PUBLIC` 静态库封装](vulir_static/CMakeLists.txt)复测。FULL 另验只链接仿真、只链接 RTL 及同时链接两者时的状态分派。[中间层客户端](vulir_static/capture.cpp)只链接 `vul_staticizer`，移走输入与首次保存的目录后再次另存。

GeneratedCounter 仿真由测试脚本在独立前端和中间层之间传递请求与绑定。前五次捕获均须报告缺失单元并返回非零，补齐后第六次捕获成功。移走输入及两个工具后，`STATIC_SIM` 客户端生成的工程须编译运行并输出 `GeneratedCounter PASS`。

prodcon 和 typed_fifo 导出后移走本地源码和前端，捕获时拦截前端、生成后端和 `circt-opt` 等子进程调用。再移走 Draft、绑定、组件、运行库、配置及中间层，只交接候选。两例各跑 sim、rtl、circt，对照普通构建生成、编译、运行，逐条比较周期输出。另验错路线无输出和离线消费者 22 个禁用调用计数均为零。`VUL_REGRESSION_CIRCT=0` 时明确跳过 CIRCT。

查看 `$DIR/run-*/` 下各配置的 `sources.txt`、`targets.txt`、`compile_commands.json`、`build.log`、`*.link.txt`、`*.ldd.txt` 和 `*.nm.txt`。各工程路线目录含 `ids.json`、`capture.log`、`guards.log`、`*.stdout` 和 `run.json`。异常回溯写入本次运行目录的 `failure.log`。

**只复测读包和单后端（S09）** 可另行运行以下命令。

```bash
VUL_REGRESSION_JOBS=4 python3 regression/vulir_static/profiles.py
```

[profiles.py](vulir_static/profiles.py) 用 `vulcpp2ir` 和 `vulbuild` 生成 prodcon 参考工程和快照。在三个源码副本中移除前端、展开、组件、工程、旧快照、捕获和未选后端，用外部 CMake 工程分别只链接 `vulstatic_reader`、`vulstatic_sim` 和 `vulstatic_rtl`。读包配置还移除工具与 RTLzz，禁用 LLVM 和 Clang 包查找，检查 `ldd` 依赖。脚本逐路线读回、另存、对照生成文件，检查另一后端拒绝该目标。优先使用 Ninja，缺少时用 Unix Makefiles。构建日志和产物保存在 `build/regression/static-profiles/run-*/`，可用 `--work DIR` 改变父目录。设置 `VUL_REGRESSION_CIRCT=0` 时跳过 CIRCT。

旧格式、服务和裁剪构建仍由 [前端回归](vulcpp2ir.py)、[多路线回归](tools/design_routes.py)、[重放回归](vulir_replay.py)和[独立构建检查](vulcore_consumer/profiles.py)覆盖，按回归约定依次执行。

### Static 固定样本和 Schema 再生成

[样本脚本](vulir_static/sample.py)从当前工作树读取十份配置和运行库文件，生成 release RTL 的 Counter，核对[固定 ID](../doc/vulir/12-static.md#固定样本和格式维护)。若 ID 变化，先对照基准 `daecaa3` 的输入字节。生成 RTL 需要与样本匹配的 LLVM 18.1.3。

```bash
work=$(mktemp -d)
python3 regression/vulir_static/sample.py "$work/counter"
build/vulbuild --static "$work/counter" -o "$work/rtl"
grep -F '[12:0] readValue__query__' "$work/rtl/top.sv"
```

修改[共享字段表](../src/vulir/static/records.hpp)后，用[生成程序](vulir_static/schema.cpp)更新 [Static Schema](../doc/vulir/static.schema.json)。只想核对时，用 `cmp "$work/static.schema.json" doc/vulir/static.schema.json` 替代复制命令。[静态快照专项](vulir_static.py)检查 Schema 字节、跨进程读写和损坏输入。

```bash
set -e
work=$(mktemp -d)
"${VUL_CXX:-clang++-18}" -std=c++20 -Isrc -Ithird_party regression/vulir_static/schema.cpp -o "$work/schema"
"$work/schema" > "$work/static.schema.json"
cp "$work/static.schema.json" doc/vulir/static.schema.json
python3 regression/vulir_static.py
```

### VULIR 跨进程重放与独立链接

[重放回归](vulir_replay.py) 也由 lite 和 full 自动收集。默认使用 FULL 目录中的消费者。以下命令在[三个构建目录](../doc/development/vulir.md#准备独立消费者)就绪后执行。

```bash
export MAKEFLAGS=-j1 VUL_REGRESSION_JOBS=1
python3 regression/vulir_replay.py
VUL_REPLAY_CORE_BIN="$PWD/build-core/vulcore_consumer" python3 regression/vulir_replay.py
python3 regression/vulcore_consumer/profiles.py
```

生产端退出后，脚本删除测试创建的输入副本，给消费者设置独立的工作目录、HOME 和 TMPDIR。CORE 和后端只接收快照及输出位置。脚本负责比对参考视图、组件锁、CLI 端口、ROM 字节和 prodcon 的 20 次提交及输出。每个消费者都检查重放期间组件 describe、generate 和缓存命中次数为零。CIRCT 可按仓库规则通过 `VUL_REGRESSION_CIRCT=0` 跳过。

| 验收 | 自动测试 |
| --- | --- |
| R1、R2 | prodcon 连接、ready 和更新顺序，Counter 的 8、13 位仿真及 RTL、错配请求、重复加载和生成 |
| R3、R4 | 关闭和激活 WHEN、缺失模块与资源、目录冲突、包内私有 ROM、旧快照与重新捕获、发布 RTL 初始化 |
| R5 | StepCounter 数组坐标和实际参数、GeneratedCounter 的两份特化与两种后端 |
| R6、R7 | 缺件、损坏、版本、捕获期间目录和提供者变化，结合 `vulir_reader` 和 `vulir_project` 检查替换、同名模块、撤销重做和结果寿命 |

[外部工程](vulcore_consumer/CMakeLists.txt) 的 `profiles.py` 使用独立临时源码副本，移除文本前端和后端，不复制子模块并禁用 Curses。配置与详细链接日志保存在 `build/regression/profiles/{MODEL,CORE}.log`。Unix Makefiles 的实际命令可直接查看。

```bash
cat build-model/CMakeFiles/vulmodel_consumer.dir/link.txt
cat build-core/CMakeFiles/vulcore_consumer.dir/link.txt
cat build/CMakeFiles/vul{sim,rtl}_consumer.dir/link.txt
```

#### BuildSnapshot 历史验收

以下为基线 `8237317` 的记录，供追溯旧结果。环境为 Linux、GCC 11.4.0、CMake 3.22.1、LLVM/Clang 18.1.8、Verilator 5.040、CIRCT `02f28db58`。

| 编号 | 当时的检查与结果 |
| --- | --- |
| A1、A2 | `vulir_tests` 区分队列端和同名子实例端口。`vulir_project` 在同一设计上依次生成 8、13、8 位 RTL，检查请求和测试台实参来源及冲突。 |
| A3 | `vulir_operations.cpp` 的 1000 节点批次一次测得 1775 微秒，整篇格式检查一次，修订递增一次，可一次撤销。 |
| A4 | `vulir_generation.cpp` 的二进制、精确路径及缺失资源检查通过。重放区分 11 和 22，原始文件改为 33 后，旧快照仍生成 22。 |
| A5、A6 | `VUL_REPLAY_CORE_BIN` 指向独立 CORE 的 14 组回归通过，包括六种输入的 SIM 和原生 RTL、发布 RTL 和 CIRCT。所有重放的组件 describe、generate、缓存命中均为 0。 |
| A7 | 当时 MODEL 链接 `vulir_model` 和 `vul_common`。CORE 另链接 `vulcore`、Crypto、LibXml2、libclang、Clang 静态库和 LLVM。两个 FULL 消费者各自引入对应后端和 `vulgen_headers`，均未链接 `vuldriver` 或 `vulcpp_frontend`。裁剪源码的外部 CORE 与 FULL 的计数器摘要一致。当前模型通过 `vulir_model` 传递链接 `vulir_document`。 |

首轮 lite 发现组件模板漏写维度，另一次测试在生成器重链接期间启动失败。补齐模板并在构建结束后重跑，最终开启 CIRCT 串行验收，R1 至 R7 通过，lite 与 full 均为 103/103（57 个回归入口）。

## 其他工程与专项

按改动选择专项。构建后在仓库根目录运行相应脚本，例如 `python3 regression/generator_query_api.py`。

| 改动 | 入口 |
| --- | --- |
| 扫描和声明 | [词法边界与源码位置](cppparse_scanning.py)、[统一声明、版本和参数绑定](generator_declaration_api.py) |
| 端口和实例 | [仿真握手保护](generator_sim_paths.py)、[查询和发布端口](generator_query_api.py)、[流水线子实例](generator_pipeline_instances.py)、[无效拍和数据复制](generator_pipeline_valid.py) |
| 运行库声明与端口边界 | [集合与映射](generator_maps.py)、[链表](generator_linkedlist.py)、[优先队列、优先级映射和编号池](generator_schedulers.py) |

例如，修改数组端口后，`lite` 会检查矩阵阵列、DMA、查询和流水线实例等路径。[子实例数组专项](generator_array_instances.py) 会统计 2×2 示例和 4×4 矩阵阵列生成的类、RTL 模块及实例数量，检查单个坐标的波形，并通过 C++ 和原生 RTL 仿真核对按列绑定参数及嵌套实例的计算结果。`full` 还会验证不同父模块复用同一子模块时的流水线请求回调，并检查二维实例 `arr[0][0]` 和一维实例 `arr__0[0]` 能否独立读出各自的值。其余工程的 RTL 输出和时序由 `full` 逐一验证。

[波形专项](generator_trace.py) 的 `lite` 用一组 8 周期输入检查寄存器、服务、请求、握手结果、拒绝时的非零响应和空闲清零。`full` 另外解析 VCD 声明和变化时间，核对宽整数、符号位、寄存器数组、实例与多维端口筛选、转发、分频停拍和复位。运行库用例还检查同周期多次写入后恢复 129 位原值时不输出变化，以及 20 位十进制时间戳。测试用标准输入驱动断点交互，检查独立重触发、导出窗口初值、无效比较诊断和关闭追踪的行为。可用 `VUL_REGRESSION_LEVEL=full python3 regression/generator_trace.py` 单独运行。

[时钟调度工程](clock_schedule/Main.utb) 在三条路径检查同频错相、嵌套分频、显式根时钟、停钟和中途复位。域内的负优先级服务要求普通子实例先于本地 Tick 计算。[调度专项](generator_scheduling_connectivity.py) 检查两阶段调用只生成一次、分频阵列中的请求流水线只分配本地调度器，以及域内更新环仍会报错。

[调度阶段检查](scheduling_stages.py) 运行 [C++ 用例](scheduling_stages.cpp)，直接构造实例和调用图，检查时钟边界、广播与回调顺序、流水线冲突、服务优先级、最近公共祖先投影、就绪实例 ID 排序和环路诊断。多个实例共享模块特化时，另检查 Tick 序号、服务下标、编译期分支、别名和实际连接能否正确区分。

[分频与异步队列专项](generator_asyncqueue.py) 在三条路径逐周期运行[嵌套分频示例](../example/asyncqueue/Main.utb)，并验证连接诊断和 RTL 发布配置。空读、超额写入和重复操作的断言检查在 `lite` 覆盖 C++ 与原生 RTL，在 `full` 增加 CIRCT。两个级别还在三条路径运行[阵列工程](asyncqueue/Main.utb)，检查分频域中的结构体传输、单比特掩码、容量查询、延迟请求和带在途数据的复位。

该专项还运行[独立时钟示例](../example/cdc/Main.utb)，逐时隙检查根时钟停止、传输中复位、同拍采样和双向同步延迟。`full` 另对两个后端的发布 RTL 运行 Verilator 静态检查。[跨域转接工程](cdc/Main.utb) 在三个后端执行，验证叶节点时钟与中间转接模块无关，并检查单槽 CDC 的容量返回。

[流水线请求专项](generator_pipeline_requests.py) 在 C++ 和原生 RTL 上运行[结算示例](../example/pipeline_requests/README.md)，检查条件请求、握手拒绝、响应传递和写回时机。仿真侧还检查显式长延迟下被舍弃的后级请求不产生调度器，只有 OREG 或只有 OVALID 的延迟写回仍按指定周期生效。另检查非法级数、重复绑定、逆序调用、局部 lambda 中的非法请求、RTL 反向依赖及发布目录。对标量重复调用、数组同下标重复调用和批量调用与单端口重叠，分别检查 `-m` 与 `-t --release` 的诊断，并验证 `if constexpr` 依据布尔字面量或局部常量舍弃的调用不占用端口。无写回的[子模块工程](pipeline_requests/Worker.vul) 也参与三个后端的开发回归。

[流水线回调工程](pipeline_callbacks/Main.utb) 在三个后端上各运行 24 个周期。测试台故意逆序声明服务，检查子模块通过父模块服务间接调用时的响应传递。另一个请求在握手成功时消耗最后一个名额，用于检查同周期重复求值时的握手结果和响应。用例还区分了流水线提前返回与局部 lambda 返回。

嵌套调用在第 2 级执行 `permit` 和 `route`，第 4 级用 `report` 发送结果。每周期先调用普通服务 `ping`，检查它立即返回正确的响应，同时确认 Tick 和流水线的服务尚未触发。Tick 先读取数值，再按奇偶性决定是否发送写请求。测试台逆序声明读写服务，检查构造和复位不会提前读，且上一周期的读响应不会触发本周期的写。调用 `sim_nextcycle()` 后，再核对握手结果和跨级传递的数据。

[流水线空泡工程](pipeline_bubbles/Router.vul) 在三个后端上运行 8 级流水线。短序列包含交替空泡、连续发射、满流水线复位、256 种主路径控制位组合和用固定种子生成的 256 个随机周期。第 3 级的 `probe`、`reserve`、`mix` 可以在同一周期依次传值。第 6 级的 `shortcut` 可以提前返回，同时另一笔输入在第 1 级调用 `decode`。

[参考模型](pipeline_bubbles/Main.utb) 在发射时根据输入和目标周期预测每次服务调用，检查 `push` 返回时没有提前触发流水线回调，逐周期核对事务编号、参数、调用顺序、有效位和写回数据。空泡期间检查输出保持，复位后检查已清除的输入不会继续发出请求。测试失败时日志给出随机种子、周期、检查项和实际值、期望值。

### 流水线检查的分工

只有总调度器已安排同一工程和后端时，专项才委托该项检查。工程任务直接在自己的输出上执行[共用断言](tools/pipeline_checks.py)，失败记入对应后端日志。单独执行专项时自行生成并检查。

- [固定延迟](generator_pipeline.py)的 `lite` 专项检查延迟 1 的生成和结构。`full` 中默认延迟 3 由[外层工程](pipeline/Main.utb)核对 `PIPELINE PASS latency=3`、RTL 级数、复位和生成结构。专项负责延迟 1、2、4、8 和反例。运行 `python3 regression/generator_pipeline.py` 可独立复测全部延迟。
- [显式分级](generator_staged_pipeline.py)的 `direct` 普通 RTL 驱动在两级均由[外层工程](staged_pipeline/Main.utb)运行并核对 `STAGED direct PASS`。专项日志用 `DELEGATED` 标明后端。带波形的 C++ 仿真仍在专项中检查逐级控制位、失败的请求尝试、边界字段、占用和私有状态。

### 显式分级流水线

`lite` 对所有正例运行 C++ 仿真并生成两种 RTL，另运行 `direct` 和[寄存器入口](../example/staged_pipeline/README.md)的两种 RTL 仿真，检查后者的发布 RTL。`direct` 逐拍核对阻塞、刷新、回调顺序、非零初值的 STATE 和完成脉冲。

所有反例在 C++ 路径检查。对已确认的共享解析和调度错误，`lite` 在两种 RTL 上各运行 [`SHARED_DIAGNOSTICS`](generator_staged_pipeline.py) 中每个错误码的首例，例如 `switch_entry`、`immediate_push` 和 `resp_cycle`。代表缺失或改码时恢复该组全部检查。未登记、新增、改码或后端专属的反例默认在所有启用后端执行。

`full` 运行全部正例和反例，诊断须匹配完整错误码并带源码行列。两种 RTL 另检查 `-t --release`，对发布成功的工程核对文件类型并执行 Verilator 静态检查，包括[无输出的单级流水线](staged_pipeline_cases/empty/Top.vul)。`immediate_push` 在带测试台时须报顺序冲突，独立发布则须成功。

[两槽穷举工程](staged_pipeline_cases/exhaustive/Main.utb) 从 4 种占用状态分别出发，枚举供数、整线停顿、整线清空、两级独立停顿和刷新共 128 种控制组合。每次先装入指定初态，执行一拍，再排空并核对两个槽的载荷。工程还用局部常量选择事务端口，验证 `if constexpr` 舍弃的调用不会占用端口。

[五级参考模型](staged_pipeline_cases/model/Main.utb) 以 0x5a19 为种子，分别在 `lite` 和 `full` 运行 512 拍和 30,000 拍。每拍根据旧槽计算推进、取消及新占用，将所有执行级的 tag、年龄、阻塞位和调用顺序与测试台实际收到的值比对，另检查输入消费次数、交付顺序和占用守恒。其他正例覆盖[独立分频时钟和单级入口](staged_pipeline_cases/endpoints/Top.vul)、[跨实例穿插执行](staged_pipeline_cases/interleave/Top.vul)、[只有有效位](staged_pipeline_cases/valid_only/Top.vul)和[握手失败后补写](staged_pipeline_cases/resp_fallback/Top.vul)。

[顶层入口工程](staged_pipeline_cases/submit/Main.utb) 将同一组数据和空拍同时送到固定延迟流水线和没有阻塞源的显式流水线，逐拍核对两者的结果。若接受资格取决于 `sim_execute()` 中的回调，专项要求生成器在测试台直接推送时报告顺序冲突。[分频阵列工程](staged_pipeline_cases/clocks/Main.utb) 检查固定流水线的跨级请求与显式级留位在独立时钟域内同时运行。

[入口保护](staged_pipeline_cases/ingress/Top.vul) 检查 `switch` 跳转、局部只读条件和静态舍弃分支。[批量握手](staged_pipeline_cases/handshakes/Main.utb) 枚举两个槽的接受组合并逐个检查补写。[回调次序](staged_pipeline_cases/ordering/Main.utb) 检查赋值下标、闭包、立即服务和拒绝后的响应保持。[配置与复位](staged_pipeline_cases/constants/Top.vul) 的两种发布 RTL 在 `full` 中还由 [SystemVerilog 测试台](staged_pipeline_cases/constants/ReleaseProbe.sv) 直接驱动时钟和两轮复位，检查首拍输出、停顿和后续交付。

[互斥请求](staged_pipeline_cases/alternatives/Top.vul)检查同级端口复用、响应和嵌套静态条件下的控制源。时序判据和历史结果见[验证记录](staged_pipeline_cases/README.md)。

显式指定 `--case` 或 `--backend` 时完整检查选中项，包括 RTL 发布。模型的序列长度仍由 `VUL_REGRESSION_LEVEL` 决定。`--run` 接收含 `build/` 的仓库路径，`--emit` 只导出源码和诊断预期。

```bash
python3 regression/generator_staged_pipeline.py --backend all
python3 regression/generator_staged_pipeline.py --run . --case direct --case constants --case immediate_push
python3 regression/generator_staged_pipeline.py --backend sim --case direct --case model
work=$(mktemp -d)
python3 regression/generator_staged_pipeline.py --emit "$work/cases"
cat "$work/cases/cases.tsv"
```

### 源码、构建与发布

[词法专项](apiinline_tokens.py) 调用 [C++ 用例](apiinline_tokens.cpp)，逐项比较原始词法器与 libclang 翻译单元返回的 Token 类别、文本和字节位置，检查 AST 访问、同长度源码改写后的缓存失效和嵌套实参切片。

[生成路径检查](smoke_paths.py) 检查多文件头的依赖顺序、循环包含诊断和实现版本选择。文件索引用例覆盖顶层路径优先级、未引用重名、引用时报告全部冲突路径、大小写和旧扩展名提示。它还用阵列工程检查坐标绑定、通配连接和跟踪代码，用 DMA 工程检查事务调度和请求转发，并对含预制件的发布版 RTL 运行 Verilator lint。

[实例生命周期检查](instance_lifetime.py) 调用同名 CMake 目标，在一个进程内反复解析带测试台的设计、纯 RTL 顶层和缺失子模块的工程，检查每轮结束后实例树的弱引用均已过期。

两级都运行以下检查。构建后可分别复测。

- [资源增量构建](generator_build_resources.py)在临时工程中测试全新构建和原地升级。核对手册、示例与组件文档间的链接重定位、运行库及工具更新、缺失文件恢复和重复构建的时间戳。旧清单中的验收报告、数据、退役专题及移除的工具脚本须从构建和安装目录清除，无关文件须保留。默认测试 Unix Makefiles，已安装 Ninja 时也测试 Ninja。
- [A55](tools/component_integration.py)检查组件专题的编号、导航、协议、Schema 和安装工具列举结果。[文档检查](tools/documentation.py)核对源码、构建副本和独立复制的安装包中的 Markdown 本地链接、图片及锚点，拒绝缺文件、坏锚点及越界引用。源码索引只接受生产源码，必备入口 `src/elaboration/session.cpp` 和 `tools/vulcomp` 须完整匹配。反例覆盖案例、测试、运行脚本、纯文本路径和相近文件名。

```bash
python3 regression/generator_build_resources.py
python3 regression/generator_components_v1.py --case A55
```

[仿真增量构建检查](generator_sim_build.py) 记录编译器调用次数，覆盖重复运行、传递头文件、组件源码、编译选项和编译器变更，以及不同模式的缓存隔离。编译失败时不得运行旧程序。

[预制件专项](generator_components.py) 在三条路径运行 [AsyncRelay](../example/component_async/Main.utb)，检查独立时钟域的双向传输、背压、暂停、复位及错误接口。full 另验证省略类型和宽度的接口，并检查两种发布版 RTL。该专项的 lite 路径检查参数匹配、同名私有模块与 ROM 隔离、文件去重和 RTL 编译顺序，并运行多实现 VUL 仿真。full 路径还会对多实现数组运行原生 RTL 与 CIRCT 的 Verilator 仿真。旧版清单的入口优先级由 full 的 `test_manifest_precedence` 验证。该用例改名后通过 `simulation.source` 和 `rtl.source` 分别指定入口，运行目录包的 VUL 仿真和归档包的原生 RTL 仿真。

[RTL 发布检查](generator_release.py) 检查发布目录的文件类型，使用普通模式生成的外部驱动仿真发布版 RTL。`lite` 验证 8 位 ROM 的稀疏地址、重复写入和位宽截断。`full` 增加 72 位卷积核 ROM，并在原生和 CIRCT 后端上运行这两组用例。

### 冒烟工程

[冒烟工程](smoke/Smoke.vul) 将下列配置放在同一模块中，每个后端只编译一次。[测试程序](smoke/Main.utb) 用短序列逐周期核对结果。

| 原语或接口 | 关键配置与检查点 |
| --- | --- |
| `REGISTER`、`WIRE`、`SERVICE`、`QUERY`、`TICK_IMPL` | 标量与数组、多写端口优先级、枚举状态、握手接受与拒绝、周期内传值和复位 |
| `PIPELINE` | 有效位配对与无有效位两种声明，检查数据延迟、空拍和复位 |
| `STAGED_PIPELINE` | 与固定延迟流水线共存，检查停顿后继续、自动有效位、输出保持和复位 |
| `BRAM`、`ROM` | 双读双写、同址读旧值、高号写端口优先、单端口 1RW、双端口 ROM 文件初始化 |
| `QUEUE` | 单宽与多宽、非二次幂深度、满队列并发出入、部分出入、回绕与清空 |
| `SET`、`MAP`、`SYNCSET`、`SYNCMAP` | 单路与多路、组合读、同步读、读写优先级、同键并发写、哈希冲突、FIFO / LRU / MRU、删除与清空 |
| `LINKEDLIST` | 两端不同的读写优先级、禁用单端口组和同周期插入取出 |
| `PRIORITYQUEUE`、`PRIORITYMAP` | 纯键与键值、结构体键、截位和原始键返回、最大或最小优先、空队列读写冲突 |
| `IDPOOL` | 最小编号与轮转选择、并发分配、重复归还、当周期和下周期复用 |
| `Int<N>` | 边界值、进位、符号扩展、混合符号比较和乘法、移位、归约、拼接、重复和位段读写。65 位请求和响应检查跨 32、64 位进位及奇数个字时的尾字读写 |

## 2. full 完整回归

完整回归对所有工程运行三个后端的仿真，并增加以下检查。

- [声明语法](declaration_api.py) 对照[声明参数表](../doc/userguide/0-declarations.md)，检查位置参数与命名参数的等价性、无参数宏、非法组合和编辑器接口。其余 Python 专项检查源码扫描、版本选择、事务连接、子实例数组、查询、组件导入、波形、流水线及端口诊断。
- [存储与整数运算](smoke/Main.utb) 增加两段各 15,000 周期的固定种子随机读写，用数组和双端队列作参考。整数运算遍历全部 65,536 对 8 位输入，用原生 C++ 整数计算期望值。
- [流水线测试](pipeline/Main.utb)覆盖 1、2、3、4、8 五种延迟。每种配置包含 30,000 周期随机输入以及连续有效、空拍、保持和复位序列。见[流水线检查的分工](#流水线检查的分工)。
- [流水线请求](pipeline_requests/Main.utb) 对所有后端执行 30,000 周期比对，覆盖隐式总延迟、同级请求、连续发射、跳过调用、跨模块转发和复位清空。专项另测首级调用、末级请求与写回同级，以及同级数组端口按逆下标顺序传递响应。
- 集成工程还包括 [矩阵乘法阵列](array/README.md)、[双通道 DMA](dma2/README.md)、[链表与映射](collections/Main.utb)、[卷积](conv8/Main.utb)、[AES](aes1/Main.utb) 和 [32 位乘法](mulu32/Main.utb)。

### 长周期参考模型

以下工程各运行 30,000 周期，末尾排空并核对尚未返回的结果。将示例中的 `main` 换成相应测试台即可单独复现。

- [单端口表](maps/Main.utb)和[三读两写表](maps_mp/Main.utb)逐周期对照四种集合与映射的参考模型，收尾检查在途同步读。[链表](linkedlist/Main.utb)用 `std::deque` 核对四种配置的读结果、写确认和长度。
- [双读双写优先队列](priorityqueue/Main.utb)按入队顺序保存记录，检查端口顺序、截位后的同级顺序和完整原始键。[优先级映射](prioritymap/Main.utb)覆盖 72 位键、128 位值和哈希冲突下的查找。
- [编号池](idpool/Main.utb)用 `std::set` 保存空闲编号，检查三分配两归还、轮转回绕、重复归还、越界编号与单槽冲突。[任务调度](priority_dispatch/Main.utb)用 `std::priority_queue` 核对出队顺序和槽号回收。

```bash
work=$(mktemp -d)
main=regression/idpool/Main.utb
build/vulsimgen -m "$main" -o "$work/sim" && "$work/sim/run.sh"
build/vulrtlgen -m "$main" -o "$work/rtl" && "$work/rtl/run.sh"
build/vulrtlgen --circt -m "$main" -o "$work/circt" && "$work/circt/run.sh"
```

### 运行库组件

[运行库专项](vullib.py) 由 `regression.sh` 自动收集。测试源码在 [vullib/](vullib/)，测试对象取自构建后的 `build/vullib/`。编译产物、ROM 数据和波形文件写入每次运行独立的临时目录。

- `lite` 在启用和关闭断言的两种模式下运行 [sim_paths.cpp](vullib/cpp/sim_paths.cpp)，覆盖定宽整数、编号池和宽键映射。
- `full` 编译并运行 [cpp/](vullib/cpp/) 下每个独立程序，额外检查关闭断言时的存储器边界行为。寄存器重复写入的三个负例必须触发预期断言。
- `full` 还用 Verilator 编译 [Components.sv](vullib/rtl/Components.sv)，直接测试库中的存储器、编号池、链表、映射、队列、分频器及跨域队列。[驱动程序](vullib/rtl/compare.cpp) 用固定种子生成 20,000 个时隙，逐拍核对 C++ 与 SV 的端口响应、仲裁结果和数据。异步队列另用独立队列检查顺序与容量。失败时输出种子、周期、端口和期望值。`--no-circt` 仍会执行这项原生 SV 仿真。

构建完成后可单独执行 `python3 regression/vullib.py`。新增独立 C++ 用例放在 `regression/vullib/cpp/`，每个源文件提供自己的 `main()`。新增 SV 组件时，在测试顶层中例化并给驱动程序增加对应的检查。

### 相邻节点通信与脉动阵列

检查 [2×2 阵列](../example/systolic2d/README.md)的生成结果时，`sim/top/mesh.decl.hpp` 应只有一个 DiagNode 类定义，`sim/top.decl.hpp` 包含 4 个连续对象和一个共享的 `right_out` 包装函数。RTL 在 `sim/top/mesh.sv` 定义一个模块，在 `sim/top.sv` 实例化 4 次。

[阵列专项](generator_mesh.py) 在 `lite` 中生成[4×4 有符号 8 位矩阵乘法示例](../example/systolic_int8/README.md)的 C++ 和原生 RTL，检查 16 个实例是否共用一个 PE 定义，并核对横纵各 12 条连接、两组 10 位输入寄存器、16 位乘积、32 位累加器、108 位输入延迟寄存器和 512 位快照。专项还会临时生成 8×8 仿真工程，要求两种规模都使用一个连续对象数组、两个请求包装函数和按下标执行的循环。`full` 在 C++、原生 RTL 和 CIRCT RTL 上运行示例，逐拍核对 66 组矩阵。

`full` 还会验证环形连接中同一请求向邻居和额外端口广播的行为。双向链用例 `registered-chain` 用 `[$+2-1]` 和 `[$-STEP]` 分别连接前后节点，在 C++ 和原生 RTL 仿真中逐拍核对两端的输出。随后运行 [3×4 环绕阵列](array/README.md#相邻节点与环绕连接)。测试逐条检查 84 条有向连接，包括两跳请求的响应回传和握手返回路径，再对 2,048 个周期中的节点状态进行比较。

### 流水线算术拆分

[拆分专项](generator_pipeline_decomp.py) 在两个级别下都检查缺省、显式关闭、非法配置、单级回退和多级拆分。它对[混合符号乘加](../example/pipeline_decomp/README.md)检查实际乘号数、分段、最长级估算并运行三个后端。`full` 另运行关闭拆分及单级配置，并在两个 RTL 后端逐周期核对第 2 级输入请求、第 4 级输出请求。

[延迟配置专项](generator_pipeline_delays.py) 检查构建和打包后的配置、两个生成器的长短参数、非法 JSON 的诊断及原有输出保护。它对照默认配置、固定乘法代价和按位宽估算的配置，检查实际 RTL 中的乘法数、非对称加法分段、放宽比例和关闭拆分时的基准延迟。`full` 还编译运行自定义配置下的仿真、原生及 CIRCT RTL。

[宽算术工程](pipeline_decomp/Main.utb) 用原生 128 位无符号运算检查 127 位加减、带进位加法、双有符号乘法和低位截断。每轮 `lite` 运行 256 拍，`full` 运行 30,000 拍，均在三个后端执行两轮并检查复位。

### 流水线空泡与同级请求

`full` 对下列每种配置各运行 4 组固定种子，每组 10,000 个随机周期，覆盖普通随机流、稀疏输入、密集输入和连续多周期空泡。每组还会在随机周期复位，末尾排空流水线。三个后端使用相同的输入和握手判定。

| 总级数 | decode | probe、reserve、mix | verify、audit、shortcut | publish | 检查重点 |
| --- | --- | --- | --- | --- | --- |
| 1 | 1 | 1 | 1 | 1 | 最长 7 次请求同级传值并写回 |
| 8 | 1 | 3 | 6 | 8 | 不同输入在各级重叠，末级请求与写回同级 |
| 12 | 2 | 7 | 7 | 9 | 两组请求合并到第 7 级，最后一次请求后再等 3 级写回 |

默认工程使用 8 级配置，[请求专项](generator_pipeline_requests.py) 另外生成 1 级和 12 级配置。测试要求 `probe`、`reserve` 和 `mix` 覆盖全部 8 种执行组合。对同时尝试 `reserve` 和 `verify` 的输入，还要求两次握手的 4 种结果分别覆盖前后相邻输入有效或为空泡的 4 种组合。只有实际完成写回的输入计入这些覆盖检查。

### 预制件创建向导

[向导回归](generator_component_wizard.py)使用 Python 标准库伪终端和 `curses`，需要 Linux 可用的 PTY 和 `xterm` 终端描述。

- `lite` 先比较 `build/` 和 `build/install/` 的 `vulcomp`、核心程序、Python 模块、SDK、配置、Schema 和运行库，文件列表、执行位或字节有差异即失败。两处分别检查帮助、非终端诊断、取消无残留和交互创建。错误注入和两套样本维护在独立复制的安装文件上执行一次。
- `full` 和默认的 `python3 regression/generator_component_wizard.py` 在两处分别执行完整检查。`python3 regression/generator_component_wizard.py --bin-dir build/install` 只检查指定目录，即使设置了 lite 也执行完整检查。

向导回归使用两份带 v1 骨架基线的组件包作为参照，分别为[仅仿真](component_wizard/sim)和[仿真加 RTL](component_wizard/sim-rtl)。测试通过键盘输入参数、结构体和五类端口，预览后返回修改，逐文件检查查看器收到的全文与落盘字节。对隐藏文件 `.vulcomp-stubs.json`，独立解码 v2 的 VulCPP 基线后与 v1 原文比对，核对其余字段和文件未变。

测试只在临时副本上执行 `stub --check`、`--diff` 和 `--update`，核对旧版只读、成功升级、重复写出稳定、手写行为保留和冲突保护。混合标签、非法载荷及重复键用例覆盖路径诊断和失败时文件不变。JSON 和报告中的整份补丁解码后与终端标准输出逐字节比对。另测未使用的结构体成员校验、错误后修改重试、取消、已有目录、符号链接、写入失败清理和缺少 `curses` 时的普通命令。五种固定模板由[作者工具用例 A61](tools/component_author.py)验证。

报告保护用例让 `--report 路径` 和 `--report=路径` 分别指向基线、清单、已登记的自定义文件、C++ 模型、测试台以及 `--config` 引用的包外头文件和链接。正常命令、互斥或未知参数、损坏基线或清单均须拒绝覆盖，逐次比对整个临时目录的文件列表与字节。包外独立的成功报告和错误报告须与终端 JSON 一致。原生 `vulcomp-core stub-write` 与 `stub-patch` 用例在批次最后一个文件和补丁中放入 NUL，检查 JSON 指针中的 `~`、`/` 转义和 `/diff/text` 定位，并确认只返回一条诊断且无部分输出。

### 泛型和预制件验收

[预制件验收驱动](generator_components_v1.py) 和旧格式专项一起加入两个级别。默认单独运行采用 full。按阶段选择时会累积之前所有阶段，按 ID 选择只运行该项。测试在临时目录生成工程，显式指定的报告在每项完成后更新。

```bash
VUL_REGRESSION_LEVEL=lite python3 regression/generator_components_v1.py --list
python3 regression/generator_components_v1.py --list
python3 regression/generator_components_v1.py --phase P1 --report build/components-p1.json
python3 regression/generator_components_v1.py --phase P6 --report build/components-full.json
python3 regression/generator_components_v1.py --case A42 --seed 37
```

| 阶段 | ID | 覆盖内容 |
| --- | --- | --- |
| P0 | B01–B04 | 旧目录包、归档、库优先级、私有模块、异步端口、性能基准与故障诊断 |
| P1 | A11–A15 | 公开头、定义分组、资源、共享 VUL、路径隔离和外部 SV 编译顺序 |
| P2 | A21–A26 | 参数、布局、可选端口、导出、约束、别名、坐标和 ASYNC 推导 |
| P3 | A31–A36 | 动态接口、归约树、依赖、1024 实例、并发缓存、授权、协议反例和外部模型签名 |
| P4 | A41–A45 | FIFO、BankedMemory、跨实例依赖、有效时钟沿、差分故障注入、发布和性能 |
| P5 | A51–A56 | 独立消费、泛型骨架、配置预览、打包、安装内容、专题编号与文档链接（源码、构建和安装目录）、目标实例校验与发布差分 |
| P6 | A61–A65 | 作者开发流程、绑定追踪、SDK 与版本工具、发布和测试矩阵 |

两个级别均执行全部已登记 ID。`--list` 和 JSON 报告中的 `backends` 表示该项检查针对的后端，包含生成、校验和预期失败的检查。是否编译、仿真及比较事件，可从每项的 `commands` 和 `metrics` 核实。

运行 `python3 regression/generator_components_v1.py --case A35` 检查缓存并发、失效与修复，换为 `--case A36` 复现未授权、超时和非法结果。A55 见[源码、构建与发布](#源码构建与发布)。早期环境、日志和性能数据见[预制件重构验收记录](../doc/component/refactor-status.md)。

| ID | lite 的主要检查 | full 增加的检查 |
| --- | --- | --- |
| B02、B03、A15、A43、A45 | StepCounter 的实现选择和共享 SV 去重、AsyncRelay 仿真、SimCounter 缺少 RTL 的诊断、组合环和独立发布检查。旧格式专项另跑三路异步端口仿真 | 逐项运行完整旧包夹具、发布检查和 200 万拍吞吐测试。A43 对照 VUL 和外部 SV 的 Tick 请求，检查回调时机及先读后写顺序 |
| A12、A13、A22–A24 | 共享 VUL 三路生成并比较签名，仿真验证行为。检查类型、端口与导出，嵌套传参和 128 项 RegFile 同时跑仿真和原生 RTL | 共享 VUL、用户类型增加两条 RTL 仿真，RegFile 增加 CIRCT RTL，导出与条件端口增加原生 RTL |
| A32 | ReductionTree 的 12 种配置对比生成的 VUL 仿真和生成的 SV 原生 RTL | 生成的 VUL 走两条 RTL 路径，生成的 SV 增加 CIRCT |
| A41 | FIFO 的 16 种配置比较 C++ 模型、共享 VUL 仿真和外部 SV 原生 RTL | 共享 VUL 走两条 RTL 路径，外部 SV 增加 CIRCT |
| A42、A44 | BankedMemory 和 DelayLine 三路逐拍比较，另跑动态计数器仿真和两种故障注入 | 增加动态计数器三路差分和长随机序列 |
| A52 | 检查泛型骨架、条件端口、握手、类型变化、动态接口特化和文件保护 | 同一工程实例化两种 FIFO 骨架配置，执行三路差分 |
| A54、A56 | FIFO 归档及随包测试，GeneratedCounter 的 CLI 差分和嵌套结构体 FIFO 发布差分均跑仿真与原生 RTL | CLI 差分使用 BankedMemory，发布差分增加 CIRCT |

A32、A41、A42、A44 在各自的 UTB 中用独立记分板检查行为，并对照各实现的 `EVENT` 序列。两个级别都保留定向边界。lite 使用一个种子和 48 拍随机段，full 使用三个连续种子，每组 1000 拍，每个配置只编译一次。full 还将 A32、A41、A42 的发布工程移到新目录独立检查。A44 在测试台中注入延迟和仲裁错误，必须命中首个偏差的周期、实例和端口。复现失败时用报告中的种子和 ID，独立命令会重新建立临时文件。

新增的作者工具验收归入 P6，保留原有 P0–P5 的编号。可用 `python3 regression/generator_components_v1.py --case A65` 单独执行矩阵测试。

| ID | lite 的主要检查 | full 增加的检查 |
| --- | --- | --- |
| [A61](tools/component_author.py) | 五种模板、接口继承、条件语法、共享与双实现骨架的检查、合并和冲突保护 | 自定义结构体与枚举的跨后端事件比较 |
| [A62](tools/component_bindings.py) | 只覆盖嵌套数组里的一个元素，检查调用点、坐标、表达式与导出值，运行 sim 和原生 RTL | CIRCT 实例覆盖与行为对齐 |
| [A63](tools/component_dev.py) | 清单未知字段、SDK 文本兼容、对象式接口与实现、结构体实参、条件端口、生成器回放、IDE 诊断与补全、迁移及兼容性 | 增加生成实现的 RTL 校验和版本兼容分支 |
| [A64](tools/component_workflow.py) | 归档摘要和缓存排除、分层状态、失败报告和工作目录、嵌套模型与行为源码行号 | 同一组发布和编译负例 |
| [A65](tools/component_workflow.py) | 配置优先级、保存表达式、单实例覆盖、跨种子复用编译、矩阵去重和失败归集 | [TaggedRegister](../example-component/TaggedRegister/README.md) 宽整数和结构体三路差分 |

A22 检查从测试入口开始多层传递表达式、布尔值、选项、局部类型和数组别名。A36 编译同一工程内多个配置生成的同名 C++ 模型及辅助文件。A56 对[嵌套结构体 FIFO](../example/component_v1/typed_fifo/Top.vul)运行发布差分，检查缺少目标实例会失败、CLI 覆盖后参数和布局与独立预览一致、生成器看到准确的类型表与目标。可通过 `python3 regression/generator_components_v1.py --case A56` 单独复现。

`regression.sh` 分别写入 `build/components-lite.json` 和 `build/components-full.json`，记录源码版本、后端、种子、命令、预期、退出码、用时、日志尾部及测量值。缺少所需工具时记录 BLOCKED，断言不符记录 FAIL，两者均返回非零。使用 `--no-circt` 只验证所选后端。独立驱动默认使用 `VUL_REGRESSION_JOBS` 的上限。`--jobs` 或 `VUL_COMPONENT_JOBS` 只能调低组件并发，整组运行时还受分配给组件的作业数限制。单作业模式下 A35 的两次缓存访问和 A65 的矩阵任务依次执行。测量时间时可单独运行 A45，避免与其它编译任务争用 CPU。若已准备一个同机编译、含 `build/vulsimgen` 的基线源码目录，可用 `python3 regression/tools/compare_component_sim.py 基线源码目录` 交替运行基线和本版本，比较吞吐与机器码摘要。

## 3. 查看结果与复现

- `lite` 按 Python 脚本和工程后端分别计数。未设置 `MAKEFLAGS` 时，短仿真的 Verilator 模型和运行库使用 `OPT_FAST=-O0 OPT_GLOBAL=-O0`。每项的命令和输出保存在 `build/regression/lite/<名称>.log`，例如 `build/regression/lite/maps_mp-rtl.log`。
- `full` 同时汇总独立任务数与通过的 Python 脚本和工程数。工程的全部选中后端成功才算通过。Python 日志保存在 `build/regression/full/`，工程日志保存在 `build/<工程名>-<后端>.log`。

测试失败后脚本会继续执行其余项目，最后汇总失败项并返回非零值。两个级别共用工程输出目录，请依次运行。要进一步验证某个工程的行为，可在 `lite` 结束后直接运行生成的脚本，例如 `build/maps_mp-rtl/run.sh`。

例如，构建后只复现冒烟工程的原生 RTL 测试，可以执行以下命令。

```bash
build/vulrtlgen -m regression/smoke/Main.utb -f -o build/check-smoke
build/check-smoke/run.sh
VUL_REGRESSION_LEVEL=full build/check-smoke/run.sh
```

第一遍运行短序列，第二遍增加随机存储访问和整数穷举。若要复现 CIRCT 路径，在生成命令中加入 `--circt`。若要复现 C++ 仿真，改用 `build/vulsimgen`。

新增专项时，将 Python 入口放在本目录，或在新建的一级子目录中提供 `Main.utb`。共享辅助代码放在 [tools/](tools/)，避免被当作独立专项。失败必须返回非零退出码。需要缩减耗时配置的 Python 专项可检查 `VUL_REGRESSION_LEVEL=lite`，单独运行时默认保留完整检查。涉及 CIRCT 的 Python 测试应遵循 `VUL_REGRESSION_CIRCT=0`。新增原语时，也请在冒烟工程中补充能区分关键配置的短序列和期望值。

### 流水线诊断与 RTL 兼容性

`lite` 与 `full` 均自动运行下列专项。也可在主项目构建后从仓库根目录单独运行。

```bash
python3 regression/generator_pipeline_debug.py
python3 regression/generator_pipeline_rtl_fixes.py
python3 regression/generator_release.py
```

第一个专项核对调度说明、按调用点统计的停顿、异名回调、拒绝握手、只读查询顺序、错误日志及改变输入后的回放。第二个专项覆盖嵌套寄存器索引、连续 case 标签、SystemVerilog 名称冲突和源码映射。第三个专项包含发布 RTL 检查与跨阶段错误定位。互斥请求和局部常量的正负例在 `generator_staged_pipeline.py` 中。详见[调试手册](../doc/userguide/9-debugging.md)。
