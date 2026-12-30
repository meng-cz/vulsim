# 2×2 脉动阵列

[Top.vul](Top.vul) 声明了一个 2×2 的 `mesh`。4 个 [DiagNode](DiagNode.vul) 参数相同，仿真共用一个 C++ 类，RTL 共用一个模块定义。每个节点用独立的 `datareg` 保存输入，并在收到输入的当拍把数据加 1 后传给下游。

[Main.utb](Main.utb) 每拍检查 4 个节点的寄存器和边界输出。以第 0 拍为例，左上角收到 1，右下角沿对角线收到 2，右边界收到 3。左下角收到 10，通过 `spill` 输出 11。右上角没有输入，寄存器保持为 0。

在 FULL 构建的 `build/` 目录或独立安装包根目录执行。

```bash
work=$(mktemp -d)
main=example/systolic2d/Main.utb
./vulsimgen -m "$main" -o "$work/sim" --trace 'top::mesh[1][1].datareg'
"$work/sim/run.sh"
./vulrtlgen -m "$main" -o "$work/rtl"
"$work/rtl/run.sh"
```

两次仿真均应输出 `systolic2d PASS`。`$work/sim/trace.vcd` 中只有右下角节点的寄存器，4 拍的值依次为 2、3、4、5。

参数绑定对定义数量的影响见[阵列化的生成行为](../../doc/userguide/8-arrayization.md#生成行为)。带乘加和空拍的示例见 [4×4 矩阵乘法](../systolic_int8/README.md)。
