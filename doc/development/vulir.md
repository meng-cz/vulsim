# VULIR 接入指南

按任务选择入口。命令在 Linux 的 Bash 中执行，除外部 CMake 工程外都从主仓库根目录开始。每个配置使用独立构建目录。含 `$work` 的后续步骤在同一终端运行，重复操作前先创建新的临时目录。选项、格式、状态与错误见 [VULIR 工程接口](../vulir/README.md)。

| 任务 | 操作步骤 |
| --- | --- |
| 从 VulCPP 取得声明，交给其他程序 | [独立转换](#构建和导出) |
| 分开部署前端、中间层和后端 | [三层构建](#三层构建)、[FIFO 包单元](#导出工程与-fifo-接口)、[动态请求](#动态接口和生成实现) |
| 在 FULL 中直接生成或通过本地服务导出快照 | [安装](#安装与直接生成)、[组件和 ROM](#绑定预制件和-rom)、[服务与重放](#服务退出后重放) |
| 交付已展开的设计 | [冻结 Static](#冻结与生成)、[驱动头](#测试驱动的私有头)、[读包和单后端](#选择构建配置) |
| 在 C++ 中捕获候选或编辑工程 | [外部中间层客户端](#外部-cmake-工程)、[计数器程序](#完整程序) |
| 在独立进程内重新展开设计 | [MODEL、CORE 和 FULL](#准备独立消费者)、[内存设计](#用纯内存设计生成-13-位计数器)、[文本工程](#导入文本工程并在另一进程重放) |

## 三层构建

各配置使用不同构建目录，均需 CMake 3.20+ 和 C++20。可以只保留本层实现和共享源码，具体文件见[裁剪清单](../../regression/vulir_static/profiles.py)。

| 阶段与配置 | 入口和依赖 | 可以移除的源码 |
| --- | --- | --- |
| 前端 `FRONTEND` | `vulcpp2ir` 链接 `vulcpp_to_vulir`、文档库和基础库。使用随附的 JSON 头文件。仅导出绑定时调用 Linux `sha256sum` | Core、静态读写、中间层、后端和 RTLzz。无需 LLVM 或 OpenSSL |
| 中间层 `STATICIZER` | `vulir2static` 经 Draft 宿主链接 `vul_staticizer`，后者依赖 `vulcore` 和 `vulstatic_reader`。需 LLVM/Clang 18、OpenSSL Crypto 和 libxml2 开发包 | `src/vulcpp/`、`src/vcpp.*`、组合宿主、后端装配、`src/simgen/`、`src/rtlgen/`、RTLzz 和回归源码 |
| 后端 `STATIC_SIM` 或 `STATIC_RTL` | `vulstatic_sim` 或 `vulstatic_rtl` 链接读包、装配与生成头文件的库。需 LLVM/Clang 18 和 OpenSSL Crypto 开发包，无显式 LibXml2 依赖，仅 RTL 需要 RTLzz | 前端、工程分析、组件选型、捕获和另一后端 |

只读取和另存时使用 [READER](#选择构建配置)，只需额外安装 OpenSSL Crypto。默认 `FULL` 组合各层。独立中间层和 FULL 都可构建 `copy_install_dir`，分发时保留 `install/` 中与工具相邻的 `vullib/`、`config/` 和 `sdk/`。

## 构建和导出

在 Linux 上准备 CMake 3.20 以上版本、支持 C++20 的编译器和构建工具。独立配置使用仓库随附的 JSON 头文件，无需 LLVM、Clang 开发包或子模块。在仓库根目录运行以下命令。

```bash
cmake -S . -B build-frontend -DVUL_BUILD_PROFILE=FRONTEND
cmake --build build-frontend --target vulcpp2ir --parallel 4
build-frontend/vulcpp2ir -m example/prodcon/Main.utb -o build-frontend/prodcon.vulir.json
build-frontend/vulcpp2ir --unit example/prodcon/Consumer.vul -o build-frontend/consumer.vulir.json
build-frontend/vulcpp2ir --unit example-component/FIFO/interface.vul \
    --role interface --package FIFO --unit-name FIFO --logical-path interface.vul \
    --binding-out build-frontend/fifo.binding.json -o build-frontend/fifo.vulir.json
```

默认 `FULL` 也会生成 `build/vulcpp2ir` 和 `build/install/vulcpp2ir`。三条命令分别导出含 5 个单元的 prodcon 工程、单独的 Consumer 模块、FIFO 接口及其绑定。独立读回时链接 `vulir_document`，见[读取声明文档](../vulir/10-exchange.md#在-c-程序中使用)。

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

第一步交接后可以移走本地工程和前端。仍需提供 `top.json`、绑定文件及其指向的单元 Draft、组件包和实际使用的资源。中间层按清单选型、校验包和原文件字节，仅读取预转换的单元声明，不解析 VulCPP 文本，也不会启动前端。捕获完成后，第二步交接只需复制整个 `candidate/`。可以使用[单后端客户端](#选择构建配置)，或在有 FULL 构建的主机上执行以下命令。

```bash
build/vulbuild --static "$work/candidate" -o "$work/out"
"$work/out/run.sh"
```

## 动态接口和生成实现

先审查[示例生成器](../../example-component/GeneratedCounter/generate.py)，准备 Python 3 和 SDK。沿用[导出 FIFO 时构建的独立工具](#导出工程与-fifo-接口)和 `$work`。此例按目录授权中间层，不需要 FULL。遇到 `IR_PROVIDER` 和退出码 1，脚本读取本轮的 [request.json](../vulir/13-staticizer.md#动态接口和生成实现)，核对版本与摘要，把缺失单元交给前端。再加上新的绑定，用下一个请求目录重试。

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

本例依次补齐参数声明、第一份接口及实现、第二份接口及实现。第六次输出 `Valid sim` 和 ID。其他工程所需次数随实际选型变化。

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

这组命令用同一份 Draft 生成三种工程，并执行仿真。CIRCT 路线还需 [circt-opt](../../README.md#circt-后端依赖)。下文使用仓库的 `build/` 中的工具。

## 绑定预制件和 ROM

[命令行资源绑定](../vulir/11-build.md#绑定预制件和-rom)支持显式组件和按槽指定的 ROM。[SimCounter 原包](../../example-component/SimCounter/manifest.json)只支持仿真，使用 `-C example-component` 生成 RTL 会报告缺少实现。需要双后端时可分别用 `-c example/component_v1/SimCounter.vul` 指定[单文件实现](../../example/component_sim_only/README.md)。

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

## 服务退出后重放

下面的 [JSON Lines 客户端](../vulir/11-build.md#本地-json-lines-协议)先用 VulCPP 生成仿真，再装入 VULIR 生成 RTL 和导出快照。服务退出后将快照移入单独目录，另一个进程按快照中记录的目标重建工程。确认五行响应的 `ok` 都为 `true`，最后一行的 `snapshot` 给出快照 ID。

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

## 冻结与生成

从主仓库根目录执行，使用默认 FULL 构建。

```bash
cmake -S . -B build
cmake --build build --target vulcpp2ir vulbuild --parallel 4
work=$(mktemp -d)
build/vulcpp2ir -m example/prodcon/Main.utb -o "$work/design.json"
build/vulbuild --ir "$work/design.json" --backend sim --emit-static -o "$work/static"
build/vulbuild --static "$work/static" -o "$work/out"
"$work/out/run.sh"
```

此处的 `--emit-static` 会在发布前读回和试生成。按[冻结与生成规则](../vulir/12-static.md#冻结与生成)选择路线和依赖。下一节用新工程演示如何同时封存测试驱动的私有头。

### 测试驱动的私有头

下面复制 prodcon，为嵌套包含指定另一份文件，并封存一个只在编译时启用的可选头。把 `__has_include` 写在活动私有头中，放在编译期条件之前，这样捕获时即使没有定义 `ONLY_AT_COMPILE_TIME`，预处理器也会查找 `optional.hpp`。

```bash
work=$(mktemp -d)
cp -R example/prodcon "$work/design"
sed -i '1i#include <local_test.hpp>' "$work/design/Main.utb"
cat > "$work/renamed.hpp" <<'EOF'
#include <detail/options.hpp>
#if __has_include("header.hpp")
#include "only_after_emit.hpp"
#endif
#if __has_include(<optional.hpp>) && defined(ONLY_AT_COMPILE_TIME)
#include <optional.hpp>
#endif
EOF
echo 'static_assert(true);' > "$work/test-options.hpp"
echo 'static_assert(true);' > "$work/only_after_emit.hpp"
echo 'static_assert(true);' > "$work/extra.hpp"
build/vulcpp2ir -m "$work/design/Main.utb" -o "$work/design.json"
build/vulbuild --ir "$work/design.json" --backend sim --emit-static \
    --header "local_test.hpp=$work/renamed.hpp" \
    --header "detail/options.hpp=$work/test-options.hpp" \
    --header "optional.hpp=$work/extra.hpp" -o "$work/static"
build/vulbuild --static "$work/static" -o "$work/out"
"$work/out/run.sh"
```

[私有头规则](../vulir/12-static.md#测试驱动的私有头)规定了探测范围。仿真捕获阶段能看到 `header.hpp`，因此 `only_after_emit.hpp` 也会随包交付。

## 选择构建配置

接收方可以只编译读取器或所需的生成库。`READER`、`STATIC_SIM` 和 `STATIC_RTL` 均无需 VulCPP 前端、工程分析库和生产工具。使用 CMake 3.20+、C++20 和 OpenSSL Crypto。两个生成配置和中间层还需要 LLVM/Clang 18 开发包。中间层显式依赖 LibXml2，两个单后端均可禁用该包查找。系统 LLVM 仍可能间接依赖 libxml2 运行库。

| `VUL_BUILD_PROFILE` | 链接目标 | 能力 |
| --- | --- | --- |
| `STATICIZER` | `vul_staticizer` | [从 Draft 捕获独立候选](#外部-cmake-工程)。无需前端、后端或 RTLzz |
| `READER` | `vulstatic_reader` | 完整校验、查询、另存三种路线的包。无需 LLVM、Clang、RTLzz 或生成后端 |
| `STATIC_SIM` | `vulstatic_sim` | 读取并用 `emitStaticSim` 生成仿真工程。无需 RTLzz |
| `STATIC_RTL` | `vulstatic_rtl` | 读取并用 `emitStaticRtl` 生成原生 RTL 或 CIRCT 工程。需要 RTLzz 子模块 |
| `FULL` | `vulstatic` | 同时提供上述消费能力，`emitStatic` 按快照目标分派 |
| `FULL` | `vulstatic_capture` | 从工程冻结并试生成，包含两种后端 |

沿用[冻结示例](#冻结与生成)的 `$work/static`。只检查快照时，可用仓库随附的[读包示例](../../regression/vulir_static/reader.cpp)。末尾的另存目录可省略。

```bash
cmake -S . -B build-reader -DVUL_BUILD_PROFILE=READER
cmake --build build-reader --target vulstatic_read --parallel 4
build-reader/vulstatic_read "$work/static" "$work/copy"
```

外部 CMake 工程可将仓库置于 `vul/`，在自己的 `CMakeLists.txt` 中加入以下内容。配置时用 `-DVUL_BUILD_PROFILE=STATIC_SIM`。切换到 RTL 时在另一个构建目录使用 `STATIC_RTL`，相应更换链接目标和入口。可参考[单后端消费示例](../../regression/vulir_static/profile_consumer.cpp)。

```cmake
cmake_minimum_required(VERSION 3.20)
project(OfflineClient LANGUAGES CXX)
add_subdirectory(vul)
add_executable(client main.cpp)
target_compile_definitions(client PRIVATE ${VUL_BUILD_PROFILE})
target_link_libraries(client PRIVATE vulstatic_sim)
```

将示例保存为 `main.cpp`，在外部工程根目录执行以下命令。若使用 FIFO 候选，把 `"$work/static"` 换成 `"$work/candidate"`。成功后客户端打印快照 ID。

```bash
cmake -S . -B build-sim -DVUL_BUILD_PROFILE=STATIC_SIM
cmake --build build-sim --target client --parallel 4
build-sim/client "$work/static" "$work/client-out"
```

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

先在 `vul/` 中按[前端构建步骤](#构建和导出)准备 `build-frontend/vulcpp2ir`。回到外部工程根目录，用前端导出的 prodcon 工程运行客户端。程序捕获 [Static 候选](../vulir/13-staticizer.md#c-入口)，保存后核对读回的 ID。

```bash
work=$(mktemp -d)
vul/build-frontend/vulcpp2ir -m vul/example/prodcon/Main.utb -o "$work/prodcon.json"
build/client "$work/prodcon.json" vul/vullib "$work/candidate"
```

## 完整程序

[计数器示例](../vulir/06-example.md)使用 C++20。将下列内容保存为外部工程的 `main.cpp`。

下面的程序只需链接 `vulsim_backend` 和 `vulrtl_backend`。在主仓库根目录运行，默认读取 `vullib/` 和 `config/`。程序先把计数器改成 13 位再撤销，恢复与测试台匹配的 8 位宽度。仿真采用已保存的入口，RTL 生成仅在本次调用中去掉测试台。

```cpp
#include "vulir/project.hpp"
#include <iostream>
#include <stdexcept>

int main() try {
    using namespace vulir;
    Project p;
    auto check = [](const Diagnostic &d) {
        if (!d.ok())
            throw std::runtime_error(std::string(d.name()) + " " + d.path + " " + d.message);
    };
    auto run = [&](const VulOperation &op) {
        auto result = p.execute(op);
        check(result.status);
        return result;
    };

    Unit counter{"module", "mod.Counter", "Counter"};
    counter.decls = {
        {"parameter", "width", {{"name", "WIDTH"}, {"default", "8"}}},
        {"register", "reg", {{"name", "value"}, {"type", "Int<WIDTH>"}}},
        {"tick", "step"},
        {"query", "read", {{"name", "readValue"}, {"type", "Int<WIDTH>"}}}
    };
    counter.decls[1].reset = Code{"value = 254u;"};
    counter.decls[2].body = Code{"value.setnext(value.get() + 1);"};
    counter.decls[3].body = Code{"return value.get();"};
    run(AddUnit{counter});

    Unit bench{"harness", "bench"};
    bench.includes = {"cstdio"};
    bench.decls = {{"query", "bench.read", {{"name", "readValue"}, {"type", "Int<8>"}}}};
    run(AddUnit{bench});
    Node test{"simulation", "bench.run"};
    test.body = Code{R"(
        sim_reset();
        for (int i = 0; i < 4; ++i) {
            std::printf("%u\n", readValue().to<unsigned>());
            sim_nextcycle();
        }
    )"};
    run(AddNode{"bench", test});
    run(SelectTop{"Counter", "bench"});

    auto width = run(GetNode{"width"}).get<Node>();
    width.attrs["default"] = "13";
    run(UpdateNode{width});
    auto draft = p.assess(ProjectState::Valid);
    if (draft.ok() || draft.state != ProjectState::Editable)
        throw std::runtime_error("expected an 8-bit test port to reject a 13-bit query");
    check(p.undo());
    check(p.checkSyntax());
    auto analysis = p.analyze();
    check(analysis.status);

    auto sim = p.simgen();
    check(sim.status);
    BuildOptions hardware;
    hardware.entry = Entry{"Counter"};
    auto rtl = p.rtlgen(hardware);
    check(rtl.status);
    std::cout << sim.files.at("run.sh") << rtl.files.at("top.sv");
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
```

程序打印生成的脚本和 RTL。运行生成的仿真工程后，计数器依次读出 `254 255 0 1`。[生成回归](../../regression/vulir_generation.cpp) 展示了把返回值写回磁盘的完整步骤。

将仓库放在该工程的 `vul/`，使用以下 `CMakeLists.txt`。

```cmake
cmake_minimum_required(VERSION 3.20)
project(CounterClient LANGUAGES CXX)
add_subdirectory(vul)
add_executable(counter main.cpp)
target_link_libraries(counter PRIVATE vulsim_backend vulrtl_backend)
```

```bash
cmake -S . -B build-counter -DVUL_BUILD_PROFILE=FULL
cmake --build build-counter --target counter --parallel 4
(cd vul && ../build-counter/counter)
```

## 准备独立消费者

在仓库根目录执行。MODEL 和[独立前端 FRONTEND](#构建和导出) 只需 CMake 3.20、C++20 和项目随附的 JSON 头文件。两者共享文档库，分别提供工程编辑和文本转换。CORE 在 MODEL 上增加分析和快照功能，另需 LLVM/Clang 18（消费者须与生产端使用相同 LLVM 版本）、OpenSSL 与 LibXml2。FULL 默认启用，还需要主仓库 [README](../../README.md) 中列出的依赖和 RTLzz。运行 CIRCT 路线时由宿主提供 `circt-opt`，编译生成工程还需 [Clang++ 18](../../README.md#c-编译器路径)，RTL 仿真需要 Verilator 和 make。

```bash
set -euo pipefail
for pair in build-model:MODEL build-core:CORE build:FULL; do
    cmake -S . -B "${pair%:*}" -DVUL_BUILD_PROFILE="${pair#*:}"
    cmake --build "${pair%:*}" --parallel 2
done
build-model/vulmodel_consumer
```

[仓库外部消费者](../../regression/vulcore_consumer/CMakeLists.txt) 用 `add_subdirectory` 引入主项目。编辑程序只链接 `vulir_model`，离线分析程序只链接 `vulcore`。生成程序按目标链接 `vulsim_backend` 或 `vulrtl_backend` 即可。文本导入在生产端链接 `vuldriver`。

## 用纯内存设计生成 13 位计数器

[生产端示例](../../regression/vulcore_consumer/producer.cpp) 的 counter 分支用 `AddUnit`、`SelectTop` 和 `topActuals` 构造设计，无需工程源文件。它还写入独立的参考产物供测试比对。消费者只读取其中的 `snapshot/`。

```bash
work=$(mktemp -d)
build/vulir_producer "$work" "$work/counter" counter13 rtl
build-core/vulcore_consumer "$work/counter/snapshot"
build/vulrtl_consumer "$work/counter/snapshot" "$work/rtl"
grep -F '[12:0] readValue__query__' "$work/rtl/top.sv"
```

## 导入文本工程并在另一进程重放

以下示例按 [BuildSnapshot 重放规则](../vulir/07-snapshot.md)只移动临时副本。使用新的工作目录、HOME 和临时目录，消费者的命令行没有原始输入位置。

```bash
work=$(mktemp -d)
repo=$PWD
mkdir -p "$work/live" "$work/isolated/tmp"
cp -R example/prodcon "$work/live/design"
build/vulir_producer "$work/live" "$work/producer" prodcon sim
mv "$work/live" "$work/removed"
(
    cd "$work/isolated"
    export HOME=$PWD TMPDIR=$PWD/tmp MAKEFLAGS=-j1
    "$repo/build-core/vulcore_consumer" "$work/producer/snapshot" >view.json
    "$repo/build/vulsim_consumer" "$work/producer/snapshot" "$PWD/sim"
    ./sim/run.sh
)
```
