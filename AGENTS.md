# 泺源 VUL 工具链

本文件适用于主仓库。命令从主仓库根目录执行。先读 [README.md](README.md) 了解项目、依赖和示例，再用 [index.ai.md](index.ai.md) 按功能定位主仓库的生产源码、关键符号和调用关系。回归入口见[回归说明](regression/README.md)。

## 仓库边界

| 目录 | 在工具链中的职责 | 工作指引 |
| --- | --- | --- |
| `rtlzz/` | 将生成的 VULC++ 组合逻辑编译为 SystemVerilog，主项目 CMake 直接引用它 | [RTLzz](rtlzz/AGENTS.md) |
| `rvcorevul/` | 用 VUL 实现的 RV64GC 顺序核、乱序核和缓存系统 | [RVCoreVUL](rvcorevul/AGENTS.md) |
| `fase-rv64/` | RV64 系统调用模拟、仿真预制件及与 CPU 的联调 | [FASE](fase-rv64/AGENTS.md) |

这些目录和 `vulcomponents/` 都是独立 Git 子模块。进入子模块时按其本地说明构建和测试。用 `git submodule status` 查看检出版本，用 `git -C rtlzz status --short` 等命令查看子模块内的修改。主仓库只记录子模块提交号。主项目随附的预制件示例在 `example-component/`。

## 从改动定位源码

两种生成器共用工程解析、类型绑定、实例展开和调度。遇到仿真与 RTL 不一致时，先用同一个 `.utb` 对比首个分歧周期的输入、握手、响应和提交状态，再定位对应阶段。

| 任务 | 优先检查 |
| --- | --- |
| 工程、声明和语法 | `src/vulcpp/project_parser.cpp` 组织工程。源码扫描在 `src/cppparse/`，参数规则在 `src/vulcpp/declaration_args.cpp`，模块和测试台各有解析器与处理函数。 |
| 泛型和预制件 | `src/types/` 绑定参数和类型。`src/elaboration/session.cpp` 的 `BuildSession` 展开实例并选择实现。`src/component/` 处理清单、归档和生成器。`tools/vulcomp`、`tools/vulcomp-core.cpp` 与 `sdk/` 提供作者工具。创建向导见 `tools/vulcomp_wizard.py`，草稿与模板生成见 `tools/vulcomp_new.py`。 |
| 连接、时钟和调度 | `src/instance_graph.cpp` 与 `src/port_shape.cpp` 展开实例和端口。`src/module/` 处理静态化、流水线与时钟。`scheduling.cpp` 划分时钟域，`scheduling_calls.cpp` 分析调用和回调，`scheduling_order.cpp` 决定更新顺序。`src/validate.cpp` 检查工程。 |
| C++ 仿真和调试 | 从 `tools/vulsimgen.cpp` 进入 `src/simgen/`。追踪和断点规则在 `src/trace.cpp`、`src/breakpoint.hpp`，波形运行库在 `vullib/runtime/`。 |
| RTL 和 Verilator | 从 `tools/vulrtlgen.cpp` 进入 `src/rtlgen/`。`src/apiinline/` 展开硬件 API，`src/rtlgen_rtlzz.cpp` 和 `src/rtlzz_bridge.cpp` 对接 RTLzz。流水线延迟配置为 `config/pipeline-delays.json`。 |

## 实现约定

- 写 VUL 前查 [规则速查](doc/userguide/llm_rulelist.md) 和 [声明参数表](doc/userguide/0-declarations.md)。共享声明放在 `header.uh` 或 `header/*.uh`，模块放在同名 `.vul`，测试台用 `.utb`。最小完整示例见 [prodcon](example/prodcon/Main.utb)。
- 更改声明时一起核对实际解析器、编辑器用的 `vullib/defhelper.hpp`、参数表和正反例。更改预制件协议时对照 [组件手册](doc/userguide/10-components.md)、`doc/component/` 下的 schema、SDK 与示例清单。
- 保持三条路径的周期语义一致。`setnext` 的结果在提交后可见。普通服务可立即返回，Tick 和流水线触发的测试台回调在 `sim_execute()` 中按调用顺序处理。外部 SV 组件通过 `dependencies.calls` 描述调用关系，详见 [后端实现](doc/userguide/components/06-implementations.md)。
- 修改运行库时核对 `src/vullib.hpp` 的输出清单和 `cmake/copy_vullib.cmake`。C++ 头文件保留子目录，仿真入口 `main.cpp` 和独立运行库 `.sv` 复制到生成目录根部。重新构建时，`cmake/stage_assets.cmake` 按文件依赖增量更新 `build/` 与 `build/install/` 下的副本。

## 构建与冒烟测试

Linux 构建使用 CMake 3.20+、C++20、LLVM/Clang 18、OpenSSL、libxml2 和 Python 3.10+。仅 `build/vulcomp new --interactive` 需要交互式终端和 Python 的 `curses` 模块。RTL 仿真还需要 Verilator 和 make，CIRCT 路径需要 PATH 中的 `circt-opt`。新克隆的仓库可用 `git submodule update --init --recursive` 初始化子模块。

```bash
cmake -S . -B build
cmake --build build --parallel 8
build/vulcomp inspect FIFO -C example-component --param DEPTH=16 --json
```

用同一个冒烟工程核对三个后端。生成器的 `-f` 会清空输出目录，复现时使用独立目录。

```bash
work=$(mktemp -d)
build/vulsimgen -m regression/smoke/Main.utb -o "$work/sim" && "$work/sim/run.sh"
build/vulrtlgen -m regression/smoke/Main.utb -o "$work/rtl" && "$work/rtl/run.sh"
build/vulrtlgen --circt -m regression/smoke/Main.utb -o "$work/circt" && "$work/circt/run.sh"
```

## 回归与诊断

按 [回归说明](regression/README.md) 在开发改动后运行 `bash regression.sh lite`，版本提交前运行 `bash regression.sh full`。脚本会自动构建。构建与测试的并发上限由 `VUL_REGRESSION_JOBS` 控制，未显式设置时固定为 4。按需指定正整数，例如 `VUL_REGRESSION_JOBS=2 bash regression.sh full`。主仓库和 RTLzz 的各组回归必须依次运行。第二次启动会在构建前报错退出。缺少 CIRCT 时可追加 `--no-circt`，报告结果时说明跳过的路径。

- 定向复现可在构建后运行 `python3 regression/generator_components_v1.py --case A43` 检查外部组件回调，或用 `VUL_REGRESSION_LEVEL=full python3 regression/generator_trace.py` 检查波形和断点。
- 回归自动收集 `regression/*.py` 与 `regression/*/Main.utb`。新增原语时给 `regression/smoke/` 增加短序列与预期值。运行库专项在 `regression/vullib.py` 和 `regression/vullib/`。
- `lite` 日志在 `build/regression/lite/`。`full` 的工程日志在 `build/<工程名>-<后端>.log`。Python 专项日志写入 `build/regression/full/`。组件报告在 `build/components-{lite,full}.json`，可按用例编号和种子复现。
