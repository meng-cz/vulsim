# 04 工程状态、检查与诊断

[目录](README.md) · [上一章](03-operations.md) · [下一章](05-generation.md)

保存草稿时只需确认编辑成功。准备运行设计时，按本次入口和目标检查语义。需要文件时直接调用生成器，它会完成前面的检查。每一步失败都可以读取同一种 [Diagnostic](../../src/vulir/diagnostic.hpp)。

## 三种工程状态

`p.assess(requested, options)` 返回 [ProjectStatus](../../src/vulir/project.hpp)。`ok()` 表示本次请求是否成功，`state` 是本次实际达到的最高状态，`status` 保存诊断。下表中的枚举值属于 `ProjectState`。

| 请求 | 成功条件 | 失败时如何判断 |
| --- | --- | --- |
| `Editable` | 当前文档格式正确，可以保存和编辑。允许空工程、缺少入口或尚未写完的声明。 | 写命令未通过格式检查时自动回滚，工程保留上次可编辑的设计。 |
| `Valid` | 语法检查通过，且在本次入口、实参、依赖和目标下通过语义检查。包括实例展开、连接合法性、测试台端口匹配和所要求的可达性检查。 | 例如激活的条件分支引用缺失的模块，结果为 `Editable`。 |
| `Buildable` | 同一上下文已达到 `Valid`，指定配置下的生成器完成构建并成功收集全部工程文件。 | 语义失败停在 `Editable`。语义通过后若 RTL 配置缺失或 RTLzz 编译失败，结果保留 `Valid`，`ok()` 为假。 |

状态是**单次请求的结果**。修改设计、撤销、重做、切换 Top 或更改外部依赖后，重新调用接口才能得到新结论。`entry` 和 `target` 记录本次的入口和目标信息。`assess(Editable)` 只检查存储的文档，返回已保存的入口，`target` 为空。

