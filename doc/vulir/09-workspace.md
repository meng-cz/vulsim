# 09 编辑器工作区

[目录](README.md) · [基础命令](03-operations.md) · [浏览与结构引用](08-editor.md)

## 字段和能力发现

只需包含 `vulir/operations.hpp` 并链接 `vulir_model`。在第一条命令执行前就可以读取 [describeKinds](../../src/vulir/document_schema.hpp) 和 [describeOperations](../../src/vulir/schema.hpp)。前者包含 4 种单元与 57 种声明，提供作用域掩码、子列表、字段类型、读写权限、必填标记、语法条件、可选值、别名和诊断相对路径。后者列出 80 个内置命令的稳定名称、参数及默认值、结果分支和批处理权限。未登记描述的扩展命令标记为 `described=false`，仍能直接执行。

[`describeCapabilities()`](../../src/vulir/schema.hpp) 按当前编译单元可见的定义报告能力。MODEL 只提供内存编辑。Core 分析以及经 Core 的构建和捕获可能读取外部文件并调用组件生成器。[独立后端](12-static.md)只使用封存的输入，不再选型或运行组件生成器。独立综合检查标记为未实现。

使用 CMake 目标时，`vulcore` 提供 [`Project::assess`](04-validation.md)，`vulsim_backend` 和 `vulrtl_backend` 各自提供对应的生成能力。可同时链接两者，也可只链接其一。外部静态库以 `PRIVATE` 或 `PUBLIC` 链接时都能在库内调用 `assess`。`PRIVATE` 不向上层源码传播编译定义，需要上层直接查询能力时用 `PUBLIC`。

手动链接时，为调用 `describeCapabilities()` 的源码按实际能力定义 `VULIR_LINK_CORE`、`VULIR_LINK_SIM`、`VULIR_LINK_RTL`。无需另编 `assess.cpp`。仅链接 Core 时，库内的两个生成器指针均为空。要让 `assess(Buildable)` 调用生成器，还须按下表将所选能力各编译一次，并把目标文件直接放在静态库之前链接。

| 工程生成库 | 能力源文件 | 编译选项 |
| --- | --- | --- |
| `vulsim_backend` | [src/vulir/assess_sim.cpp](../../src/vulir/assess_sim.cpp) | `-DVULIR_LINK_SIM` |
| `vulrtl_backend` | [src/vulir/assess_rtl.cpp](../../src/vulir/assess_rtl.cpp) | `-DVULIR_LINK_RTL` |

仅在没有链接上述能力对象时，才可对 `libvulcore.a` 使用 `--whole-archive`。否则会同时引入库内的同名指针，导致重复定义。

`p.readNodes(ids)` 返回完整声明的副本。`p.projectFieldsStrict(ids, keys)` 可同时投影单元和声明。两者均返回 `status`、`revision` 和可选的 `value`，保持请求顺序及重复 ID。未知键使整次严格投影返回 `IR_SCHEMA`，失败无值。已知键逐行返回 `NotApplicable`、`Unset` 或 `Present`。显式空列表、空代码、false 和字符串 `"0"` 均为有值。子列表投影返回直接子节点 ID。旧 `GetFields` 和 `GetNodes` 仍保持宽松读取。

例如寄存器的类型用 `attrs.type` 写入，可用 `type` 读取，诊断后缀是 `/type`。`KindSpec::field` 接受读取别名，`canonicalField` 仅接受规范键。补丁按规范键与存储类型写入。ROM 读取 `init` 得到资源槽，写入用 `attrs.init`，给 ROM 执行 `SetCode` 会返回 `IR_SCHEMA`。wire 的 `init` 是代码，允许显式空代码。表达式原文保留到分析阶段。

## 新建和批量提交

```cpp
vulir::NodeBuilder builder(p);
auto width = builder.addParameter(parentId, "WIDTH", "8");
auto reg = builder.addRegister(parentId, "counter", "Int<WIDTH>");
if (width.ok() && reg.ok()) {
    auto result = p.applyBatchDetailed(builder.baseRevision(), builder.commands());
    if (result.ok()) selectNode(*reg.value);
}
```

`addInstance`、`connect` 和 `connectAsync` 也返回实际 ID。显式 ID 冲突返回 `IR_ID`。自动 ID 避开现有声明、来源键及本批已预留的 ID。生成的命令由 builder 持有，使用命令指针期间要保留 builder。提交成功后撤销和重做保持这些 ID。

`BatchResult` 给出基础修订、当前修订、状态、失败阶段、可选的零基操作序号、目标和字段、逐条返回值及变更清单。操作失败时结果和清单为空。处理器通过 `target` 和 `field` 指明出错对象与命令参数。例如，删除不存在的绑定指向 `name`，移动越界指向 `where.index`，非法子列表指向 `list`。批末格式错误以候选文档路径为准，不推测出错序号。空批次不推进修订。详细接口用 `IR_STALE` 拒绝过期修订，旧批处理接口仍返回 `IR_BIND`。

`changes` 按提交前后实际差异记录增删、直接字段或子列表修改、带前后位置的移动，以及入口、导入、来源和环境变化。位置使用父 ID、列表和索引。仅改变孙节点的属性不会将所有祖先列为修改。`undoDetailed()` 和 `redoDetailed()` 返回对应方向的变更。

## 预览结构改名

```cpp
auto plan = p.planRename(instanceId, "sink");
if (plan.blockers().empty() && confirmChanges(plan.changes(), plan.gaps())) {
    auto result = p.commit(plan, vulir::Coverage::LoadedStructureOnly);
    if (result.ok()) refresh(result.changes);
}
```

