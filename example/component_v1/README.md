# 用同一份调用源码验证不同实现

在仓库根目录构建工具后运行下列命令。安装目录内可去掉命令开头的 `build/`。每次运行时使用新的输出目录。

## 单文件泛型模块

[DelayLine](../../example-component/DelayLine.vul) 把输入保存在寄存器里。接受输入的下一拍可以查到新值，空拍保持。使用者在父模块中为类型参数指定项目头文件定义的结构体，再复用别名。

```cpp
MODULE_ALIAS(DelayedOp, DelayLine, TYPE(T)=MicroOp);
CHILD_INSTANCE(DelayedOp, ops, dims=[2]);
```

[测试台](delay/Main.utb) 分别给两个实例插入空拍，同时验证默认的 `uint32_t`、`Int<37>` 和结构体往返。首次写入后开始比较，复位后重新装入。

```sh
build/vulsimgen -m example/component_v1/delay/Main.utb -c example-component/DelayLine.vul -o build/delay-sim
bash build/delay-sim/run.sh
build/vulrtlgen -m example/component_v1/delay/Main.utb -C example-component -o build/delay-rtl
bash build/delay-rtl/run.sh
```

[RegFile](../../example-component/RegFile.vul) 默认有 128 项、8 个读端口和 4 个写端口，导出 7 位地址类型。所有读口观察已提交的值。同拍写冲突时，端口编号小的写入生效。[父模块](regfile/Top.vul) 用 `TYPEOF(rf, Address)` 引用子模块的公开地址类型。[测试台](regfile/Main.utb) 用平坦数组模拟读写顺序，定期使全部写端口竞争最后一个地址。

```sh
build/vulcomp inspect RegFile -C example-component --json
build/vulrtlgen -m example/component_v1/regfile/Main.utb -C example-component --circt -o build/rf-circt
bash build/rf-circt/run.sh
```

## 让 FIFO 传递嵌套结构体

[头文件](typed_fifo/header.uh)定义含嵌套标记的 75 位 DispatchOp。[父模块](typed_fifo/Top.vul)使用类型别名、父参数和子实例导出来决定寄存器队列的接口。[测试台](typed_fifo/Main.utb)写满再逐项读出，核对每个字段、高位和占用数。

```sh
build/vulcomp diff FIFO -C example-component --main example/component_v1/typed_fifo/Main.utb \
    --type T=Item --param 'DEPTH=LANES + bitwidth(T)/25' \
    --param 'ENABLE_FLUSH=WIDE && MODE == FALL_THROUGH' --option MODE=FALL_THROUGH \
    --release --report build/typed-fifo.json
```

覆盖后深度从 4 变为 5，每个后端应报告同一语义摘要及 10 条事件。测试台的 `capacity()` 读取 FIFO 导出的 `Size`，`occupancy()` 的返回类型跟随 `TYPEOF(pending, Count)`。

## 包内用例

目录包自带 `tests/Main.utb` 与示例调用模块，打成归档后仍可一起分发。以下命令中的 `--trust` 授权执行相应包内的 Python 脚本，使用修改过的包前应先检查脚本。

| 组件 | 验证内容 | 在仓库根目录运行 |
| --- | --- | --- |
| [FIFO](../../example-component/FIFO/README.md) | 16 种配置，C++ 模型、共享 VUL 和手写 RTL | `build/vulcomp diff FIFO -C example-component --seed 37` |
| [ReductionTree](../../example-component/ReductionTree/README.md) | 12 种配置，生成 VUL 或 SV | `build/vulcomp diff ReductionTree -C example-component --trust example-component/ReductionTree --seed 37` |
| [BankedMemory](../../example-component/BankedMemory/README.md) | 8 个私有 Bank，4R2W 仲裁，同址写优先，两拍读返回 | `build/vulcomp diff BankedMemory -C example-component --trust example-component/BankedMemory --seed 37` |

`VUL_SEED` 和 `VUL_CYCLES` 控制各测试台的随机种子和随机拍数，默认分别为 37 和 1000。测试台会额外执行定向边界序列。日志中 `EVENT` 行使用逻辑层次路径，屏蔽无效负载，保留握手控制和复位标记。错误行以 `E_TIMING` 开头，包含首个错误周期、实例和种子。

在完整源码树中，运行 `python3 regression/generator_components_v1.py --case A41 --seed 37` 可检查 FIFO 的全部实现组合。换用 A32、A42、A44 可分别检查归约树、分 Bank 存储及延迟线与差分反例。
