# 05 入口、展开与生成

[目录](README.md) · [上一章](04-validation.md) · [下一章](06-example.md)

一个设计可以用不同的入口生成多个目标。比如，保存带测试台的入口用于日常仿真，发布硬件时用 `BuildOptions::entry` 临时指定纯硬件顶层。两次调用共享可编辑设计，各自进行语义检查和展开。

## 从哪里取得设计

| 输入 | 操作 | 注意事项 |
| --- | --- | --- |
| 空工程或已有设计副本 | 创建 `vulir::Project`，用 [AddUnit、AddNode 或 ReplaceDesign](03-operations.md) 装入设计 | 可直接使用内存接口，无需源文件。 |
| 一个 VulCPP 工程 | [vulcpp::readProject(project_dir, top_file_path, main_file_path, search)](../../src/vulcpp/project_parser.hpp) | `search` 可省略。装入头文件、顶层和可选测试台，设置模块查找器，加载后清空编辑历史。 |
| 单个文件 | [vulcpp::readUnit(design, name, path, role)](../../src/vulcpp/reader.hpp) | 追加到 `Design` 并检查单元内部结构。继续追加可能使上一次返回的引用失效。跨单元依赖和入口需要在完整设计中设置。 |

从文本工程得到的 `Project` 可能只装入了部分模块。`GetDesign` 只复制当前文档和环境。若要把设计转给另一个工程，需要一并配置查找器，或将所需单元全部加入文档。

## 选择入口与目标

| 调用 | 入口选择 | 结果 |
| --- | --- | --- |
| `p.execute(SelectTop{"Counter", "bench"})` | 将模块名与测试台单元 ID 写入工程，可撤销。 | `OperationResult` |
| `p.analyze(options)` | 采用本次入口和目标，执行语义检查与实例展开。 | `Analysis` |
| `p.simgen(options)` | 固定使用仿真后端，要求指定测试台。 | `GeneratedFiles` |
| `p.rtlgen(options)` | 固定使用 RTL 后端，支持纯硬件入口或带测试台的入口。 | `GeneratedFiles` |

后三个调用都可省略 `options`。传入 `options.entry = Entry{"Counter"}` 会替换**本次调用的整个入口**，包括去掉已保存的测试台。`p.document().entry` 保持不变。该覆盖也适用于带选项的语法和语义检查。

`analyze` 和 `assess` 默认在入口带测试台时选择 `VulComponentBackend::Simulation`，否则选择 `VulComponentBackend::RTL`。可设置 `options.backend` 指定目标，例如在生成前检查带测试台的 RTL 工程。`simgen` 和 `rtlgen` 始终使用函数名对应的后端。

## 顶层实参

`options.topActuals = {{"WIDTH", "int", "13"}};` 适用于纯硬件和带测试台的入口。支持 `int`、`bool`、`type` 和 `option`。请求与测试台分别在调用方作用域求值。同名实参的类别和规范值必须一致，模块默认值仅在两侧都省略时使用。`analysis.actuals.at("WIDTH")` 提供 `form`、`value`、`request`、`harness` 和 `isDefault()`。同值的两个来源可以同时为真。请求不写回文档和历史。

`analysis.view().json()` 返回独立视图中的只读 JSON 字符串。持有视图即可在原工程销毁后读取入口、实例路径、参数、端口、连接、时钟和调度。若只保留字符串，按值复制它。库默认不打印进度，按请求设置 `options.events` 和 `options.explain` 指向调用方管理的流。库的生成入口串行运行，CLI 的 `-j` 可以由单线程协调进程启动并行 RTL 任务。

## 依赖与可达性

[Core](../../src/vulir/project.cpp) 先检查完整文档，再根据入口绑定参数和展开实例。三个常见的依赖来源如下。

