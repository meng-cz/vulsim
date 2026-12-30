# 07. 预制件打包、清单与实现选择

[返回预制件文档索引](../10-components.md)

新建目录包时，先用 [模板](05-stubs.md) 生成接口、行为文件和测试台，然后通过 [分层验证](04-workflow.md#分层验证) 检查包。维护旧包时，可直接查阅[旧版清单](#旧版包布局与清单)和[版本迁移](08-dev.md#迁移和检查版本)。

## 创建和发布

简单组件只需一个与模块同名的文件。在文件开头的 `INTERFACE()` 声明配置和端口，随后编写普通 VUL 逻辑，参见 [DelayLine](../../../example-component/DelayLine.vul) 和 [RegFile](../../../example-component/RegFile.vul)。以下流程还会创建一个完整目录包、生成独立的仿真与 RTL 骨架，并测试归档。

```bash
work=$(mktemp -d)
build/vulcomp new Delay --single -o "$work/Delay.vul"
build/vulcomp inspect Delay -c "$work/Delay.vul" --type 'T=Int<37>'
build/vulcomp new Shift -o "$work/Shift"
build/vulcomp stub Shift -c "$work/Shift" -o "$work/stubs"
build/vulcomp validate Shift -c "$work/Shift"
build/vulcomp generate Shift -c "$work/Shift" --backend rtl -o "$work/generated"
build/vulcomp pack "$work/Shift" -o "$work/Shift.vulcomp"
build/vulcomp unpack "$work/Shift.vulcomp" -o "$work/copy"
build/vulcomp test Shift -c "$work/Shift.vulcomp"
build/vulcomp diff Shift -c "$work/copy" --seed 37
```

`new` 生成共享 VUL 实现和可运行的测试台。`stub` 按静态公开声明生成泛型 `sim/Shift.vul`、参数化 `rtl/Shift.sv` 和候选清单 `manifest.stub.json`，保留类型参数、条件端口和维度。重跑时已有文件列在 `preserved` 中。将需要的实现和清单条目放回包目录，补齐行为、复位和握手，再对不同参数分别运行 `validate`。具体流程和动态接口的适用范围见[生成预制件骨架](05-stubs.md)。

`generate` 导出当前规则的实现文件及依赖，输出目录须为空。生成完整工程仍使用 `vulsimgen` 或 `vulrtlgen`。`pack` 将包文件写为根部带清单的 ZIP，跳过指定的缓存目录及隐藏的骨架基线。归档和报告应放在包目录外。发布前用 `--dry-run` 检查文件清单，用 `--verify` 编译回读的归档。依赖包按各自清单单独分发，消费工程用 `-C` 或 `-c` 提供它们。

## 格式 1 的有序实现

下面的清单为 Shift 指定共享 VUL 实现和自测入口。完整字段见[清单 Schema](../../component/manifest.schema.json)。文件路径相对于包根，公开接口文件内直接写声明，行为文件中只写实现。包版本标识发布内容，模块源码中的 `VERSION` 仍按原规则选择。

```json
{
  "format_version": 1,
  "module": "Shift",
  "version": "1.0.0",
  "interface": "interface.vul",
  "test": "tests/Main.utb",
  "implementations": [
    {"id": "shared", "kind": "vul", "backend": ["sim", "rtl"], "source": "behavior.vul"}
  ]
}
```

- `interface_headers` 按依赖顺序列出公开的 `.uh`。包内私有模块列在实现的 `private_modules` 中，其他文件可分列在 `sources`、`headers`、`data` 或统一列入 `files`。省略时仅使用入口。私有模块按文件名解析，不会出现在库索引。显式 SV 编译单元列表中须包含一次入口，辅助文件排在使用者前面。
- 包级 `"dependencies":{"Stage":{"module":"DelayLine","version":"1.0.0"}}` 允许包内使用 `CHILD_INSTANCE(Stage, stage)`。使用精确版本，还可附上 `digest`。缺失、版本冲突、私有模块与依赖别名重名、递归都会导致失败。
- `id` 在包内唯一。先过滤后端，再按顺序选中首个匹配的 `when`。可引用绑定参数、派生值、选项、`bitwidth(T)`、`T.signed`、`target.vendor`、`target.family`、`target.backend`、`target.route` 和 `target.release`。用 `--vendor`、`--family` 指定目标。例如 `"when":"target.vendor == 'nativevul'"`。选中项失败会直接报错。
- `vul` 可供两后端共用。只需要两个直接入口时，可省略 `implementations` 并用 `"sim":"sim/Shift.vul", "rtl":"rtl/Shift.sv"`。仅仿真的 C++ 辅助代码放入 sim 实现。使用共同接口时，参数、端口顺序、方向、形状、握手和类型必须一致。
- `sv` 仅用于 RTL。`module` 指定顶层名，`parameters` 只传入明确列出的 SV 参数，如 `{"WIDTH":"bitwidth(T)","DEPTH":"DEPTH"}`。`ports` 可把公开引脚映射成实际引脚名，也可把多出的输入引脚接到 `1'b0` 或 `1'b1`。引脚形状见 [SystemVerilog 实现](06-implementations.md#systemverilog-实现)。`inspect` 的 `pins` 与 `stub` 使用相同接口。
- `generator` 使用 `produces` 声明输出种类。静态接口只需实现 `generate`。必须计算接口时，将 `interface` 改为含静态参数表 `parameters` 和 `describe` 入口的对象。见[生成器用法](09-protocol-v1.md)和[文件协议](../../component/protocol-v1.md)。

## 生成器授权与可复现构建

生成器是构建机上的程序。工具使用独立工作目录、路径检查、超时和日志上限，运行环境没有操作系统沙箱。静态浏览无需授权。运行 `describe` 和 `generate` 前，请审阅程序并用 `--trust` 指定本地开发目录或 `sha256:包摘要`。随库生成式案例的内置自测仅在包内容符合工具中登记的摘要时预授权，修改后需重新明确授权。不要对来源不明的包直接运行测试。

```bash
work=$(mktemp -d)
build/vulcomp generate ReductionTree -C example-component --param N=3 --param L=2 \
  --backend rtl --vendor generatedsv --trust example-component/ReductionTree \
  --cache "$work/cache" --report "$work/tree.json" -o "$work/tree"
```

`--timeout` 设置生成器超时秒数。若依赖包外的数据或环境，请[关闭跨进程复用](09-protocol-v1.md#缓存与常见诊断)。两后端生成器也接受 `--report`，报告包含各实例的路径、来源、规格、实现和统计。仿真和普通 RTL 输出写入 `components.lock.json`，发布 RTL 在顶层文件末尾的 `// VULCOMP_LOCK` 注释保留同一解析清单。目录包的调试位置指向原源码，归档或临时生成的 VUL 在非发布构建时另存于 `component-debug/`，便于在缓存和解包目录清理后查看调试映射。

## 旧版包布局与清单

下文以旧式格式 1 目录包为例。`simulation` 和 `rtl` 对象、默认 `header.uh` 和自动发现规则继续兼容。新包优先使用[有序实现](#格式-1-的有序实现)。迁移时增加 `version`、`interface`、`interface_headers`，把每个候选写成独立的实现项，显式列出私有模块、辅助文件和 SV 参数。

模块名以 `manifest.json` 中的 `module` 为准，用于 `CHILD_INSTANCE` 和输出目录。包目录名、`.vulcomp` 文件名及入口文件名可以各自命名。模块名使用 ASCII 字母、数字和下划线，首字符为字母或下划线。目录包与 ZIP 包使用相同的相对路径。ZIP 根目录直接包含 `manifest.json`、`header.uh` 和 `interface.vul`。

```text
OffsetRelay/
├── manifest.json
├── header.uh
├── interface.vul
├── sim/
│   ├── OffsetRelay.vul
│   ├── RelayAdder.vul
│   ├── relay_math.hpp
│   └── relay_math.cpp
└── rtl/
    ├── OffsetRelay.sv
    └── offset_relay_math.svh
```

| 必需文件 | 用途 |
| --- | --- |
| `manifest.json` | 记录包格式版本、模块名和实现文件 |
| `header.uh` | 按[项目头文件语法](../2-header.md)声明全局常量和类型。没有全局定义时可留空 |
| `interface.vul` | 声明仿真和 RTL 共用的参数与端口 |
| 仿真入口 `.vul` | 提供根仿真实现，每项实现用 `source` 指定路径 |

以下是 [OffsetRelay 的清单](../../../example-component/OffsetRelay/manifest.json)。

```json
{
  "format_version": 1,
  "module": "OffsetRelay",
  "simulation": {
    "source": "sim/OffsetRelay.vul"
  },
  "rtl": {
    "source": "rtl/OffsetRelay.sv"
  }
}
```

| 清单字段 | 要求 |
| --- | --- |
| `format_version` | 必填，整数 `1` |
| `module` | 必填，指定包的公开模块名 |
| `simulation` | 必填，单个实现对象或非空的有序实现数组，每项用 `source` 指向仿真入口 `.vul` |
| `rtl` | 可选，单个实现对象或非空的有序实现数组，每项用 `source` 指向 RTL 入口 `.sv` |

仅仿真包省略整个 `rtl` 字段。清单中的路径相对于包根目录，使用 `/` 分隔。文件须存在且为普通文件。工具拒绝绝对路径、含 `.` 或 `..` 的路径、符号链接和重复条目。

可以用以下命令打包并导入示例。

```sh
(cd example-component/OffsetRelay && zip -r ../../build/OffsetRelay.vulcomp .)
build/vulsimgen -m example/component_relay/Main.utb \
    --component build/OffsetRelay.vulcomp -o build/relay-from-zip
bash build/relay-from-zip/run.sh
```

## 按实例参数选择实现

旧式目录包的各个实现共用 `header.uh` 和 `interface.vul`。可以只给其中一个后端配置多种实现。生成器展开每个实例时，先确定 `PARAM` 覆盖值和 `COORD` 绑定值，再按公开接口的声明顺序求值。已有覆盖值的参数直接使用该值，其余参数按默认表达式计算，可以引用前面参数的实际值。最后用求值结果匹配当前后端的候选项。选择在生成时完成，无需运行时分支。

[StepCounter](../../../example-component/StepCounter/manifest.json) 在接口中声明 `PARAMETER(STEP, 1)` 和 `PARAMETER(DELTA, STEP * 2)`。当增量为零时，仿真和 RTL 均直接返回零，其他实例使用累加器。两个后端可以采用不同的规则顺序。

```json
{
  "format_version": 1,
  "module": "StepCounter",
  "simulation": [
    {
      "when": [{"parameter": "DELTA", "op": "==", "value": 0}],
      "source": "sim/Constant.vul",
      "files": []
    },
    {
      "source": "sim/Counting.vul",
      "files": ["sim/Accumulator.vul"]
    }
  ],
  "rtl": [
    {
      "when": [{"parameter": "DELTA", "op": "!=", "value": 0}],
      "module": "StepCounterActive",
      "source": "rtl/Active.sv",
      "files": ["rtl/step.svh"]
    },
    {
      "module": "StepCounterZero",
      "source": "rtl/Zero.sv",
      "files": []
    }
  ]
}
```

- 按数组顺序选取第一个满足条件的实现。省略 `when` 表示无条件匹配，只能放在末尾。可以省略兜底项，届时没有命中的实例会报错，诊断包含后端、实例路径和实际参数值。
- `when` 是非空数组，所有比较都必须成立。`parameter` 引用公开接口中的 `PARAMETER`，`value` 为有符号 64 位 JSON 整数。`op` 支持 `==`、`!=`、`<`、`<=`、`>` 和 `>=`。例如，用下面的条件选择步长在 1 到 4 之间且增量为正的实例。

```json
{
  "when": [
    {"parameter": "STEP", "op": ">=", "value": 1},
    {"parameter": "STEP", "op": "<=", "value": 4},
    {"parameter": "DELTA", "op": ">", "value": 0}
  ],
  "source": "sim/Counting.vul",
  "files": ["sim/Accumulator.vul"]
}
```

### 文件范围和编译顺序

每项的 `files` 列出相对于包根目录的辅助文件，入口由 `source` 自动加入。数组项省略 `files` 等效于 `[]`。单个对象省略 `files` 时沿用原有的入口目录递归发现规则，显式指定 `files` 即可限定范围。

| 后端 | 可列入 `files` 的文件 |
| --- | --- |
| `simulation` | 包内子模块 `.vul`、C++ 辅助源码 `.cpp` 和头文件 `.hpp`、ROM 数据 `.hex` 和 `.mem` |
| `rtl` | 辅助源码 `.sv`、头文件 `.svh` 和 `.vh`、数据 `.hex` 和 `.mem` |

工具在加载用到的包时检查清单中的路径、文件和条件参数名。生成时只使用当前后端命中的实现。不同实现可以有同名的私有 VUL 模块，每个实现按自己的文件列表解析。显式列出的 ROM 数据按当前 `.vul` 所在目录、包根目录的顺序解析，输出保留包内相对路径。共享文件按路径去重。C++ 辅助符号和 SV 模块名须能共同编译。

RTL 每项可通过 `module` 指定实际例化的 SV 顶层名，默认取包的公开模块名。同时选中的不同入口文件须使用不同的 SV 顶层名。工具按每项 `files` 中的顺序编译辅助 `.sv`，再编译该项入口。多项共享源码时会合并顺序约束，出现循环则报错。

### 运行示例

[示例工程](../../../example/component_variants/README.md) 的 [Top.vul](../../../example/component_variants/Top.vul) 声明了一个三元素数组。

```cpp
CHILD_INSTANCE(StepCounter, lanes, dims=[3], PARAM(STEP)=COORD(0));
```

三个实例的 `DELTA` 分别为 0、2、4。如果再指定 `PARAM(DELTA)=0`，三个实例会全部选中常量实现。保持示例原样运行，两条路径都应依次输出 `0 0 0`、`0 2 4`、`0 4 8` 三组计数值。

```sh
build/vulsimgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-sim
bash build/step-sim/run.sh
build/vulrtlgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-rtl
bash build/step-rtl/run.sh
```

## 包头与全局符号

`header.uh` 须自包含，导出的符号在项目中全局可见。包头与项目头的同名符号在声明种类和定义一致时合并，否则报错。

| 声明 | 比较内容 |
| --- | --- |
| `CONFIG` | 求值结果 |
| `ENUM` | 成员名、顺序和实际值 |
| `STRUCT` | 成员名、顺序、类型和数组维度 |
| `ALIAS` | 目标类型和数组维度 |

两个已使用的预制件在包头中定义同名符号时，工具报告重名。
