# ReductionTree

[接口](interface.vul) 以 `T` 的打包位宽作为每路无符号输入的宽度，默认是 `Int<16>`。共 `N` 路，输入 0 位于总线低端。结果类型 `Result` 为 `Int<bitwidth(T)+clog2(N)>`。连续输入的最小间隔是 1 拍，没有输出背压。

| `L` | 事务协议 |
| --- | --- |
| 0 | `reduce(inputs, value)` 直接返回本拍结果 |
| 1 到 64 | 通过 `reduce(inputs)` 发起请求，在第 `n+L` 拍检查 `valid()`，有效时读取 `sum()`。空拍以无效标记传播，复位清除在途项 |

[生成器](generate.py) 用同一个树形分层算法生成 VUL 和 SV。每层相邻两项相加前先零扩展一位，奇数尾项同样扩展并经过相同的寄存器边界。寄存器尽量均匀地分布在各层，多余延迟在树的输出端补齐。默认生成 VUL，以便复用普通的仿真和综合流程。测试目标 `--vendor generatedsv` 在 RTL 后端生成带唯一模块名的 SV。

编写 VUL 生成器时，推荐像 `vul_tree` 一样直接返回 `VulModule`。用 `VulExpr.at` 取出输入，用 `VulRegister` 建立流水级。端口签名由 `interface.vul` 的 `WHEN` 分支决定。`VulServiceImpl("reduce", reduce_body)` 只提供行为，零拍配置在服务中赋值，多拍配置再添加 `VulTick` 和两个 `VulQueryImpl`。

在仓库根目录检查脚本后再执行带授权的命令。

```sh
build/vulcomp inspect ReductionTree -C example-component --param N=3 --param L=0 --json
build/vulcomp diff ReductionTree -C example-component --trust example-component/ReductionTree --seed 37
build/vulcomp diff ReductionTree -C example-component --trust example-component/ReductionTree --vendor generatedsv --seed 37
```

[调用示例](tests/ReductionLane.vul) 在 `WHEN` 分支中分别绑定组合与多拍接口。[测试台](tests/Main.utb) 将 1、3、16、32 路分别与 0、2、3 拍延迟组合，使用独立整数求和并按到期拍检查每路结果与有效位。
