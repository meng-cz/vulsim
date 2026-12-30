# 08. 预制件开发工具

[返回预制件文档索引](../10-components.md)

从仓库根目录执行下列示例。独立安装时将命令中的 `build/` 换成安装目录。首次编写接口和实现可先看[预制件入门](01-examples.md)及[生成实现骨架](05-stubs.md)。这里说明编辑、调试和发布新版本时的检查方法。

## 在编辑器中检查清单与接口

在 VS Code 工程中，可让工具生成清单的 [JSON Schema](../../component/manifest.schema.json) 关联、Python SDK 的补全路径和一组 VUL 代码片段。先在临时目录中试用。

```sh
work="$(mktemp -d)"
build/vulcomp ide FIFO -C example-component --ide-mode config -o "$work/.vscode"
build/vulcomp ide FIFO -C example-component --param DEPTH=7 --ide-mode complete --json
build/vulcomp ide FIFO -C example-component --json
build/vulcomp ide FIFO -C example-component --backend sim --json
```

- `config` 将 `settings.json` 和 `vulcomp.code-snippets` 写入指定的新目录。如果工作区已有 `.vscode`，将需要的设置和片段合入已有配置。它使用当前工具链的绝对路径，移动安装目录后应重新生成。没有模块名时仅提供通用配置与实例化片段。省略 `-o` 时只输出 JSON。
- `complete` 返回参数模式与 `items`。根据当前绑定提供实例声明、导出值与类型、子服务、查询、请求和异步连接片段。可在编辑器中输入 `vul-FIFO` 筛选。改变参数、类型或选项后重新生成，尤其是有条件端口的包。
- 缺省模式 `diagnose` 调用接口前端，适合保存时触发。附加 `--backend sim` 或 `--backend rtl` 时再展开选中的实现。需要执行脚本时仍要显式授权。调用失败返回非零状态，JSON 的 `diagnostics` 包含错误码、原始原因及可取得的文件、行、列和 JSON 路径，行列从 1 开始。仅预览接口时需查看 `complete`，尚待连接推断的字段在上层工程中验证。编辑尚未写完的清单时，直接指定包目录，库索引会跳过无法解析的文件。

