# 08 设计浏览、编辑与结构引用

[目录](README.md) · [基础命令和历史](03-operations.md) · [快照](07-snapshot.md)

本章的 59 个命令与基础命令共用 `Project::execute`。包含 [vulir/operations.hpp](../../src/vulir/operations.hpp)，链接 `vulir_model`。完整的 C++20 参数类型见 [commands.hpp](../../src/vulir/commands.hpp)。本层操作已加载的 VULIR 声明树，读取不会展开实例、读取文件、调用生成器或改变历史。

## 浏览和字段投影

```cpp
#include "vulir/operations.hpp"
using namespace vulir;

OperationResult registers(Project &p) {
    ListNodes query{"module.CPU"};
    query.kinds = {"register", "wire"};
    query.recursive = true;
    query.maxDepth = 4;
    query.fields = {"id", "kind", "name", "type", "dims"};
    return p.execute(query);
}
```

先检查 `result.ok()`。修订号在 `result.revision`，行列表在 `result.get<Rows>().items`。每行是 `FieldMap`，键为请求的字段名，值使用 `std::variant` 保存原生类型。例如 `std::get<string>(row.at("id"))`。缺省字段不出现，显式空列表会保留。结果拥有自己的存储，可跨编辑保留。

| 命令 | 返回和范围 |
| --- | --- |
| `ListUnits{}`、`ListUnits{"module"}` | `Rows`，按文档顺序列出全部或指定种类的单元。可指定 `fields`。 |
| `ListNodes{parentId}` | `Rows`，默认只看直接子节点。空父 ID 从所有单元开始。可设置 `kinds`、`fields`、`recursive`、`maxDepth`。 |
| `GetParent{id}`、`GetChildren{id}` | `Rows`，节点的直接父对象或指定对象的直接子节点。单元可作为父对象。 |
| `GetLocation{id}` | `NodeLocation` 包含 `unitId`、`parentId`、`list`、从零开始的 `index`。 |
| `FindByName{parentId,name}`、`FindByKind{parentId,kind}` | `Rows`，默认递归，支持和 ListNodes 相同的深度及投影。空父 ID 按名称查询时也匹配单元。 |
| `GetNodes{ids}`、`GetNodes{ids,fields}` | 省略字段返回完整 `vector<Node>`。指定非空字段返回 `Rows`。按请求 ID 顺序返回，保留重复项，缺少任一 ID 整次失败。 |
| `GetFields{id,fields}` | `Rows`，只投影一个单元或节点的请求字段。 |
| `ListImports{}` | `Rows`，按导入顺序返回 `kind` 和 `slot`，包括资源槽。 |
| `GetStatistics{}` | `Statistics` 包含单元、模块、节点、资源声明、导入、资源槽的计数和 `byKind`。资源声明包括寄存器、线、存储器、队列和容器。 |

常规列表的默认字段为 `id`、`kind`、`name`。读取具名属性时可用 `attrs.type` 或 `type`。有同名结构字段时请写完整路径，例如 `attrs.init` 是 ROM 槽，`init` 是连线初值代码。引出端口的 `name` 可读出其别名。投影不复制子树，只有显式请求 `body`、`reset` 或 `init` 才会复制对应的 `Code`。

根作用域自身深度为 0，直接子节点深度为 1，递归默认不限深度。遍历依次访问 `decls`、`endpoints`、`states`，按各列表原始顺序深度优先。类别筛选仅影响返回的行，仍会进入未命中的容器。未选择的 VERSION 和 WHEN 内部声明也可浏览。

## 局部修改

```cpp
PatchNode change{"reg.data", {{"attrs.type", "Int<128>"}}};
SetCode behavior{"cpu.execute", "body", "pc.setnext(pc.get() + 4);"};
SetAttribute noHandshake{"cpu.request", "handshake", false};
SetDimensions scalar{"cpu.port", vector<string>{}};
UnsetAttribute inferred{"cpu.port", "dims"};
```

| 命令 | 效果 |
| --- | --- |
| `PatchNode{id,set,unset}` | 只修改指定字段。具名属性写作 `attrs.key`，其他字段直接用模型成员名。可修改 `fields`、`members`、`bindings`、端点和代码等有类型的值。 |
| `PatchUnit{id,set,unset}` | 支持 `name`、`dependencies`、`actuals`、`includes`。直接修改名称后，调用方负责更新相应引用。需要预览和同步结构引用时，使用 [planRename](09-workspace.md)。 |
| `SetAttribute{id,key,value}`、`UnsetAttribute{id,key}` | 操作单个字符串属性、`handshake`、`debug` 或 `dims`。表达式零写为字符串 `"0"`。 |
| `SetCode{id,field,text,lang}` | `field` 取 `body`、`reset` 或 `init`。`lang` 默认为 `vulcpp`，也可传 `vulcppb64`。传空文本保留空代码块，删除代码块用 `PatchNode{id,{},{"body"}}`。 |
| `SetDimensions{id,dims}` | 传 `vector<string>{}` 表示显式标量，传 `std::nullopt` 删除字段。 |
| `InsertField{id,record,index}`、`UpdateField{id,index,record}` | 接口使用 `Field{"arg","data","Int<32>"}` 或 `resp`，结构体使用 `Member{"data","Int<32>",{}}`。插入默认追加。 |
| `RemoveField{id,index}`、`MoveField{id,from,to}` | 删除或调整字段，目标下标按移动后的顺序计算。 |

