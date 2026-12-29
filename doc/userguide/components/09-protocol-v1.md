# 09. VUL 预制件生成器文件协议 V1

[返回预制件文档索引](../10-components.md)

VUL 工具在构建机上通过 UTF-8 JSON 文件调用生成器。清单的 `format_version` 和协议的 `protocol_version` 都是整数 1，独立演进。普通模块和直接交付 VUL 或 SV 的包无需生成器。可执行程序无需链接编译器，也无需依赖 Python。完整的声明式接口示例见 [ReductionTree](../../../example-component/ReductionTree)，生成私有模块的例子见 [BankedMemory](../../../example-component/BankedMemory)。[JSON Schema](../../component/protocol-v1.schema.json) 描述请求和结果的形状。路径、模块身份、依赖、类型和实际接口还由展开器检查。

## 生命周期和授权

1. 库索引只读名称和清单。静态接口由 VUL 前端解析。动态接口的参数声明也必须完全静态可读。
2. 实参绑定后，仅对动态接口调用 `describe`。工具将返回的声明连同静态参数声明交给同一解析器，检查约束、派生、导出和端口并冻结规格。单独预览允许存在尚未从连接推导出的 ASYNC 字段。
3. 工具按后端和清单顺序选中第一条匹配规则。在规格完整且需要生成实现时，才执行该规则的 `generate`。出错直接停止。一个包可以对不同后端或目标选择不同实现。
4. 每次调用使用新工作目录。生成器应在收到的输出位置写完文件后退出，成功状态码为 0。工具校验文件和协议，将代码送入所选后端的正常处理路径。脚本不参与仿真周期。

生成器是任意本地程序。运行环境没有 OS 沙箱，必须先审阅程序和依赖。默认拒绝运行，命中缓存时仍需授权。可重复传入 `--trust /已审阅的目录`，仅限该目录内的开发包或归档。也可用 `--trust sha256:摘要` 只认可一个包的内容，摘要见未授权提示或规格中的 `resolution`。嵌套依赖的生成器必须分别在授权范围内。

以审阅过的 ReductionTree 为例，在仓库根目录执行以下命令。第二次生成时更换输出目录，保持缓存目录和参数不变即可观察 `generate_calls` 降至零。

```sh
work="$(mktemp -d)"
build/vulcomp inspect ReductionTree -C example-component --param N=3 --json
build/vulcomp generate ReductionTree -C example-component --backend rtl \
  --trust example-component/ReductionTree --param N=3 --param L=2 \
  --cache "$work/cache" -o "$work/rtl" --json
```

`--timeout` 单位为秒，默认 30。超时结束生成器进程组。每次调用合并记录标准输出和错误输出，最多 1 MiB。失败时诊断带 `E_GENERATOR`、包名、规则及已创建的日志路径。生成器不应把结果打印到标准输出供解析。

## 清单

编辑器可关联 [manifest.schema.json](../../component/manifest.schema.json)。原生加载器从同一份 Schema 提取允许的字段名，检查嵌套对象和不同实现种类。多写的字段会报告 JSON 路径，拼写相近时会给出建议。清单根对象和新版实现规则可以使用 `x-组织名` 或 `extensions` 对象存储自有元数据。工具不会将这些键解释为规则。旧版 `simulation` 和 `rtl` 规则仍按原来的固定字段集解析。测试矩阵和调用方配置单独保存，避免将其混入清单。

