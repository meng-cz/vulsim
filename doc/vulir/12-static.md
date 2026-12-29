# 12 VULIR-Static 静态快照

一次冻结固定一个入口、一组实参和一条生成路线。把整个快照目录交给另一台有相容工具链的主机，就可以生成该目标的工程。接收方无需原工程、预制件包、生成器、组件缓存、ROM 原件或原来的运行库目录。

| 用途 | 输入 | 生成前的工作 |
| --- | --- | --- |
| 继续编辑、重新选型 | [VULIR-Draft](10-exchange.md) | 解析声明、绑定和分析 |
| 用封存的声明和依赖重做分析 | [BuildSnapshot](07-snapshot.md) | `vulbuild --snapshot` 离线重放原请求 |
| 交付已展开的硬件 | VULIR-Static 1 | `vulbuild --static` 读取、校验并装配后直接调用后端 |

## 冻结与生成

只需独立捕获时，用 [`STATICIZER` 的 `vulir2static`](13-staticizer.md) 或 [`captureStatic`](../../src/vulir/staticizer.hpp)。中间层完整校验候选，达到 `Valid`，不调用后端。候选和正式发布的快照使用相同的 Static v1 格式，都能直接交给下游。包的 ID、读回或另存均不证明本次生成成功。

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

- 冻结时用 `--backend sim`、`rtl` 或 `circt` 选择路线。按[命令行构建](11-build.md#绑定预制件和-rom)绑定组件和资源，按需用 `--trust` 授权生成器、`--cache` 指定缓存。默认从包内读取文本，显式指定 `--unit-binding` 后只读取预转换单元。
- 读取时只指定 `--static DIR` 和 `-o OUT`。需要切换后端、实参、调试选项或组件时，从原工程另行冻结。输出目录必须新建或为空，放在快照目录以外。
- 冻结会重新读取候选快照，并在独立目录实际生成一次，成功后才交付。后续加载只做校验。生成成功对应 `Buildable`，编译和运行仍由目标工程完成。
- 生成工程时，主机需要匹配的 LLVM 版本、生成 ABI、系统头和目标工具。CIRCT 路线还需 `circt-opt`。运行用户代码时自行打开的外部文件须单独安排。快照含可编译的 C++ 或 SV，摘要只能验证内容一致性，请从可信来源取得。

### 测试驱动的私有头

从源码构建时，工具在测试台和工程目录中查找私有头。用 `--ir` 时，默认从 Draft 所在目录查找。若 Draft 已移出工程或文件改过名，普通生成、独立捕获和正式冻结时都可以重复指定 `--header NAME=FILE`。`NAME` 是输出目录内的逻辑相对路径。工具先放入显式绑定，绑定文件的父目录也可提供依赖。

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

含驱动头的构建默认调用 `clang++-18` 按 C++20 预处理，收集双引号、尖括号、宏展开包含和活动的 `__has_include` 探测所找到的私有头，再用隔离后的文件复核依赖。[`VUL_CXX`](../../README.md#c-编译器路径) 仅指定 Clang++ 18 的路径。捕获和后端共用[驱动头顺序和默认编译设置](../../src/driver_contract.hpp)，捕获时在临时目录模拟生成头的可见性。

- 仿真可见 `header.hpp`、实例的 `.decl.hpp` 和 `.impl.hpp`、`VulTestMain.hpp` 等。上例在生成前就会收集 `only_after_emit.hpp`。
- RTL 和 CIRCT 驱动可见 Verilator 的顶层模型头及其保护宏。以 prodcon 为例，可探测 `VTopModule_sim_top.h` 或 `obj_dir/VTopModule_sim_top.h`。默认的 `VM_TRACE` 等宏已定义为零，`#ifdef VM_TRACE` 和 `#if VM_TRACE` 结果不同。

捕获阶段不会实际生成模型。系统头由主机提供，Verilator 头可用时才参与预处理。编译机独有的工具头、额外宏或自定义编译参数可能改变包含分支。此时请像上例一样对每个额外依赖做活动探测并显式绑定。只探测可选头不会展开其内部的包含。缺失的活动包含会在生成前报错，重复、非法、与生成文件冲突或未使用的绑定也会被拒绝，写在 `#if 0` 内的探测无效。读取 `--static` 和重放 `--snapshot` 时只使用封存的输入，不能覆盖头文件。

## 选择构建配置

接收方可以只编译读取器或所需的生成库。`READER`、`STATIC_SIM` 和 `STATIC_RTL` 均无需 VulCPP 前端、工程分析库和生产工具。使用 CMake 3.20+、C++20 和 OpenSSL Crypto。两个生成配置和中间层还需要 LLVM/Clang 18 开发包。中间层显式依赖 LibXml2，两个单后端均可禁用该包查找。系统 LLVM 仍可能间接依赖 libxml2 运行库。

| `VUL_BUILD_PROFILE` | 链接目标 | 能力 |
| --- | --- | --- |
| `STATICIZER` | `vul_staticizer` | [从 Draft 捕获独立候选](13-staticizer.md#外部-cmake-工程)。无需前端、后端或 RTLzz |
| `READER` | `vulstatic_reader` | 完整校验、查询、另存三种路线的包。无需 LLVM、Clang、RTLzz 或生成后端 |
| `STATIC_SIM` | `vulstatic_sim` | 读取并用 `emitStaticSim` 生成仿真工程。无需 RTLzz |
| `STATIC_RTL` | `vulstatic_rtl` | 读取并用 `emitStaticRtl` 生成原生 RTL 或 CIRCT 工程。需要 RTLzz 子模块 |
| `FULL` | `vulstatic` | 同时提供上述消费能力，`emitStatic` 按快照目标分派 |
| `FULL` | `vulstatic_capture` | 从工程冻结并试生成，包含两种后端 |

只检查快照时，可用仓库随附的[读包示例](../../regression/vulir_static/reader.cpp)。末尾的另存目录可省略。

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

## C++ 入口

**冻结。** 在 FULL 中链接 `vulstatic_capture`，包含 [vulir/static_capture.hpp](../../src/vulir/static_capture.hpp)。`BuildOptions` 可选择 release、测试驱动、journal、追踪与断点。私有头使用 `driver_headers` 映射和 `driver_header_root` 目录。

```cpp
auto snapshot = vulir::freezeStatic(project.readRevision(), options);
vulir::saveStatic(snapshot, destination);
```

**读取。** 仅需 [vulir/static/reader.hpp](../../src/vulir/static/reader.hpp) 和 `vulstatic_reader`。读取器会验证格式和 ABI，具体 LLVM 版本在目标生成前核对，因此没有匹配 LLVM 的主机也能读包和另存。

```cpp
auto saved = vulir::loadStatic(source);
const auto &design = saved.project();
const auto root = design.instances().row(design.top());
const auto definition = design.definitions().row(root.definition());
const auto &module = definition.module();
```

**离线生成。** 包含 [vulir/static.hpp](../../src/vulir/static.hpp)，按所链接的库选择入口。以下是 `vulstatic_sim` 的调用。单后端收到另一种目标时返回 `IR_BIND`，诊断指向 `/target/route`，输出目录保持原状。

```cpp
vulir::DirectorySink files(output);
auto status = vulir::emitStaticSim(saved, files);
if (!status.ok()) vulir::raiseDiagnostic(status.status);
```

`id()` 返回磁盘原始表示对应的摘要，`target()` 返回生成目标。`project()` 提供[只读表](../../src/vulir/static/model.hpp)，其中的字符串、行视图和迭代器依赖快照的生命周期。快照拥有生成所需的全部字节，读入后移走目录仍可重复生成。每次调用独立装配，可传 `MemorySink` 取得文件字节和可执行文件名。可选的 `StaticHost` 只指定临时目录与事件流。参见[两种 sink 的比较](../../regression/vulir_static/consumer.cpp)。

**普通构建。** 既有 `Project::simgen`、`Project::rtlgen` 及 BuildSnapshot 的 `emitSim`、`emitRtl` 仍分别链接 `vulsim_backend`、`vulrtl_backend`。上层完成分析、选型、调度、观测解析和输入收集后，在内存中创建同一份 `StaticProject` 和文件字节，直接装配和生成。普通构建无需写出快照或试生成，正式冻结才执行读回和试生成。BuildSnapshot 保留原有的重放分析步骤。

## 清单与编号

只需检查清单结构时，可在 `MODEL` 配置构建 `vulstatic_format`。它只链接 `vulir_document` 及其基础库，使用仓库随附的 JSON 头文件，无需 LLVM、OpenSSL 或生成后端。[格式接口](../../src/vulir/static/codec.hpp)的 `checkStaticShape` 检查严格解析后的清单，调用方核对原表示摘要和文件后再用 `normalizeStatic` 检查表引用、解码代码并验证片段边界。完整读包请用 `vulstatic_reader` 的 `loadStatic`。

目录内有 UTF-8 的 `static.json`、按原始字节的 SHA-256 命名的 `blobs/<digest>`，以及可选的 `debug.json`。不同逻辑路径可共用相同字节。每个路径使用相对形式，分隔符为 `/`，禁止空段、点段、反斜杠、绝对路径、符号链接和文件与目录前缀冲突。

[JSON Schema](static.schema.json)列出所有字段、类型和互斥分支。未标为可选的空表、空数组和 false 都必须保留。读取器拒绝重复键、未知字段、null、浮点数、NUL 和越界值。32 位整数用 JSON 整数，64 位整数用十进制字符串，零只写 `"0"`，禁止正号和前导零。

| 清单字段 | ID | 保留的内容 |
| --- | --- | --- |
| `instances` | I | 从 `top="I0"` 按子实例顺序先序遍历。每个实例有独立状态、具体连接、别名、时钟、资源绑定和生成变体 |
| `definitions` | D | 按首次使用编号。包含实际绑定、接口、作用域与选中的 `native`、`cppModel` 或 `externalSV` 实现。多个实例可共享完整相等的定义 |
| `types` | T | 有效类型布局及具名声明，依赖先于引用者。结构体成员从低位累加，数组最右轴变化最快 |
| `clocks` | C | `C0` 是根时钟。分频只引用较早的父时钟。跨域队列比较最终独立源 |
| `files` | F | 按路径的 UTF-8 字节序排列。每项含逻辑路径、角色、长度、摘要和执行位 |

ID 的十进制后缀就是表下标。例如 `"I2"` 指本快照的第三个实例。每张表独立编号，禁止跨表或跨快照套用。生成分组还考虑去坐标的层级路径和 `variant`，同一定义在不同接线、资源或时钟下可生成不同文件。

`target` 保留路线、厂商、系列、release、命名根、journal、方言及工具链版本。仿真始终有 `program` 和 `driver`。RTL 两条路线要求 `rtlzzABI` 和 `inputs.timing`，按实际需要携带驱动。带驱动的命名根为 `sim/top`。release RTL 使用测试台选定的实参后即使省略驱动，也可保留该路径。

`globals` 和局部 `scope` 保存可见常量、类型和辅助函数。`inputs` 引用本路线的运行库、时序配置、组件锁、编译单元及可选的仿真观测计划。编译单元按 `owners` 关联定义，保留源文件次序、支持文件和包含目录。ROM 在各实例的 `assets` 中绑定。未选分支、组件查找历史、生成器和缓存不随包交付。

`driver.headers` 按包含顺序保存系统头名或私有根头的 F 引用。存在私有驱动头时，新包在 `inputs.driverHeaders` 列出根头、启用的传递依赖和活动探测找到的私有头，按逻辑路径排序、去重，均引用角色为 `header` 的文件。读端核对表序、角色、根头覆盖和文件字节，无需再运行预处理器。没有该字段的旧版 Static 1 包仍按原规则从根头追踪双引号包含。

## 代码、执行顺序与摘要

所有内嵌代码都采用 `{"lang":"vulcpp","text":"..."}` 或 `vulcppb64`。新冻结遇 CR 或 LF 使用带填充的 Base64，其余用明文。两种表示可以混用。读取器只解码一次，内存中统一为 `vulcpp`。文件字节始终单独存放。

`Block.code` 无分隔符地拼接原片段。`ends` 记录每段累计结束的 UTF-8 字节偏移，允许相邻位置相同，末项必须等于解码后的字节数。无片段用 `[]`，一个空片段用 `[0]`。例如 `["中", "", "b\r\n"]` 对应 `[3,3,6]`。流水线调用范围、返回位置和分级停顿点也按解码后的字节定位。

`execution.domains` 保存时钟域与根。仿真的 `hierarchical` 用每个成员的 `updates`，自身项先执行固定流水线再执行 Tick。含显式分级 Tick 的域用 `flat`，按 `actions` 逐项执行。RTL 和 CIRCT 使用 `hardware`，保留局部 `logicOrder`。普通服务可立即返回，Tick 和流水线回调按 `driver.callbacks` 的调用顺序在 `sim_execute()` 中处理。所有触发域执行完再提交，`setnext` 在提交后可见。

计算 `snapshotId` 时，移除清单顶层的该字段，对按键排序、无空白和末尾换行的紧凑 UTF-8 JSON 取 SHA-256。转义按仓库 nlohmann JSON 的默认 `dump()`。改写合法代码标签或内容也会改变摘要。`saveStatic` 另存已加载快照时保留原始表示和 ID。

读取依次检查结构与版本、原始清单摘要、文件字节、代码和跨表关系。Schema 只能检查存储结构。引用范围、布局、覆盖、输入闭包和执行计划由 `loadStatic` 核对。错误用 [IR 诊断](04-validation.md)和 JSON Pointer 定位。例如 `IR_JSON at /definitions/0/implementation/logic/queries/0/body/code/text` 指首个定义中首个查询的代码载荷。

`debug.json` 可选，记录同一 `snapshotId` 和 `locations` 数组。每个位置用 `pointer` 引用清单对象，可用 `segment` 指定代码片段，并记录逻辑 `uri`、从 1 开始的 `line` 和 `column`，未知列用 0。删除这个文件不改变 ID、生成所需数据或硬件语义。

## 固定样本和格式维护

[样本脚本](../../regression/vulir_static/sample.py)读取基准 `daecaa3` 的十份配置及运行库文件，构造 release RTL 的 Counter，打印并核对 ID `6b45927273fb2494a5d90d8ac0a8e4db2e99b30599ab516c14002235a33c3dd5`。样本指定 LLVM 18.1.3。

```bash
work=$(mktemp -d)
python3 regression/vulir_static/sample.py "$work/counter"
build/vulbuild --static "$work/counter" -o "$work/rtl"
grep -F 'readValue__query__' "$work/rtl/top.sv"
```

修改[共享字段表](../../src/vulir/static/records.hpp)时，按下列命令重新生成 Schema，并用[跨进程专项](../../regression/vulir_static.py)检查读写及损坏输入。读取器无需在运行时打开 Schema 文件。

```bash
work=$(mktemp -d)
"${VUL_CXX:-clang++-18}" -std=c++20 -Isrc -Ithird_party regression/vulir_static/schema.cpp -o "$work/schema"
"$work/schema" > doc/vulir/static.schema.json
python3 regression/vulir_static.py
```
