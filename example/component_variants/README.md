# 按实例参数选择计数器实现

[Top.vul](Top.vul) 将三个计数器的数组坐标绑定到 `STEP`。[公开接口](../../example-component/StepCounter/interface.vul) 用 `STEP * 2` 计算 `DELTA` 的默认值。[预制件清单](../../example-component/StepCounter/manifest.json) 根据 `DELTA` 分别选择仿真和 RTL 入口。

| 实例 | STEP | DELTA | 仿真入口 | RTL 模块 |
| --- | ---: | ---: | --- | --- |
| `lanes[0]` | 0 | 0 | `sim/Constant.vul` | `StepCounterZero` |
| `lanes[1]` | 1 | 2 | `sim/Counting.vul` | `StepCounterActive` |
| `lanes[2]` | 2 | 4 | `sim/Counting.vul` | `StepCounterActive` |

从仓库根目录运行三个后端。第三条生成命令需要 `circt-opt`。

```sh
build/vulsimgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-sim
bash build/step-sim/run.sh
build/vulrtlgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-rtl
bash build/step-rtl/run.sh
build/vulrtlgen --circt -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-circt
bash build/step-circt/run.sh
```

在独立安装包根目录运行时，将生成命令中的 `build/vulsimgen` 和 `build/vulrtlgen` 分别换成 `./vulsimgen` 和 `./vulrtlgen`，其余路径保持不变。

[测试台](Main.utb) 每周期打印三个计数值。三条路径应输出相同的三行结果。

```text
step counters: 0 0 0
step counters: 0 2 4
step counters: 0 4 8
```

查看 `build/step-rtl/sim/top.sv` 可以确认第一个实例使用常量模块，后两个实例共用累加器模块并分别传入 2 和 4。`build/step-rtl/components.f` 中每份选中的 SV 源码只出现一次。
