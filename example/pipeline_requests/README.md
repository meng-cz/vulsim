# 在流水线中查询单价并提交订单

[Checkout.vul](Checkout.vul) 每周期可接收一笔订单。`push` 在边沿 k 写入商品编号、数量和有效位。下表使用 [header.uh](header.uh) 中的默认级数。

| 时机 | 操作 |
| --- | --- |
| 边沿 k 后，第 1 级 | 接收有效订单。无效输入不发请求 |
| 边沿 k+1 后，第 2 级 | 数量非零时，通过 `price` 查询商品编号加 100 对应的单价 |
| 边沿 k+3 后，第 4 级 | 查询成功时，调用 `post` 提交商品编号和总金额，取得回执 |
| 边沿 k+5 | `done()` 表示本周期有结果。`result()` 返回商品编号与回执之和。未提交时回执按 0 计算 |

[Main.utb](Main.utb) 用周期号参与计算单价和回执，逐周期检查两个请求的参数、调用次数和写回数据。编号为 5 的倍数时拒绝查询，编号为 7 的倍数时插入空拍。

在 FULL 构建的 `build/` 目录或独立安装包根目录执行。

```bash
work=$(mktemp -d)
main=example/pipeline_requests/Main.utb
./vulsimgen -m "$main" -o "$work/sim"
"$work/sim/run.sh"
./vulrtlgen -m "$main" -o "$work/rtl"
"$work/rtl/run.sh"
./vulrtlgen --circt -m "$main" -o "$work/circt"
"$work/circt/run.sh"
```

三个版本均应输出 `Checkout pipeline PASS`。修改级数时保持 `1 <= PRICE_STAGE <= POST_STAGE <= TOTAL_LATENCY`。声明规则和无写回示例见[流水线块](../../doc/userguide/3-module.md#310-流水线块-pipeline)。
