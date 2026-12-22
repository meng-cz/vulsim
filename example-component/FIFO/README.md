# FIFO

[公开接口](interface.vul) 声明元素类型 `T`、深度 `DEPTH`、冲刷开关 `ENABLE_FLUSH` 与选项 `MODE`。默认配置为 16 个 `uint32_t`，关闭冲刷，空队列不旁路。计数类型 `Count` 宽度为 `clog2(DEPTH+1)`，可以表示满状态。公开常量 `Size` 给出容量。

```cpp
CHILD_INSTANCE(FIFO, q, TYPE(T)=uint32_t, PARAM(DEPTH)=16,
               PARAM(ENABLE_FLUSH)=true, OPTION(MODE)=FALL_THROUGH);
USE_CHILD_QUERY(q, count, occupancy, TYPEOF(q, Count));
USE_CHILD_SERVICE(q, flush, clear_queue);
USE_CHILD_SERVICE(q, cycle, offer, ARG(bool) in_valid, ARG(uint32_t) data,
                  ARG(bool) out_valid, RESP(bool) in_ready,
                  RESP(bool) out_ready, RESP(uint32_t) item);
```

## 如何发起事务

- **双向并发**请调用一次 `offer(push, data, pop, can_push, can_pop, item)`。两个方向各按自己的 `valid && ready` 成交。满时若有出队，入队也能成交。深度为 1 时同样返回原队首并保存新元素。
- **单向操作**可直接使用带握手的 `enq(data)`、`deq(item)`。如果同拍分开使用，按 `enq` 再 `deq` 的顺序调用。先执行的入队只看已提交的容量，满时会被拒绝。需要满队同拍替换时应改为联合调用 `cycle`。不要在一拍内混用两套调用方法。
- **空队列**在 `NORMAL` 模式下拒绝出队。`FALL_THROUGH` 模式下可旁路同拍入队的数据，两个方向同时成交时占用保持 0。只在出队成交时读取 `item`。
- **复位和冲刷**都清空队列，复位优先。启用 `ENABLE_FLUSH` 后，先发起 `flush` 再提交本拍请求，进出均会被拒绝。关闭后该端口从接口消失。`count` 观察提交后的占用，不能预先看到本拍操作。

[清单](manifest.json) 默认选择 [C++ 环形缓冲](sim/FIFO.hpp) 或[手写 SV](rtl/FIFO.sv)。模型使用 `collect`、`decide` 联合处理进出请求，`commit` 才改写存储。SV 按 `bitwidth(T)` 实例化数据宽度，未启用的冲刷输入接零。两个后端都支持用测试目标 `--vendor nativevul` 选择[共享 VUL](FIFO.vul)。

在仓库根目录执行下列命令。

```sh
build/vulcomp inspect FIFO -C example-component --param DEPTH=16 --option MODE=FALL_THROUGH --json
build/vulcomp test FIFO -C example-component
build/vulcomp diff FIFO -C example-component --vendor nativevul --seed 37
```

[调用示例](tests/Lane.vul) 根据数组坐标选择配置。16 路覆盖深度 1、3、16、32 与两种模式、两种冲刷配置的笛卡尔积。[记分板](tests/Main.utb) 在每个有效沿用独立的 `std::deque` 核对占用、握手和出队数据。
