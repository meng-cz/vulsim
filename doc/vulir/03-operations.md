# 03 工程操作与撤销重做

[目录](README.md) · [上一章](02-components.md) · [下一章](04-validation.md)

用 `vulir::Project p;` 创建空工程。每个工程独立保存[设计](01-model.md)和编辑历史。包含 [`vulir/operations.hpp`](../../src/vulir/operations.hpp)，使用 C++20，链接 CMake 目标 `vulir_model` 即可编辑和查询。

## 执行命令与读取结果

`p.execute(op)` 接受 `const VulOperation &`，返回 `OperationResult`。先检查 `result.ok()`。失败时从 `result.status` 读取错误码、消息和位置，详见[检查与诊断](04-validation.md)。

- 查询成功后，用 `result.get<T>()` 读取表中的成功值。结果对象持有查询时的副本。左值调用返回 `const T &`，右值调用移出 `T`。类型不匹配会抛出 `std::bad_variant_access`。
- 下表中基础写命令的成功值均为 `std::monostate`，表中记为「无」。只需检查状态。
- `p.document()` 和 `p.design()` 直接返回工程内的只读引用。编辑可能使容器元素的引用失效。跨编辑保留对象时，用查询命令取得副本。

`result.revision` 是命令返回时的工程修订。除本章的 21 项基础命令外，[编辑器命令](08-editor.md)提供字段投影、局部补丁、移动、复制、结构引用及硬件专用操作。复制命令会返回 `IdMap`。

## 21 项基础命令

参数按构造顺序排列，省略了 `vulir::` 前缀。表中列出各命令常见的失败原因。所有写操作还须通过文档格式检查。

### 单元与节点

单元和节点共用 ID 空间。插入位置 `index` 从零起算，允许等于列表长度，默认值 `append` 表示追加。更新命令按传入对象的 `id` 定位，原位替换整棵子树。要只改一个属性，可以用 `GetNode` 取副本，修改其 `attrs`，再执行 `UpdateNode`。

| 命令 | 参数 | 成功值 | 效果与撤销 | 常见失败 |
| --- | --- | --- | --- | --- |
| `AddUnit` | `Unit unit, size_t index = append` | 无 | 插入单元。可另设命令的 `origins` 成员，随单元一起撤销。 | 越界 `IR_INDEX`，重复 ID `IR_ID`，来源键超出新单元子树 `IR_ORIGIN` |
| `GetUnit` | `string id` | `Unit` | 读取整个单元。 | 找不到该单元 `IR_NOT_FOUND` |
| `UpdateUnit` | `Unit unit` | 无 | 替换单元，撤销恢复旧单元及关联信息。 | 找不到原单元 `IR_NOT_FOUND` |
| `RemoveUnit` | `string id` | 无 | 删除单元及其子树，撤销放回原位置。 | 找不到该单元 `IR_NOT_FOUND` |
| `AddNode` | `string parent_id, Node node, ChildList list = ChildList::Decls, size_t index = append` | 无 | 在父对象的指定列表插入节点，撤销移除新增子树。 | 父对象缺失 `IR_NOT_FOUND`，列表无效 `IR_SCHEMA`，越界 `IR_INDEX` |
| `GetNode` | `string id` | `Node` | 按 ID 查找任意深度的节点，返回整棵子树。 | 找不到该节点 `IR_NOT_FOUND` |
| `UpdateNode` | `Node node` | 无 | 替换节点和后代，撤销恢复旧子树及关联信息。 | 找不到原节点 `IR_NOT_FOUND`，新子树 ID 冲突 `IR_ID` |
| `RemoveNode` | `string id` | 无 | 删除节点和后代，撤销放回原父对象、原列表和原位置。 | 找不到该节点 `IR_NOT_FOUND` |

`ChildList::Decls` 对应 `decls`，单元只接受这个列表。向流水线添加端点用 `ChildList::Endpoints`，向级添加私有状态用 `ChildList::States`。例如 `AddNode{"stage1", state, ChildList::States, 0}` 把状态插到该级的首位。

替换时，保留相同 ID 的 `Document::origins`，移除已消失对象的来源。节点更新或删除会清除旧子树的声明和代码坐标。单元更新或删除会清除该单元的整份 `Environment::sources` 记录，删除单元还会移除对应的 `simulation_headers`。撤销会恢复这些记录。

### 导入与来源

导入按槽名 `slot` 定位，槽名与单元、节点 ID 独立。来源按单元或节点 ID 定位，同一对象可以有多条来源。

