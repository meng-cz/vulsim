# 01 工程与数据模型

[目录](README.md) · [下一章](02-components.md)

一个 `vulir::Project` 管理一份可编辑设计、独立的撤销与重做历史，以及可选的模块查找器。项目按单写者使用。把工作交给后台线程前，先在编辑线程调用 `readRevision()` 复制设计并取得本次查找器。修订号只在当前项目中有意义。需要跨进程重放时，使用[构建快照](07-snapshot.md)。同一进程可以同时创建多个工程，各工程可以使用相同的 ID 和模块名。下文中的类型均位于 `vulir` 命名空间。

## 设计包含什么

[Design](../../src/vulir/input.hpp) 将设计声明与外部环境分开。用 `p.design()` 查看完整设计，用 `p.document()` 查看声明树。两者都返回只读引用。修改工程后，原来指向树内元素的引用可能失效。

| 对象 | 主要字段 | 用途 |
| --- | --- | --- |
| `Design` | `document`、`environment` | 可以通过 `GetDesign` 取出副本，再通过 `ReplaceDesign` 载入另一工程。历史和查找器由各工程自己管理。整体替换解除旧查找器。 |
| `Document` | `units`、`entry`、`imports`、`origins` | 保存有序单元、可选入口、导入声明和来源映射。默认标识为 `format="VULIR"`、`version="0.1"`、`dialect="vulcpp-0.1"`。 |
| `Unit` | `kind`、`id`、`name`、`decls` | 一个设计单元及其顶层声明。部分种类还有专用字段，见下表。 |
| `Node` | `kind`、`id`、`attrs` 及结构字段 | 一条声明，可递归包含其他声明、流水线端点或级内状态。 |
| `Entry` | `top`、`harness` | 顶层模块的逻辑名和可选的测试台单元 ID。 |
| `Import` | `kind`、`slot` | 一个 `asset`、`component` 或 `library` 导入槽。资源和包在展开时解析。 |
| `Environment` | `project_dir`、`assets`、`discover`、`simulation_headers`、`sources` | 保存工程目录、资源绑定、包内仿真头文件和编译器调试信息。 |

## 四种单元

| `Unit.kind` | 对应内容 | `name` 与专用字段 |
| --- | --- | --- |
| `header` | 共享常量、类型和辅助代码，通常来自 `.uh` | `name` 留空。`dependencies` 按 ID 引用其他头文件单元。 |
| `module` | 可作为顶层或子实例的硬件模块，通常来自 `.vul` | `name` 填模块逻辑名，同一文档内模块名应唯一。可以直接列出声明，或以 `interface` 节点开头。 |
| `component_interface` | 预制件独立公开接口 | `name` 填逻辑名。`decls` 直接保存公开声明。用作 Top 的单元必须是 `module`。 |
| `harness` | 测试台，通常来自 `.utb` | `name` 留空。`actuals` 保存传给 Top 的实参，`includes` 保存不带尖括号的系统头名称，如 `cstdio`。语法检查要求恰好一个 `simulation` 节点。 |

### 区分 ID、名称和路径

以 [06 计数器](06-example.md) 为例，模块单元 ID 为 `mod.Counter`，模块名为 `Counter`，测试台 ID 为 `bench`。因此 `GetUnit{"mod.Counter"}` 查询模块，`SelectTop{"Counter", "bench"}` 选择入口。参数节点 ID 为 `width`，表达式引用的是它的声明名 `WIDTH`。

- 单元与所有层级的节点共用一套 ID。ID 长度为 1 到 128 个 ASCII 字符，首字符为字母或数字，后续还允许 `_`、`.`、`:`、`-`。导入槽名使用相同格式，在独立的命名空间中唯一。
- 模块和声明名称通常符合 `[A-Za-z_][A-Za-z0-9_]*`。例如 `reg.value` 可以作 ID，声明名应写为 `value`。
- 结构路径随插入和删除变化。持久引用用 ID，需要路径时调用 [locate](../../src/vulir/navigation.hpp)。例如把新声明插到 `width` 前面后，它的序号改变，`GetNode{"width"}` 仍能找到它。

