# 06 计数器示例

[目录](README.md) · [上一章](05-generation.md) · [下一章](07-snapshot.md)

本例检查一次参数修改和撤销对[工程状态](04-validation.md)的影响。构造时按下列顺序加入单元和节点，所有调用使用同一个 `Project`。可运行的 [C++ 完整程序](../development/vulir.md#完整程序)只读取生成结果，不执行仿真。

## 输入

1. `AddUnit` 添加模块 `Counter`（ID `mod.Counter`）。参数 `WIDTH` 的节点 ID 为 `width`，默认表达式为 `"8"`。寄存器 `value` 和查询 `readValue` 的类型都是 `Int<WIDTH>`。复位将寄存器置为 254，每拍执行 `value.setnext(value.get() + 1);`。查询返回 `value.get()`。
2. `AddUnit` 添加测试台 `bench`，声明返回 `Int<8>` 的 `readValue`。此时缺少仿真块，格式检查通过，语法检查失败。再用 `AddNode` 添加仿真块 `bench.run`，复位后连续四次先读出计数值再调用 `sim_nextcycle()`。
3. 用 `SelectTop{"Counter", "bench"}` 保存入口。取出 `GetNode{"width"}` 返回的节点副本 `width`，设置 `width.attrs["default"] = "13"` 并提交修改。

## 观察结果

| 执行位置 | 预期结果 |
| --- | --- |
| `UpdateNode{width}` 之后 | 位宽从 8 变为 13，设计仍可编辑。测试台的 `readValue` 仍返回 8 位，`assess(ProjectState::Valid)` 失败，状态为 `Editable`。 |
| `undo()` 和 `analyze()` 之后 | 位宽恢复为 8，语义检查通过，`analysis.state` 为 `Valid`。 |
| `simgen()` 之后 | 仿真工程生成成功，`sim.state` 为 `Buildable`，`sim.files` 包含 `run.sh`。 |
| `rtlgen(hardware)` 之后 | `hardware.entry = Entry{"Counter"}`，本次只选择硬件顶层，`rtl.files` 包含 `top.sv`。工程里保存的入口仍然带有 `bench`。 |

运行生成的仿真工程，四次读数应依次为 `254 255 0 1`。`setnext` 在提交后可见，8 位计数值在 255 后回绕。

[目录](README.md) · [上一章](05-generation.md) · [下一章](07-snapshot.md)
