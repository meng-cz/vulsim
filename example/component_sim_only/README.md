# 仅仿真预制件与显式替换

[原包](../../example-component/SimCounter/manifest.json)只提供仿真实现。用库搜索加载它时，仿真打印 0、3、6、9，RTL 生成会报告 `Component SimCounter has no RTL implementation at top::counter`。

```sh
build/vulsimgen -m example/component_sim_only/Main.utb -C example-component -o build/counter-sim
build/counter-sim/run.sh
```

要在两个后端运行同一工程，显式选择[单文件 SimCounter](../component_v1/SimCounter.vul)。它保留了原包的 `STEP` 默认值、复位值与提交时序。测试台逐拍核对计数及回调次数。

```sh
build/vulsimgen -m example/component_sim_only/Main.utb -c example/component_v1/SimCounter.vul -o build/counter-vul
build/counter-vul/run.sh
build/vulrtlgen -m example/component_sim_only/Main.utb -c example/component_v1/SimCounter.vul -o build/counter-rtl
build/counter-rtl/run.sh
```
