# 两级流水线如何拒绝并重试输入

[Producer.vul](Producer.vul) 在自己的 Tick 中依次尝试发送 1、2、3。接收方 [Top.vul](Top.vul) 用 `ready=scale.can_push()` 控制握手，接受时调用 `scale.pushnext(data)`。第一级计算 `10 * x + age.get()`，第二级调用测试台的 `sink`。在第 3 拍之前，`sink` 拒绝所有请求。

[Main.utb](Main.utb) 从复位后的第 0 拍开始计数。下表的输入动作发生在本拍，输出为本拍提交后的值。

| 拍 | 入口 | compute 拍首的 x / age | writeback | valid | data |
| --- | --- | --- | --- | --- | --- |
| 0 | 接受 1 | 空 | 空 | 0 | 0 |
| 1 | 接受 2 | 1 / 1 | 空 | 0 | 0 |
| 2 | 拒绝 3 | 2 / 1 | 11 被拒 | 0 | 0 |
| 3 | 接受 3 | 2 / 2 | 交付 11 | 1 | 11 |
| 4 | 无 | 3 / 1 | 交付 22 | 1 | 22 |
| 5 | 无 | 空 | 交付 31 | 1 | 31 |
| 6 | 无 | 空 | 空 | 0 | 31 |

第 2 拍两个槽都已占用。`compute` 仍执行一次，`age.setnext()` 生效，这一拍算出的 21 被丢弃。第 3 拍 `sink` 首次接受，`compute` 用更新后的 age 重新计算，交付 22，同时入口接收 3。下一拍新项的 age 回到初值 1。

在主仓库根目录构建工具后，三个后端可使用同一个测试台。每条命令都应输出 `STAGED registered PASS`。

```bash
work=$(mktemp -d)
main=example/staged_pipeline/Main.utb
build/vulsimgen -m "$main" -o "$work/sim" && "$work/sim/run.sh"
build/vulrtlgen -m "$main" -o "$work/rtl" && "$work/rtl/run.sh"
build/vulrtlgen --circt -m "$main" -o "$work/circt" && "$work/circt/run.sh"
```
