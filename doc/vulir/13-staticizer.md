# 13 从 Draft 独立生成 Static 候选

[目录](README.md) · [声明交换](10-exchange.md) · [正式冻结与离线生成](12-static.md)

在没有 VulCPP 解析器和生成后端的主机上，`vulir2static` 可以从完整工程 Draft、组件及资源封存一条路线。把候选目录交给对应的独立后端即可生成工程。

## 三层构建

各配置使用不同构建目录，均需 CMake 3.20+ 和 C++20。可以只保留本层实现和共享源码，具体文件见[裁剪清单](../../regression/vulir_static/profiles.py)。

| 阶段与配置 | 入口和依赖 | 可以移除的源码 |
| --- | --- | --- |
| 前端 `FRONTEND` | `vulcpp2ir` 链接 `vulcpp_to_vulir`、文档库和基础库。使用随附的 JSON 头文件。仅导出绑定时调用 Linux `sha256sum` | Core、静态读写、中间层、后端和 RTLzz。无需 LLVM 或 OpenSSL |
| 中间层 `STATICIZER` | `vulir2static` 经 Draft 宿主链接 `vul_staticizer`，后者依赖 `vulcore` 和 `vulstatic_reader`。需 LLVM/Clang 18、OpenSSL Crypto 和 libxml2 开发包 | `src/vulcpp/`、`src/vcpp.*`、组合宿主、后端装配、`src/simgen/`、`src/rtlgen/`、RTLzz 和回归源码 |
| 后端 `STATIC_SIM` 或 `STATIC_RTL` | `vulstatic_sim` 或 `vulstatic_rtl` 链接读包、装配与生成头文件的库。需 LLVM/Clang 18 和 OpenSSL Crypto 开发包，无显式 LibXml2 依赖，仅 RTL 需要 RTLzz | 前端、工程分析、组件选型、捕获和另一后端 |