## 节点字段

[Node](../../src/vulir/model.hpp) 的 `attrs` 是字符串到字符串的映射。类型、维度和常量表达式在设计树中保留原写法。比如 `attrs["type"]` 可以是 `Int<WIDTH>`，绑定后不同实例可以得到不同位宽。省略可选字段时保持缺省，具体允许的字段见 [02 组件表](02-components.md)。

| 字段 | C++ 值或元素类型 | 含义 |
| --- | --- | --- |
| `handshake`、`debug` | `optional<bool>` | 分别用于事务端口和查询。未指定与显式 `false` 可以区分。 |
| `dims` | `optional<vector<string>>` | 每一项为一个维度表达式。引出子端口时，省略维度允许推断，空列表明确要求标量。 |
| `fields` | `Field{role, name, type}` | `role` 取 `arg` 或 `resp`。保留输入与响应交错的声明顺序。 |
| `bindings` | `Binding{name, form, value}` | 实例和模块别名的绑定形式为 `param`、`coord`、`type`、`option`。测试台的 `Unit.actuals` 使用相同记录，形式为 `int`、`bool`、`type`、`option`。 |
| `members` | `Member{name, type, dims}` | 结构体成员和各自的数组维度。 |
| `enum_items`、`items` | `EnumItem{name, value}`、`string` | 枚举项的 `value` 可省略，显式 `"0"` 会保留。`items` 单独存放选项参数的候选名。 |
| `hash` | `KeyHash{type, expr}` | 哈希值类型和表达式。 |
| `child` | `Child{name, indices}` | 子实例和逐轴选择器，如 `Child{"lane", {"*", "1"}}`。 |
| `from`、`to` | `Endpoint{port, child}` | 事务连接的两端。本模块端口省略 `child`。 |
| `left`、`right` | `AsyncRef{port, child, queue, side}` | 异步端口使用 `port` 和可选的 `child`，队列端使用 `queue` 与 `side`，后者取 `enq` 或 `deq`。 |
| `body`、`reset`、`init` | `Code{text, lang}` | 行为体、复位代码和连线初值。内存中的 `lang` 固定为 `vulcpp`，`text` 保存明文。ROM 的资源槽存入 `attrs["init"]`。 |
| `decls`、`endpoints`、`states` | `vector<Node>` | 分别存放嵌套声明、流水线端点和级内状态。顺序由数组决定，源码坐标仅用于定位。 |

导入外部代码时，用 [`parseCode(lang, text, path)`](../../src/vulir/code_codec.hpp) 取得明文 `Code`。服务的 `attrs["ready"]` 和 `KeyHash::expr` 在内存中仍是明文字符串。它们在[交换文件](10-exchange.md#代码对象)中也使用代码对象。

## 从声明到静态路由

`Declaration` 保留端点、队列端、子实例、各轴选择器和可选维度。静态路由按类别解析，显式的子端口 `a.deq` 不能匹配名为 a 的队列。组件模板输出时才将维度格式化为 VulCPP 文本。

旧处理器仍通过 `args` 读取参数、常量、类型声明前缀、版本和条件、部分存储资源与流水线属性，以及事务的 handshake、priority 和 ready 等字段。它们是 Core 内部适配，快照保存原始 Node。

## 来源与环境

`Document.origins` 按单元或节点 ID 保存一组 `Origin`。每条记录有 `kind`、`uri` 和可选的 `field` 路径。文本来源 `text` 用从零开始的 `start`、`end` 表示位置，文本前端按 UTF-16 代码单元计列。图形来源 `graph` 和生成来源 `generated` 用 `object` 标识对象，坐标保持零值。用 `SetOrigins` 传空列表可清除映射。

`Environment.sources` 按单元 ID 保存 `SourceInfo`，其中 `file`、`declarations`、`code` 和 `actuals` 用于编译器的源码映射，列按字节计。没有来源信息也能展开内存设计。实际构建用到的资源仍需绑定，例如 ROM 的槽名必须能在 `Environment.assets` 中找到相应路径。详见 [05 入口、展开与生成](05-generation.md)。

[目录](README.md) · [下一章](02-components.md)
