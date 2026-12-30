# 有符号 8 位矩阵乘法脉动阵列

[Top.vul](Top.vul) 用 4×4 个 [PE](PE.vul) 计算矩阵乘积 `C = A × B`。输入矩阵 A、B 的形状分别为 4×K、K×4。每个 PE 保存一个输出元素，内积长度 K 由输入次数决定。[测试台](Main.utb) 取 K = 8。

## 如何输入一组矩阵

每个有效周期调用一次 `push(column, row, first)`。第 k 次调用传入 A 的第 k 列和 B 的第 k 行。仅 k = 0 时将 `first` 置为 `true`。省略一次调用会插入一个空拍，已经进入阵列的数据继续前进。

```cpp
for (int k = 0; k < K; ++k) {
    Vector8 column{}, row{};
    for (int lane = 0; lane < SIDE; ++lane) {
        column[lane] = a[lane][k];
        row[lane] = b[k][lane];
    }
    push(column, row, k == 0);
    sim_nextcycle();
}
for (int t = 0; t < 2 * SIDE; ++t) sim_nextcycle();
const auto c = snapshot();
int32_t c00 = c[0][0].to<int32_t>();
```

`snapshot()` 读取所有累加寄存器的当前值。读取完整矩阵前需等待最后一项到达右下角。读取后可以直接提交下一组矩阵，首项标记会随数据到达每个 PE，并用新乘积覆盖上一组的累加值。

## 数据如何对齐

Top 先将输入保存到 `input_frame`。第 i 路在进入阵列前再延迟 i 拍，4 路共用 0 + 1 + 2 + 3 = 6 个延迟位置。每个位置同时保存 A、B 元素及首项、有效标记。

- A 从左向右传递，每拍前进一列。
- B 从上向下传递，每拍前进一行。
- 第 i 行、第 j 列的 PE 同时收到 `A[i][k]` 和 `B[k][j]`。两个输入都有效时才更新累加器。

若第 k 对输入在周期 t 提交，`C[i][j]` 的第 k 次乘加结果在周期 `t + i + j + 2` 的 `sim_nextcycle()` 返回后可见。例如，连续 8 拍输入时，最后一对输入在第 7 拍提交，左上角在第 9 拍完成，右下角在第 15 拍完成。周期从 0 开始编号。

两个 `Int<8>` 操作数分别调用 `.sint()` 按补码解释。乘积为 `Int<16>`，再用 `.sint()` 符号扩展到 `Int<32>` 后累加。溢出时保留低 32 位。

## 运行与检查

在 FULL 构建的 `build/` 目录或独立安装包根目录执行。

```bash
work=$(mktemp -d)
main=example/systolic_int8/Main.utb
./vulsimgen -m "$main" -o "$work/sim"
"$work/sim/run.sh"
./vulrtlgen -m "$main" -o "$work/rtl"
"$work/rtl/run.sh"
./vulrtlgen --circt -m "$main" -o "$work/circt"
"$work/circt/run.sh"
```

三个版本均应输出 `systolic_int8 PASS: 66 matrices, 1381 cycles`。测试台先检查 8 项 `(-128) × (-128)` 和 `(-128) × 127` 的累加结果 131072 和 -130048，再检查 64 组随机矩阵。每拍都按输入时刻和行列号计算参考值，核对全部 16 个输出。

从更小的阵列开始理解数据传递，可先看 [2×2 脉动阵列](../systolic2d/README.md)。