工具会提示未识别的清单字段。比如把 `when` 写成 `whne` 时，诊断将指向 `$.implementations[0].whne` 并建议使用 `when`。要附加自定义元数据，请使用[清单扩展字段](../../component/protocol-v1.md#清单)。参数配置和回归矩阵分别通过 `--config` 和 `tests/matrix.json` 管理。

## 调试生成器

### 在 Python 中编写和测试

推荐使用 [Python SDK](09-protocol-v1.md#python-sdk) 的结构化构造方式。先写带类型参数的寄存器 `Holding`，让它接收用户定义的结构体。把下面的清单保存为 `Holding/manifest.json`。`T` 在清单中静态声明，默认值为 `uint32_t`，调用者可以在实例化时覆盖。

```json
{
  "format_version": 1,
  "module": "Holding",
  "version": "1.0.0",
  "interface": {
    "parameters": [{"name": "T", "kind": "type", "default": "uint32_t"}],
    "describe": "gen.py"
  },
  "implementations": [
    {"id": "shared", "kind": "generator", "source": "gen.py",
     "backend": ["sim", "rtl"], "produces": ["vul"]}
  ]
}
```

在 `Holding/gen.py` 中，用 `VulInterface` 声明输入服务 `push` 和查询 `item`。在 `VulModule` 中实现它们。`push` 每拍都可接受数据，`item` 读取最近一次提交的寄存器值。

```python
from vulcomp_sdk import (
    Spec, VulArg, VulInterface, VulModule, VulQuery, VulQueryImpl,
    VulRegister, VulService, VulServiceImpl, describe, generate,
)

@describe
def interface(spec: Spec) -> VulInterface:
    return VulInterface([
        VulService("push", arguments=[VulArg("data", "T")], handshake=True),
        VulQuery(name="item", type="T"),
    ])

@generate
def build(spec: Spec) -> VulModule:
    slot = VulRegister("slot", "T")
    return VulModule([
        slot,
        VulServiceImpl("push", [slot.setnext("data")], ready=True),
        VulQueryImpl("item", slot.get()),
    ])
```

这里的 `"T"` 始终引用类型形参，`"data"` 引用 `push` 的输入。`VulServiceImpl` 和 `VulQueryImpl` 继承接口签名。在仓库根目录审阅脚本后，先用默认类型预览，再用[嵌套结构体](../../../example/component_v1/typed_fifo/header.uh)检查生成结果。

```sh
build/vulcomp inspect Holding --trust Holding --json
build/vulcomp validate Holding --trust Holding --header example/component_v1/typed_fifo/header.uh \
  --type T=DispatchOp --backend sim --json
```

在第二次输出中，`types.T.width` 和 `spec.queries[0].width` 都应为 75。若生成逻辑依赖字段布局，在 `build` 中用 `spec.type("T").field("payload").width` 可取得 37，`spec.type("DispatchTag").field("speculative").offset` 应为 5。这些字段只在相应类型配置下存在，支持多种输入类型时应先检查 `spec.type("T").kind` 和 `fields`。

向子实例传递同一个类型和编译期表达式，可用 `VulChild("Stage", "d", types={"T": "T"}, parameters={"N": "N+1"})`。这样由 VUL 前端在当前作用域中解析 `T` 和 `N+1`。若需要在 Python 中按参数计算要创建的端口数量，可用 `spec.integer("N")` 读取已求值的整数。

### 从预览开始回放

以下示例以 [GeneratedCounter](../../../example-component/GeneratedCounter) 为例。先审阅脚本及依赖。生成器作为本机程序运行，`--trust` 是执行授权。

```sh
work="$(mktemp -d)"
pkg=example-component/GeneratedCounter
build/vulcomp explain "$pkg" --backend sim --param 'LOOKAHEAD=1+2' \
    --trust "$pkg" --report "$work/preview.json"
build/vulcomp replay "$work/preview.json" --script "$pkg/generate.py" \
    --trust "$pkg" -o "$work/first"
build/vulcomp replay "$work/first/request.json" --script "$pkg/generate.py" \
    --trust "$pkg" -o "$work/second"
```

第一次回放从完整预览构造 generate 请求。它会沿用目标，使用带 `_debug_` 标记的模块名，结果中有 `fixture: true`。建议使用 `explain` 保留选中的规则名，`inspect` 没有规则名时使用 `debug`。第二次直接使用保存的协议请求，保留目标、规则名和模块名。原始 describe 请求也能回放。

每次使用新目录，包含输入 `request.json`、工作目录 `work/` 和日志 `generator.log`。生成阶段的结果在 `generated/result.json`，描述阶段在 `spec.json`。可通过 `--timeout` 指定秒数，默认 30。脚本或所在目录需显式授权，独立脚本模式不使用包摘要授权。回放直接执行指定程序，不走实现选择和构建缓存。生成结果仍需通过包的 `validate` 和行为测试。

若希望给回调打断点，可在上面命令所在的 shell 中直接运行以下代码。导入时 SDK 不读取命令行或运行被装饰函数。

```sh
PYTHONPATH="build/sdk:$pkg" python3 -B - "$work/preview.json" "$work/inline" <<'PY'
import json
from pathlib import Path
import sys
from generate import implementation
from vulcomp_sdk import Spec, run

spec = Spec.from_preview(json.loads(Path(sys.argv[1]).read_text()))
result = run(spec, implementation, Path(sys.argv[2]))
print(result["entry"])
PY
```

### 从失败现场回放

运行构建或测试时加上 `--keep-on-failure --json`。失败输出的 `work_dir` 是保留的工作目录。生成器从未启动且未命中缓存时可能还没有请求。若已进入生成阶段，使用 `find "$work_dir" -name request.json` 查找原始输入。首次运行的输入位于 `vulcomp-*/request.json`，命中缓存时从 `cached/<key>/request.json` 读取。矩阵测试还会按用例分目录。检查每个请求的 `component`、`operation` 和 `provider` 后，选用对应脚本执行 `replay`。保留的目录可能包含输入参数、用户类型、模型源码和日志，分享前请检查内容。

## 迁移和检查版本

迁移生成独立的新包。源目录、归档与版本声明保持原样，输出目录必须尚不存在并位于源包之外。以下示例把旧版 [StepCounter](../../../example-component/StepCounter) 迁移为显式实现列表，并检查两个不同的分支。

```sh
work="$(mktemp -d)"
old=example-component/StepCounter
new="$work/StepCounter"
build/vulcomp migrate "$old" --version 1.1.0 -o "$new"
build/vulcomp compat "$new" --against "$old" --param STEP=0 --backend sim --json
build/vulcomp compat "$new" --against "$old" --param STEP=3 --backend rtl --json
build/vulcomp validate "$new" --backend sim --param STEP=0
build/vulcomp validate "$new" --backend rtl --param STEP=3
```

`migrate` 可读取包目录和 `.vulcomp`。它复用打包清单和旧加载器解析出的资源列表，保留条件、优先顺序、私有模块和 RTL 参数映射，把旧 `simulation` 或简写的 `sim`、`rtl` 转成 `implementations`。对旧 `simulation` 包还会核对迁移前后的选定接口。已有新版清单可单独用 `--version` 更新包版本。省略该参数保留原包版本。清单格式仍为 1。单文件模块没有可迁移的清单。

含 REQUEST 的旧 SV 可能需要人工确认调度摘要，迁移报告会列出 `warnings`。应按活跃服务、真实调用链和组合路径复核，再验证所有支持的目标及条件端口。动态接口迁移不自动执行脚本。包版本和摘要改变后，记得更新依赖该包的清单及测试中的固定摘要。

`compat` 从旧包调用者的角度比较两个版本。用 `--against` 指定旧包路径，候选包与旧包共享当前命令的参数、类型、头文件和依赖选择。检查内容包括参数种类、默认值、选项次序、端口方向与握手、维度、导出项、嵌套字段布局、时序和声明的后端。显式指定后端时还会验证规则是否仍能匹配该目标。

| 变化 | 报告 |
| --- | --- |
| 删除参数、收窄选项、更改已有端口签名、变更字段偏移、新增须连接的 REQUEST 或异步端口 | `breaking`，退出码非零 |
| 新增可选参数、查询或服务 | `compatible`，仍需测试 |
| 新增时序承诺 | `review`，检查实现和行为测试 |

报告保留 `changes`、`binding` 和版本建议。只对形如 `1.2.3` 的旧版本计算下一个建议版本。接口兼容结论仅适用于这次绑定，不证明任意参数组合、行为或时序等价。发布前针对默认配置、边界值、用户类型、目标和条件端口分别运行 `compat`，再进行回归与差分测试。
