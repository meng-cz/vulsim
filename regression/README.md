# 主项目回归测试

**开发中每次修改后运行 `lite`，每个版本提交前运行 `full`。** 在仓库根目录执行 [regression.sh](../regression.sh)。脚本会先用 CMake 配置并构建工具，依赖安装见 [README](../README.md#测试环境依赖)。

| 命令 | 使用时机 | 检查范围 |
| --- | --- | --- |
| `bash regression.sh` | 每次修改后 | 默认运行 `lite`，快速检查生成路径和原语的关键配置 |
| `bash regression.sh full` | 每个版本提交前 | 包含 `lite`，并执行全部语法、诊断、集成和长周期测试 |
| `bash regression.sh --help` | 查询参数 | 显示用法，不构建工程 |

也可显式指定 `lite`、`--lite` 或 `--full`。一次只能选择一个级别。两个级别默认都运行 C++ 仿真、原生 RTL 和 CIRCT RTL，后两者用 Verilator 仿真。

本地尚未配置 CIRCT 时，可以使用 `bash regression.sh --no-circt` 或 `bash regression.sh full --no-circt`。该选项同时跳过 Python 专项中的 CIRCT 检查。版本提交前请在配置好全部后端的环境中运行 `bash regression.sh full`。

## 1. lite 冒烟测试

[生成路径检查](smoke_paths.py) 检查多文件头的依赖顺序、循环包含诊断和实现版本选择。它还用阵列工程检查坐标绑定、通配连接和跟踪代码，用 DMA 工程检查事务调度和请求转发，并用预制件工程检查 RTL 发布目录与文件清单。这一步只生成和检查文件。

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

完整回归自动收集 `regression/*.py` 和 `regression/*/Main.utb`。同一个冒烟工程在此级别增加随机输入和穷举检查。

- [声明语法](declaration_api.py) 对照[声明参数表](../doc/userguide/0-declarations.md)，检查位置参数与命名参数的等价性、无参数宏、非法组合和编辑器接口。其余 Python 专项检查源码扫描、版本选择、事务连接、子实例数组、查询、组件导入、波形、流水线及端口诊断。
- [存储与整数运算](smoke/Main.utb) 增加两段各 15,000 周期的固定种子随机读写，用数组和双端队列作参考。整数运算遍历全部 65,536 对 8 位输入，用原生 C++ 整数计算期望值。
- [单端口表](maps/Main.utb)、[多端口表](maps_mp/Main.utb)、[链表](linkedlist/Main.utb)、[优先队列](priorityqueue/Main.utb)、[优先级映射](prioritymap/Main.utb)、[编号池](idpool/Main.utb) 和 [任务调度](priority_dispatch/Main.utb) 各运行 30,000 周期，并检查末尾尚未返回的结果。
- [流水线专项](generator_pipeline.py) 覆盖 1、2、3、4、8 五种延迟。每种配置都运行 [流水线测试](pipeline/Main.utb)，包含 30,000 周期随机输入以及连续有效、空拍、保持和复位序列。
- 集成工程还包括 [矩阵乘法阵列](array/README.md)、[双通道 DMA](dma2/README.md)、[链表与映射](collections/Main.utb)、[卷积](conv8/Main.utb)、[AES](aes1/Main.utb) 和 [32 位乘法](mulu32/Main.utb)。

## 3. 查看结果与复现

每个 Python 文件和每个仿真工程各计一项。工程内各后端并行运行，全部选中后端成功才算通过。某项失败后脚本会继续执行其余项目，最终汇总每项退出码。全部通过时脚本返回 0，任一检查失败时返回非零值。

Python 诊断直接显示在终端。仿真工程的生成、编译和运行日志分别保存在 `build/<工程名>-sim.log`、`build/<工程名>-rtl.log` 和 `build/<工程名>-circt.log`。重复运行同一工程会覆盖对应后端的输出。两个级别共用构建目录，请依次运行。

例如，构建后只复现冒烟工程的原生 RTL 测试，可以执行以下命令。

```bash
build/vulrtlgen -m regression/smoke/Main.utb -f -o build/check-smoke
build/check-smoke/run.sh
VUL_REGRESSION_LEVEL=full build/check-smoke/run.sh
```

第一遍运行短序列，第二遍增加随机存储访问和整数穷举。若要复现 CIRCT 路径，在生成命令中加入 `--circt`。若要复现 C++ 仿真，改用 `build/vulsimgen`。

新增专项时，将 Python 脚本放在本目录，或在新建的子目录中提供 `Main.utb`。失败必须返回非零退出码。涉及 CIRCT 的 Python 测试应遵循 `VUL_REGRESSION_CIRCT=0`。新增原语时，也请在冒烟工程中补充能区分关键配置的短序列和期望值。
