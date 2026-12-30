# 09. 编写和调试预制件生成器

[返回预制件文档索引](../10-components.md)

直接交付 VUL 或 SV 的包无需生成器。按参数生成实现时，保留静态接口，只写 `generate`，见 [ReductionTree](../../../example-component/ReductionTree/generate.py)。端口数量或签名也要计算时，用 `describe` 根据实参声明接口，再用 `generate` 实现选定的规格。脚本只在构建机上运行，不参与仿真周期。使用其他语言可直接实现[文件协议 V1](../../component/protocol-v1.md)。

## 运行与授权

生成器是任意本地程序。运行环境没有 OS 沙箱，必须先审阅程序和依赖。默认拒绝运行，命中缓存时仍需授权。可重复传入 `--trust /已审阅的目录`，仅限该目录内的开发包或归档。也可用 `--trust sha256:摘要` 只认可一个包的内容，摘要见未授权提示或规格中的 `resolution`。嵌套依赖的生成器必须分别在授权范围内。

以下命令均在 FULL 构建的 `build/` 目录或独立安装包根目录执行。审阅过 ReductionTree 后运行下列命令。两次生成使用相同的参数和缓存目录，第二次报告中的 `generate_calls` 应为 0。

```sh
work="$(mktemp -d)"
./vulcomp inspect ReductionTree -C example-component --param N=3 --json
for run in first second; do
  ./vulcomp generate ReductionTree -C example-component --backend rtl \
    --trust example-component/ReductionTree --param N=3 --param L=2 \
    --cache "$work/cache" -o "$work/$run" --json
done
```

## 为计数器声明入口

新建空目录，在同一终端完成以下计数器示例。

```sh
work="$(mktemp -d)"
mkdir "$work/Gauge"
```

将清单保存为 `$work/Gauge/manifest.json`，将下一节的脚本保存为 `$work/Gauge/gen.py`。这里用同一脚本声明并实现 `count`。参数 `STEP` 的默认值为 2。其他参数种类和输出限制见[清单规则](../../component/protocol-v1.md#清单)。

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

## Python SDK

**在 Python 中生成 VUL，首选返回结构化对象。** 用 `VulInterface` 描述公开规格，用 `VulModule` 描述行为。SDK 将对象转换成文件协议要求的 VUL 文本，处理宏名、参数顺序、括号和分号。工具自动将 [vulcomp_sdk.py](../../../sdk/vulcomp_sdk.py) 和 [vulcomp_vul.py](../../../sdk/vulcomp_vul.py) 所在目录加入子进程的 `PYTHONPATH`。生成器只需从 `vulcomp_sdk` 导入所用对象。

### 可运行的计数器

下面的 `$work/Gauge/gen.py` 公开名为 `count` 的查询。复位后读数为 0，每拍递增 `STEP`。公开类型只需在 `VulQuery` 中声明一次。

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

检查这两个文件后，运行下列命令。`explain` 的 `spec.queries` 中应有一个 32 位查询 `count`，`parameters.STEP` 应为 3。输出目录须位于包外。

```sh
./vulcomp explain Gauge -c "$work/Gauge" --trust "$work/Gauge" --param 'STEP=1+2' \
  --report "$work/preview.json" --json
./vulcomp generate Gauge -c "$work/Gauge" --trust "$work/Gauge" --param 'STEP=1+2' \
  --backend sim -o "$work/sim" --json
./vulcomp validate Gauge -c "$work/Gauge" --trust "$work/Gauge" --backend rtl --json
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

在上述 Gauge 示例的 shell 中，用 `PREVIEW="$work/preview.json" PYTHONPATH="./sdk:$work/Gauge" python3 -B` 启动解释器，执行以下代码。`Spec.from_preview` 从 `explain` 导出的完整预览恢复目标，并分配带 `_debug_` 标记的模块名。要保留实际模块名，可改用 `Spec(json.loads(Path("request.json").read_text()))` 读取原始请求。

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

第一段打印内存中的实现，第二段通过 `run(spec, callback, output)` 调用同一回调，读取实际写出的入口文件。`run` 在当前 Python 进程执行，适合自己维护的代码。describe 的输出为新文件路径，generate 的输出为目录。如需单独调试脚本，可[回放原始请求](08-dev.md#调试生成器)，先审阅指定目录内的程序和依赖。回放不读写构建缓存，正式发布前仍需运行 `validate` 和行为测试。

### 生成 C++ 模型

同一工程可以同时使用多个生成配置。下面的回调适用于带有 `PARAMETER(STEP, 2)` 和 `QUERY(count, uint32_t)` 的接口。在清单的原实现规则中把 `backend` 改为 `["sim"]`，把 `produces` 改为 `["cpp_model"]`，用此回调替换原来的 `@generate` 函数。该模型返回固定的 STEP 值，便于测试方法映射。每个配置都可使用相同的模板名 `Model`、方法名和辅助文件名。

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

多个配置共用一个工程时，请按[模型兼容规则](../../component/protocol-v1.md#生成式-c-模型的兼容性)组织头文件和符号。

## 缓存与常见诊断

程序必须确定性地产生文件。只使用请求和包内声明的输入。若使用包外资源、系统状态或未固定版本的第三方工具，在清单或生成规则中写 `"cache": false` 关闭跨进程复用。缓存应只允许当前用户写入。默认目录为系统临时目录下的用户专属 `vulcomp-cache-<uid>`，可通过 `--cache` 指定外部目录。

用 `--report` 查看 `describe_calls`、`generate_calls`、`cache_hits`、`unique_specs`、`unique_artifacts` 和 `instances`。缓存损坏时，下次授权调用会重新生成。

`--timeout` 单位为秒，默认 30。超时结束生成器进程组。每次调用合并记录标准输出和错误输出，最多 1 MiB。失败时诊断带 `E_GENERATOR`、包名、规则及已创建的日志路径。生成器不应把结果打印到标准输出供解析。

用 `./vulcomp validate Gauge -c "$work/Gauge" --trust "$work/Gauge" --backend sim --json` 验证上面的 C++ 模型。`validate` 和 `generate` 都需要 Clang++ 18 检查模型和声明的源文件。可用 `VUL_CXX` 指定 Clang++ 18 的路径，不应换用其他编译器或版本。检查涵盖方法绑定、数组端口、握手和 REQUEST 回调，不链接或执行模型。检查失败会报告 `E_INTERFACE`，且不会发布该产物。请使用测试台验证运行时行为。
