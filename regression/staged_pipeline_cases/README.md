# 显式分级流水线回归

[专项脚本](../generator_staged_pipeline.py)收集本目录的工程、[直接入口案例](../staged_pipeline/Main.utb)和[寄存器入口示例](../../example/staged_pipeline/Main.utb)，从可运行的工程生成负例。流水线的时序、端口和控制规则见[用户手册](../../doc/userguide/3-module.md#311-显式分级流水线-staged_pipeline)。

## 复现和日志

在主仓库根目录依次运行。两个回归级别共享构建目录。

```bash
cmake -S . -B build
cmake --build build --parallel 12
VUL_REGRESSION_JOBS=10 bash regression.sh lite
VUL_REGRESSION_JOBS=10 bash regression.sh full
```

| 检查 | 结果 | 退出码 |
| --- | --- | --- |
| 配置和构建 | 生成工具及安装目录副本 | 0 |
| lite | 101 项通过，包含三级工程的三路运行 | 0 |
| full | 101 项通过，包含 32 个专项和 23 个工程各自的三路仿真 | 0 |
| 安装目录示例 | 在 `build/install` 下运行 [示例的三组命令](../../example/staged_pipeline/README.md)，命令中的 `build/` 换成 `./`，三个输出序列一致 | 0 |
| 发布 RTL | 17 个正例和只在硬件顶层允许直接推送的 `immediate_push` 各生成两种 RTL。36 次 Verilator 静态检查通过。`constants` 的两种发布版本另用独立测试台仿真 | 0 |

专项日志在 `build/regression/{lite,full}/generator_staged_pipeline.py.log`。完整回归的三级工程日志在 `build/staged_pipeline-{sim,rtl,circt}.log`。使用以下命令可以单独复查一个工程，或者导出每个工程的完整源码和预期诊断。导出路径须为新目录。

```bash
python3 regression/generator_staged_pipeline.py --case direct --backend all
python3 regression/generator_staged_pipeline.py --case constants --case ingress --case handshakes --case ordering --case callbacks
work=$(mktemp -d)
python3 regression/generator_staged_pipeline.py --emit "$work/cases"
cat "$work/cases/cases.tsv"
```

## 逐拍检查

每个工程在三条路径上使用同一份 `.utb`。原生 RTLzz 和 CIRCT 两路都用 Verilator 运行生成的硬件。测试台在第一次偏差时报告周期及观测值。

专项在完整模式下覆盖 17 个正例和 70 个负例。三条路径的 51 次正例仿真全部通过，未观察到周期分歧。210 次负例生成均以非零状态退出，记录的错误码和源码位置格式符合预期。硬件顶层的两种发布路径另行检查，其中 `immediate_push` 不受测试台立即返回的限制。

| 工程 | 判据 |
| --- | --- |
| [direct](../staged_pipeline/Main.utb) | 复位后回调依次为 `NP ONP OR ON WONP WON WN N`。第 2 拍 ex 受阻仍刷新，fetch 被杀，第 3 拍 fetch 受阻仍调用 note。第 4 至 6 拍交付 17、29、37。C++ SIM 另核对 VCD 中的 32 个信号及中途复位。 |
| [registered](../../example/staged_pipeline/Main.utb) | 第 2 拍拒收，第 3 拍重试成功并完成同拍替换。有效位依次为 0、0、0、1、1、1、0，数据为 0、0、0、11、22、31、31。测试台在接受后立即耗尽本拍额度，防止重复回调。 |
| [valid_only](valid_only/Main.utb) | 空载荷边界的完成序列为 0、0、1、0、1、0、1、0，循环内停顿退出整个级。 |
| [resp_fallback](resp_fallback/Main.utb) | 输出为 0、7、42、9、42、11、42、13、42。另一路在失败后停顿，只交付成功的响应。 |
| [exhaustive](exhaustive/Main.utb) | 4 种拍首占用乘以 128 种输入及控制组合。每组先建立初态，执行一拍，再排空并检查载荷、占用守恒及回调。 |
| [model](model/Main.utb) | 五级参考模型按种子 `0x5a19` 运行，逐拍检查执行级、tag、年龄、阻塞、取消、完成顺序及占用守恒。三条路径各 30,000 拍，均完成 8,989 项，取消 2,808 项。 |
| [interleave](interleave/Top.vul)、[clocks](clocks/Top.vul)、[submit](submit/Top.vul) | 跨实例穿插、分频阵列、固定延迟请求流水线共存和可提前确定的入口握手。 |
| [endpoints](endpoints/Top.vul)、[empty](empty/Top.vul) | 多输入、单级、无状态无输出、枚举与定宽整数、静态选择及独立时钟。 |
| [constants](constants/Main.utb) | 配置值 `-1` 与 `1U` 比较时保持有符号 64 位语义。连续两轮复位后，停顿线保持 0，推进线输出 142，带入口寄存器的输出依次为 0、47、47。[独立测试台](constants/ReleaseProbe.sv) 在两个发布版复查同一序列。另覆盖 `WHEN`、同名字段和复位块提前返回。 |
| [ingress](ingress/Main.utb) | 第 1 拍从 `switch` 直接跳入后一个分支，首级正在停顿。第 2 拍必须交付 110。静态舍弃分支不占用写者，也不引入整线控制。 |
| [handshakes](handshakes/Main.utb) | 枚举两个槽的四种接受组合。上一拍的批量响应和本拍两个条件声明的响应分别补写，并核对实际服务次数。 |
| [ordering](ordering/Main.utb)、[callbacks](callbacks/Main.utb) | 核对赋值两侧、闭包和立即返回服务的实参、调用顺序、接受及拒绝结果。普通寄存器工程每拍都应只执行 source、adjust、enable，末尾改变额度不会让 reserve 再次尝试。 |
| [alternatives](alternatives/Main.utb) | 32 拍内交替选择同一子服务和同一握手请求的不同实参，核对结果、回调顺序、拒绝和整线冻结。控制源用局部常量和嵌套的同名常量选择。 |

## 排查与范围

- 冒烟工程里服务的 RESP 参数与流水线输出同名。最先出错的是接口改写阶段。现在先区分形参，保留 `result = s` 的原有绑定。
- 单级无输出工程最先在 CIRCT 生成时报空输出错误。现在省略没有输出的组合单元，保留外层端口。硬件顶层另用 `verilator --lint-only --top-module <顶层名> <全部发布源文件>` 检查。
- 未绑定的顶层服务与级共用同一请求时，曾出现带测试台生成与硬件生成诊断不一致。现在所有外部端口参与冲突检查。只有测试台已绑定的输入需要检查立即返回时机。专项用 `unbound_driver` 和 `immediate_push` 分别验证。
- `switch_entry`、`shadowed_ready` 和 `double_push` 要求 `E_SP_ENTRY`。`lambda_double` 要求 `E_SP_PORT`。错用或改写握手接受位要报 `E_SP_DEF`，通过 `STATE.get()` 修改数组元素要报 `E_SP_CONTROL`。
- `overlap_port` 和 `cross_stage_port` 确认同拍可同时执行或跨级的两个调用仍报 `E_SP_PORT`。`unknown_gate` 和 `runtime_gate` 分别把未定义名称和服务的运行时参数当作静态条件，两者均要求 `E_SP_CONTROL`。
- `cycle_brace` 用花括号初始化局部阻塞标志，保留组合反馈，要求 `E_SP_CYCLE`。`cycle_overwrite` 无条件覆盖该标志，只剩服务优先级冲突，要求 `E_SP_ORDER`。
- 检查范围为功能仿真、生成期诊断、发布 RTL 静态检查及部分发布 RTL 独立仿真。没有做 FPGA 或 ASIC 布局布线、时序收敛评估或任意 C++ 控制流的形式证明。生成器可能保守拒绝复杂条件关联和无法证明执行次数的循环。
