# 10 VulCPP 转换与 VULIR 声明交换

[目录](README.md) · [上一章](09-workspace.md) · [下一章 命令行构建与本地服务](11-build.md) · [JSON Schema](vulir.schema.json) · [固定样本](example.vulir.json)

`vulcpp2ir` 把一个 VulCPP 文件或工程的声明树写入 UTF-8 编码的 `.vulir.json`。接收程序只需链接 `vulir_document`，就能查看有序声明、表达式、行为代码、来源和所有 `WHEN`、`VERSION` 分支。转换时不求值、不展开实例、不调度，也不执行组件生成器。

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

默认的 `FULL` 构建也会生成 `build/vulcpp2ir` 和 `build/install/vulcpp2ir`。运行 `--help` 可查看参数。每次转换选用以下一种模式，并用 `-o` 或 `--out` 指定输出文件。请预先创建父目录。输出不能覆盖本次已读取的任何源码，指向同一物理文件的符号链接和硬链接也会被拒绝。

| 模式 | 输入与结果 |
| --- | --- |
| 工程 | 传入 `-m/--main` 或 `-t/--top`，也可以同时传入。显式顶层优先于测试台的 `TOP(...)`。可用 `-p/--project` 指定优先搜索的工程目录。导出的 `entry` 指明顶层模块名和可选测试台 ID。 |
| 普通单元 | `--unit` 仅读取一个文件，省略 `entry`。按扩展名将 `.uh`、`.utb`、`.vul` 识别为头文件、测试台、模块，文件名 `interface.vul` 默认为组件接口。可用 `--role header\|harness\|module\|interface` 指定与扩展名匹配的角色。 |
| 包单元 | `--unit` 配合 `--role`、`--package`、`--unit-name`、`--logical-path` 和 `--binding-out`，按指定逻辑名导出单元 Draft 和绑定。仅此模式需要 `sha256sum`。五种角色、实现 ID 和动态请求键见[包单元绑定](13-staticizer.md#包单元绑定)。 |

工程模式按命令行目录、测试台 `PROJECT`、顶层 `PROJECT`、顶层文件所在目录的顺序查找 `header.uh` 或 `header/`。源码内的相对路径从声明所在文件的目录解析。取第一个包含头文件的目录，找不到头文件时取第一个存在的目录。先按依赖顺序装入头文件，再装入顶层和可选测试台，最后按模块名收集其余本地模块。头文件之间、模块文件之间分别按物理文件身份去重，符号链接和硬链接指向同一文件时只收集一次。显式选定的顶层优先保留，同名模块指向不同文件时报冲突。示例中的 prodcon 导出 5 个单元，含 Producer、Consumer 和顶层的两条连接。

全工程导出会检查未引用的本地模块。现有 `vulsimgen` 和 `vulrtlgen` 仍通过 `readProject` 按需查找子模块，命令行只接受原有源码入口。工程和普通单元在写入前执行 `checkSyntax`。包单元执行格式检查和按角色的单元校验。CLI 在目标目录写完并关闭临时文件后原子替换单个目标。包单元先写 Draft、复核输入后再写绑定。失败返回非零退出码，诊断写入标准错误。

## 交换格式 v2

交换文件沿用[编辑器草稿](09-workspace.md#草稿和显式装入)的编码。下面是格式合法的空草稿，完整设计的语法检查要求至少一个单元。

```json
{
  "format": "VULIR-Draft",
  "version": 2,
  "document": {
    "format": "VULIR",
    "version": "0.1",
    "dialect": "vulcpp-0.1",
    "units": [],
    "imports": [],
    "origins": {}
  }
}
```

- 新文件的外层 `version` 写整数 `2`，读取时兼容整数 `1`。内层 `version` 是字符串 `"0.1"`。读入时拒绝未知版本、方言、重复键、未知记录成员、缺失必填成员、类型错误和原始零字节。不可用 `null` 表示缺省。
- `document` 严格按 [C++ 数据结构](../../src/vulir/model.hpp)的成员名存储。单元和节点的 ID 在整份文档中唯一。头文件的 `dependencies` 引用头文件 ID，`entry.top` 使用模块名，`entry.harness` 使用测试台 ID。来源表 `origins` 按 ID 索引，文本坐标从零开始，列按 UTF-16 代码单元计算。
- 对象的键顺序无语义。数组保持原顺序，尤其是 `units`、`decls`、`endpoints`、`states` 和交错的 `arg`、`resp` 字段。每个节点都要写出 `attrs` 和非可选列表，即使内容为空。枚举项写在 `enum_items`，选项参数的候选名写在 `items`。
- 未设置的可选成员直接省略。例如[固定样本](example.vulir.json)中，参数缺省值 `attrs.default` 是表达式字符串 `"false"`，未求值的条件块仍包含服务。其中 `clear` 服务明确写出 `handshake: false`、`dims: []` 和 `body: {"lang":"vulcpp","text":""}`，分别表示关闭握手、标量、存在空实现。三者都可与未指定区分。
- [JSON Schema](vulir.schema.json) 采用 Draft 2020-12，描述记录、成员类型和版本。解析器还须在构造对象前检查重复键并区分整数与浮点记法。`decodeDraft` 进一步检查 ID 唯一性、每个 `kind` 可用及必需的字段等[格式约束](02-components.md)。`checkSyntax` 检查所有分支的作用域、依赖、引用和入口。格式有效的未完成草稿可以在编辑器中打开。

## 代码对象

每段代码都有两个必填字符串成员 `lang` 和 `text`，不接受其他成员。标签区分大小写。同一文档可以混用两种表示。下面是[固定样本](example.vulir.json)中 `readZero` 服务的部分字段，解码后的行为体为 `data = 0;`，末尾有一个 LF。

```json
{
  "attrs": {"name": "readZero", "ready": {"lang": "vulcpp", "text": "true"}},
  "body": {"lang": "vulcppb64", "text": "ZGF0YSA9IDA7Cg=="}
}
```

| `lang` | 读取规则 | 默认写出 |
| --- | --- | --- |
| `vulcpp` | 原样保留 JSON 解析后的文本。比如 `YWJj` 仍为四个字符 | 空串和不含 CR、LF 的代码 |
| `vulcppb64` | 按标准 Base64 解码一次。比如 `YWJj` 得到 `abc`，`WVdKag==` 得到 `YWJj` | 含 CR 或 LF 的代码，包括末尾换行 |

单行 Base64 和多行明文也可读入。写出时 [`formatCode(plain, policy)`](../../src/vulir/code_codec.hpp) 的默认策略为 `CodePolicy::Auto`，单独生成代码对象也可指定 `Plain` 或 `Base64`。解码后必须是无 NUL 的 UTF-8。Base64 使用标准字母表、规范填充和零填充位，禁止空白和折行。JSON Schema 检查对象结构和 Base64 拼写，解码后的字节由读取器检查。标签和文本错误分别在 `/lang` 和 `/text` 处报告 `IR_JSON`。重复键、缺键和未知成员同样报告对应的 JSON Pointer。

`body`、`reset`、线网 `init`、服务 `attrs.ready` 和散列 `hash.expr` 都采用代码对象，适用于各层 `decls`、`endpoints`、`states` 及未选择分支。仅 v1 允许 `attrs.ready` 和 `hash.expr` 直接写明文字符串。所有版本的代码对象都由自己的标签决定如何解析。ROM 的资源槽 `attrs.init`、散列类型 `hash.type`、`WHEN` 和 `REQUIRE` 的表达式仍是普通字符串。

读取器把代码还原成明文，保留 CRLF、制表符、行尾空格和末尾空行，不再处理第二次 JSON 转义。读回后重新导出可能改变标签，原文字节保持不变，再次导出结果稳定。

## 在 C++ 程序中使用

[转换接口](../../src/vulcpp/convert.hpp)的 CMake 目标是 `vulcpp_to_vulir`。调用 `vulcpp::convertUnit(file, role)` 或 `vulcpp::convertProject(project_dir, top_file_path, main_file_path, search)`。角色和搜索信息可省略，未指定的工程路径传空字符串。`ConversionResult` 成功时通过 `value` 返回独立持有数据的 `Design`，失败时查看 `status`。普通单元和工程发布前依次检查 `checkSyntax(result.value->document)` 和 `encodeDraft(result.value->document)` 的结果。

包单元使用 `vulcpp::convertPackageUnit(file, id)`，传入 [`vulir::binding::Identity`](../../src/vulir/unit_binding.hpp)。转换库验证单元，绑定文件的摘要及发布由 [CLI](../../tools/vulcpp2ir.cpp) 负责。下例读取带工程语法检查的文档。

接收程序只链接 `vulir_document`，使用 `vulir/draft.hpp`。例如以下函数接收完整文件字节，成功后才替换输出文档。

```cpp
#include "vulir/draft.hpp"
#include <utility>

vulir::Diagnostic readDesign(std::string_view bytes, vulir::Document &out) {
    auto decoded = vulir::decodeDraft(bytes);
    if (!decoded.ok()) return decoded.status;
    auto status = vulir::checkSyntax(*decoded.value);
    if (status.ok()) out = std::move(*decoded.value);
    return status;
}
```

只保存 `Design.document`。文件中可能含源码路径和行为代码，但不含 `Environment`、查找器、历史、分析结果或外部资源内容。要编辑或展开设计，链接相应的[工程接口](README.md#选择链接目标)，用 `ReplaceDesign` 装入文档。ROM 的 `attrs.init` 保存 `asset` 槽名，宿主须补齐 `Environment.assets` 和所需的外部组件配置。要离线重放特定入口、实参和目标的构建，请使用[构建快照](07-snapshot.md)。

## 验证

在默认 `FULL` 构建后，从仓库根目录运行 `python3 regression/vulcpp2ir.py`。[回归](../../regression/vulcpp2ir.py)先等待 CLI 退出，再用[独立文档读取器](../../regression/vulir_document_reader.cpp)检查落盘文件，与[转换库的内存文档](../../regression/vulcpp_reference.cpp)逐字段核对。另一个[后端程序](../../regression/vulir_import.cpp)直接装入 prodcon 文档，检查展开结果及事务。
