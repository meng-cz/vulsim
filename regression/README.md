# 主项目回归测试

**开发中每次修改后运行 `lite`，每个版本提交前运行 `full`。** 在仓库根目录执行 [regression.sh](../regression.sh)。脚本会先用 CMake 配置并构建工具，依赖安装见 [README](../README.md#测试环境依赖)。

| 命令 | 使用时机 | 检查范围 |
| --- | --- | --- |
| `bash regression.sh` | 每次修改后 | 默认遍历全部回归工程，检查生成、接口和代表性行为 |
| `bash regression.sh full` | 每个版本提交前 | 包含 `lite`，并执行全部语法、诊断、集成和长周期测试 |
| `bash regression.sh --help` | 查询参数 | 显示用法，不构建工程 |

也可显式指定 `lite`、`--lite` 或 `--full`。一次只能选择一个级别。两个级别都自动收集 `regression/*.py` 和 `regression/*/Main.utb`，默认检查 C++ 仿真、原生 RTL 和 CIRCT RTL 三条路径。

本地尚未配置 CIRCT 时，可以使用 `bash regression.sh --no-circt` 或 `bash regression.sh full --no-circt`。该选项同时跳过 Python 专项中的 CIRCT 检查。版本提交前请在配置好全部后端的环境中运行 `bash regression.sh full`。

## 1. lite 开发回归

`lite` 覆盖全部回归工程。修改声明、公共类型或接口后，即使出错的工程与当前开发的功能无关，也能在日常回归中发现生成和编译问题。

| 路径 | lite | full |
| --- | --- | --- |
| C++ 仿真 | 编译并运行所有工程。冒烟工程运行短序列，其他工程用 `-O0` 加快编译，保留原有测试输入 | 所有工程使用生成的 `run.sh`，冒烟工程增加随机和穷举输入 |
| 原生 RTL、CIRCT RTL | 冒烟工程完整仿真。其余工程使用 Verilator 生成模型，按模型头文件编译检查实际 C++ 驱动，检查端口访问和类型是否匹配 | 所有工程编译、链接并运行 Verilator 模型，检查周期行为 |
| Python 专项 | 运行全部脚本。声明、实例数组、流水线和预制件专项减少重复仿真或配置组合，保留生成、结构和诊断检查 | 运行全部配置、负例和仿真 |

例如，修改数组端口后，`lite` 会检查矩阵阵列、DMA、查询和流水线实例等路径。[子实例数组专项](generator_array_instances.py) 还会运行嵌套实例的 C++ 和原生 RTL 仿真，核对参数计算与窄寄存器相加的结果。其余工程的 RTL 输出和时序由 `full` 逐一验证。

[生成路径检查](smoke_paths.py) 检查多文件头的依赖顺序、循环包含诊断和实现版本选择。它还用阵列工程检查坐标绑定、通配连接和跟踪代码，用 DMA 工程检查事务调度和请求转发，并对含预制件的发布版 RTL 运行 Verilator lint。

[RTL 发布检查](generator_release.py) 检查发布目录的文件类型，使用普通模式生成的外部驱动仿真发布版 RTL。`lite` 验证 8 位 ROM 的稀疏地址、重复写入和位宽截断。`full` 增加 72 位卷积核 ROM，并在原生和 CIRCT 后端上运行这两组用例。

[冒烟工程](smoke/Smoke.vul) 将下列配置放在同一模块中，每个后端只编译一次。[测试程序](smoke/Main.utb) 用短序列逐周期核对结果。

| 原语或接口 | 关键配置与检查点 |
| --- | --- |
| `REGISTER`、`WIRE`、`SERVICE`、`QUERY`、`TICK_IMPL` | 标量与数组、多写端口优先级、枚举状态、握手接受与拒绝、周期内传值和复位 |
| `PIPELINE` | 有效位配对与无有效位两种声明，检查数据延迟、空拍和复位 |
| `BRAM`、`ROM` | 双读双写、同址读旧值、高号写端口优先、单端口 1RW、双端口 ROM 文件初始化 |
| `QUEUE` | 单宽与多宽、非二次幂深度、满队列并发出入、部分出入、回绕与清空 |
| `SET`、`MAP`、`SYNCSET`、`SYNCMAP` | 单路与多路、组合读、同步读、读写优先级、同键并发写、哈希冲突、FIFO / LRU / MRU、删除与清空 |
| `LINKEDLIST` | 两端不同的读写优先级、禁用单端口组和同周期插入取出 |
| `PRIORITYQUEUE`、`PRIORITYMAP` | 纯键与键值、结构体键、截位和原始键返回、最大或最小优先、空队列读写冲突 |
| `IDPOOL` | 最小编号与轮转选择、并发分配、重复归还、当周期和下周期复用 |
| `Int<N>` | 边界值、进位、符号扩展、混合符号比较和乘法、移位、归约、拼接、重复和位段读写 |

## 2. full 完整回归

完整回归对所有工程运行三个后端的仿真，并增加以下检查。

- [声明语法](declaration_api.py) 对照[声明参数表](../doc/userguide/0-declarations.md)，检查位置参数与命名参数的等价性、无参数宏、非法组合和编辑器接口。其余 Python 专项检查源码扫描、版本选择、事务连接、子实例数组、查询、组件导入、波形、流水线及端口诊断。
- [存储与整数运算](smoke/Main.utb) 增加两段各 15,000 周期的固定种子随机读写，用数组和双端队列作参考。整数运算遍历全部 65,536 对 8 位输入，用原生 C++ 整数计算期望值。
- [单端口表](maps/Main.utb)、[多端口表](maps_mp/Main.utb)、[链表](linkedlist/Main.utb)、[优先队列](priorityqueue/Main.utb)、[优先级映射](prioritymap/Main.utb)、[编号池](idpool/Main.utb) 和 [任务调度](priority_dispatch/Main.utb) 各运行 30,000 周期，并检查末尾尚未返回的结果。
- [流水线专项](generator_pipeline.py) 覆盖 1、2、3、4、8 五种延迟。每种配置都运行 [流水线测试](pipeline/Main.utb)，包含 30,000 周期随机输入以及连续有效、空拍、保持和复位序列。
- 集成工程还包括 [矩阵乘法阵列](array/README.md)、[双通道 DMA](dma2/README.md)、[链表与映射](collections/Main.utb)、[卷积](conv8/Main.utb)、[AES](aes1/Main.utb) 和 [32 位乘法](mulu32/Main.utb)。

## 3. 查看结果与复现

- `lite` 按 Python 脚本和工程后端分别计数。默认最多并行运行 12 项，且不超过检测到的 CPU 数。可以用 `VUL_REGRESSION_JOBS=4 bash regression.sh` 调低并行数。每项的命令和输出保存在 `build/regression/lite/<名称>.log`，例如 `build/regression/lite/maps_mp-rtl.log`。
- `full` 按 Python 脚本和工程计数。每个工程内的后端并行运行，全部选中后端成功才算通过。Python 诊断直接显示在终端，工程日志保存在 `build/<工程名>-sim.log`、`build/<工程名>-rtl.log` 和 `build/<工程名>-circt.log`。

两个级别的计数单位不同。测试失败后脚本会继续执行其余项目，最后汇总失败项并返回非零值。两个级别共用工程输出目录，请依次运行。要进一步验证某个工程的行为，可在 `lite` 结束后直接运行生成的脚本，例如 `build/maps_mp-rtl/run.sh`。

例如，构建后只复现冒烟工程的原生 RTL 测试，可以执行以下命令。

```bash
build/vulrtlgen -m regression/smoke/Main.utb -f -o build/check-smoke
build/check-smoke/run.sh
VUL_REGRESSION_LEVEL=full build/check-smoke/run.sh
```

第一遍运行短序列，第二遍增加随机存储访问和整数穷举。若要复现 CIRCT 路径，在生成命令中加入 `--circt`。若要复现 C++ 仿真，改用 `build/vulsimgen`。

新增专项时，将 Python 脚本放在本目录，或在新建的子目录中提供 `Main.utb`。失败必须返回非零退出码。需要缩减耗时配置的 Python 专项可检查 `VUL_REGRESSION_LEVEL=lite`，单独运行时默认保留完整检查。涉及 CIRCT 的 Python 测试应遵循 `VUL_REGRESSION_CIRCT=0`。新增原语时，也请在冒烟工程中补充能区分关键配置的短序列和期望值。