[`Project::assess`](../../src/vulir/assess.cpp) 由 `vulcore` 提供。直接链接 `vulcore`、`vul_staticizer` 或通过静态库封装它们（`PRIVATE` 和 `PUBLIC` 均可），就能检查 `Editable` 和 `Valid`。请求 `Buildable` 时，按目标调用已链接的 `vulsim_backend` 或 `vulrtl_backend`，缺少对应能力则返回 `IR_UNSUPPORTED`。详见[能力发现与手动链接](09-workspace.md#字段和能力发现)。

`assess(Buildable)` 实际生成后只返回状态信息。需要静态实例或生成文件时，直接调用 [analyze、simgen 或 rtlgen](05-generation.md) 可以避免重复展开。它们的结果都含有上述状态字段。

[`captureStatic`](13-staticizer.md) 成功表示已分析并完整校验候选，达到 `Valid`。[`freezeStatic`](12-static.md) 还会读回候选并试生成，成功才达到 `Buildable`。两种操作使用同一包格式，状态不写入包。`Buildable` 的保证到生成器完成为止，编译、运行及硬件综合需要另行验证。

## 选择检查级别

[Project::check](../../src/vulir/project.cpp) 返回 `Diagnostic`。可省略 `options`。无参的 `check()` 默认执行语法检查。

| `CheckLevel` | 调用 | 检查范围 |
| --- | --- | --- |
| `Format` | `p.checkFormat()` | 检查文档标识、种类、字段类型与适用范围、必填标量、ID 和导入槽唯一性。写入自动执行此检查。 |
| `Syntax` | `p.checkSyntax()` 或 `p.check(CheckLevel::Syntax, options)` | 检查非空文档、声明作用域、版本选择、握手、连接形状、流水线端点、测试台、头文件依赖、ROM 槽以及已设置的入口。覆盖未选中的分支，允许表达式保留符号。 |
| `Semantics` | `p.check(CheckLevel::Semantics, options)` | 返回 `p.analyze(options).status`。需要入口，可能读取资源、查找模块或调用预制件生成器。 |
| `Synthesizability` | `p.check(CheckLevel::Synthesizability)` | 独立检查接口已预留，当前返回 `IR_UNSUPPORTED`。RTL 生成中的编译错误由 `rtlgen()` 报告。 |

例如，[计数器示例](06-example.md) 刚添加测试台 `bench` 时还缺少仿真块，此时写入成功，语法检查失败。补入 `bench.run` 后，语法通过。再把模块的位宽改为 13，测试台仍声明 8 位返回值，此时语法仍通过，语义检查会指出不匹配的查询。

需要同时显示多个错误时，调用 `p.checkAll(CheckLevel::Syntax, 20)` 或传入 `CheckLevel::Format`。上限须为正数。结果按检查顺序列出独立诊断，仍有其他错误时 `truncated` 为真。检查器会跳过依赖无效字段的后续检查。

## 根据诊断定位对象

| 字段或方法 | 读取方式 |
| --- | --- |
| `code`、`number()`、`name()` | 同一错误的枚举、整数和名称。代码分支可直接比较 `d.code == ErrorCode::IR_SCOPE`。 |
| `ok()`、`severity()` | 成功对应 `true` 和 `"ok"`，失败对应 `false` 和 `"error"`。 |
| `phase` | 区分 `Operation`、`Format`、`Structure`、`Semantics`、`Synthesis`、`Generation`。同一错误码可能出现在不同阶段。 |
| `message`、`path` | 消息供人阅读。主文档路径为相对文档根的 JSON Pointer，数组从零起算。键中的 `~` 和 `/` 分别写成 `~0` 和 `~1`。 |
| `target`、`field` | 编辑处理器报告的目标和公开命令参数。缺少父级时，`CreateInstance`、`ConnectAsync` 和 `ExposeChildPort` 返回 `parentId`，直接调用 `AddNode` 返回 `parent_id`。插入时缺少锚点返回 `anchor`。批末格式错误按候选文档的 `path` 定位。 |
| `sourceKey` | 主文档使用空字符串。外部模块的绑定与连接错误按[来源键和局部 ID](09-workspace.md) 定位，路径相对来源声明。若只能定位到外部单元，仍保留来源键和单元 ID，不能用同名 ID 查询主文档。 |
| `unit_id`、`node_id` | 指向所属单元和节点。只有单元可定位时，节点 ID 为空。语义或后端错误缺少结构上下文时，位置可能为空。 |
| `related` | 相关路径列表。重复 ID、导入槽或实参绑定等冲突会附上首次出现的位置。连接签名不兼容时列出两端路径。 |

缺少仿真块的例子会得到 `3 / IR_SCOPE`、`path="/units/1/decls"` 和 `unit_id="bench"`。缺少的节点尚未创建，`node_id` 为空。字段路径按 VULIR 结构命名，例如 `attrs["type"]` 对应 `/type`，`Unit.dependencies` 对应 `/requires`。

异步连接在生成实例名之前检查子实例、下标个数和每一维的范围。例如，长度为 2 的数组使用 `lane[2]` 或 `lane[-1]` 时，诊断指向原连接，路径以 `/left/child/indices/0` 或 `/right/child/indices/0` 结尾。

[locate(document, id)](../../src/vulir/navigation.hpp) 返回当前的 `Location{path, unit_id, node_id}`，找不到时三个字符串均为空。`visitElements(document, visitor)` 依次访问单元与各层节点，先访问父对象，再按 `decls`、`endpoints`、`states` 顺序递归。失败编辑的诊断描述被拒绝的候选文档，回滚后应按 ID 核对当前位置。

## 错误码速查

下表与 [ErrorCode](../../src/vulir/diagnostic.hpp) 的整数值对应。`errorName(code)` 可单独查询名称。

| 整数 | 名称 | 含义或常见原因 |
| --- | --- | --- |
| 0 | `OK` | 成功 |
| 1 | `IR_SCHEMA` | 文档标识、节点种类、字段或值的形式不符合要求 |
| 2 | `IR_ID` | 单元或节点 ID 非法、重复 |
| 3 | `IR_SCOPE` | 声明所在作用域或测试台结构不合法 |
| 4 | `IR_BIND` | 同一组实参中重复绑定同一名称 |
| 5 | `IR_CONNECT` | 连接模式、端点或选择器不合法 |
| 6 | `IR_HANDSHAKE` | 握手与就绪条件不一致 |
| 7 | `IR_VERSION` | 接口或版本块顺序错误、重复版本或所选版本不存在 |
| 8 | `IR_STAGE` | 显式分级流水线、边界或级内状态结构错误 |
| 9 | `IR_PIPE` | 固定流水线的延迟、请求或有效信号端点不合法 |
| 10 | `IR_HEADER` | 头文件依赖缺失、重复或存在环 |
| 11 | `IR_IMPORT` | 导入声明、槽名、模块提供方或资源绑定错误 |
| 12 | `IR_ENTRY` | 模块名冲突、入口错误或目标所需的测试台缺失 |
| 13 | `IR_ORIGIN` | 来源对象、坐标或字段路径不合法 |
| 14 | `IR_NOT_FOUND` | 查询或编辑对象不存在，或撤销、重做栈为空 |
| 15 | `IR_INDEX` | 插入位置越界 |
| 16 | `IR_SEMANTIC` | 绑定、实例展开、端口匹配等语义检查失败 |
| 17 | `IR_GENERATION` | 目标生成或后端编译失败 |
| 18 | `IR_IO` | 输出路径冲突、文件读写或产物收集失败 |
| 19 | `IR_UNSUPPORTED` | 操作未注册，或请求尚未实现的检查 |
| 20 | `IR_INTERNAL` | 操作处理器或诊断转换遇到内部错误 |
| 21 | `IR_JSON` | [草稿](09-workspace.md) 的 JSON 格式、版本、重复键或成员类型错误，以及[代码对象](10-exchange.md#代码对象)的标签和文本错误 |
| 22 | `IR_UNREACHABLE` | 启用严格可达性检查后发现不可达的模块单元 |
| 23 | `IR_PROVIDER` | 编辑或切换工作区时无法准备模块查找器，保留原绑定和历史 |
| 24 | `IR_STALE` | 详细批次的修订已过期，或计划来自另一工程或旧修订 |

直接处理文档时可以调用 [checkFormat(document) 和 checkSyntax(document)](../../src/vulir/validate.hpp)。底层的 `validateUnit`、`validate`、`headerOrder` 和 `elaborate` 通过异常报告错误，可用 `diagnose(document, error, fallback)` 转成诊断。`validateUnit` 只检查一个单元，跨单元引用应交给完整文档检查。

[目录](README.md) · [上一章](03-operations.md) · [下一章](05-generation.md)