| 命令 | 参数 | 成功值 | 效果与撤销 | 常见失败 |
| --- | --- | --- | --- | --- |
| `AddImport` | `Import item` | 无 | 追加导入，撤销移除该项。 | 种类或槽名非法、槽名重复 `IR_IMPORT` |
| `GetImport` | `string slot` | `Import` | 读取导入声明。 | 槽不存在 `IR_NOT_FOUND` |
| `UpdateImport` | `Import item` | 无 | 按 `item.slot` 原位替换。将 `asset` 改为其他种类时解除资源绑定，撤销恢复原声明和绑定。 | 槽不存在 `IR_NOT_FOUND`，种类非法 `IR_IMPORT` |
| `RemoveImport` | `string slot` | 无 | 删除导入和同名资源绑定，撤销恢复原位置及绑定。 | 槽不存在 `IR_NOT_FOUND` |
| `GetOrigins` | `string id` | `vector<Origin>` | 按保存顺序读取来源。 | 没有来源记录 `IR_NOT_FOUND` |
| `SetOrigins` | `string id, vector<Origin> origins` | 无 | 整体替换来源列表，空列表清除映射。撤销恢复先前的映射状态。 | 对象不存在 `IR_NOT_FOUND`，来源格式非法 `IR_ORIGIN` |

### 工程入口

顶层用模块名，测试台用单元 ID。`SelectTop{"Counter", "bench"}` 选中两者，再执行 `SelectTop{"Counter"}` 会去掉测试台。只想临时切换入口时，可在[本次构建](05-generation.md)中指定 `BuildOptions::entry`。

| 命令 | 参数 | 成功值 | 效果与撤销 | 常见失败 |
| --- | --- | --- | --- | --- |
| `SelectTop` | `string top, optional<string> harness = {}` | 无 | 选择文档中已有的模块和可选测试台，撤销恢复原选择。 | 找不到对应模块或测试台 `IR_ENTRY` |
| `GetEntry` | 无 | `Entry` | 读取已保存的入口。 | 尚未选择入口 `IR_NOT_FOUND` |
| `ClearEntry` | 无 | 无 | 清除入口，撤销恢复原选择。 | 入口已空时也成功 |

删除所选单元或修改顶层模块名后，已保存的入口仍保留原值。此时 `GetEntry` 仍可读出旧选择，`checkSyntax()` 会检查引用是否有效。可用 `SelectTop` 重新选择，或用 `ClearEntry` 清除。

### 设计与环境

[设计与环境定义](../../src/vulir/input.hpp)中，`Design` 包含 `Document` 和 `Environment`。环境保存工程目录、资源绑定、包内仿真头文件和调试坐标。用 `p.setLookup(lookup)` 绑定模块查找器，或用 `p.setProvider(factory)` 为每次构建创建独立查找器。传入空工厂会解除绑定。两个接口都保留异常行为。需要按诊断处理工厂调用失败时，可使用 `Diagnostic status = p.trySetProvider(factory)`。

普通编辑及其撤销、重做沿用当前工作区的工厂，包括 `SetEnvironment`。例如在 A 中添加节点后切换到 B，撤销和重做都使用 B。只有 `ReplaceDesign` 会解除绑定。若在 A 中整体替换设计，随后绑定 B，撤销会恢复 A，重做会恢复 B。一个批次中多次整体替换也只跨越一次工作区边界。

| 命令 | 参数 | 成功值 | 效果与撤销 | 常见失败 |
| --- | --- | --- | --- | --- |
| `GetDesign` | 无 | `Design` | 读取文档与环境的完整副本。 | 空工程也成功 |
| `ReplaceDesign` | `Design design` | 无 | 整体替换文档和环境，撤销一次即可恢复原设计。 | 文档格式检查失败，返回对应诊断 |
| `GetEnvironment` | 无 | `Environment` | 读取环境副本。 | 空环境也成功 |
| `SetEnvironment` | `Environment environment` | 无 | 整体替换环境，撤销恢复旧环境。 | 此时不检查外部文件是否可用 |

## 修订和批量写入

`revision()` 返回项目内单调递增的修订号。成功写入、非空写批次、撤销、重做和更换提供者各递增一次。查询、清空历史、空批次和失败操作保持原修订。更换提供者清空 redo，保留已有撤销记录。外部文件可以独立变化，不能用修订号作为构建缓存键。

```cpp
vulir::Project p;
auto base = p.revision();
vulir::AddUnit top{{"module", "top", "Counter"}};
vulir::AddNode width{"top", {"parameter", "w", {{"name", "WIDTH"}, {"default", "8"}}}};
vulir::SelectTop select{"Counter"};
auto status = p.applyBatch(base, {&top, &width, &select});
if (status.ok()) {
    auto input = p.readRevision();
    p.undo(); // input.design 仍包含 Counter
}
```

`applyBatch` 只借用调用期间的命令指针。过期修订、空指针、查询或任一命令失败时整批失败。命令依次作用于临时设计，后续命令能引用刚创建的对象。批末只做一次全篇格式检查，成功后占一个撤销位置。`formatChecks()` 可观察编辑提交时调用格式检查的累计次数。文本导入一次装入完整声明树，加载后没有可撤销记录。

