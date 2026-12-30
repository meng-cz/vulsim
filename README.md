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

**项目导航** · [快速入门](#快速入门) · [用户手册](#用户手册) · [扩展工具](#扩展工具) · [项目介绍（PDF）](doc/LuoYuan20260708-FULL.pdf) · [VUL 示例工程](example/) · [贡献](#贡献)

## 快速入门

下面以 Ubuntu 24.04 为例，运行仓库自带的[生产者与消费者示例](example/prodcon/)。请在同一个终端里依次执行。

### 依赖

安装构建工具、LLVM/Clang 18、用于 RTL 仿真的 Verilator。

```bash
sudo apt update
sudo apt install git gcc g++ make cmake libxml2-dev libssl-dev python3 \
    llvm-18-dev clang-18 libclang-18-dev
```

建议安装与回归基线一致的 **Verilator 5.020**。如果 Ubuntu 软件源提供 5.020，可用包管理器安装：

```bash
sudo apt install python3 verilator
```

如果软件源提供其他版本，请按官方文档安装构建依赖，在 Verilator 源码仓库中执行 `git checkout v5.020` 后编译安装。[Verilator 官方源码编译安装指南](https://verilator.org/guide/latest/install.html#git-quick-install)

安装后运行 `verilator --version`，确认当前终端使用的是 5.020。

### 构建

递归克隆仓库并构建两个生成器。已有本地仓库时，在仓库根目录执行 `git submodule update --init --recursive`，然后从 `cmake` 开始。

```bash
git clone --recurse-submodules https://github.com/meng-cz/vulsim.git
cd vulsim
cmake -S . -B build
cmake --build build --parallel 8
```

构建完成后会在 `build` 目录下生成如下文件：
- `vulsimgen`：VulCPP 仿真代码生成工具，用于将 VulCPP 项目转换为可执行的仿真代码
- `vulrtlgen`：VulCPP RTL 代码生成工具，用于将 VulCPP 项目转换为可综合的 RTL 代码
- `vullib`：VulCPP 运行库目录，供生成的仿真/RTL代码使用；默认从当前目录下的 `./vullib` 读取，也可通过 `-l/--lib` 指定
- `config` 包含 [流水线延迟配置](config/pipeline-delays.json)，构建时也复制到 `build/install/config`。详见[延迟模型与配置](doc/userguide/pipeline-delays.md)
- `userguide`：用户手册文档目录
- `example`：示例代码目录

### 运行 C++ 仿真

[Main.utb](example/prodcon/Main.utb) 指定了[顶层模块](example/prodcon/TopModule.vul)，并驱动设计运行 20 个周期。`vulsimgen` 生成 C++ 工程，`run.sh` 编译并运行它。

```bash
work=$(mktemp -d)
build/vulsimgen -m example/prodcon/Main.utb -o "$work/sim"
# -m/--main: 必需，指定 Main 测试文件
# -t/--top: 可选，覆盖 Main 中 TOP(...) 声明的顶层模块路径
# -p/--project: 可选，覆盖 Main 中 PROJECT(...) 声明的项目目录
# -l/--lib: 运行库目录（默认 ./vullib）
# -d/--config-dir 指定配置目录，仿真器预留此接口，当前不读取延迟配置
# -o/--out: 仿真代码输出目录（默认 ./simout）
# -f/--force: 输出目录非空时跳过确认并清空；未指定时会询问
# 可用 -T/--tracefile 或 --trace 配置追踪，用 -B/--breakfile 或 --break 配置断点

"$work/sim/run.sh"
```

### 生成 RTL 并对照结果

用同一份测试台生成 SystemVerilog，再用 Verilator 运行 RTL 仿真。

```bash
build/vulrtlgen -m example/prodcon/Main.utb -o "$work/rtl"
# -t/--top: 指定顶层模块文件；也可用 -m/--main 指定带 TOP(...) 的 TestMain 文件
# -p/--project: 项目目录（默认顶层模块文件所在目录）
# -l/--lib: 运行库目录（默认 ./vullib）
# -d/--config-dir 指定含有 pipeline-delays.json 的目录，默认为可执行文件旁的 config
# -o/--out: RTL 输出目录（默认 ./rtlout）
# -j: 并行模块生成数（默认 1）
# -r/--release: 不保留中间 C++、调试文件和 TestMain C++ 文件
# --circt: 通过 CIRCT HW/Comb/Seq 后端而不是原生 RTL Emitter 生成质量更好的 RTL
# -f/--force: 输出目录非空时跳过确认并清空；未指定时会询问

"$work/rtl/run.sh"
# 应当输出与运行 vulsimgen 生成的仿真代码相同的结果
```

## 用户手册

- **编写设计** · [VulCPP 入门](doc/userguide/1-intro.md) · [头文件与类型](doc/userguide/2-header.md) · [硬件模块](doc/userguide/3-module.md) · [测试台](doc/userguide/4-Main.md)
- **数据与存储** · [定宽整数](doc/userguide/5-uint.md) · [BRAM 与 ROM](doc/userguide/6-bram.md) · [队列](doc/userguide/7-queue.md) · [集合与映射](doc/userguide/11-map.md) · [链表](doc/userguide/12-linkedlist.md) · [优先队列](doc/userguide/13-priorityqueue.md) · [编号池](doc/userguide/14-idpool.md)
- **组织与调试** · [阵列化实例](doc/userguide/8-arrayization.md) · [分级流水线示例](example/staged_pipeline/README.md) · [时钟与跨域通信](doc/userguide/15-asyncqueue.md) · [波形、断点与事务回放](doc/userguide/9-debugging.md)

## 扩展工具

在仓库根目录运行 `cmake --build build --parallel 8` 构建全部工具，安装包位于 `build/install/`。

| 用途 | 工具与文档 |
| --- | --- |
| 创建、检查和打包预制件 | [`vulcomp` 使用手册](doc/userguide/10-components.md) · [预制件示例库](example-component/README.md) |
| 从 RTL 信号定位源码 | [`vul-signal-tracer` 调试指南](doc/userguide/9-debugging.md) |
| 转换设计与生成静态快照候选 | [`vulcpp2ir` 声明交换](doc/vulir/10-exchange.md) · [`vulir2static` 独立中间层](doc/vulir/13-staticizer.md) |
| 从设计文档或快照生成工程 | [`vulbuild` 与 `vulserver`](doc/vulir/11-build.md) · [静态快照](doc/vulir/12-static.md) |

### C++ 编译器路径

生成的工程默认使用 `clang++-18`。若安装在其他位置，请将 `VUL_CXX` 设为 Clang++ 18 可执行文件的完整路径。详见 [VulCPP 入门](doc/userguide/1-intro.md)。

### CIRCT 后端依赖

可选的 CIRCT Verilog 生成后端需要 `circt-opt` 1.160.0 或更高版本。将其加入 `PATH` 后，给 `vulrtlgen` 加上 `--circt` 即可启用。[下载 CIRCT](https://github.com/llvm/circt/releases) · [官方构建说明](https://circt.llvm.org/docs/GettingStarted/)

## 贡献

开发工具链可从[生产源码索引](index.ai.md)入手。另见[生成器实现](doc/development/generation.md)、[运行库文档](doc/vullib/)、[VULIR 工程接口](doc/vulir/README.md)和[VULIR 接入指南](doc/development/vulir.md)。

### 回归测试

在仓库根目录按开发阶段选择命令。脚本会自动构建。

| 时机 | 命令 |
| --- | --- |
| 开发改动后 | `bash regression.sh lite` |
| 版本提交前 | `bash regression.sh full` |

默认覆盖 C++ 仿真、原生 RTL 和 CIRCT RTL。未安装 CIRCT 时可追加 `--no-circt`，并在报告中注明跳过该后端。并发设置、日志与失败复现见[回归说明](regression/README.md)。

## “泺源”简介

“泺源”之名，取自济南趵突泉——古泺水的发源地，它是泉城的文化根脉，承载着“源头活水”的含义。

“泺”作为自然源头，代表着创新的起点，就像趵突泉为古泺水注入不竭动能，平台也为处理器研发提供源头性的性能模拟支撑；“源”也代表着处理器设计的源头，强调技术的源头开放、共享协作。“泺源”二字彰显了平台以源头创新驱动芯片技术突破的愿景，成为处理器研发领域的核心引擎。