静态接口的 `interface` 为相对路径。如需程序化接口，使用以下形式。可以共用一个脚本，也可以将两个阶段拆分到不同文件。将下面的内容保存为 `Gauge/manifest.json`，再按 [Python SDK](#python-sdk) 一节编写 `Gauge/gen.py`。

```json
{
  "format_version": 1,
  "module": "Gauge",
  "version": "1.0.0",
  "interface": {
    "parameters": [{"name":"STEP","kind":"int","default":2}],
    "describe": "gen.py"
  },
  "implementations": [
    {"id":"make","backend":["sim","rtl"],"kind":"generator",
     "source":"gen.py","produces":["vul"]}
  ]
}
```

`parameters` 按定义顺序列出。每个参数包含 `name` 和 `kind`。整数、布尔、类型和选项对应 `int`、`bool`、`type`、`option`。默认值可写 JSON 整数、布尔或 VUL 表达式字符串。类型参数省略 `default` 表示必填。选项还需 `options` 字符串数组及有效默认值。

`produces` 必须显式列出可能返回的种类。VUL 可用于任意后端，SV 仅用于 rtl，cpp_model 仅用于 sim。规则的 `when` 可用常量表达式、`MODE == NORMAL`、`bitwidth(T)`、`T.width`、`T.signed`、`T.kind`、`T.name` 和目标属性。示例为 `target.vendor == 'vendor_a' && bitwidth(T) <= 64`。target 公开 backend、route、vendor、family 和布尔 release。describe 无权根据目标改变接口。

跨包引用使用包内别名。下例的生成代码可写 `CHILD_INSTANCE(Stage, d);`。被引用包应能通过相同的 `-c` 或 `-C` 搜索到。版本字符串要求精确匹配，记录中可加 `digest` 锁定内容。单文件包的版本为 1.0.0。

```json
{"dependencies":{"Stage":{"module":"DelayLine","version":"1.0.0"}}}
```

## Python SDK

**在 Python 中生成 VUL，首选返回结构化对象。** 用 `VulInterface` 描述公开规格，用 `VulModule` 描述行为。SDK 将对象转换成文件协议要求的 VUL 文本，处理宏名、参数顺序、括号和分号。工具自动将 [vulcomp_sdk.py](../../../sdk/vulcomp_sdk.py) 和 [vulcomp_vul.py](../../../sdk/vulcomp_vul.py) 所在目录加入子进程的 `PYTHONPATH`。生成器只需从 `vulcomp_sdk` 导入所用对象。

### 可运行的计数器

下面的 `Gauge/gen.py` 公开名为 `count` 的查询。复位后读数为 0，每拍递增 `STEP`。公开类型只需在 `VulQuery` 中声明一次。

```python
from vulcomp_sdk import (
    Spec, VulInterface, VulModule, VulQuery, VulQueryImpl,
    VulRegister, VulRequire, VulTick, describe, generate,
)

@describe
def layout(spec: Spec) -> VulInterface:
    interface = VulInterface()
    interface.append(VulRequire("STEP >= 0 && STEP <= 65535", "STEP must be in [0, 65535]"))
    interface.append(VulQuery(name="count", type="uint32_t"))
    return interface

@generate
def build(spec: Spec) -> VulModule:
    value = VulRegister("value", "uint32_t", reset=0)
    return VulModule([
        value,
        VulTick([value.setnext(value.get() + spec.integer("STEP"))]),
        VulQueryImpl("count", value.get()),
    ])
```

在仓库根目录检查这两个文件后，运行下列命令。`explain` 的 `spec.queries` 中应有一个 32 位查询 `count`，`parameters.STEP` 应为 3。输出目录须位于包外。

```sh
work="$(mktemp -d)"
build/vulcomp explain Gauge -c Gauge --trust Gauge --param 'STEP=1+2' \
  --report "$work/preview.json" --json
build/vulcomp generate Gauge -c Gauge --trust Gauge --param 'STEP=1+2' \
  --backend sim -o "$work/sim" --json
build/vulcomp validate Gauge -c Gauge --trust Gauge --backend rtl --json
```

脚本按 `--input` 和 `--output` 调用时，装饰器在执行到被装饰函数时运行匹配的阶段。先定义回调需要的辅助函数。每个阶段只注册一个回调。用 Python 导入时装饰器保留普通函数，便于单测和断点调试。

### 构造公开接口

参数表由清单静态提供，`@describe` 根据已求值的实参构造端口、约束和导出项。`VulInterface([声明, ...])` 按顺序保存对象，可用 `append` 追加一个声明，或用 `extend` 批量添加。`interface.render()` 可以在调试时查看生成的声明文本。回调也可以直接返回单个声明、声明列表或元组。

| 对象 | 用法 |
| --- | --- |
| `VulQuery("item", "T")` | 公开返回类型为 `T` 的查询。调试查询可传 `debug=True` |
| `VulService("push", arguments=[VulArg("data", "T")], handshake=True)` | 公开握手服务。按接口顺序列出 `VulArg` 输入和 `VulResp` 输出。服务支持 `dims` 和 `priority` |
| `VulRequest("send", arguments=[VulArg("data", "T")])` | 声明出站请求。可设置 `handshake` 和 `dims` |
| `VulAsyncEnq("tx", "T", width=2)`、`VulAsyncDeq("rx", "T", width=2)` | 声明异步端口。`width` 是通道数，省略类型或通道数时从连接推断 |
| `VulDerived("BITS", "bitwidth(T)")`、`VulRequire("BITS > 0", "empty type")` | 保留 VUL 编译期表达式，由前端计算派生值、检查约束 |
| `VulExportType("Word", "T")`、`VulExportValue("Width", "BITS")` | 向调用方公开类型和值 |
| `VulWhen("HAS_FLAG", [VulQuery("flag", "bool")])` | 根据 VUL 条件启用一组声明 |

同一接口中，若某一条件已由 Python 算出，可返回 `Description(interface, ((ok, message),))`。工具在解析接口之前检查这些布尔结果。依赖 VUL 派生值的条件应使用 `VulRequire`。

### 构造行为和私有模块

`@generate` 接收冻结后的 `Spec`。返回一个 `VulModule` 时，SDK 自动写出入口和资源。可以先建空模块，再按顺序 `append` 或 `extend`。顶层实现按名字继承公开签名，包含当前配置下生效的类型、参数顺序和维度。调试时可调用 `render(spec)` 检查继承的服务名、查询名和握手条件，或用 `render()` 单独预览源码。

| 对象 | 用法 |
| --- | --- |
| `slot = VulRegister("slot", "T")` | 声明寄存器。`slot.get()` 读当前值，`slot.setnext("data")` 构造写语句。多写口可指定 `ports` 和写入的 `port` |
| `VulServiceImpl("push", [slot.setnext("data")], ready=True)` | 实现服务。握手服务必须给出 `ready`，其他服务省略 |
| `VulQueryImpl("item", slot.get())` | 用一个表达式实现查询。多条语句可用 `body=[..., VulReturn(result)]` |
| `VulTick([value.setnext(value.get() + 1)])` | 构造每拍执行的时序逻辑 |
| `VulExpr("word").at(7, 0)`、`VulExpr("send").call("data")` | 构造位切片和调用表达式。用 `+`、`-`、`*` 组合表达式 |
| `VulVar("tmp", "T", "data")`、`VulAssign("resp", "tmp")`、`VulIf("enable", [slot.setnext("tmp")])` | 构造局部变量、赋值和分支。表达式可直接使用标识符、整数、布尔值或 `VulExpr` |
| `VulChild("Stage", "d", types={"T":"T"}, parameters={"N":"N+1"}, dims=[2])` | 子实例保留类型和参数表达式。选项可传 `options={"MODE":"FAST"}` |
| `VulUseChildService("d[*]", "push", "put", arguments=[VulArg("data", "T")])`、`VulUseChildQuery("d[*]", "item", "read", "T")` | 将子实例的服务和查询绑定到本地名字。签名相同时，可用 `arguments=spec.services["push"].arguments` 复用当前实例的参数 |
| `VulConnect("CONNECT_S_CS", ["push", "d[0]", "push"])` | 把本模块的服务转发到一个子实例 |
| `VulBram("mem", "T", 256)` | 声明块内存 |

私有模块也可以用 `VulModule` 构造。它有自己的签名，因此可直接把实现放在 `VulService(..., body=[...])` 或 `VulQuery(..., body=[...])` 中。将私有模块对象放入父模块的 `private_modules={"Bank.vul": bank}`。完整示例见 [BankedMemory](../../../example-component/BankedMemory/generate.py)。[ReductionTree](../../../example-component/ReductionTree/generate.py) 演示按参数分层生成逻辑，[GeneratedCounter](../../../example-component/GeneratedCounter/generate.py) 演示动态创建多个查询。带用户结构体的握手服务见[泛型生成器示例](08-dev.md#在-python-中编写和测试)。

### 读取冻结规格

| 调用 | 用法 |
| --- | --- |
| `spec.request` | 完整输入字典 |
| `spec.type("T")` | 返回 `Layout`，支持类型形参、导出类型和引用类型。通过 `.field("tag").offset` 或 `.fields[0]["offset"]` 读取字段。嵌套布局可用 `spec.type(field.type)` 继续查询 |
| `spec.value("N")` | 查询实参、选项、派生值或导出值 |
| `spec.integer("N")`、`spec.boolean("B")`、`spec.option("MODE")` | 分别返回整数、布尔和选项名。布尔值不会被当作整数 |
| `spec.schema["N"]` | describe 阶段的参数声明，含种类、默认表达式、必填标志和可选项 |
| `spec.services["push"]`、`spec.requests["out"]` | `Transaction` 保留握手、数组形状、优先级和按声明排序的 `Argument` 元组 |
| `spec.queries["count"]`、`spec.async_ports["rx"]` | 返回 `Query`、`AsyncPort`，区分通道数与元素位宽 |
| `spec.module`、`spec.target.vendor`、`spec.interface` | 生成阶段指定的唯一名称、目标属性和规格字典 |

### 与现有生成器配合

已有脚本可以继续返回纯文本接口，`Description` 也接受接口文本。两参数回调 `build(spec: Spec, module: Module)` 可以用 `module.append(node)` 添加对象，或继续使用 `module.child`、`module.register`、`module.service`、`module.tick`、`module.query`。行为中可保留原有的表达式字符串和 VUL 语句。使用显式写出方式时，在回调中调用一次 `emit_*`，返回 `None`。直接返回 `VulModule` 时无需调用 `emit_*`。

| 调用 | 用法 |
| --- | --- |
| `module.forward_service("push", "d", "put")`、`module.forward_request("d", "out", "relay")` | 转发公开服务和子实例请求 |
| `module.connect("USE_CHILD_QUERY", "d", "value", "get", "T")` | 添加连接声明，参数按 VUL 语法拼写 |
| `module.emit_vul(code, private_modules={"Bank.vul": body}, files={...})` | 在已加入的声明后写入行为和私有模块 |
| `module.emit_sv(code, sources={"helper.sv": body}, files={...})` | 按字典顺序写入辅助源，最后写入入口，代码中的顶层模块名取 `spec.module` |
| `module.emit_cpp_model(header, class_name, dependencies, files={...})` | 写入模型模板头文件和调度摘要，可通过 `methods` 字典映射方法 |

`files` 为相对路径到文本或字节串的字典。SV 还支持 `parameters` 和 `ports` 映射。需要生成 REQUEST 的 SV 可传入 `dependencies`。C++ 模型可通过 `arbitration={"port":"cycle"}` 声明一组联合决策的输入和输出。调度摘要可使用原始字典，或 `Dependencies(calls={"push":["relay"]}, combinational={})`。所有 VUL 表达式和行为最终都由前端检查。

### 单步运行

在上述 Gauge 示例的 shell 中，用 `PREVIEW="$work/preview.json" PYTHONPATH=build/sdk:Gauge python3 -B` 启动解释器，执行以下代码。`Spec.from_preview` 从 `explain` 导出的完整预览恢复目标，并分配带 `_debug_` 标记的模块名。要保留实际模块名，可改用 `Spec(json.loads(Path("request.json").read_text()))` 读取原始请求。

```python
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from gen import build
from vulcomp_sdk import Spec, run

spec = Spec.from_preview(json.loads(Path(os.environ["PREVIEW"]).read_text()))
print(build(spec).render())
with TemporaryDirectory() as tmp:
    result = run(spec, build, Path(tmp))
    print((Path(tmp) / result["entry"]).read_text())
```

第一段打印内存中的实现，第二段通过 `run(spec, callback, output)` 调用同一回调，读取实际写出的入口文件。`run` 在当前 Python 进程执行，适合自己维护的代码。describe 的输出为新文件路径，generate 的输出为目录。独立脚本也可以使用 `vulcomp replay request.json --script gen.py --trust . -o run-dir` 回放两个阶段的请求，先审阅指定目录内的程序和依赖。回放不读写构建缓存，正式发布前仍需运行 `validate` 和行为测试。

## 独立可执行程序

工具把脚本或可执行文件的路径与参数分别传给进程，下面的绝对路径仅作示意。

```sh
generator --input /work/request.json --output /work/spec.json
generator --input /other/request.json --output /other/generated
```

请求中以下字段适用于两个阶段。

| 字段 | 内容 |
| --- | --- |
| protocol_version、operation | 整数 1 以及 describe 或 generate |
| component、version、semantic_key | 模板名、包版本、与实例路径无关的语义摘要 |
| parameters、options、derived | 按名字索引的整数和布尔实参、选项名、派生值 |
| types、type_table | 类型参数名到布局、类型名到布局的字典 |
| exports | types 为公开布局字典，values 为公开常量字典 |

布局包含 name、width、kind、signed。width 为硬件打包位数。struct 的 fields 按源声明顺序排列，记录 name、type、offset、width、dimensions，offset 从最低位起算。alias 的 element 指向 type_table 条目，dimensions 保留数组形状。enum 的 values 保留各项名字、顺序和数值。每个引用均由前端从已解析类型生成。禁止使用宿主内存布局推算宽度。

### describe

额外输入 `schema` 为规范化参数模式。输出位置为文件，`interface` 为 VUL 接口文本，参数声明由工具追加到文本之前。可选的 `constraints` 为检查结果数组，任一 `ok` 为 false 时以对应消息终止。下面是协议层的 JSON 示例。使用 Python SDK 时，由 SDK 完成这一步序列化。

```json
{"protocol_version":1,"interface":"QUERY(count, uint32_t);",
 "constraints":[{"ok":true,"message":"STEP must be positive"}]}
```

### generate

额外输入为规则 `provider`、稳定的专用标识符 `module`、`target` 以及冻结的 `spec`。spec 具有 requests、services、queries、async_ports、timing、exports 和空的 incomplete 列表。事务保留 handshake、dimensions 及按声明顺序排列的 arguments。声明了优先级的服务还会携带 priority。每项参数具有 type、width、direction 和 name，direction 为 ARG 或 RESP。标量 dimensions 是空数组，与 [1] 不同。async_ports 的 direction 为 enq 或 deq，width 为通道数，element_width 为单个元素的位宽。

输出位置为预先建立的目录，在其下写入 `result.json` 和实际文件。生成器无法通过结果覆盖公开规格。入口、辅助文件和私有模块均用目录内相对路径，用斜杠分隔。禁止绝对路径、空段、点号段、越界、反斜杠、符号链接、设备文件和重复文件。协议 JSON 文件上限 16 MiB。

```json
{"protocol_version":1,"kind":"vul","entry":"model.vul",
 "private_modules":["Bank.vul"],"files":["helper.hpp","data.mem"]}
```

VUL 的入口只写实现体。私有文件名的主干就是模块名，不能覆盖依赖别名。工具会检查实现签名。files 可列出明确依赖的头文件和编译单元，headers、data 也可单列。

```json
{"protocol_version":1,"kind":"sv","module":"Gauge_g…","entry":"gauge.sv",
 "sources":["helpers.sv","gauge.sv"],"files":["defs.svh"],"parameters":{},"ports":{}}
```

实际 module 必须等于输入中指定的完整名称。sources 为有序编译单元，入口必须出现一次。建议用相同的名称后缀区分专用辅助模块。参数固化时留空映射。方向和握手引脚遵守用户指南中的端口 ABI。发出 REQUEST 的实现还需声明 dependencies。

工具会根据 `spec` 生成临时验证模块，按发布文件清单调用 Verilator。检查针对实参绑定之后的端口，覆盖引脚名、方向、位宽、展开后的数组维度和缺失的 include 文件。事务数组沿用 SV 的 `pin[N]` 声明，索引从 0 递增。接口检查只证明该配置可以接入，时序行为须通过测试台验证。普通 `inspect` 无需 Verilator。

```json
{"protocol_version":1,"kind":"cpp_model","entry":"model.hpp","class":"Model",
 "sources":["math.cpp"],"methods":{"count":"read_count"},
 "dependencies":{"calls":{},"combinational":{},"state":"committed"}}
```

cpp_model 使用与静态清单相同的类模板和调度摘要。`calls` 从调用方映射到可能发出的 REQUEST 名称数组，`combinational` 从输出映射到输入依赖。必须声明 `"state":"committed"`，同一周期内的查询只能观察已提交的状态。缺失必要依赖将导致调度诊断。

同一工程可以同时使用多个生成配置。下面的回调适用于带有 `PARAMETER(STEP, 2)` 和 `QUERY(count, uint32_t)` 的接口。每个配置都可使用相同的模板名 `Model`、方法名和辅助文件名。

```python
from vulcomp_sdk import generate

@generate
def build(spec, module):
    header = """#include "constant.hpp"
template<class Spec> struct Model {
    void reset() {}
    void commit() {}
    uint32_t read_count() const { return increment; }
};
"""
    module.emit_cpp_model(
        header, "Model",
        {"calls": {}, "combinational": {}, "state": "committed"},
        methods={"count": "read_count"},
        files={"constant.hpp": f"constexpr auto increment = {spec.value('STEP')};\n"},
    )
```

工具在复制生成式模型到仿真工程时，按产物摘要为入口模板、辅助头文件和 `.cpp` 编译单元分配同一个私有命名空间。不同配置可以在同一翻译单元中共存。等价配置共享代码，各物理实例仍有独立的模型对象。入口头文件的保护宏和辅助头中的宏在入口结束时恢复。SDK 和独立生成器采用相同规则，缓存与 `vulcomp generate` 导出的文件保留生成器原文。

请将 `#include` 写在文件顶层。用 `Model` 和 `increment` 这样的名字引用本配置内的符号，前导 `::` 会查找全局作用域。标准库头和工程公共声明仍在全局作用域中。需要提供全局符号的代码（如 `extern "C"` 定义）须由作者保证链接名唯一。静态清单直接引用的 C++ 模型继续使用原有作用域。

对独立的 cpp_model 执行 `vulcomp validate` 或 `vulcomp generate` 时，工具先生成与实际仿真相同的适配器，再用 `clang++-18 -std=c++20 -fsyntax-only` 检查模型和声明的源文件。可用 `VUL_CXX` 指定 Clang++ 18 的路径，不应换用其他编译器或版本。检查涵盖方法绑定、数组端口、握手和 REQUEST 回调，不链接或执行模型。检查失败会报告 `E_INTERFACE`，且不会发布该产物。请使用测试台验证运行时行为。

## 缓存与复现

- 包内容摘要按相对文件名升序，将每个 UTF-8 文件名、一个零字节、该文件 SHA-256 的小写十六进制串依次拼接，最后对整串计算 SHA-256。单文件组件直接计算文件 SHA-256。解包临时路径和时间戳不影响结果。
- 包内容、依赖闭包、规范化参数与布局、协议和缓存版本、SDK 内容及生成阶段的目标与规则共同确定缓存键。为避免短标识冲突，生成的模块使用完整摘要作为后缀。
- 程序必须确定性地产生文件。只使用请求和包内声明的输入。若使用包外资源、系统状态或未固定版本的第三方工具，在清单或生成规则中写 `"cache": false` 关闭跨进程复用。缓存应只允许当前用户写入。默认目录为系统临时目录下的用户专属 `vulcomp-cache-<uid>`，可通过 `--cache` 指定外部目录。
- 同一构建中的等价请求复用产物。磁盘缓存按键加锁，先验证结果和文件，前端完成规格与实现检查后同文件系统原子发布。命中时重新校验内容摘要。损坏条目在下一次授权调用时重建。独立实例的状态和路径始终由实例图管理。
- 通过 `--report` 查看 describe_calls、generate_calls、cache_hits、unique_specs、unique_artifacts、instances。运行 `python3 regression/generator_components_v1.py --case A35` 检查并发、失效和修复，使用 `--case A36` 复现未授权、超时和非法结果。
