# 四级宽整数乘加流水线

[Top.vul](Top.vul) 每拍接收一个 97 位有符号数、一个 73 位无符号数和一个 170 位偏置。乘加结果保留低 170 位。只有 `x` 使用 `.sint()`。输入在边沿 k 生效，结果和有效位在边沿 k+4 生效。

```cpp
PIPELINE(mac, latency=LATENCY, decomp=1,
    IREG(x, Int<97>) { x = ~Int<97>(0); },
    IREG(y, Int<73>) { y = 7; },
    IREG(bias, Int<170>) { bias = 2; },
    IVALID(iv), OREG(z, Int<170>), OVALID(ov)) {
    z = x.sint() * y + bias;
}
```

在主项目根目录分别运行三条路径。

```bash
build/vulsimgen -m example/pipeline_decomp/Main.utb -o build/mac-sim -f
build/mac-sim/run.sh
build/vulrtlgen -m example/pipeline_decomp/Main.utb -o build/mac-rtl -f
build/mac-rtl/run.sh
build/vulrtlgen --circt -m example/pipeline_decomp/Main.utb -o build/mac-circt -f
build/mac-circt/run.sh
grep '^pipeline ' build/mac-rtl/sim/top.sv.dbg
```

本例使用默认 `config/pipeline-delays.json`，四级时乘法分成 1×4 个部分积，偏置加法分成两个 85 位段。改为五级后，偏置加法从低到高分成 21、43、42 和 64 位。各段通过一位进位连接。相邻的乘法树和写回逻辑会影响每一级可用的组合延迟预算。改变 [header.uh](header.uh) 中的 `LATENCY` 后，分段和跨级寄存器数可能随之变化。

下表是本例在不同 `LATENCY` 下的生成报告摘录。未拆分时，乘法单个节点的估算代价为 7.711。增加流水级可以缩短最长级的组合路径，也会增加需要对齐的数据量。这里的内部寄存器位数包含有效位，不含 IREG 和 OREG。

| LATENCY | 乘法分块 | 偏置加法段宽（低位在前） | 最长级估算 | 内部寄存器位数 |
| ---: | ---: | --- | ---: | ---: |
| 2 | 1×2 | 85 + 85 | 5.643 | 438 |
| 3 | 2×2 | 85 + 85 | 5.273 | 852 |
| 4 | 1×4 | 85 + 85 | 4.120 | 1400 |
| 5 | 2×4 | 21 + 43 + 42 + 64 | 3.188 | 2388 |
| 6 | 4×4 | 170 | 2.637 | 4085 |
| 7 | 4×4 | 170 | 2.637 | 4256 |
| 8 | 4×4 | 170 | 2.637 | 4427 |

将 `decomp=1` 改为 `decomp=0` 可比较生成结构。比较延迟时使用同一份开启拆分的报告中的 `intact_delay` 和 `final_delay`。两者使用相同权重，单位为相对代价。使用 `-d DIR` 或 `--config-dir DIR` 可替换调度使用的 JSON 配置文件。

[Main.utb](Main.utb) 用逐位移位和加减计算参考结果，覆盖负数、最高位、溢出、连续输入、空拍及流水线未排空时复位。设置环境变量 `VUL_REGRESSION_LEVEL=full` 可把每轮输入从 128 拍增加到 10,000 拍。