- **模块**。优先在文档中按模块名查找。缺失时使用 `p.setLookup(lookup)` 配置的 [UnitLookup](../../src/vulir/input.hpp)。回调按逻辑名返回 `optional<UnitView>`，Core 在下次调用前复制读取结果。自定义提供者需保证借用在复制结束前有效。`p.lookup()` 可读取当前回调。
- **头文件和预制件**。[头文件绑定](../../src/vulir/headers.cpp) 按依赖顺序进行，同一头文件先计算常量再求值类型。`options.imports` 提供组件和库，`options.packages` 提供包内单元读取器。可用[预转换单元](13-staticizer.md#外部-cmake-工程)，或实现接收 [PackageRequest](../../src/component/package.hpp) 的回调，按逻辑路径、角色、实现和请求键返回 `Design`。文档中的 `component` 和 `library` 槽必须与 `imports.slots` 的名称和种类匹配。
- **ROM 资源**。即使 ROM 位于未选中的分支，语法检查也要求 `attrs["init"]` 指向已声明的 `asset` 槽。只有展开到该 ROM 时才需要 `Environment.assets` 提供实际绑定。原生 VULIR 的路径相对工程目录精确读取。文本导入的裸文件名允许在工程目录递归发现，显式带目录的路径不回退。包内相对路径按所选实现或私有模块所在目录解析。绑定的字节同时供文件复制与发布 RTL 初始化使用。相同输出名对应不同内容会报错。

Core 先选择 `VERSION`，再在特化时计算 `WHEN`。特化生成 `VulBoundModule`，随后创建静态实例。未选中的版本和分支不贡献实例，编辑操作仍作用于原始声明树。

`Analysis` 包含[本次状态](04-validation.md)、静态工程 `project` 以及 `reachable` 和 `unreachable`。这两份列表按文档顺序列出模块单元 **ID**，只统计文档中的模块。启用 `require_reachable` 后，首个不可达模块会触发 `IR_UNREACHABLE`，两份列表仍可读取。

## 配置生成器

[BuildOptions](../../src/vulir/project.hpp) 继承 [EmitOptions](../../src/vulir/emit_options.hpp)。以下选项均作用于单次调用。[独立捕获](13-staticizer.md#外部-cmake-工程)也使用这些选项。

| 选项 | 缺省值 | 用途 |
| --- | --- | --- |
| `entry`、`backend` | 未指定 | 覆盖入口和分析目标，选择规则见上文。 |
| `imports`、`packages` | 空 | 预制件解析上下文和读取器。目标的厂商、系列来自 `imports.target`。 |
| `require_reachable`、`explain` | `false`、`nullptr` | 严格检查所有模块是否可达，或指定输出流接收调度说明。 |
| `library`、`config_dir` | `"vullib"`、`"config"` | 运行库与配置目录。RTL 读取其中的 `pipeline-delays.json`。工作目录不在仓库根时可显式给定路径。 |
| `program` | `"Main"` | 仿真程序的相对路径。允许子目录，脚本会创建缺少的目录。目标与生成文件或内部构建缓存冲突会返回 `IR_IO`。 |
| `trace_file`、`trace_line` | 空字符串 | 仿真追踪匹配文件或逗号分隔的匹配项。 |
| `break_file`、`break_line`、`break_cycles` | 空字符串、空字符串、`64` | 仿真断点文件、断点描述及历史周期数。使用断点时需开启追踪，历史周期数必须大于零。 |
| `release`、`test_driver` | 均为 `false` | 发布模式和 RTL 测试驱动。普通构建带测试台时自动打开驱动，发布构建需要显式开启并提供测试台。 |
| `circt`、`processes` | `false`、`1` | RTL 默认使用原生路线，启用 CIRCT 时需要 `circt-opt`。RTL 生成进程数必须为正。 |
| `journal` | `false` | 启用事务记录支持。RTL 路线要求有测试驱动。 |

追踪、断点和事务回放的规则见[调试手册](../userguide/9-debugging.md)。

## 读取返回文件

成功时 `GeneratedFiles.state` 为 `Buildable`。`files` 是从规范化相对路径到文件内容的 `std::map<string, string>`，`executables` 是需要可执行权限的路径集合。失败时两个容器均为空，先检查 `ok()` 再访问文件。

| 目标 | 常见文件 |
| --- | --- |
| C++ 仿真 | `main.cpp`、模块头文件、运行库、`build.sh` 和 `run.sh` |
| 纯硬件 RTL | `top.sv` 及子模块、资源文件 |
| 带测试驱动的普通 RTL | `sim/top.sv`、`VulTestMain.cpp`、Verilator 的 `run.sh` 等 |

写回磁盘时，为每个相对路径创建父目录，以二进制方式按完整长度写入内容，再恢复 `executables` 中各文件的执行权限。资源可能含有零字节。[生成回归](../../regression/vulir_generation.cpp) 的 `materialize` 演示了完整步骤。

[文件收集](../../src/vulir/delivery.cpp) 使用独立临时目录，复用命令行的生成流程。收集普通文件时会去掉编译器调试信息中的临时路径前缀。返回或异常退出时释放临时目录。设置 `VULCOMP_FAILURE_DIR` 时，[临时目录管理器](../../src/component/package.cpp) 会尝试保留副本。内存接口无需输出目录，命令行仍写到 `-o` 指定的路径。

[目录](README.md) · [上一章](04-validation.md) · [下一章](06-example.md)