只读取和另存时使用 [READER](12-static.md#选择构建配置)，只需额外安装 OpenSSL Crypto。默认 `FULL` 组合各层。独立中间层和 FULL 都可构建 `copy_install_dir`，分发时保留 `install/` 中与工具相邻的 `vullib/`、`config/` 和 `sdk/`。

## 导出工程与 FIFO 接口

在仓库根目录执行。示例中 [typed_fifo](../../example/component_v1/typed_fifo/Main.utb) 的仿真选用 [FIFO](../../example-component/FIFO/manifest.json) 的 C++ 模型，只需预转换公开接口。包内的其他 VUL 实现没有被选中。

```bash
work=$(mktemp -d)
cmake -S . -B "$work/front" -DVUL_BUILD_PROFILE=FRONTEND
cmake --build "$work/front" --target vulcpp2ir --parallel 4
cmake -S . -B "$work/mid" -DVUL_BUILD_PROFILE=STATICIZER
cmake --build "$work/mid" --target vulir2static --parallel 4

"$work/front/vulcpp2ir" -m example/component_v1/typed_fifo/Main.utb -o "$work/top.json"
"$work/front/vulcpp2ir" --unit example-component/FIFO/interface.vul \
  --role interface --package FIFO --unit-name FIFO --logical-path interface.vul \
  --binding-out "$work/fifo.binding.json" -o "$work/fifo.vulir.json"

"$work/mid/vulir2static" --ir "$work/top.json" --backend sim -C example-component \
  --unit-binding "$work/fifo.binding.json" -o "$work/candidate"
```

第一步交接后可以移走本地工程和前端。仍需提供 `top.json`、绑定文件及其指向的单元 Draft、组件包和实际使用的资源。中间层按清单选型、校验包和原文件字节，仅读取预转换的单元声明，不解析 VulCPP 文本，也不会启动前端。捕获完成后，第二步交接只需复制整个 `candidate/`。可以使用[单后端客户端](12-static.md#选择构建配置)，或在有 FULL 构建的主机上执行以下命令。

```bash
build/vulbuild --static "$work/candidate" -o "$work/out"
"$work/out/run.sh"
```

## 选择路线与资源

`vulir2static --ir FILE --backend sim|rtl|circt -o DIR` 要求带入口的工程 Draft。仿真需要测试台。RTL 和 CIRCT 允许纯硬件顶层，均封存时序配置。普通纯 VUL 工程捕获 CIRCT 路线无需运行 RTLzz 或 `circt-opt`，后端生成时才需要。外部 SV 接口检查可能调用 Verilator。私有驱动头预处理默认使用 `clang++-18`，[`VUL_CXX`](../../README.md#c-编译器路径) 仅指定 Clang++ 18 可执行文件路径。

| 参数 | 用法 |
| --- | --- |
| `-c/--component PATH`、`-C/--component-lib DIR` | 分别导入组件或组件库，可重复。绑定文件不能代替组件清单或模型文件 |
| `--unit-binding FILE` | 每个包单元提供一份[绑定](#包单元绑定)，可重复。所有被请求的包单元都必须有匹配项 |
| `--export-missing-unit DIR` | [导出本次缺失的单元](#动态接口和生成实现)及请求信息。目录必须尚不存在，且与候选、组件、运行库、配置和缓存目录分开 |
| `--asset SLOT=PATH`、`--header NAME=FILE` | 分别绑定[工程 ROM 槽](11-build.md#绑定预制件和-rom)和[私有驱动头](12-static.md#测试驱动的私有头)，可重复指定不同键。默认从 Draft 所在目录查找驱动头 |
| `--trust DIR` 或 `--trust DIGEST`、`--cache DIR` | 对已审查的生成器按目录或包摘要授权，可重复授权。可单独指定缓存目录 |
| `--vullib DIR`、`--config-dir DIR` | 覆盖可执行文件旁的运行库和配置目录 |

输出参数也可写为 `--out DIR`。单值参数只能出现一次。不接受源码入口、`--snapshot`、`--static` 或 `--emit-static`。命令行路径相对当前工作目录。输出须为新目录或空目录，与输入、组件库、缓存和其他快照分开。

成功输出 `Valid <路线> <snapshotId>`。中间层分析一次，完成参数与类型绑定、选型、实例展开、流水线降低、调度、输入封存和完整读包校验，不调用生成后端。**候选达到 `Valid`，尚未验证生成。**

需要正式发布时，由 FULL 从相同输入执行 `vulbuild --ir … --emit-static`，在私有目录保存候选，释放分析现场，读回并核对 ID，仅用读回数据试生成一次。成功达到 `Buildable` 后才发布。两者使用同一 [Static v1 格式](12-static.md#清单与编号)。目录名、ID、加载和另存都不能证明试生成成功。编译和运行还需单独验证。

## 包单元绑定

普通 `--unit` 按文件名取名。上例额外给出 `--role`、`--package`、`--unit-name`、`--logical-path` 和 `--binding-out`，使 `interface.vul` 导出为名为 `FIFO` 的接口。用 `--unit` 传实际文件，`--logical-path` 传包内逻辑路径。每份单元 Draft 只含一个单元，无工程入口。

| `--role` | `--unit-name` 和 `--logical-path` | `--implementation` |
| --- | --- | --- |
| `header` | 包名和包内头文件，如 `StepCounter`、`header.uh`。Draft 的单元名仍为空 | 省略 |
| `interface` | 包名和清单指定的接口，如 `FIFO`、`interface.vul`。动态接口见下节 | 省略 |
| `preview` | 单文件包预览用包名和 `包名.vul`。私有模块预览用模块名和包内路径 | 私有模块填所属实现 ID |
| `module` | 单文件包正文用包名和 `包名.vul`。私有模块用文件主名和包内路径，如 `Accumulator`、`sim/Accumulator.vul` | 私有模块填所属实现 ID，如 `simulation_1` |
| `implementation` | 包名和实际 VUL 实现路径，如 `StepCounter`、`sim/Counting.vul` | 必填，如 `simulation_1` |

单文件包的预览与正文应分别导出，使用不同的绑定文件，捕获时重复传入 `--unit-binding`。C++ 模型和外部 SV 文件作为编译输入收集，无需转为 Draft。导出和读回都按角色检查单元，只有 `implementation` 使用外部实现的语法规则。

[绑定文件](../../src/vulir/staticizer/bindings.cpp)是独立的 JSON 对象，`version` 为整数 `1`。用 `package`、`role`、`name`、`source` 及适用的 `implementation`、`semanticKey` 匹配请求。`draft` 相对绑定文件所在目录解析。两份输出放在包外，Draft 放在绑定文件的同级或子目录。`source` 和 `draft` 均使用 `/` 分隔的规范相对路径，不含 `.` 或 `..` 路径段。绑定与 Draft 必须是不同的普通文件，Draft 路径不能经过符号链接。

导出器先写 Draft，再发布绑定。`sourceDigest` 和 `draftDigest` 分别是两个原始文件的 SHA-256，均为 64 位小写十六进制。绑定不写入工程 Draft 或 Static。工具注册时检查绑定元数据，按实际请求读取单元并核对摘要。仅使用可信来源的绑定，摘要只用于发现内容变化。

绑定中的可选字段 `simulationHeaders` 按顺序保存 `.hpp` 包含路径，`assets` 保存 ROM 槽到文件路径的映射。这两类资源路径以引用它们的单元所在目录为基准，可以使用 `./` 或 `../`。解析后必须仍在包内，并且属于所选实现允许的文件集合。例如 `sim/private/Accumulator.vul` 中的 `./table.hex` 和 `../table.hex` 分别指向 `sim/private/table.hex` 和 `sim/table.hex`。

## 动态接口和生成实现

不知道需要哪些绑定时，可从零份绑定开始。给 `vulir2static` 指定 `--export-missing-unit DIR`。缺少匹配的包单元时，工具报告 `IR_PROVIDER`，在新目录中写出一份 `request.json` 和该单元的原始字节，**仍返回退出码 1，不发布候选**。把这两个文件交给前端，转换后追加一份 `--unit-binding`，换新请求目录再试。成功时返回 0 并写出候选，不创建该次请求目录。其他错误应按诊断处理。`vulbuild` 不接受这一选项。

`request.json` 的 `version` 为 1。`artifact` 指向同目录的 `unit.uh`（头文件）或 `unit.vul`，`sourceDigest` 是原始字节的 SHA-256。向前端传入 `--unit` 时使用实际文件，`--logical-path` 则取 `source`。其余身份字段与[绑定文件](#包单元绑定)同名。以 [GeneratedCounter](../../example-component/GeneratedCounter/manifest.json) 仿真为例。

| 单元 | `role` 与 `source` | 授权和请求身份 |
| --- | --- | --- |
| 参数声明 | `interface`，`schema.vul` | 由清单生成，不执行组件代码，无 `semanticKey` |
| 动态接口 | `interface`，`described/<KEY>.vul` | 中间层须获授权才能调用 `describe` 或使用其缓存。`semanticKey` 与路径中的 KEY 一致 |
| 生成的 VUL 实现 | `implementation`，实际入口路径 | 中间层须获授权才能调用 `generate` 或使用其缓存。传递 `implementation` 和本次的 `semanticKey` |

执行前审查[示例生成器](../../example-component/GeneratedCounter/generate.py)，准备 Python 3 和 SDK。用 `--trust DIR` 或 `--trust sha256:包摘要` 授权中间层。导出请求、提供单元绑定或命中缓存都不能代替授权。前端只转换交来的源码，离线后端只消费候选，两者都无需生成器授权。下例沿用[前面构建的两个独立工具](#导出工程与-fifo-接口)和 `$work`，由外部脚本逐次交接，无需 FULL。

```bash
python3 - "$work" <<'PY'
import hashlib, json, subprocess, sys
from pathlib import Path

work = Path(sys.argv[1])
front, mid = work / "front/vulcpp2ir", work / "mid/vulir2static"
pkg = Path("example-component/GeneratedCounter")
draft, out = work / "counter.json", work / "counter-static"
subprocess.run([front, "-m", pkg / "tests/Main.utb", "-o", draft], check=True)
args = [mid, "--ir", draft, "--backend", "sim", "-c", pkg,
        "--trust", pkg, "--cache", work / "cache", "-o", out]
for i in range(6):
    folder = work / f"request-{i}"
    if folder.exists():
        raise FileExistsError(folder)
    result = subprocess.run([*args, "--export-missing-unit", folder])
    if result.returncode == 0:
        break
    request = folder / "request.json"
    if result.returncode != 1 or not request.is_file():
        result.check_returncode()
    r = json.loads(request.read_bytes())
    unit = folder / r["artifact"]
    if r["version"] != 1 or hashlib.sha256(unit.read_bytes()).hexdigest() != r["sourceDigest"]:
        raise ValueError(request)
    binding = work / f"binding-{i}.json"
    cmd = [front, "--unit", unit, "--role", r["role"], "--package", r["package"],
           "--unit-name", r["name"], "--logical-path", r["source"],
           "--binding-out", binding, "-o", work / f"unit-{i}.json"]
    for key, option in [("implementation", "--implementation"), ("semanticKey", "--semantic-key")]:
        if key in r:
            cmd.extend([option, r[key]])
    subprocess.run(cmd, check=True)
    args.extend(["--unit-binding", binding])
else:
    raise RuntimeError("GeneratedCounter did not produce a candidate")
PY
```

本例预期前五次分别补齐一份参数声明、两份接口和两份实现，第六次输出 `Valid sim` 和 ID。其他工程所需次数随实际选型变化。请求键为 64 位小写十六进制，应逐份读取。若各请求的实现字节完全相同，可提供不带键的通用实现绑定，同一请求不能同时命中通用和专用绑定。见[动态组件回归](../../regression/vulir_static/units.py)。

## 外部 CMake 工程

将仓库放在外部工程的 `vul/`，在外部工程根目录执行 `cmake -S . -B build -DVUL_BUILD_PROFILE=STATICIZER` 和 `cmake --build build --target client --parallel 4`。只需链接一个目标。

```cmake
cmake_minimum_required(VERSION 3.20)
project(StaticClient LANGUAGES CXX)
add_subdirectory(vul)
add_executable(client main.cpp)
target_link_libraries(client PRIVATE vul_staticizer)
```

以下 `main.cpp` 读取不含外部组件的 prodcon Draft。依次传入工程 Draft、运行库目录和候选输出目录。

```cpp
#include "vulir/staticizer.hpp"
#include "vulir/draft.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char **argv) try {
    if (argc != 4) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) return 1;
    std::ostringstream bytes;
    bytes << in.rdbuf();
    auto draft = vulir::decodeDraft(bytes.str());
    if (!draft.ok()) vulir::raiseDiagnostic(draft.status);
    vulir::Project project;
    auto change = project.execute(vulir::ReplaceDesign{vulir::Design{std::move(*draft.value)}});
    if (!change.ok()) vulir::raiseDiagnostic(change.status);
    vulir::BuildOptions options;
    options.library = argv[2];
    auto candidate = vulir::captureStatic(project.readRevision(), options);
    vulir::saveStatic(candidate, argv[3]);
    return vulir::loadStatic(argv[3]).id() == candidate.id() ? 0 : 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
```

[`captureStatic`](../../src/vulir/staticizer.hpp) 接受 `Revision` 和可省略的 [BuildOptions](05-generation.md#配置生成器)。默认有测试台选仿真，否则选 RTL。要捕获 CIRCT，设置 `options.backend = VulComponentBackend::RTL`、`options.circt = true` 和 `options.config_dir`。使用预制件时先设置 `options.imports`，再调用 [`vulir::bindPackageUnits(options, paths)`](../../src/vulir/staticizer/bindings.hpp) 安装预转换读取器。外部客户端如需 SDK，可设置 `options.imports.options.sdk`。返回的 `StaticSnapshot` 拥有全部输入，移走原工程后仍可查询、保存和另存。

## 诊断与复现

失败时 CLI 返回非零并将原因写入标准错误。根据诊断中的包名、角色、路径、实现 ID、请求键和 JSON Pointer 定位。

| 诊断 | 复现和处理 |
| --- | --- |
| `IR_ENTRY` | 将单元 Draft 传给 `--ir`。改用带入口的工程 Draft |
| `IR_IMPORT`、`IR_JSON` | 检查角色、路径、版本、重复 JSON 键和单元类型，按字段路径修正并重新导出 |
| `IR_PROVIDER` | 从 [FIFO 捕获命令](#导出工程与-fifo-接口)去掉 `--unit-binding`，会报告缺少 `FIFO interface FIFO (interface.vul)`。按实际请求补齐匹配项 |
| `IR_BIND` | 重复传入同一绑定，或将仿真包交给 RTL 后端。去重或改用匹配的后端 |
| `IR_STALE` | 源码或 Draft 摘要不匹配，或捕获期间依赖发生变化，包括已选组件的 ZIP 归档被替换。固定输入后重新导出并捕获 |
| `not trusted` | 核实组件来源和内容后按目录或包摘要授权，使用缓存时也要授权 |

按[回归说明](../../regression/README.md#vulir-static-独立生成)复测组件、正式发布、物理隔离及三路线交接。