示例中的 `selectNode`、`confirmChanges` 和 `refresh` 由宿主实现。计划拥有命令和预览数据，不装入依赖，不运行分析或生成器。默认提交要求覆盖完整。显式接受 `LoadedStructureOnly` 仅允许跳过列明的缺口，不能绕过歧义、冲突或名称捕获。跨工程和过期计划拒绝提交。相同名称产生空计划。

实例改名更新唯一指向它的普通连接、异步连接和引出端口。模块改名更新入口和直接引用，保留别名使用处。改名会检查同作用域内的异步队列别名与选项字面量。模块改名不能将未解析入口悄然绑定到新名称。未装入模块、表达式及行为代码须由宿主另行核对。改名后可调用 `analyze()` 检查可展开性，或用一次 `undo()` 恢复。低级补丁仍允许中间草稿。

## 诊断与物理实例

`p.checkAll(CheckLevel::Syntax, 20)` 返回按遍历顺序排列的 `diagnostics`。超过上限时 `truncated` 为真。也可指定 `CheckLevel::Format`。上限必须大于零。单个无效节点可能阻止检查依赖它的字段。原有的 `checkFormat()` 和 `checkSyntax()` 只返回首错，语义检查仍需调用 `analyze()`。

分析成功后读取 `analysis.navigation()`。结果拥有独立存储，可在释放分析对象后继续使用。应用异步结果前核对 `revision` 和 `requestId`。提供者的外部输入变化后需重新分析。重放时使用 `frozen.navigation()` 的 `snapshotId` 和 `requestId`，此时没有文档修订号。导航元数据不参与已有视图 JSON 或快照等价比较。

- `nav.find({sourceKey, unitId, nodeId})` 返回匹配记录的索引，`nav.at(index)` 可反查声明。主文档的 `sourceKey` 为空，按需提供的模块使用逻辑来源，例如 `project/Consumer`。外部的局部 ID 只在该来源内有效，即使它与主文档的 ID 完全相同。显式装入的 `LoadedUnitMap::sourceKey` 沿用此逻辑键，宿主传入的原键另存于 `hostSourceKey`。
- 实例记录的 `declaration` 指向实例声明，`definition` 指向模块单元。`path` 和 `coordinates` 保留每一层的实例名和坐标，标量层的坐标为空。顶层用 `top` 标识，无声明来源的合成记录用 `synthetic` 标识。
- 端口、普通连接和异步连接有独立记录。显式的 ASYNCQUEUE 端口别名可反查队列声明。连接定位失败时查看诊断的 `sourceKey`、`unit_id`、`node_id` 和 `path`。本地路径指向本次分析的输入文档，外部端点路径相对于该来源的声明。下标错误定位到具体一侧，双端签名不兼容时路径指向连接，`related` 给出两个端点。

## 草稿和显式装入

包含 `vulir/draft.hpp`，用 `encodeDraft(p.document())` 生成 UTF-8 JSON，`decodeDraft(bytes)` 先解析到临时文档。两者均返回诊断和可选值。外层格式名为 `VULIR-Draft`，新写入的版本为整数 2，也能读入版本 1。各段代码独立选择[明文或 Base64](10-exchange.md#代码对象)。内层按模型成员名编码，保留列表顺序、表达式、未选择分支、空代码和来源，省略未设置的可选字段。未知字段、重复键、错误类型、原始零字节和非法 ID 都会被拒绝。合法 JSON 转义按解码后的字段规则检查。草稿中的 `path` 和 `related` 使用实际 JSON 字段名，例如 `/document/units/0/decls/0/attrs/name`。

草稿只要求格式有效。宿主负责文件选择与原子落盘。[独立转换工具](10-exchange.md)沿用相同编码，另做语法检查。成功解码后可用 `ReplaceDesign{Design{*decoded.value}}` 导入，再绑定环境和查找器。作为新工程打开时可显式 `clearHistory()`。草稿不保存环境、历史、分析结果或生成文件。需要可离线重放的成功构建时使用[构建快照](07-snapshot.md)。

`p.planLoadUnits({"Producer","Consumer"})` 使用独立查找器，只请求列出的模块并立即复制借用数据。先检查 `blockers()`，再用 `p.commit(plan)` 一次性合入。计划的 `loadedUnits()` 为每个来源分别返回对象 ID 与资源槽映射。名称冲突、查找失败或无法确定的 ROM 资源会阻止整批提交。提交不重新读取模块，保留原入口、工程目录和工厂。

文本前端可通过 `vulcpp::matchReload(before, after)` 恢复选择。优先按唯一图形来源匹配，其次要求来源单元、父级、子列表、种类和逻辑名一致且唯一。仅使用 `matched` 中的映射。对 `ambiguous` 或 `invalidated` 中的旧 ID 重新选择，不按序号恢复。

## 重复查询和测量

同一修订内，ID 位置和结构关系按需要建立。成功写入、切换提供者、撤销或重做会让旧索引失效。批内命令只读取工作副本。连续修改用一次批处理提交，`editorStats()` 可核对索引建立次数和工作副本次数。

```bash
cmake --build build --parallel 4 --target vulir_bench
build/vulir_bench 1000
build/vulir_bench 10000
```

每次进程先预热，再记录 21 次末节点读取、反查、单改和批改十项的中位纳秒数，以及进程峰值驻留内存。测试源码见 [vulir_bench.cpp](../../regression/vulir_bench.cpp)。

[目录](README.md) · [下一章](10-exchange.md)
