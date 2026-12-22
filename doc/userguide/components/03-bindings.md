# 03. 预制件参数追踪与实例配置

[返回预制件文档索引](../10-components.md)

预制件作者可以先用 `inspect` 验证接口，再用 `explain --main` 查看具体调用点。下面的命令在源码根目录运行，使用 [FIFO](../../../example-component/FIFO/interface.vul) 和 [自定义结构体示例](../../../example/component_v1/typed_fifo/Top.vul)。

## 看清表达式如何求值

```bash
build/vulcomp inspect FIFO -C example-component \
  --type 'T=Int<7>' --param 'DEPTH=2*bitwidth(T)' --json
```

在输出的 `binding_trace.DEPTH` 中，`expression` 为 `2*bitwidth(T)`，`dependencies` 记录 `T` 为 `Int<7>`、`bitwidth(T)` 为 7，`value` 为 14。沿着 `binding_trace.COUNT_WIDTH` 和 `binding_trace.Count` 可以看到计数位宽为 4，导出类型为 `Int<4>`。追踪只记录求值时实际读取的符号和内建函数。条件表达式跳过的分支不会产生依赖。

| 字段 | 如何解读 |
| --- | --- |
| `kind`、`value`、`width` | 声明种类和最终值。类型给出规范名称及打包位宽，布尔值和选项保留各自的语义 |
| `origin` | `default` 为声明默认值，`test` 为测试入口参数，`instance` 为子实例传参，`alias` 为模块别名传参，`coordinate` 为坐标绑定，`cli` 为传给原生工具的覆盖，`derived` 和 `export` 为计算结果 |
| `location` | 对应声明或传参宏的文件、行和列。归档内的文件用 `包名.vulcomp!/interface.vul` 这样的路径表示。命令行传入的表达式用 `<command line>` 和零行列表示 |
| `expression`、`dependencies` | 原始表达式及其直接读取的值。父作用域中的同名符号优先于其他传入的绑定 |
| `alias`、`coordinate_axis` | 引入绑定的模块别名，或 `COORD` 使用的维度编号，从 0 开始 |
| `declaration`、`replaces` | 显式传参对应的声明和被覆盖的原始绑定。工具不会为追踪额外求值被跳过的表达式 |
| `layer`、`input_file` | `vulcomp` 给原生 `origin=cli` 补充的输入来源。层级包括 `cli`、`config`、`matrix`，来自文件时可查看文件路径 |

报告中的 `sources` 仍然只区分 `explicit` 和 `default`。路径、表达式和追踪信息不参与 `semantic_key` 的计算。相同参数值可以共享特化，实例各自保留自己的来源。

## 只修改一个实例

[包内测试](../../../example-component/FIFO/tests/Top.vul) 使用 16 个通道。[通道模块](../../../example-component/FIFO/tests/Lane.vul) 按通道编号求出默认深度 `D`。单独预览第 1 号通道的队列，把它的深度从 1 改为 2。

```bash
build/vulcomp explain FIFO -C example-component \
  --main example-component/FIFO/tests/Main.utb \
  --instance 'top.lane[1].q' --param 'DEPTH=D+1' --json
```

`--instance` 按 VUL 逻辑实例名精确匹配。上例也可写成 `'lane[1].q'` 或报告中的 `'sim::top::lane[1]::q'`。每层数组都要写出全部坐标，二维数组使用 `cells[1][0]`。一次只选一个实例，不支持通配符。省略此选项会将覆盖应用到被测预制件的所有实例。测试入口本身及其他实例仍参与整个工程的展开和运行。

- `TYPEOF`、`VALUEOF` 预览和实际子实例共用该位置的参数。覆盖可以读取同一数组其他元素的导出。循环读取自己正在计算的导出会报告 `E_CYCLE`。
- 数组末端可以用 `--param 'ID=COORD(0)'` 绑定第一个轴。其他命令行表达式需要读取这个 `ID` 时必须选定具体元素。例如 `--instance 'top.cells[1][0]' --param 'ID=COORD(0)' --param 'N=ID+3'`，此处 `ID` 为 1，`N` 为 4。该写法要求父作用域没有遮蔽 `ID` 的同名常量。
- 路径格式错误会报告 `E_ARG`。路径不存在、坐标越界或路径对应的实例并非指定的包时，工具报告 `E_BIND`。如果配置改变了接口，还需要让父模块的连接满足新接口。

`explain --main` 会展开工程，跳过测试执行。上述通道测试按固定深度构建参考队列，改变深度后应同步调整参考模型。下一节用能读取真实容量的测试运行对比。

## 保存表达式并跨后端复用

[示例头文件](../../../example/component_v1/typed_fifo/header.uh) 定义了 75 位的 `DispatchOp`，父模块用 `Item` 引用它。`configure` 将配置写入 JSON，保留用户类型名和表达式。运行时再次传入库和测试入口，以便在实际调用点解析它们。

```bash
MAIN=example/component_v1/typed_fifo/Main.utb
build/vulcomp configure FIFO -C example-component --main "$MAIN" \
  --instance top.pending --type T=Item --param 'DEPTH=LANES+bitwidth(T)/25' \
  -o fifo-config.json --json

build/vulcomp explain FIFO -C example-component --main "$MAIN" \
  --config fifo-config.json --json
build/vulcomp diff FIFO -C example-component --main "$MAIN" \
  --config fifo-config.json --report fifo-diff.json
```

这个例子中 `LANES=2`，因此队列深度为 5。`binding_trace.DEPTH.replaces` 指向原来在 `OpQueue` 中写下的表达式 `2 * LANES`。对比报告按后端分组，例如 `instances.sim[0].binding_trace`。只运行仿真可改用 `test`。环境未安装 CIRCT 时可在 `diff` 命令中加 `--no-circt`。

配置可以手写。下面的文件与示例使用相同的实例路径和参数。

```json
{
  "format_version": 1,
  "module": "FIFO",
  "instance": "top.pending",
  "types": {"T": "Item"},
  "parameters": {"DEPTH": "LANES+bitwidth(T)/25"},
  "options": {},
  "headers": [],
  "target": {"release": false}
}
```

- `parameters` 接受整数、布尔值和表达式字符串。类型填入 `types`，选项填入 `options`。独立预览工程类型时，用 `--header` 按依赖顺序传入 `.uh` 文件。配置中的 `headers` 按配置文件所在目录解析。
- `target` 可记录 `backend`、`circt`、`vendor`、`family`、`release`。打算跨后端共用配置时，可以像本例一样省略 `backend`。
- 对同一参数，命令行绑定优先级最高，其次依次为测试矩阵中具体案例的值、矩阵各参数的组合值、配置文件和源码绑定。用 `--param 'DEPTH=LANES*3'` 即可临时覆盖保存的深度，无需修改文件。

## 在原生生成器中查看全工程

`vulsimgen` 和 `vulrtlgen` 用 `--test-component FIFO` 指定要覆盖的包。原生报告的 `instances` 数组包含所有实例，可以通过 `selected` 找到目标，再对照其余实例的参数。直接生成工程时省略 `--report` 就无需采集绑定追踪。

```bash
build/vulsimgen -m example-component/FIFO/tests/Main.utb -C example-component \
  --test-component FIFO --instance 'top.lane[1].q' --param 'DEPTH=D+1' \
  --report-only --report all-bindings.json -o fifo-preview
```

更多接口、包导入和测试约定见[在工程中使用预制件](02-usage.md)。
