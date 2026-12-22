# GeneratedCounter

[清单](manifest.json) 静态给出三个整数参数。`STEP` 为每拍增量，默认 2。`BIAS` 为复位值，默认 0。`LOOKAHEAD` 为额外查询数量，默认 0，上限 16。计数器按无符号 32 位回绕。

[生成器](generate.py) 演示了推荐的对象写法。公开接口和 VUL 实现分别返回一个对象，SDK 负责写出源文件与协议结果。

1. `describe` 返回含 `VulRequire` 和 `VulQuery` 的 `VulInterface`。除了当前值 `count`，还用 `result.append(VulQuery(name=f"ahead{i}", type="uint32_t"))` 追加未来第 `i` 拍的预测值。
2. `generate` 遍历 `spec.queries` 计算偏移。仿真后端返回由 `VulRegister`、`VulTick` 和 `VulQueryImpl` 构成的 `VulModule`，查询实现继承接口中的返回类型。RTL 后端调用 `module.emit_sv` 生成带唯一模块名的 SystemVerilog。

在仓库根目录先读取参数，再检查脚本并授权执行。`info` 无需执行第三方代码，动态接口的 `inspect` 只运行 `describe`。协议细节见[文件协议 V1](../../doc/component/protocol-v1.md)。

```sh
build/vulcomp info GeneratedCounter -C example-component --json
build/vulcomp inspect GeneratedCounter -C example-component --trust example-component/GeneratedCounter --param LOOKAHEAD=3 --json
build/vulcomp generate GeneratedCounter -C example-component --trust example-component/GeneratedCounter --backend rtl -o build/counter-export
build/vulcomp diff GeneratedCounter -C example-component --trust example-component/GeneratedCounter --seed 37
```

要单独调试生成器，可保存一份已绑定的接口预览并回放。下列命令在新临时目录中生成带两个预测查询的仿真实现。打开 `$work/run/generated/` 查看 VUL 源文件和 `result.json`。把 `--backend sim` 换成 `--backend rtl` 可以检查生成的 SV。

```sh
work="$(mktemp -d)"
pkg=example-component/GeneratedCounter
build/vulcomp explain "$pkg" --trust "$pkg" --backend sim --param LOOKAHEAD=2 --report "$work/preview.json"
build/vulcomp replay "$work/preview.json" --script "$pkg/generate.py" --trust "$pkg" -o "$work/run"
```

[示例工程](tests/Top.vul) 同时实例化默认计数器和带 3 个预测查询的计数器。[测试台](tests/Main.utb) 逐拍检查计数、预测、32 位溢出与中途复位。