`SetCode` 和 `PatchNode` 都在提交前按[代码标签](10-exchange.md#代码对象)解析 `Code`。例如 `SetCode{"cpu.execute","body","YWJj","vulcppb64"}` 与 `PatchNode{"cpu.execute",{{"body",Code{"abc"}}}}` 写入相同的明文。查询、撤销与重做都使用规范化的 `Code`。标签或编码错误会使整条命令或整个批次失败，设计和历史保持不变。设置 `attrs.ready` 或 `KeyHash::expr` 时仍传明文字符串。

未提及的字段保留原值。`set` 保留显式空值、零和 false，`unset` 清除可选字段或清空非可选列表。同一字段不能同时设置和删除。ID、种类和三个子列表由结构命令管理。操作仍需通过已有格式检查。局部修改保留子节点及其来源，失效的当前节点编译器坐标在撤销时恢复。

## 结构编辑与复制

```cpp
MoveNode move{"pipeline.stage3", "pipeline", Before("pipeline.stage2")};
WrapNodes guard{{"reg.a", "reg.b"}, When("ENABLE_EXTENSION", "extension")};
CloneUnit copy{"module.ALU", "module.ALU2"};
```

| 命令 | 效果 |
| --- | --- |
| `MoveNode{id,parentId,where,list}`、`MoveUnit{id,where}` | 保持 ID。目标位置使用最终下标、`Before(id)`、`After(id)` 或 `append`。节点默认追加到 `ChildList::Decls`，也可指定 `Endpoints`、`States`。禁止移入自身子树。 |
| `CloneNode{id,newId,parentId,where,list}` | 除源 ID 外参数均可省略。默认在原父对象的同一列表末尾追加副本。 |
| `CloneUnit{id,newId,name}` | 复制单元及全部子树。模块名可显式指定，默认尝试采用新 ID 尾段，否则生成可用名称。 |
| `InsertBefore{anchor,node}`、`InsertAfter{anchor,node}` | 在锚点所属列表的相邻位置插入。 |
| `ReplaceSubtree{id,node}` | 替换子树，新根 ID 为空时沿用旧 ID。保留相同 ID 的来源，清理消失对象的来源。 |
| `WrapNodes{ids,wrapper}` | 选中同一声明列表的一段连续兄弟节点，按原始顺序移入新容器。可用 `When(expr)` 自动分配 ID。返回 `Rows`，含容器 ID。 |
| `UnwrapNode{id}` | 删除容器，将声明原位提升。若容器带端点或状态则拒绝，避免丢失内容。 |

复制命令返回 `result.get<IdMap>()`，包含根和所有后代从旧 ID 到新 ID 的映射。复制的来源按新 ID 保存，图形对象等外部来源标识保留，可用 `SetOrigins` 重绑。跨单元移动保留来源并移除旧单元中失效的编译器位置。移动 STAGE 不改写 PIPEVAR、表达式、逻辑名称或行为代码。每条命令一次撤销，批次可使用 `p.applyBatch(base, ops, results)` 同时取得按命令排列的 `vector<OperationResult>`。失败时结果列表为空。

## 结构引用和覆盖范围

```cpp
auto result = p.execute(FindReferences{"instance.cons"});
if (result.ok()) {
    const auto &refs = result.get<References>();
    // refs.ids 为去重后的对象 ID，refs.edges 保留各条关系和端点。
    // refs.complete 为 false 时查看 refs.issues。
}
```

| 命令 | 查询方向 |
| --- | --- |
| `FindReferences{id}`、`GetDependents{id}` | 引用该对象的声明。 |
| `GetDependencies{id}` | 该对象发出的直接结构引用。 |
| `GetModuleInstances{unitId}` | 通过模块名或模块别名引用指定定义的实例声明。 |
| `GetReferencedAssets{scope}` | 指定声明子树内的 ROM 资源槽，省略范围查整个工程。 |
| `GetConnectionEndpoints{id}` | 原始 `from/to` 或 `left/right` 和已解析的实例、端口或队列。 |
| `GetRelatedConnections{id}`、`GetConnectedPorts{id}` | 涉及指定实例、端口或队列的普通和异步连接，或这些连接另一端的端口、队列。 |
| `GetDependencyGraph{scope}` | 返回以指定范围内对象为起点的结构关系，省略范围查整个工程。 |

所有这些命令均返回 `References`。每条边有 `source`、`target`、`relation`、`side`、`indices` 和 `uncertain`。资源边的目标是槽名，若槽名和对象 ID 重名，按 ID 反查优先使用声明对象，资源边可通过 `GetReferencedAssets` 查看。

`coverage` 为 `structural`。范围包括头依赖、模块和别名、显式绑定对应的形参、直接命名的绑定类型、连接、端口引出、ROM、版本选择及流水线请求。遇到未装载定义、未完成端点、条件歧义时，`complete` 为 false，`issues` 给出来源、符号和原因。反向查询保守地报告文档内未解析的引用。即使结构覆盖完整，查询也没有分析表达式及行为代码中的符号，不能仅凭空列表判定删除安全。

例如，按名称查得 [prodcon 顶层](../../example/prodcon/TopModule.vul)中 `cons` 的声明 ID 后，用 `FindReferences` 反查。仅载入顶层时能找到两条连接，同时报告缺少子模块，`complete` 为 `false`。加入 Producer 和 Consumer 后可定位具体端口，断开并撤销后工程可再次展开。

## 连接与端口

```cpp
Connect link{ChildPort("prod","send"), ChildPort("cons","recv")};
Reconnect retarget{"connection.12", Target{ChildPort("cons2","recv")}};
ConnectAsync asyncLink{"top","async.1",AsyncPort(ChildPort("lane","inbox",{"0"})),QueueEnd("q","deq")};
```

| 命令 | 效果 |
| --- | --- |
| `Connect{parentId,id,from,to,target}` | 根据端点推断连接模式。可用 `LocalPort(name)`、`ChildPort(instance,port,indices)`，局部目标可显式指定 `LocalTarget::Request` 或 `Service`。短形式要求能唯一确定子实例所在的共同作用域。返回含 ID 的 `Rows`。 |
| `ConnectAsync{parentId,id,left,right}` | 两端用 `AsyncPort(endpoint)` 或 `QueueEnd(name,side)`。创建连接时可用 `std::nullopt` 留空一端。 |
| `Reconnect{id,SourceEnd{...},Target{...}}` | 可省略一端保持原状，显式传 `std::nullopt` 清掉该端。普通、异步端点不能混用。 |
| `Disconnect{id}`、`DisconnectAll{id}` | 删除指定连接，或删除涉及该实例、端口或队列的全部已匹配连接。目标有歧义或无匹配时失败。引出声明单独管理。 |
| `ListConnections{parentId}` | 默认递归，返回带模式和结构化端点的 `Rows`。 |
| `ExposeChildPort{parentId,id,endpoint,alias,queryType}`、`UnexposeChildPort{id}` | 给出返回类型时引出查询，否则引出服务。可指定服务 `fields` 和 `dims`。 |

## 实例、绑定和版本

| 命令 | 效果 |
| --- | --- |
| `CreateInstance{parentId,id,module,name}`、`ReplaceInstance{id,module}` | 创建实例或只切换模块名。后者保留原有维度、时钟与绑定。 |
| `GetBindings{id}` | 返回实例显式绑定的 `vector<Binding>`。 |
| `SetBinding{id,name,arg}` | 按名称原位更新或追加。例如 `SetBinding{"cpu0","ROB_SIZE",Param("128")}`，另支持 `TypeArg("Packet")`、`OptionArg("FAST")`、`Coord("0")`。 |
| `RemoveBinding{id,name}`、`ClearBindings{id}` | 删除一个名称或清空全部显式绑定。 |
| `SetInstanceShape{id,dims}`、`SetClockConfig{id,domain,div,phase}` | 设置实例形状或整组时钟属性。时钟中未给出的字段恢复缺省。只改一个字段可用 SetAttribute。 |
| `ListVersions{unitId}`、`SelectVersion{unitId,name}` | 列出版本摘要，或选择唯一同名版本。 |
| `DuplicateVersion{versionId,name,newId}` | 将副本插在原版本后，返回 `IdMap`。省略新 ID 时自动分配。 |
| `GetInterface{unitId}` | 返回未展开的 `vector<Node>`。有 INTERFACE 时读取其中的声明，平铺模块提取公开声明并保留条件结构。 |

模块默认值用 `SetAttribute{parameterId,"default","8"}` 编辑，子实例实参用 SetBinding 编辑，单次构建的顶层实参通过 [BuildOptions::topActuals](05-generation.md) 给出。已特化端口和实际位宽由 [DesignView](07-snapshot.md) 提供。编辑允许暂时不完整的结构，按需调用 [checkSyntax 或 analyze](04-validation.md) 验证。

[目录](README.md) · [下一章](09-workspace.md)
