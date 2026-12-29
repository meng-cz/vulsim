# 泺源微架构建模与模拟平台

## 项目概述

泺源（LuoYuan）微架构建模与模拟平台，是一套用于处理器微架构建模、探索与调试的软件平台。基于新型高层芯片描述语言：可视化微架构语言（Visualized μarch Language，VUL）构建。

基于VUL，泺源平台为新型微架构设计者提供了：

1. 统一化的、结构化的通用微架构行为级设计描述
2. 周期精确的并行模拟，周期行为对齐到最终的RTL实现
3. 内置调试工具和性能统计工具
4. 自动化生成 RTL 代码

## 项目总架构

![项目总架构图](./doc/arch.png "项目总架构图")

## 项目地图

本项目为 Vul 的核心命令行工具链。相关项目目录如下：

| 组成部分 | 类型 | 职责 | 当前状态 | 入口 |
| --- | --- | --- | --- | --- |
| RTLZZ: VULC++-RTL编译器 | 子仓库 | 把VULC++描述的组合逻辑函数编译成verilog | 与主项目同步开发 | [RTLZZ](https://github.com/meng-cz/RTLzz) |
| VUL Tools VSCode 插件 | 独立子项目 | 用于可视化VUL开发的VSCode插件与工具包 | 开发中 | [VUL Tools](https://github.com/meng-cz/vultools) |
| 前端GUI（Demo）| 独立子项目 | 基于PYQT的VUL组件可视化工具Demo | 已停止 | [前端GUI（Demo）](https://github.com/meng-cz/VulSimGUI) |
| NullRVSim模拟器 | 独立子项目 | 基于VUL模拟代码架构的RISC-V微架构性能模拟器 | 开发中 | [NullRVSim](https://github.com/meng-cz/nullrvsim) |
| FASE-RV64系统调用仿真框架 | 独立子项目 | 为类RTL模拟提供微架构无关的多线程系统调用仿真支持 | 开发中 | [FASE-RV64](https://github.com/meng-cz/fase-rv64) |
| 案例项目：RISC-V TPU | 独立子项目 | 基于 VUL 原生设计实现的使用 RISC-V 指令扩展的可编程 TPU 计算核心 | 开发中 | [RISC-V TPU](https://github.com/meng-cz/oootpu-sim) |
| 案例项目：TCA-ADK | 独立子项目 | 张量计算适配评价框架，为后续张量加速器微架构探索与性能模拟提供算子分析和架构需求输入 | 开发中 | [TCA-ADK](https://gitee.com/wei-yanxuan/TCA-ADK) |
| 案例项目：3DCacheSim | 独立子项目 | 面向 Chiplet 多核处理器与 3D 堆叠缓存架构的系统级周期精确模拟框架 | 开发中 | [3DCacheSim](https://gitee.com/x1jia/large-cache-sched-sim) |

VULIDE、自动化测试、IP核库、更多示例项目等正在规划中。

## User Guide

- [1. VulCPP 简介（Get Started）](./doc/userguide/1-intro.md)
- [2. VulCPP header 常量与数据结构定义](./doc/userguide/2-header.md)
- [3. VulCPP 硬件模块定义](./doc/userguide/3-module.md) · [显式分级流水线](./doc/userguide/3-module.md#311-显式分级流水线-staged_pipeline) · [入口反压与重试示例](./example/staged_pipeline/README.md)
- [4. VulCPP Main 模块（Test Harness）定义](./doc/userguide/4-Main.md)
- [5. VulCPP 无符号任意宽度整数类型 Int](./doc/userguide/5-uint.md)
- [6. VulCPP 通用块内存组件 BRAM/ROM](./doc/userguide/6-bram.md)
- [7. VulCPP 通用队列组件 QUEUE](./doc/userguide/7-queue.md)
- [8. VulCPP 阵列化子实例](./doc/userguide/8-arrayization.md)
- [9. VulCPP 波形追踪与调试](./doc/userguide/9-debugging.md) · [流水线停顿分析](./doc/userguide/9-debugging.md#4-分级流水线的调度与停顿分析) · [事务记录与回放](./doc/userguide/9-debugging.md#5-跨后端逐事务核对和载荷回放)
- [10. 预制件简介与文档索引](./doc/userguide/10-components.md)
- [11. VulCPP 组相联集合与映射 SET / MAP / SYNCSET / SYNCMAP](./doc/userguide/11-map.md)
- [12. VulCPP 多端口双向链表 LINKEDLIST](./doc/userguide/12-linkedlist.md)
- [13. VulCPP 多端口优先队列与优先级映射 PRIORITYQUEUE / PRIORITYMAP](./doc/userguide/13-priorityqueue.md)
- [14. VulCPP 多端口编号池 IDPOOL](./doc/userguide/14-idpool.md)
- [15. 分频时钟、独立时钟域与 ASYNCQUEUE](./doc/userguide/15-asyncqueue.md) · [嵌套分频示例](./example/asyncqueue/Top.vul) · [独立时钟 CDC 示例](./example/cdc/Main.utb)

开发工具链或编辑器时，可查阅 [VULIR 工程接口](./doc/vulir/README.md)、[设计组件表](./doc/vulir/02-components.md)、[工程操作表](./doc/vulir/03-operations.md)和[声明交换格式](./doc/vulir/10-exchange.md)。

介绍PPT：[Vul（泺源）项目介绍与工作整理](./doc/LuoYuan20260708-FULL.pdf)

## 依赖

基于 CMake 构建系统，支持 Linux 平台，Windows 下仍需测试。可按需[独立构建前端](#独立转换-vulcpp)、[中间层和单个后端](doc/vulir/13-staticizer.md#三层构建)。默认完整构建依赖 CMake 3.20 及以上版本、C++20、LLVM/Clang 18、OpenSSL 和 libxml2 的开发包、Python 3.10 及以上版本。仅预制件终端向导需要 Python 的 `curses` 模块。

安装环境（以 Ubuntu / apt 工具为例，如果发行版仓库已经提供 LLVM 18）：

```bash
sudo apt update
sudo apt install git gcc g++ make cmake libxml2-dev libssl-dev python3 \
    llvm-18-dev clang-18 libclang-18-dev
```

如果当前 Ubuntu 版本默认仓库不提供 LLVM 18，可以参考 LLVM 官方 apt 源安装流程：

```bash
sudo apt update
sudo apt install wget gnupg software-properties-common
wget https://apt.llvm.org/llvm.sh
chmod +x llvm.sh
sudo ./llvm.sh 18
sudo apt install git gcc g++ make cmake libxml2-dev libssl-dev python3 llvm-18-dev clang-18 libclang-18-dev
```

安装后可检查版本：

```bash
llvm-config-18 --version
clang++-18 --version
```

### C++ 编译器路径

VUL 工具链自身的 CMake 构建沿用 CMake 的编译器选择规则。生成的 C++ 仿真、Verilator 模型和驱动、预制件模型检查、VULIR 驱动头预处理及回归脚本默认使用 `clang++-18`，不读取 `CXX` 来选择编译器。

如果 `clang++-18` 不在 `PATH` 中，请在运行工具或生成的脚本前指定安装路径。

```bash
export VUL_CXX="/opt/llvm-18/bin/clang++"
"$VUL_CXX" --version
```

**`VUL_CXX` 仅用于指定 Clang++ 18 的路径，不应换用其他编译器或其他版本。** 请填写单个可执行文件的路径，建议使用绝对路径。路径可以包含空格，请勿附加编译选项。未设置或留空时按 `PATH` 查找 `clang++-18`。找不到指定的编译器时会报错，不会自动改用其他编译器。

### 测试环境依赖

建议安装与 `lite` 和 `full` 回归基线一致的 **Verilator 5.020**。原生 RTL 和 CIRCT RTL 测试均需要 Verilator、Clang++ 18 和 make，Python 回归需要 Python 3。仅运行生成的 C++ 仿真时无需 Verilator。

如果 Ubuntu 软件源提供 5.020，可用包管理器安装：

```bash
sudo apt install python3 verilator
```

如果软件源提供其他版本，请按官方文档安装构建依赖，在 Verilator 源码仓库中执行 `git checkout v5.020` 后编译安装。[Verilator 官方源码编译安装指南](https://verilator.org/guide/latest/install.html#git-quick-install)

安装后运行 `verilator --version`，确认当前终端使用的是 5.020。

### CIRCT 后端依赖

在 RTL 生成时，可以选择 CIRCT 后端来获得更优化的 Verilog 输出。依赖 PATH 环境变量中的 `circt-opt` 可执行程序。可使用已有 CIRCT 安装；或下载官方的 [Release 二进制文件 版本号 >= 1.160.0](https://github.com/llvm/circt/releases)；从源码构建请参考 [CIRCT 官方构建说明](https://circt.llvm.org/docs/GettingStarted/)。将 CIRCT 可执行文件目录加入当前 shell 的 `PATH`，例如：

```bash
# 改成实际 CIRCT 构建目录；已安装的版本也可指向其安装前缀
export CIRCT_ROOT=/path/to/circt/build
export PATH="$CIRCT_ROOT/bin:$PATH"

command -v circt-opt
circt-opt --version
verilator --version
```

如需持久生效，可将上述环境设置加入自己的 shell 配置。

VULC++ 的 CIRCT 后端依赖部分 CIRCT pass，在使用不同的 CIRCT 版本时，运行下面这条命令检查相关 pass 是否可用：

```bash
circt-opt --help | grep -E -- 'comb-assume-two-valued|comb-int-range-narrowing|comb-overflow-annotating|comb-balance-mux|lower-seq-compreg-ce|lower-seq-to-sv|lower-comb|hw-legalize-modules|prettify-verilog|export-verilog' | wc -l
```

输出应为 10，表示所需 pass 都可用。

## 构建

### 独立转换 VulCPP

在主仓库根目录运行以下命令。独立前端只需 CMake 3.20 及以上版本、C++20 编译器和构建工具，使用仓库随附的 JSON 头文件，无需初始化子模块。

```bash
cmake -S . -B build-frontend -DVUL_BUILD_PROFILE=FRONTEND
cmake --build build-frontend --target vulcpp2ir --parallel 4
build-frontend/vulcpp2ir -m example/prodcon/Main.utb -o build-frontend/prodcon.vulir.json
build-frontend/vulcpp2ir --unit example/prodcon/Consumer.vul -o build-frontend/consumer.vulir.json
```

第一条转换命令导出工程内全部本地模块，第二条仅导出 Consumer。文件保留未求值的声明、代码、来源和外部引用。独立读取程序链接 `vulir_document` 即可。见[命令行、JSON Schema 和读回示例](doc/vulir/10-exchange.md)。只做内存编辑可选 `MODEL`，需要展开和重放可选 [`CORE`](doc/vulir/07-snapshot.md)。

### 独立生成 VULIR-Static

接上例，使用 `STATICIZER` 从 prodcon 的工程 Draft 生成仿真候选。中间层需要 LLVM/Clang 18、OpenSSL Crypto 和 libxml2 开发包，无需 VulCPP 解析器、生成后端或 RTLzz 源码。

```bash
cmake -S . -B build-mid -DVUL_BUILD_PROFILE=STATICIZER
cmake --build build-mid --target vulir2static --parallel 4
work=$(mktemp -d)
build-mid/vulir2static --ir build-frontend/prodcon.vulir.json --backend sim -o "$work/candidate"
```

成功输出 `Valid sim` 和候选 ID。将整个目录交给[对应路线的独立后端](doc/vulir/12-static.md#选择构建配置)，本例用 `STATIC_SIM`。正式发布用 FULL 的 `vulbuild --ir … --emit-static`，读回并试生成成功才达到 `Buildable`。

使用预制件时还需导出[包单元绑定](doc/vulir/13-staticizer.md#导出工程与-fifo-接口)。动态接口和生成实现可用 [`--export-missing-unit DIR`](doc/vulir/13-staticizer.md#动态接口和生成实现) 逐次取得缺失单元，再交给前端转换。测试驱动有条件包含时，请核对[私有头的查找和显式封存](doc/vulir/12-static.md#测试驱动的私有头)。

### 完整构建（默认 FULL）

初始化 git 目录与 submodule：

```bash
git clone https://github.com/meng-cz/vulsim.git
cd vulsim
git submodule update --init --recursive
```

构建命令如下：

```bash
mkdir build
cd build
cmake ..
make -j8
```

默认的单配置构建在 GCC 和 Clang 上使用 `-O2` 编译工具链的 C++ 代码，保留断言。调试生成器时可使用 `cmake -DCMAKE_BUILD_TYPE=Debug ..`。显式指定的构建类型或 C++ 优化级别优先。生成的仿真程序使用独立的编译选项。

在 `build/` 目录下，可用 `cmake --build . --target vulsimgen --parallel 8` 单独构建仿真生成器，或将目标换成 `vulrtlgen` 单独构建 RTL 生成器。默认构建会按文件依赖更新运行库、示例、文档和 `install/` 下的安装包。只需更新安装包及其依赖时可指定 `--target copy_install_dir`。

构建完成后会在 `build` 目录下生成如下文件：
- `vulcpp2ir` 将 VulCPP 文件或工程转换为 `.vulir.json`，`vulir2static` 将工程 Draft 与依赖封存为 [Static 候选](doc/vulir/13-staticizer.md)。默认构建将两者复制到 `build/install/`。
- [`vulbuild` 和 `vulserver`](doc/vulir/11-build.md) 从工程 VULIR 生成仿真或 RTL。服务还可直接装入 VulCPP，导出目标快照，交给独立进程离线重放。
- `vulsimgen`：VulCPP 仿真代码生成工具，用于将 VulCPP 项目转换为可执行的仿真代码
- `vulrtlgen`：VulCPP RTL 代码生成工具，用于将 VulCPP 项目转换为可综合的 RTL 代码
- `vul-signal-tracer` 根据生成的模块名和信号名[反查 VUL 源码位置](doc/userguide/9-debugging.md#3-从-rtl-信号反查-vul-源码)。需要保留普通模式的 `*.sv.signals` 文件。
- `vullib`：VulCPP 运行库目录，供生成的仿真/RTL代码使用；默认从当前目录下的 `./vullib` 读取，也可通过 `-l/--lib` 指定
- `config` 包含 [流水线延迟配置](config/pipeline-delays.json)，构建时也复制到 `build/install/config`。详见[延迟模型与配置](doc/userguide/pipeline-delays.md)。
- `userguide`：用户手册文档目录
- `example`：示例代码目录
- `vulcomp` 与 `vulcomp-core` 用于组件预览、校验、生成、打包和独立测试。运行 `./vulcomp inspect FIFO -C example-component --param DEPTH=16 --json` 查看实例接口，生成器 SDK 位于 `sdk/`。[结构体 FIFO](example/component_v1/typed_fifo/Top.vul) 展示参数表达式、用户定义类型和[发布差分测试](doc/userguide/components/02-usage.md#表达式和自定义类型)。
- 编写 Python 生成器时，推荐用 [SDK 对象](doc/userguide/components/09-protocol-v1.md#python-sdk) 返回公开接口 `VulInterface` 和行为实现 `VulModule`。可以从 [GeneratedCounter](example-component/GeneratedCounter/generate.py) 的动态查询开始，也可以用 `build/vulcomp new Stage --template generator` 创建带静态接口的模板。
- 新建预制件可以运行 `build/vulcomp new Stage`，在生成的接口、行为和测试台里分别维护规格、方法体和预期值。运行 `build/vulcomp check Stage` 验证编译，运行 `build/vulcomp diff Stage` 对比三个后端。用 `build/vulcomp diff TaggedRegister -C example-component --matrix -j2` 体验[跨类型差分测试](example-component/TaggedRegister/README.md)。
- 自定义参数和端口时，在交互式终端运行 `build/vulcomp new --interactive` 打开[创建向导](doc/userguide/components/05-stubs.md#4-用终端向导创建模板)。预览后确认写入仿真骨架和可选的 RTL 骨架。旧命令 `vul-comp-creater` 作为兼容脚本保留一个发布周期。
- `example-component` 包含可通过 `-c` 或 `-C` 导入的预制件。[StepCounter 示例](example/component_variants/README.md) 展示同一个数组的不同元素如何选择独立的仿真和 RTL 实现。[AsyncRelay 示例](doc/userguide/components/06-implementations.md#异步时钟域预制件) 展示独立时钟域预制件的双向队列接口。

## 运行示例：

```bash
# 生成仿真代码
./vulsimgen -m example/prodcon/Main.utb
# -m/--main: 必需，指定 Main 测试文件
# -t/--top: 可选，覆盖 Main 中 TOP(...) 声明的顶层模块路径
# -p/--project: 可选，覆盖 Main 中 PROJECT(...) 声明的项目目录
# -l/--lib: 运行库目录（默认 ./vullib）
# -d/--config-dir 指定配置目录，仿真器预留此接口，当前不读取延迟配置
# -o/--out: 仿真代码输出目录（默认 ./simout）
# -f/--force: 输出目录非空时跳过确认并清空；未指定时会询问
# 可用 -T/--tracefile 或 --trace 配置追踪，用 -B/--breakfile 或 --break 配置断点

# 编译生成的仿真代码（默认使用 clang++-18）
cd simout
source build.sh
# 运行仿真（可执行文件名取 Main 文件的基本名）
./Main

# 增量编译并运行，也可直接传递程序参数
./run.sh
# 如需强制重编
VULSIM_REBUILD=1 ./run.sh
```

同一个生成目录中，`run.sh` 会先调用 `build.sh`。有 GNU make 和 `flock` 时，`build.sh`、`release.sh` 和 `debug.sh` 在 `.vulsim-build/` 下分别缓存目标文件与依赖信息，源码和编译配置不变时复用已有程序。缺少这些工具时仍可全量编译。修改 VUL 源文件后须重新运行 `vulsimgen`，`-f` 会连同缓存清空输出目录。

```bash
# 生成 RTL 代码
./vulrtlgen -t example/prodcon/TopModule.vul
# -t/--top: 指定顶层模块文件；也可用 -m/--main 指定带 TOP(...) 的 TestMain 文件
# -p/--project: 项目目录（默认顶层模块文件所在目录）
# -l/--lib: 运行库目录（默认 ./vullib）
# -d/--config-dir 指定含有 pipeline-delays.json 的目录，默认为可执行文件旁的 config
# -o/--out: RTL 输出目录（默认 ./rtlout）
# -j: 并行模块生成数（默认 1）
# -r/--release: 不保留中间 C++、调试文件和 TestMain C++ 文件
# --circt: 通过 CIRCT HW/Comb/Seq 后端而不是原生 RTL Emitter 生成质量更好的 RTL
# -f/--force: 输出目录非空时跳过确认并清空；未指定时会询问
ls -lah rtlout

# -m/--main 非 release 模式会生成 Verilator 驱动和一键构建/运行脚本
./vulrtlgen -m example/prodcon/Main.utb
cd rtlout
./run.sh
# 应当输出与运行 vulsimgen 生成的仿真代码相同的结果
```

`vulrtlgen` 至少需要 `-t/--top` 或 `-m/--main` 之一；使用 `-m` 时，TestMain 中的 `TOP(...)` 可提供顶层模块路径。`-r/--release` 会省略中间文件，`--circt` 选择 CIRCT HW/Comb/Seq 后端。
使用 `-m` 且未指定 `-r/--release` 时，输出目录会包含 Verilator C++ 驱动和 `run.sh`。运行脚本需要已安装 Verilator、make 和 Clang++ 18，并会构建后立即启动仿真。可从任意当前目录调用该脚本，额外参数会传递给仿真程序。Verilator 构建日志和仿真日志分别保存在 `verilator_build.log` 与 `simulation.log`；失败时脚本会显示对应日志并返回失败状态。


## 回归测试

完整构建后可在项目根目录运行 `python3 regression/vulcpp2ir.py`，检查裁剪构建、单元和工程导出、独立读回及 prodcon 的事务一致性。用 `python3 regression/vulir_static.py --run` 核对候选、正式发布和离线生成的三路线运行结果。另见[三层物理隔离检查](regression/README.md#vulir-static-独立生成)。


也可以在项目根目录运行回归脚本。脚本会先配置并构建工具。

- **开发中每次修改后运行 `lite`**。默认遍历全部回归工程，运行 C++ 仿真，检查两种 RTL 后端的生成结果与测试驱动接口，并对冒烟工程做逐周期仿真。
- **每个版本提交前运行 `full`**。完整回归包含冒烟测试、语法与诊断检查、集成测试和关键组件的长周期正确性测试。

```bash
# 默认运行 lite，等价于 bash regression.sh lite
bash regression.sh

# 每个版本提交前运行完整回归
bash regression.sh full

# 本地未安装 CIRCT 时，两级都可以跳过该后端
bash regression.sh --no-circt
bash regression.sh full --no-circt
```

两级默认都验证 C++ 仿真、原生 RTL 和 CIRCT RTL。构建和测试的并发上限由 `VUL_REGRESSION_JOBS` 控制，**未设置时固定为 4**。显式设置正整数可调整上限，例如 `VUL_REGRESSION_JOBS=2 bash regression.sh full`。


## 开发文档：

[vullib模块文档](./doc/vullib) 

前期工作链接：
1. [nullrvsim](https://github.com/meng-cz/nullrvsim): 验证VUL模型生成的模拟器框架的正确性和并行效率
2. [FASE](https://github.com/meng-cz/fase-rv64)：对RTL实现的处理器实现系统调用模拟（SE模式），为VUL模型上的SE模式做准备

## “泺源”简介

“泺源”之名，取自济南趵突泉——古泺水的发源地，它是泉城的文化根脉，承载着“源头活水”的含义。

“泺”作为自然源头，代表着创新的起点，就像趵突泉为古泺水注入不竭动能，平台也为处理器研发提供源头性的性能模拟支撑；“源”也代表着处理器设计的源头，强调技术的源头开放、共享协作。“泺源”二字彰显了平台以源头创新驱动芯片技术突破的愿景，成为处理器研发领域的核心引擎。