需要复制映射等返回值时，使用 `vector<OperationResult> results;` 并调用 `p.applyBatch(base, operations, results)`。成功时按命令顺序返回结果，所有结果的 `revision` 都是同一个提交修订。失败及空批次会清空 `results`。

## 回滚、撤销与重做

1. 工程先准备操作。查询和准备失败的操作直接返回，两份历史保持不变。
2. 写操作执行后，工程调用 `checkFormat()`。格式失败时丢弃临时设计，返回诊断。格式通过后，工程保留这次修改，允许继续编辑尚未通过语法检查的设计。
3. 每次成功写入占一个撤销位置并清空重做记录。查询、失败的编辑、检查和生成均保留两份历史。

用 `p.canUndo()`、`p.canRedo()` 判断是否有记录。`p.undo()` 反向执行最近一次写入并将记录移到重做栈，`p.redo()` 再次正向执行并将记录移回撤销栈。两者都返回 `Diagnostic`，空栈返回 `IR_NOT_FOUND`。`p.clearHistory()` 清空两份历史并保留当前设计。

切换工厂、写入、撤销和重做都会先准备目标查找器，成功后才提交。工厂准备失败时，`trySetProvider`、写操作和历史操作返回 `IR_PROVIDER`。设计、环境、有效查找器、修订号、提供者代次和两份历史均保持原状。传入已构造的 `LookupFactory` 左值时，`trySetProvider` 也会捕获复制异常。右值按移动方式安装。修复工厂依赖后，可以直接重试原操作。若改用新的工厂，成功切换会清空重做记录。

工程无法回滚宿主工厂对外部资源或共享状态的修改。扩展处理器的历史动作仍须遵守不抛异常的约定。

## 注册自定义命令

命令派生自 `VulOperation`。只有一个参数时，可用 `Command<Tag, T>` 定义命令，参数保存在 `value`。不同的 `Tag` 使参数类型相同的命令也能独立注册。

处理器基类 `VulOperationHandler` 的 `prepare` 接收只读设计和命令。继承 `OperationHandler<Op>` 后，只需实现类型明确的 `plan`。在一个参与链接的源文件中定义一次 `RegisterOperation<Op, Handler>` 对象即可自动注册。[调度实现](../../src/vulir/operations.cpp)按命令的动态类型查找工厂，每次执行都创建新处理器。未注册的命令返回 `IR_UNSUPPORTED`，重复注册会抛出 `std::logic_error`。

下面的独立程序注册 `SetDirectory`，修改工程目录，再验证撤销、查询快照和重做。运行成功时退出码为零。

```cpp
#include "vulir/operations.hpp"
#include <string>

namespace {
using namespace vulir;
using SetDirectory = Command<struct DirectoryTag, std::string>;

struct DirectoryHandler final : OperationHandler<SetDirectory> {
    OperationResult plan(const Design &, const SetDirectory &op) override {
        reversible([saved = op.value](Design &d) mutable {
            d.environment.project_dir.swap(saved);
        });
        return {};
    }
};
const RegisterOperation<SetDirectory, DirectoryHandler> registerDirectory;
}

int main() {
    vulir::Project p;
    if (!p.execute(SetDirectory{"design"}).ok()) return 1;
    const auto snapshot = p.execute(vulir::GetEnvironment{});
    if (!snapshot.ok()) return 2;
    if (!p.undo().ok() || !p.design().environment.project_dir.empty()) return 3;
    if (snapshot.get<vulir::Environment>().project_dir != "design") return 4;
    if (!p.redo().ok() || p.design().environment.project_dir != "design") return 5;
    return 0;
}
```

把可能失败的检查放在 `plan` 中。找不到对象时可返回 `{failure(ErrorCode::IR_NOT_FOUND, "No unit")}`。自定义查询直接返回 `{{}, unit}` 这样的结果，值类型须在 `QueryValue` 中。写操作通过 `reversible` 安排动作。

- `reversible(exchange)` 在执行、回滚、撤销和重做时调用同一动作。示例中的 `swap` 每次交换工程目录和处理器保存的值，交换两次即可恢复原状。
- `reversible(forward, reverse)` 在执行和重做时调用 `forward`，在格式失败回滚和撤销时调用 `reverse`。

处理器随历史记录保留。闭包应按值保存备份、ID 或下标，避免捕获命令或容器元素的引用。正反向动作只做已准备好的修改，撤销和重做的动作须保证不抛异常。更多用法见[操作回归](../../regression/vulir_operations.cpp)和[完整工程示例](06-example.md)。

[目录](README.md) · [上一章](02-components.md) · [下一章](04-validation.md)
