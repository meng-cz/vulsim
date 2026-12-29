# 11 命令行构建与本地服务

[目录](README.md) · [上一章](10-exchange.md) · [快照格式和依赖](07-snapshot.md)

`vulbuild` 从工程 Draft、BuildSnapshot 或 [Static](12-static.md) 生成工程。`vulserver` 在本地进程内保留当前设计，接受 VulCPP 和工程 VULIR，支持重复生成和导出 BuildSnapshot。服务通过标准输入和输出通信，不监听网络端口。只使用可信的请求、设计、资源、预制件和快照。请求可以访问本地文件，生成工程可以包含用户代码。

## 安装与直接生成

按[完整构建依赖](../../README.md#依赖)准备 Linux 环境，在仓库根目录运行以下命令。两个入口都属于 `FULL` 配置。只构建 `vulbuild` 或 `vulserver` 目标也会同步运行库和配置。安装时保留整个 `build/install/`，工具从可执行文件所在目录查找 `vullib/` 和 `config/`。命令行及 JSON 请求中的相对路径以进程工作目录为准。

```bash
cmake -S . -B build -DVUL_BUILD_PROFILE=FULL
cmake --build build --target copy_install_dir --parallel 4
bin=$PWD/build/install
work=$(mktemp -d)
(
    cd "$work"
    "$bin/vulcpp2ir" -m "$bin/example/prodcon/Main.utb" -o design.vulir.json
    "$bin/vulbuild" --ir design.vulir.json --backend sim -o sim
    "$bin/vulbuild" --ir design.vulir.json --backend rtl -o rtl
    "$bin/vulbuild" --ir design.vulir.json --backend circt -o circt
    ./sim/run.sh
)
```

`--ir FILE` 读取[工程声明文档](10-exchange.md)，不从来源表重读工程或查找缺失模块。`--unit` 导出的独立单元缺少工程入口，不能直接构建。必须指定 `--backend sim|rtl|circt` 和 `-o/--out DIR`。仿真需要测试台，RTL 可以只指定顶层。CIRCT 需要 PATH 中的 `circt-opt`。生成与导出的目标目录须为新目录或空目录，不能与组件包重叠。命令失败返回非零退出码，诊断写入标准错误。

加 `--emit-static` 可从 Draft [正式冻结](12-static.md#冻结与生成)，读回候选并试生成成功后发布。单独捕获 `Valid` 候选用 [`vulir2static`](13-staticizer.md)。两者都能用 `vulbuild --static DIR -o OUT` 继续生成。`--static` 和 `--snapshot` 互斥，均只能再指定输出目录。

## 绑定预制件和 ROM

- `-c/--component PATH` 导入单个模块、包目录或归档，`-C/--component-lib DIR` 搜索预制件库。两者均可重复使用。工具不自动授权预制件生成器。
- `vulbuild --ir` 普通生成和正式冻结默认用文本读取器加载包内单元。一旦给出任意一份 `--unit-binding FILE`，两种操作都只使用[预转换单元](13-staticizer.md#包单元绑定)，缺少匹配项即报错。独立 `vulir2static` 始终只用预转换单元，即使由 FULL 构建也一样。
- `--trust DIR` 或 `--trust DIGEST` 授权已审查的生成器，`--cache DIR` 设置缓存，见[动态接口和生成实现](13-staticizer.md#动态接口和生成实现)。`--vullib DIR`、`--config-dir DIR` 覆盖运行库和配置目录。`--header NAME=FILE` 绑定[私有驱动头](12-static.md#测试驱动的私有头)。
- `--asset SLOT=PATH` 为一个 ROM 资源槽指定文件，可重复指定不同槽。槽名见文档的 `document.imports` 中 `kind` 为 `asset` 的记录。只需为实际使用的 ROM 提供映射。显式文件在加载时复制到临时目录，输出沿用文件名。两个不同文件若同名会冲突，需要先为它们选择不同的文件名。

以下示例从仓库根目录运行。[SimCounter 原包](../../example-component/SimCounter/manifest.json)只支持仿真，使用 `-C example-component` 生成 RTL 会报告缺少实现。需要双后端时可分别用 `-c example/component_v1/SimCounter.vul` 指定[单文件实现](../../example/component_sim_only/README.md)。

```bash
work=$(mktemp -d)
build/vulcpp2ir -m example/component_sim_only/Main.utb -o "$work/counter.json"
build/vulbuild --ir "$work/counter.json" --backend sim -C example-component -o "$work/sim"
for target in sim rtl; do
    build/vulbuild --ir "$work/counter.json" --backend "$target" \
        -c example/component_v1/SimCounter.vul -o "$work/dual-$target"
done
build/vulcpp2ir -m regression/smoke/Main.utb -o "$work/smoke.json"
slot=$(python3 -c 'import json, sys
imports = json.load(open(sys.argv[1]))["document"]["imports"]
print(next(i["slot"] for i in imports if i["kind"] == "asset"))' "$work/smoke.json")
build/vulbuild --ir "$work/smoke.json" --backend sim \
    --asset "$slot=regression/smoke/data.hex" -o "$work/smoke"
```

## 本地 JSON Lines 协议

每行发送一个 UTF-8 JSON 对象，服务按顺序处理并立即输出一行响应。普通成功返回 `{"ok":true}`。导出成功另有 `snapshot` 字段，值为快照 ID。失败返回 `{"ok":false,"error":"诊断信息"}`。调用方逐行检查 `ok`。单次失败后仍可使用原设计。关闭标准输入后服务退出。

| 操作 | 字段和效果 |
| --- | --- |
| `load` | 用字符串 `ir` 指定工程文档，或用 `main`、`top` 至少一项指定 VulCPP 入口，可另给 `project` 搜索目录。两类输入互斥。装入和语法检查成功后替换当前设计。实例展开和后端检查留到生成或导出时执行。 |
| `simgen` | 用字符串 `out` 指定仿真工程目录。 |
| `rtlgen` | 用字符串 `out` 指定 RTL 工程目录。可加布尔字段 `circt`，默认 `false`。 |
| `export` | 用 `backend` 选择 `sim`、`rtl` 或 `circt`，将该目标的构建快照写入 `out`。 |

两种 `load` 均可添加字符串数组 `components` 和 `libraries`，分别对应 `-c` 和 `-C`。对象 `assets` 以槽名为键、文件路径为值。VulCPP 入口默认使用源码声明的 ROM 路径。预制件和未显式绑定的源码资源在生成或导出时仍须可访问。

## 服务退出后重放

在仓库根目录执行。下面的客户端先用 VulCPP 生成仿真，再装入 VULIR 生成 RTL 和导出快照。服务退出后将快照移入单独目录，另一个进程按快照中记录的目标重建工程。

```bash
bin=$PWD/build
work=$(mktemp -d)
cp -R example/prodcon "$work/source"
(
    cd "$work"
    "$bin/vulcpp2ir" -m source/Main.utb -o design.json
    "$bin/vulserver" <<'JSONL'
{"op":"load","main":"source/Main.utb"}
{"op":"simgen","out":"sim"}
{"op":"load","ir":"design.json"}
{"op":"rtlgen","out":"rtl"}
{"op":"export","backend":"rtl","out":"snapshot"}
JSONL
    mkdir offline
    mv snapshot offline/
    mv source moved-source
    mv design.json moved-design.json
    cd offline
    "$bin/vulbuild" --snapshot snapshot -o rtl
)
```

`--snapshot DIR` 只接受 `-o/--out`，使用同版本工具链，按快照内封存的声明、组件、资源和运行库重新展开和生成，无需原工程、组件包或 ROM。调试路径可变成逻辑名称。外部工具及系统头文件仍由使用环境提供。
