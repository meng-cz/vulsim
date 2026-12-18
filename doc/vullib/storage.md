# `vullib/memory/storage.hpp` 寄存器实现

## 标量寄存器

`VulRegister<T, WRPortNum>` 保存当前值、候选写入和复位值。写端口数范围是 1 到 63。`VulRegisterImpl1<T>` 是单端口实现的别名。

| 操作 | 行为 |
|---|---|
| `get()`、转换为 `const T&` | 读取当前拍已提交值 |
| `setnext<P>(value)` | 提交一笔候选写入，默认端口为 0 |
| `holdnext()` | 保持当前值，取消本拍的普通写入 |
| `resetnext()` | 在下一次提交时载入复位值，优先于保持与写入 |
| `apply_next_tick()` | 应用本拍最终操作，再清空候选状态 |
| `_set_reset_value(value)` | 设置复位值，当前值不变 |
| `_reset()` | 立即载入复位值，丢弃尚未提交的写入、保持和复位请求 |

当前值和复位值默认初始化为 `T{}`。所有普通写入只在提交时可见。若多个端口写入同一个寄存器，编号最小的端口获胜，与调用顺序无关。单个端口在同一拍内只允许写入一次，调试构建会检查重复写入。定义 `NDEBUG` 后省略检查，重复写入的结果无保证。

`PendingWrite<T, Ports>` 将操作状态编码为一个字节。低于 `Ports` 的数值表示当前获胜端口，其余三个状态是空闲、保持、复位。空闲时提交直接返回，保持时只清状态。普通写入和复位分别从候选值和复位值复制到当前值。这样可以避免大结构体在空闲周期反复复制。

## 寄存器数组

`VulRegisterArray<T, Size, WRPortNum>` 的每个下标独立仲裁。通过 `operator[]` 读取已提交值，使用 `setnext<P>(index, value)` 写入。同一个端口可以在一拍内写入不同下标。`holdnext(index)` 和 `resetnext(index)` 只作用于一个元素，省略下标时作用于整个数组。

构造时可传入一个初值。`_set_reset_value` 接受单个值或包含所有元素初值的 `std::array<T, Size>`。`_reset()` 立即恢复整组初值并清空所有待提交操作。

- 当 `Size <= 4`，或 `Size <= 16` 且 `sizeof(T) <= 8` 时，`VulRegisterArrayFullImpl` 在提交时遍历所有元素，每个元素按标量规则提交。
- 其他情况使用 `VulRegisterArrayDirtyImpl`。第一次写入、保持或复位某下标时将它加入 `dirty_indices_`。同拍再次访问由该元素的非空闲状态判重。提交只访问记录过的下标，结束后清空计数。当前值连续存放，便于读端口查找。

## 流水线端点和测试

`PipelineWriteView` 只公开输入端点的 `setnext`。`PipelineReadView` 只公开输出端点的读取接口。流水线输出与其他寄存器在同一提交阶段更新。

[写端口契约测试](../../regression/vullib/cpp/storage_write_contract.cpp) 检查优先级、保持、复位和重复写入断言。[随机测试](../../regression/vullib/cpp/storage_ub_stress.cpp) 使用独立模型检查标量、数组和结构体数据。
