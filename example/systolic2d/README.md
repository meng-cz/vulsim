# 2×2 脉动阵列

[Top.vul](Top.vul) 声明了一个 2×2 的 `mesh`。4 个 [DiagNode](DiagNode.vul) 参数相同，仿真共用一个 C++ 类，RTL 共用一个模块定义。每个节点用独立的 `datareg` 保存输入，并在收到输入的当拍把数据加 1 后传给下游。

[Main.utb](Main.utb) 每拍检查 4 个节点的寄存器和边界输出。以第 0 拍为例，左上角收到 1，右下角沿对角线收到 2，右边界收到 3。左下角收到 10，通过 `spill` 输出 11。右上角没有输入，寄存器保持为 0。

在仓库根目录构建工具后运行以下命令。

```bash
build/vulsimgen -m example/systolic2d/Main.utb -f -o build/mesh-sim --trace 'top::mesh[1][1].datareg'
bash build/mesh-sim/run.sh
build/vulrtlgen -m example/systolic2d/Main.utb -f -o build/mesh-rtl
bash build/mesh-rtl/run.sh
```

两次仿真均应输出 `systolic2d PASS`。`build/mesh-sim/trace.vcd` 中只有右下角节点的寄存器，4 拍的值依次为 2、3、4、5。

以下命令分别检查类定义、包含 4 个对象的数组、共享的 `right_out` 包装函数、RTL 模块定义和硬件实例，预期依次输出 1、1、1、1、4。

```bash
grep -c '^class DiagNode_sim_top_mesh {' build/mesh-sim/sim/top/mesh.decl.hpp
grep -c 'std::array<DiagNode_sim_top_mesh, 4>' build/mesh-sim/sim/top.decl.hpp
grep -c '__wrapper_DiagNode_sim_top_mesh_right_out(' build/mesh-sim/sim/top.decl.hpp
grep -c '^module DiagNode_sim_top_mesh(' build/mesh-rtl/sim/top/mesh.sv
grep -c '^DiagNode_sim_top_mesh ' build/mesh-rtl/sim/top.sv
```

参数绑定对定义数量的影响见[阵列化的生成行为](../../doc/userguide/8-arrayization.md#生成行为)。带乘加和空拍的示例见 [4×4 矩阵乘法回归](../../regression/array/README.md)。
