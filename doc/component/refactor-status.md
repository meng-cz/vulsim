# 预制件重构验收记录

本文保留 2026 年 12 月的验收环境、命令和结果。当前工作流以[预制件手册](../userguide/10-components.md)和[回归说明](../../regression/README.md)为准。

## 验收结论

两个回归级别都覆盖 P0 至 P6 的 37 项预制件验收。下文各阶段列出完整检查范围。[逐项结果](acceptance.json) 保存各级的后端、状态、命令数、负例数和周期矩阵，以及 full 的缓存统计。生成命令和原始日志位置见[回归结果及复现](#回归结果及复现)。

下文并发参数记录验收当时的显式设置。

## P0 基线

2026-12-22，HEAD 2ec5dc7fd8f161b330cbf70b7eff8d0584fceae9。初始工作树仅有未跟踪的设计文档。子模块 rtlzz cdde9d4、fase-rv64 1adee4a、rvcorevul 70a4a61。Linux x86_64，32 个逻辑处理器，GCC 11.4，CMake 3.22.1，Ninja 1.10.1，LLVM/Clang 18.1.8，Verilator 5.040，circt-opt LLVM 24.0.0git。

- `cmake -S . -B build -G Ninja && cmake --build build -j 16` 用时 20.51 秒，沿用工程默认选项。
- `VUL_REGRESSION_JOBS=10 bash regression.sh lite` 覆盖三个后端，88/88 通过，59.5 秒。
- `python3 regression/generator_components_v1.py --phase P0 --report build/components-p0.json` 通过 B01–B04。OffsetRelay 输出 15 26 15 26，StepCounter 三组 STEP / DELTA 分别为 0/0、1/2、2/4，AsyncRelay 时钟域测试和 SimCounter 的 RTL 负例通过。另检查错误归档、优先级和未使用组件。
- B02 基准使用三组不同配置的计数器和一个 Top，200 万拍，仅最后一次回调打印，g++ -O2 -g，计入进程启动，三次取中位数。基线生成 34 个文件，生成 13.79 ms，编译 1.50 秒，约 3.61 亿拍/秒。短程序受 CPU 调频和调度影响，数字仅供同机比较。

## P1 统一展开和后端分派

对应 G1、G3、G5、G8。工程和作者工具分别从 `src/vulcpp/project_parser.cpp`、`tools/vulcomp-core.cpp` 进入 `src/elaboration/session.cpp`。公开规格按声明来源、依赖闭包、规范实参、布局和异步绑定区分。会话内用 SpecId 与 DefinitionId 连接实现与静态实例。相同数组配置可复用尚未接线的静态声明，保留独立路径、子节点与状态。只有外部 SV 跳过 VUL 综合。

| ID | 核查结果 |
| --- | --- |
| A11 | 缺失私有模块或公开头失败。发布 RTL 内联指定子目录的 ROM，忽略同名的浅层数据。 |
| A12 | 普通模块与共享包都有有效规格和定义，两个等价实例复用定义，各后端公开签名一致。 |
| A13 | 仅交付 VUL 的 Shared 组件进入仿真、原生和 CIRCT 综合。两个实例分别存取 12 和 37，求和为 49。 |
| A14 | 不同实现的同名私有模块和初始化资源相互隔离。 |
| A15 | 旧式共享 SV 编译单元去重，检查实现种类分派及参数化实例。 |

阶段复现用 `python3 regression/generator_components_v1.py --phase P1 --report build/components-p1.json`。新旧格式共享分派。旧式清单仍保留自动发现、同名参数映射及原有诊断。

## P2 泛型、约束、布局和导出

对应 G2、G3、G5。`src/types/` 和 `src/vulcpp/` 将泛型解析接入原有宏式声明及常量求值。调用方先解析实参，使用方未覆盖的默认值按依赖求值。解析器检查未启用分支的声明语法，内部 C++ 只编译启用的行为。原有整数参数通过绑定结果继续供资源和后端使用。

| ID | 核查结果 |
| --- | --- |
| A21 | int、bool、TYPE、OPTION 的覆盖、惰性求值、选项范围、只读派生项和错误种类符合预期。 |
| A22 | 37 位数据、父局部结构体、枚举编码、别名与多维数组跨边界往返，同宽异名结构体被拒绝。枚举用显式整数转换检查编码。包含从测试入口到多级子模块的值、布尔、选项、局部结构体和数组别名转发。 |
| A23 | RegFile 深度 128，8 读 4 写，地址为 7 位。标量、一元素数组和二维数组保留各自形状。 |
| A24 | 可选服务与连接在相同条件下启用。检查 COORD、部分绑定、TYPEOF、VALUEOF、未启用服务与导出依赖环。 |
| A25 | 零深度、零 Bank、非法派生运算、维度溢出、类型和约束失败在生成前报告。 |
| A26 | 预览列出未推断的类型和宽度，正式展开拒绝无来源端口。两个异步实例分别绑定 16 位单通道、37 位双通道并独立分组。 |

执行入口为 `regression/tools/component_generics.py`，可逐项用 `--case A21` 到 `--case A26` 重跑。

## P3 生成协议、依赖与缓存

对应 G3、G4、G5。`src/component/package.cpp` 按包别名和固定版本解析依赖。`src/component/generator*.cpp` 负责目标选择、授权、调用和缓存。`sdk/vulcomp_sdk.py` 与[文件协议](protocol-v1.md) 提供外部边界。为避免短后缀碰撞，生成 SV 名称直接使用完整内容键。脚本需明确授权，测试命令只为随库三个生成式案例的固定内容摘要登记自测授权。独立工作目录不提供操作系统沙箱。

| ID | 核查结果 |
| --- | --- |
| A31 | 静态接口预览不启动脚本。动态接口先 describe，冻结后才 generate。冷构建的临时源码和动态接口保留调试副本。 |
| A32 | ReductionTree 覆盖 1、3、16、32 路与延迟 0、2、3。输出分别为 16、18、20、21 位。生成 VUL 和专用 SV 均与记分板一致。 |
| A33 | 嵌套依赖与两个私有 Entry 共存。缺包、版本冲突、递归、外部符号重名被拒绝。 |
| A34 | 1024 个相同叶实例加 Top 产生两份规格。单后端冷构建 generate 一次，热构建零次，两个配置各一次。 |
| A35 | 单独修改 SDK 的 VUL 渲染模块会使缓存失效，相同源码的迁移副本可复用缓存。脚本、类型布局、目标、资源及依赖变更也会使缓存失效。并发产生一致产物，损坏条目自动重建。 |
| A36 | 未授权、超时、进程错误、路径越界、协议或接口伪造、损坏结果、SV 方向或维度错误及 C++ 方法不匹配均被拒绝。同名生成模型的多配置工程编译运行通过，热缓存无需重复生成。 |

执行入口为 `regression/tools/component_providers.py` 和 `component_cycles.py`。归档和生成代码经过与目录包相同的前端及后端检查。持久缓存采用本地按键加锁、内容复核和同文件系统原子发布。无法固定外部依赖时用 `"cache":false`。

## P4 异构实现和周期验证

对应 G4、G6、G8。`src/elaboration/external.cpp` 生成模型成员与静态调用，`sv.cpp` 用实际参数和端口映射检查 SV，`dependencies.cpp` 沿具体实例和端口槽位检查组合环。行为模型声明已提交状态，查询和就绪判断在只读模型上执行。联合仲裁通过显式 cycle 事务一次收集所有输入。分开调用 enq 和 deq 有调用顺序，满队同拍替换使用 cycle。

| ID | 核查结果 |
| --- | --- |
| A41 | FIFO 的 4 个深度 × 2 个 flush 配置 × 2 种模式通过共享 VUL、C++ 模型和手写 SV 对照。复位、清空、空满、旁路、背压和同拍替换均有定向刺激。 |
| A42 | BankedMemory 覆盖 2048 × 512 位、8 Bank、4R2W、两拍读延迟。轮询授权、跨 Bank 并发、同址写优先、返回标签和全宽数据一致。 |
| A43 | 检查缺失摘要、隐藏回调、跨实例调用环及双时钟传输、停钟和复位。 |
| A44 | DelayLine 各实例与动态计数器逐拍匹配。记分板对故意延迟一拍的响应在第 18 拍定位到 top.memory.responses[0]，对错误仲裁在第 17 拍定位到 top.memory.issue。 |
| A45 | 移走开发包后发布工程可独立通过 Verilator 检查。比较原生仿真吞吐与生成代码。 |

两级都用独立记分板验证定向序列和随机输入，并在同一输入下逐条比较 `EVENT`。lite 使用种子 37 和 48 个随机有效沿。full 使用 37、38、39 三个种子，每组 1000 个随机有效沿。下表给出每个种子、每条实现路径的事件数。

| 验收项 | lite 检查路径 | lite 事件数 | full 增加的路径 | full 事件数 |
| --- | --- | ---: | --- | ---: |
| A32 ReductionTree | 12 种配置，生成 VUL 仿真、生成 SV 原生 RTL | 708 | 生成 VUL 的原生及 CIRCT RTL、生成 SV 的 CIRCT RTL | 12132 |
| A41 FIFO | 16 种配置，C++ 模型、共享 VUL 仿真、外部 SV 原生 RTL | 2176 | 共享 VUL 的原生及 CIRCT RTL、外部 SV 的 CIRCT RTL | 17408 |
| A42 BankedMemory | 仿真、原生 RTL、CIRCT RTL | 650 | 相同三路 | 5410 |
| A44 DelayLine | 仿真、原生 RTL、CIRCT RTL | 48 | 相同三路 | 1000 |

A44 还用种子 37 运行 GeneratedCounter，lite 仿真 112 条事件，full 三路差分 2016 条事件。以上记录来自 `regression/tools/component_cycles.py`，比较按逻辑路径和有效负载执行。范围检查和有限刺激覆盖不构成形式化等价证明。

## P5 作者与使用者工具

对应 G1、G3、G7、G8。Python 命令行 `tools/vulcomp` 处理文件操作与测试流程，原生 `tools/vulcomp-core.cpp` 和生成器复用同一构建会话。独立 C++ 模型在 validate 和 generate 时还会编译实际适配器以检查签名。[终端向导](../userguide/components/05-stubs.md#4-用终端向导创建模板)现由 `vulcomp new --interactive` 启动。使用说明见[接口与打包](../userguide/components/07-packages.md)、[空工程教程](../userguide/components/01-examples.md)和[协议](protocol-v1.md)。

| ID | 核查结果 |
| --- | --- |
| A51 | 新项目仅通过库目录和 CHILD_INSTANCE 消费已归档的 Shared，生成两后端工程并运行。调试映射仍可定位解包源码副本。 |
| A52 | new 生成可用工程，泛型 stub 对多配置、可选端口和数组复用行为文件与参数化 SV，重复执行保留文件。动态 describe 授权后按指定配置生成，两侧验证通过，其他参数被拒绝。修改公开签名后 validate 定位接口不一致。 |
| A53 | list、info、configure、inspect、validate、explain 对参数来源、派生值、容量、规则和排除原因给出一致结果。 |
| A54 | pack、unpack、generate、test、diff 在独立临时目录执行。目录和归档的语义键一致，可追溯依赖版本及摘要。 |
| A55 | 安装目录中可调用 CLI 并列出参考库，验证 SDK、协议、手册、索引与两级回归。 |
| A56 | 未实例化的目标包触发 E_BIND。发布差分验证参数覆盖、75 位嵌套结构体、表达式依赖、类型表、生成式模型与手写 SV 的 10 条事件。 |

本轮额外用安装目录的工具检查 75 位 FIFO。使用 `TYPEOF`、`VALUEOF` 从同级实例读取结构体、深度计算量和布尔开关，三个后端各得到相同的 8 条事件。使用 `LANES + bitwidth(T)/25` 时得到 5 项容量、10 条事件。将发布测试和单独发布输出的 SystemVerilog 逐文件比较，原生和 CIRCT 各 9 个文件。统一注释中的临时路径后内容一致，实例报告相同，独立发布未附带运行脚本。

另从 `build/install` 实际运行作者教程。新建的 Shift 归档通过自测，解包后仿真与两条 RTL 各输出相同的 10 条事件。FIFO 默认自测、AsyncRelay 接口检查与生成式 SV 导出通过。

## P6 作者工作流验收

本节沿用原有验收编号，把作者体验优化的 P0 至 P6 合并到五项新用例中。复现命令见[开发工作流](../userguide/components/04-workflow.md)、[绑定追踪](../userguide/components/03-bindings.md)及[开发工具](../userguide/components/08-dev.md)。

| ID | 核查内容 |
| --- | --- |
| A61 | 五种新建模板，继承签名、握手与条件分支，骨架基线、增量合并、冲突和用户文件保护。 |
| A62 | 在数组中只修改一个实例，验证坐标、别名、声明位置、依赖、被覆盖绑定和类型导出在预览与实际工程中一致。 |
| A63 | 用 `VulInterface` 与 `VulModule` 生成动态接口和行为，覆盖 75 位结构体、握手和条件端口。另验证旧式文本、独立回放、缓存命中后留存请求、清单字段建议、IDE 诊断和补全、迁移和兼容性。 |
| A64 | 打包与缓存排除、内容摘要复核、目标矛盾、失效测试入口、递归模型检查、行为编译报错行号、失败日志与生成请求。 |
| A65 | 保存表达式、配置与实例覆盖、归档头文件、跨类型矩阵、失败归集、按种子复用编译、UTB 行号。 |

另在仓库外用安装目录里的 `new --template generator` 创建 PacketStage，传入用户定义的 75 位 DispatchOp，三个后端通过 12 拍差分。GeneratedCounter 用 `LOOKAHEAD=1+2` 预览得到三个预测查询，随包测试在三个后端通过 40 个事件的比较。

额外从安装目录创建 Stage，以 137 位数据运行仿真，再以 37 位数据执行三个后端的 12 拍差分。验证归档后，在发布目标比较 3 拍。TaggedRegister 使用外部配置和 75 位用户结构体对归档执行编译检查，随后从归档读取矩阵验证两种数据类型。

## 回归结果及复现

2026-12-22 在 P0 的源码基线上使用本次未提交的工作树。沿用 P0 的工具链和三个后端。构建增加 OpenSSL Crypto 开发包，模型校验使用 g++，SV 检查使用 Verilator 的 JSON 或 XML 展开结果。未修改三个子项目的提交。

```bash
cmake -S . -B build -G Ninja
cmake --build build -j16
VUL_REGRESSION_JOBS=10 VUL_COMPONENT_JOBS=7 bash regression.sh lite
VUL_REGRESSION_JOBS=10 VUL_COMPONENT_JOBS=7 bash regression.sh full
python3 regression/generator_components_v1.py --list
python3 regression/generator_components_v1.py --case A42 --seed 37
```

三后端均启用，23 个 Python 专项和 22 个工程共 45 项。每个工程按三条后端路径分别计数，合计 89 个任务。以下为上述固定并发命令的结果。用时取回归驱动输出，未计入前置 CMake 配置和构建。

| 级别 | 全仓任务 | 用时 | 预制件专项验收 | 专项命令数 | 其中预期失败 |
| --- | ---: | ---: | ---: | ---: | ---: |
| lite | 89/89 | 58.4 秒 | 37/37 | 400 | 161 |
| full | 89/89 | 165.4 秒 | 37/37 | 549 | 186 |

- 两级均包含 B01–B04、A11–A15、A21–A26、A31–A36、A41–A45、A51–A56、A61–A65，无 FAIL、BLOCKED 或 SKIP。完整命令、退出码、预期、日志尾部与统计分别在 `build/components-lite.json`、`build/components-full.json`。任务日志位于 `build/regression/lite/`、`build/regression/full/` 和 `build/<工程>-<后端>.log`。通过 `--case` 可重新构造单个临时工程。
- 同机以 10 个外层任务复测 P0 提交 `2ec5dc7`，原有 88 个任务通过，用时 60.5 秒。新增 37 项验收后，调整前用时 80.2 秒。将重复的旧包测试、吞吐基准和部分实现与后端的组合留到 full 后，结合调度和编译优化，lite 用时减少了 21.8 秒。lite 优先启动较长的任务，未指定 `MAKEFLAGS` 时以 `-O0` 编译 Verilator 模型与运行库。full 保留原编译选项，逐项核对的后端、命令数与预期结果均与调整前一致。
- 按本机默认并发度复测 `bash regression.sh lite`，外层 12 个任务，新专项内部 4 个进程。基线和当前版本都使用独立的已构建目录，依次运行，三轮均通过。基线用时 55.8、57.3、57.6 秒，当前用时 55.0、55.6、55.0 秒，中位数从 57.3 秒降至 55.0 秒，约减少 4.0%。这些结果用于同机比较，其他机器的编译器、并发度与负载会影响耗时。
- 另以 `VUL_REGRESSION_LEVEL=lite VUL_REGRESSION_CIRCT=0` 单独执行预制件专项，37/37 通过，共 395 条命令。该轮仅覆盖仿真和原生 RTL，未计入上述三后端耗时。
- 早期整合中发现的接口别名、异步端口诊断、参数覆盖后的 SV 位宽和旧清单符号冲突已修复。旧包中的外部模块名要在仿真父节点接入且具体类名确定后检查。对于参数化 SV，工具按实例展开后的端口检查，避免查询默认参数宽度。

## 性能对照

在同一机器从原始提交另建工具目录，比较 StepCounter 的生成、编译和运行。下面的命令只提取本次测量所需的基线文件，rtlzz 复用相同的子模块版本。

```bash
ref=$(mktemp -d)
git archive 2ec5dc7 CMakeLists.txt cmake src third_party tools config vullib example example-component | tar -x -C "$ref"
ln -s "$PWD/rtlzz" "$ref/rtlzz"
cmake -S "$ref" -B "$ref/build" -G Ninja
cmake --build "$ref/build" --target vulsimgen -j12
python3 regression/tools/compare_component_sim.py "$ref"
```

本轮修复后，对基线与工作树各生成 9 次并取中位数，分别编译一次，再交替运行各 31 次并取中位数。每次 200 万拍，包含进程启动。

| 工程 | 生成文件 | 生成时间 | 编译时间 | 吞吐量 |
| --- | ---: | ---: | ---: | ---: |
| 基线 2ec5dc7 | 34 | 12.133 ms | 1.539 s | 3.55 亿拍/秒 |
| 本次实现 | 35 | 17.206 ms | 1.500 s | 3.56 亿拍/秒 |

多出的文件为 `components.lock.json`。本次构建增加内容摘要、布局计算和规格冻结，生成时间增加 5.073 ms。用 `objcopy` 提取两份可执行文件的 `.text`，SHA-256 都为 `0d16ad9dc3afd561c264f642474168f76fbe836665ed1761353fcab1d3c0ed7d`。该原生用例的指令相同。短程序的吞吐波动受进程启动和系统负载影响，不能据此推断其它设计的提速幅度。
