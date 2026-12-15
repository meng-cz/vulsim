# src 代码索引

VUL 用户源码：全局定义 `.uh`（`header.uh` 或 `header/**/*.uh`）、模块 `.vul`、测试 `.utb`；旧输入扩展名已移除。搜索用户源码时显式使用 `rg -g '*.uh' -g '*.vul' -g '*.utb'`。本索引中的工具实现及生成的真实 C++ 文件继续使用 `.h/.hpp/.cpp`。

核心流程：`vulcpp/` 解析工程 → `module/` 静态化与调度 → `simgen/` 或 `rtlgen/` 生成代码。`cppparse/` 提供源码扫描；`instance_graph` 与 `port_shape` 由分析、验证和生成器共享。根目录头文件保留公共接口，子目录中的 `detail.hpp` 仅供内部实现使用。

## src/apiinline/apiinline.cpp

**文件功能**：串联各类 API inline pass，将模块逻辑代码中的 VUL API 调用替换为端口读写代码。

**主要函数**
- `inlineAPIs(...)`：依次执行 Register、集合与链表、Queue、Memory、Request 的 API inline，生成文件级 helper 函数并仅在用户逻辑中替换 API 调用点，同时保留调试行号映射。
- `inlineCollectionAPIs(...)` 复用同一份词法分析结果处理 SET / MAP 和 LINKEDLIST 调用，仅替换对象和方法名，保留端口模板实参、嵌套调用参数与调试映射。

## src/apiinline/apiinline.hpp

**文件功能**：声明 API inline 总入口和 `mapHelpers`、`linkedListHelpers`。

**主要函数/类型**
- `inlineAPIs(...)`：对逻辑 HLS 代码执行所有已支持 API 的 inline 替换。

## src/apiinline/bram.cpp

**文件功能**：实现 BRAM/ROM API 调用到 HLS 端口读写的 inline 替换。

**主要函数**
- `inlineMemoryAPIs(...)`：扫描逻辑代码中的 BRAM/ROM 对象调用并替换为端口操作。
- `unpackHelper(...)`：生成将 packed `Int<N>` 还原为内存数据类型的文件级 helper 函数。
- `memoryPortHelpers(...)`：生成 BRAM/ROM 请求、读数据和写数据的文件级函数模板，直接访问全局端口，并将端口号保留为编译期非类型模板参数。
- `emitPack(...)`：生成将内存写入值打包为 `Int<N>` 的代码。
- `bram1rwReqBlock(...)`：生成 1RW BRAM 请求端口赋值代码块。
- `bramWriteBlock(...)`：生成多端口 BRAM 写请求代码块。
- `readReqBlock(...)`：生成 BRAM/ROM 读请求代码块。
- `readDataExpr(...)`：生成 BRAM/ROM 读返回值表达式。

## src/apiinline/bram.hpp

**文件功能**：声明 BRAM/ROM API inline 接口。

**主要函数**
- `inlineMemoryAPIs(...)`：对内存相关 API 调用执行端口化替换。

## src/apiinline/linked_list.cpp

**文件功能**：`linkedListHelpers` 生成两端的同步请求、结果和状态查询函数。头尾端口按方向合并为数组，模板约束检查每端的端口范围，关闭的端口组不生成接口。

## src/apiinline/map.cpp

**文件功能**：`mapHelpers` 按读写方向检查端口范围，为每张表生成类型化的 KeyHash 函数、键值打包与返回值解包代码，供 RTLZZ 编译。

## src/apiinline/queue.cpp

**文件功能**：实现 Queue/QueueMP API 调用到 HLS 端口读写的 inline 替换。

**主要函数**
- `inlineQueueAPIs(...)`：扫描并替换队列 API 调用。
- `unpackValueHelper(...)`：生成队列出队 packed 数据到原类型的文件级解包 helper。
- `emitPackValue(...)`：生成队列入队值到 packed 数据的打包代码。
- `enqNextBlock(...)`：生成 `enqnext` 对入队端口的赋值代码。
- `frontExpr(...)`：生成 `front` 读取表达式。
- `frontAssignBlock(...)`：将多出队 `front()` 的整数组赋值改写为逐元素赋值。
- `frontHelper(...)`：生成队列 `front` 返回值的文件级 helper。
- `queuePortHelpers(...)`：生成 ready/valid、enq/deq 和 clear 的文件级 helper，直接访问新 ABI 的全局端口变量；多端口计数按 RTL 原生位宽读取后扩展为 API 的 `uint32_t`。
- `deqNextBlock(...)`：生成 `deqnext` 对出队 ready 端口的赋值代码。

## src/apiinline/queue.hpp

**文件功能**：声明 Queue API inline 接口。

**主要函数**
- `inlineQueueAPIs(...)`：对队列相关 API 调用执行端口化替换。

## src/apiinline/register.cpp

**文件功能**：实现 Register API 调用到 HLS 端口读写的 inline 替换。流水线输入只生成写接口，输出只生成读接口，拒绝访问另一侧及额外控制接口。

**主要函数**
- `inlineRegisterAPIs(...)`：扫描并替换寄存器读写 API。
- `readRegisterHelper(...)`：生成从寄存器 packed 读端口还原原类型的文件级 helper。
- `registerWriteHelper(...)`：生成寄存器 `setnext` 文件级函数模板，保持 `value` 等 API 语义参数名、直接访问全局写端口，并保留编译期写端口模板参数。
- `registerControlHelpers(...)`：生成寄存器 `holdnext`/`resetnext` 文件级 helper。
- `writeRegisterBlock(...)`：生成 `setnext` 写使能和写数据端口赋值代码。
- `controlRegisterBlock(...)`：生成 `holdnext`/`resetnext` 控制端口赋值代码。
- `inlineRegisterReadsInExpr(...)`：在表达式内部替换寄存器读操作。

## src/apiinline/register.hpp

**文件功能**：声明 Register API inline 接口。

**主要函数**
- `inlineRegisterAPIs(...)`：对寄存器相关 API 调用执行端口化替换。

## src/apiinline/request.cpp

**文件功能**：实现 Request/Service API 调用到握手端口和参数端口的 inline 替换。

**主要函数**
- `inlineRequestAPIs(...)`：扫描并替换 request/service 调用。
- `emitRequestBody(...)`：生成一次请求调用的 valid、参数和返回值端口操作。
- `requestHelperDef(...)`：为握手与非握手请求统一生成文件级 helper，直接访问全局请求端口；arrayed Request 的槽位保持为编译期非类型模板参数。
- `requestReadyPrelude(...)`：生成直接作为 if 条件的请求调用预处理代码。
- `requestCallExpr(...)`：生成请求调用表达式或 helper 调用表达式。

## src/apiinline/request.hpp

**文件功能**：声明 Request/Service API inline 接口。

**主要函数**
- `inlineRequestAPIs(...)`：对请求/服务相关 API 调用执行端口化替换。

## src/apiinline/utils.cpp

**文件功能**：提供 API inline 共用的文本处理、libclang token 化、字段 pack/unpack 和 debug map 工具。

**主要函数**
- `joinLines(...)`：将代码行拼接为完整源码字符串。
- `splitLinesKeepEnds(...)`：按行拆分源码并保留换行符。
- `uintExtractExpr(...)`：生成 `Int<N>.at<hi, lo>()` 位段访问表达式。
- `castToLvalueTypeExpr(...)`：生成旧式按目标左值类型转换的表达式。
- `packedSlice`、`packPort` 生成 SET / MAP 和 LINKEDLIST 共用的位段访问与按端口打包逻辑。
- `packFlatFieldValueExpr(...)`：根据 `FlatField` 生成结构体字段打包到 `Int<N>` 的表达式。
- `unpackFlatFieldValueExpr(...)`：根据 `FlatField` 生成 packed 位段还原为结构体成员的表达式。
- `flatFieldValueExpr(...)`：将展平字段名映射为相对某个根对象的访问表达式。
- `enumDefaultValueExpr(...)`：计算 enum 类型的默认初始成员表达式。
- `defaultValueExprForType(...)`：生成类型默认值表达式。
- `findMatching(...)`：在 token 序列中查找匹配括号位置。
- `splitTopLevelArgs(...)`：按顶层逗号拆分调用参数。
- `tokenizeWithLibclang(...)`：使用 libclang 对源码进行 token 化。
- `applyReplacementsWithDebug(...)`：应用文本替换并同步更新 debug 行号映射。
- `normalizeTemplateLambdaCalls(...)`：识别生成的泛型 lambda，并将其 `name<...>(...)` 调用规范为 C++20 的 `name.template operator()<...>(...)`。

## src/apiinline/utils.hpp

**文件功能**：声明 API inline 共用数据结构和工具函数。

**主要函数/类型**
- `TokenInfo`：保存一个 libclang token 的文本、类型和源码区间。
- `Replacement`：描述一次源码替换的起止位置和替换文本。
- `InlineCode`：保存 inline 后代码行及其 debug 映射。
- `packFlatFieldValueExpr(...)`：声明字段打包表达式生成函数。
- `unpackFlatFieldValueExpr(...)`：声明字段解包表达式生成函数。
- `tokenizeWithLibclang(...)`：声明 libclang token 化入口。
- `normalizeTemplateLambdaCalls(...)`：声明生成泛型 lambda 调用语法的规范化入口。

## src/breakpoint.hpp

**文件功能**：解析断点表达式并将其转换为 trace 系统可使用的位串比较条件。

**主要函数/类型**
- `VulBreakConditionSpec`：表示一个断点条件中的信号、期望位串和显示值。
- `VulBreakPointSpec`：表示一个完整断点表达式及其条件列表。
- `collectTracedSignalWidths(...)`：收集已 trace 信号的运行时名称和位宽。
- `parseBreakExpression(...)`：解析单条断点表达式。
- `parseBreakSpecs(...)`：解析命令行或文件中的断点配置。
- `breakpointParseLiteralToBits(...)`：将断点字面量转换为固定宽度二进制字符串。

## src/bundlelib.cpp

**文件功能**：解析、静态化和展平 VUL 的 struct、enum、alias 类型定义。

**主要函数**
- `parseMemberDeclaration(...)`：解析结构体成员声明文本。
- `parseTypeSignature(...)`：解析类型签名并识别 `Int<N>`。
- `staticalizeBundle(...)`：将临时 bundle 定义解析为静态 bundle。
- `mergeStaticBundleLibs(...)`：合并全局和局部 bundle 库。
- `get_basic_width(...)`：计算基础类型位宽。
- `flatten_member(...)`：递归展平成 packed 字段列表。
- `flatten_bundle(...)`：将 struct、alias 或 enum 展平成 `FlatField` 列表；标量与嵌套枚举统一按实际显式/隐式成员值计算位宽，至少一位以表示零。

## src/bundlelib.h

**文件功能**：定义 VUL 类型系统中 bundle、成员、enum 和展平字段的数据结构。

**主要函数/类型**
- `VulStaticTypeSignature`：表示静态类型签名及 `Int<N>` 位宽。
- `VulStaticBundle`：表示静态 struct、enum 或 alias 定义。
- `FlatField`：表示展平后的字段路径、位宽、offset、fixint 标志和 enum 类型名。
- `flatten_type_signature(...)`：按类型签名生成展平字段列表。
- `flatten_bundle(...)`：声明 bundle 展平入口。
- `flatten_member(...)`：声明成员展平入口。

## src/configexpr.cpp

**文件功能**：实现配置表达式的词法分析、语法分析、求值和引用提取。

**主要函数**
- `tokenizeConfigValueExpression(...)`：将配置表达式拆成 token。
- `parseConfigValueExpression(...)`：将 token 序列解析为 AST。
- `evaluateConfigValueExpression(...)`：计算配置表达式 AST 的整数值。
- `parseReferencedIdentifier(...)`：提取表达式中引用的配置名。

## src/configexpr.hpp

**文件功能**：声明配置表达式解析器的数据结构和接口。

**主要函数/类型**
- `Token`：表示配置表达式 token。
- `ASTNode`：表示配置表达式 AST 节点。
- `tokenizeConfigValueExpression(...)`：声明配置表达式词法分析入口。
- `parseConfigValueExpression(...)`：声明配置表达式语法分析入口。
- `evaluateConfigValueExpression(...)`：声明配置表达式求值入口。

## src/configlib.cpp

**文件功能**：实现配置库静态化、常量表达式求值和配置合并。

**主要函数**
- `insertStaticConfig(...)`：将一个配置项插入静态配置库。
- `calculateConstexprValue(...)`：在给定配置库下计算常量表达式值。
- `mergeStaticConfigLibs(...)`：合并全局和局部静态配置。

## src/configlib.h

**文件功能**：定义配置项、配置库和配置求值接口。

**主要函数/类型**
- `VulTempConfig`：表示解析阶段的配置定义。
- `VulStaticConfigLib`：表示静态配置名到整数值的映射。
- `insertStaticConfig(...)`：声明配置静态化入口。
- `calculateConstexprValue(...)`：声明配置表达式求值入口。
- `mergeStaticConfigLibs(...)`：声明配置库合并入口。

## src/cppparse.hpp

**文件功能**：声明轻量 C++/宏源码解析工具。

**主要函数/类型**
- `TrimResult`：保存去注释后的代码和行号映射。
- `LinePosition`：表示源码行列位置。
- `MatchMacroResult`：表示一次宏匹配结果。
- `BlockResult`：表示括号代码块范围。
- `MacroEntry`：表示解析出的宏调用条目，`arg_pos` 保存各参数起始位置，用于定位嵌套端点诊断。
- `parseMacroFragment(...)`：声明无分号宏片段解析入口。
- `findAllMacroEntries(...)`：声明宏扫描入口。

## src/cppparse/

**文件功能**：按源码处理、基础扫描和宏条目扫描拆分，公共声明保留在 `src/cppparse.hpp`。

| 实现文件 | 主要函数与职责 |
|---|---|
| `source.cpp` | `readFileLines`、`stripComments`；保留注释处理与续行的原始行号映射。 |
| `scanning.cpp` | `findNext`、`findNextBraceBlock`、`matchMacros`、`codeblockContainsFunctionCall`；轻量扫描。 |
| `macro_entries.cpp` | `findAllMacroEntries`、`findAllMacroEntriesPreservingLinePositions`、`parseMacroFragment`；解析无分号的流水线嵌套端点，处理嵌套参数、字面量、数字分隔符及宏体位置，词法辅助留在匿名命名空间。 |

## src/debugmap.hpp

**文件功能**：维护生成代码行到原始代码位置的调试映射。

**主要函数**
- `vulDebugAppendLine(...)`：追加一行代码及其 debug 位置。
- `vulDebugAppendLines(...)`：批量追加代码及 debug 位置。
- `vulDebugBuildGeneratedMap(...)`：构建最终行号映射。
- `vulDebugNormalize(...)`：规整代码行和 debug 映射长度。
- `vulDebugWriteMapToFile(...)`：写出 debug map 文件。

## src/errormsg.cpp

**文件功能**：实现全局错误上下文栈的压入、弹出和格式化。

**主要函数**
- `getGlobalErrorContextStack()`：返回进程内全局错误上下文栈。
- `vulGetErrorContextStack()`：读取当前错误上下文栈。
- `vulPushErrorContext(...)`：压入一层错误上下文。
- `vulPopErrorContext()`：弹出一层错误上下文。

## src/errormsg.hpp

**文件功能**：定义错误对象、异常类型和 RAII 错误上下文工具。

**主要函数/类型**
- `ErrorMsg`：保存错误码和错误消息。
- `VulException`：携带上下文栈的运行时异常。
- `VulErrorContextGuard`：进入作用域时压入错误上下文，离开时弹出。
- `EStr(...)`：构造 `ErrorMsg`。

## src/instance_graph.cpp / src/instance_graph.h

**文件功能**：共享具体实例端点展开，保留声明路径生成身份。

- `materializeConcreteConnections(...)`：绑定源坐标并求值目标索引，展开多维边界通配与子事务维度到扁平事务索引，落实隐式子服务 REQUEST 的完整形状；分析、验证和两种生成器使用相同连接结果。
- `concreteGenerationView(...)`：将具体子节点和连接转换为生成视图，不改变声明路径及坐标上下文。

## src/module.h

**文件功能**：定义 VUL 模块、寄存器、请求、服务、队列、BRAM、子实例和静态实例层次的数据结构。

**主要函数/类型**
- `VulTempModule`：表示宏解析后的临时模块。
- `VulStaticModuleInstance`：表示静态化后的模块实例。
- `VulStaticReqServ`：表示静态 request/service 定义。
- `VulStaticRegister`：表示静态寄存器定义。
- `VulTempPipeline` / `VulStaticPipeline`：保存流水线名称、延迟、端点、函数体和源码位置。
- `VulRegisterRole`：区分普通寄存器、流水线数据和 valid 的输入／输出归属。
- `VulTempLinkedList` / `VulStaticLinkedList` 保存链表声明、求值后的端口数与优先级以及节点字段布局。
- `VulStaticQueue`：表示静态队列定义。
- `instantiateModule(...)`：声明模块实例化入口。
- `setupUpdateSequence(...)`：声明更新顺序构建入口。

## src/module/

**文件功能**：将临时模块静态化，分析事务调用并计算具体实例的更新顺序。公共数据模型与入口保留在 `src/module.h`。

| 实现文件 | 主要函数与职责 |
|---|---|
| `instantiate.cpp` | `instantiateModule`；求值参数、配置和局部类型，按原顺序编排各静态化阶段；拒绝流水线函数及用户代码引用生成器保留的内部存储名称。 |
| `transactions.cpp` | `staticalizeReqServ`、`staticalizeTransactions`、`staticalizeTicks`；匹配 Service／QUERY 声明与实现，要求 QUERY 返回类型匹配且具有唯一实现；保留逻辑块编号与 priority。 |
| `resources.cpp` | `staticalizeResources`；静态化 LINKEDLIST 并合并两端的默认值与覆盖属性，检查容量和端口数。静态化 Register、Wire、Queue、BRAM、ROM、SET / MAP 系列及 PIPELINE，检查组数、路数、读写端口数、整数哈希类型并展平键值字段；求值流水线延迟和输入端口数，沿类型别名检查端点必须为非数组类型，边界寄存器只登记一次。 |
| `children.cpp` | `staticalizeChildren`；子实例维度与统一 PARAM 赋值，`PARAM(name)=COORD(dim)` 降低为坐标绑定。 |
| `connections.cpp` | `staticalizeConnections`；连接索引解析、通配边界连接与子接口引出；QUERY 支持多通配，记录返回值外层形状与逐实例槽位。 |
| `call_analysis.cpp` | `detectRequestCallInLogicBlocks`；`joinCode`、`transactionCallIndices`、`activeConstexprCode` 供调度阶段提取静态有效调用并保留诊断偏移。 |
| `scheduling.cpp` | `setupUpdateSequence`；建立具体事务端点调用图，诊断调用环、重复调用、多更新源及更新约束环，将 priority 投影到公共祖先。 |
| `detail.hpp` | `vulmodule::detail::InstantiationContext` 与内部阶段声明；共享目标实例、临时模块、配置／类型库和逻辑块编号。 |

具体连接仍由 `materializeConcreteConnections` 展开；事务调用维度规则复用 `port_shape`。

## src/port_shape.cpp / src/port_shape.h

**文件功能**：共享多维事务形状与调用降低规则。

- `portCoordinates(...)` / `portSubscript(...)` / `portIndexExpression(...)`：按最后一维变化最快转换坐标、参数访问和扁平编号。
- `portArrayType(...)` / `portRequestFacade(...)`：构造嵌套数组类型，以及显式坐标／批量 REQUEST 接口；批量 ARG 取得值副本、RESP 保持引用、握手返回逐端口结果。
- `portCallSlots(...)`：静态校验调用坐标或展开全部调用端点。
- `lowerPortIndexDims(...)`：将 Service 的 `IDX_DIM` 降低为一致的坐标常量表达式。

## src/component/

**文件功能**：发现和校验预制件目录与 ZIP 包，管理解包目录的生命周期，并复制后端清单中的文件。

- `load(...)`：按路径去重，处理库目录，解析清单并构建模块名索引。
- `parseTempModule(...)` 位于 `src/vulcpp/module_parser.cpp`，复用普通模块接口解析和实现校验，并支持预制件的独立 `interface.vul`。
- `previewComponent(...)` 和 `writeComponent(...)` 为 `vul-comp-creater` 校验向导草稿、预览并写出预制件模板。
- 工程解析按包划分仿真模块查找范围，仿真生成复用普通模块流程，RTL 生成只使用公开接口和独立 RTL 实现。

## src/project.h

**文件功能**：定义完整 VUL 工程的静态表示。

**主要类型**
- `VulStaticProject`：保存顶层模块、全局配置、全局 bundle、全局 helper、测试模块、预制件索引和 ZIP 临时目录。

## src/rtlgen.h

**文件功能**：声明 RTLGen 结果结构和 RTL 生成入口。

**主要函数/类型**
- `RTLGenResult`：保存 skeleton、logic、debug map、资源文件列表及多个流水线编译单元。
- `PipelineRTLUnit`：保存独立流水线源码、端口布局、延迟和映射；`reset_source` / `reset_top` 用于求值输入初值，`input_valid_name` / `output_valid_name` 指定 RTLZZ 管理的 valid 端口。
- `LogicRTLResult::output_reset_values`：按 OREG 名返回推导复位值，类型为 `map<string, vector<uint64_t>>`，低位 limb 在前，数组按逐元素布局拼接。
- `LogicSubModuleName(...)`：生成逻辑子模块名称。
- `genModuleRTL(...)`：声明唯一的 RTL skeleton/APIInline 生成入口。
- `appendLogicRTL(...)`：声明调用 RTLZZ 追加 logic RTL 的入口。
- `genVerilatorTestMainCpp(...)`：声明 Verilator 测试代码生成入口。

## src/rtlgen/

**文件功能**：生成 RTL skeleton、经 API inline 的 HLS logic 和 Verilator 测试桥接。公共入口保留在 `src/rtlgen.h`。

| 实现文件 | 主要函数与职责 |
|---|---|
| `module.cpp` | `genModuleRTL`；建立具体生成视图、编排处理阶段、组装输出和调试映射；为每个流水线构造独立 `PipelineRTLUnit`，复用类型打包布局。输出局部值不初始化，由 RTLZZ 检查完整定义；记录 IVALID／OVALID 端口名交给 RTLZZ，OVALID 不进入生成的计算函数，也不生成 valid bypass。 |
| `declarations.cpp` | `_procConstAndBundle`、`_procWires`；常量、类型、helper 和 wire。 |
| `registers.cpp` | `_procRegisters`；寄存器端口、RTL 实例、零初始化及用户复位块；流水线输入保留仲裁和复位，输出每周期采样，仅流水线驱动 D。输出复位字面量占位符由 RTLZZ 报告回填。 |
| `transactions.cpp` | `_procRequests`、`_procServicesAndTicks`、`_procQueries`；事务端口、逻辑入口及 priority。 |
| `connections.cpp` | `_procChildrenAndConnection`；子模块线网、Service／Query 引出与转发；通配 QUERY 生成非模板快照 helper，逐实例解包到返回数组。 |
| `linked_lists.cpp` | `_procLinkedLists` 生成 VulLinkedList 实例、读写请求、返回数据、插入确认、清空和计数端口。 |
| `maps.cpp` | `_procMaps` 为四类组相联表生成读写端口数组、逐端口缺省驱动及参数化 VulMap 实例。 |
| `queues.cpp` | `_procQueues`；Queue／QueueMP 端口及 RTL 实例，计数输入使用硬件计数位宽。 |
| `memories.cpp` | `_procBRAMAndROM`；存储器端口、实例及 ROM 资源文件。 |
| `verilator.cpp` | `genVerilatorTestMainCpp`；测试绑定、数组事务与复位，宽端口按 Verilator 存储布局转换。 |
| `common.hpp` / `common.cpp` | `ArgPort`、端口命名、字段表达式和参数展平。`addArrayPort` 为链表与组相联表生成 HLS 数组、初始化及 RTL 连线，声明在 `detail.hpp`。 |
| `detail.hpp` | `rtlgen::detail::RTLGenContext`、内部处理阶段；集中持有代码缓冲区和调试映射。 |

**顺序约束**：先收集事务／连接／资源逻辑并检查 Register API 使用情况，再处理寄存器；API inline 完成后插入寄存器复位计算。文件级全局端口与方向 pragma 的 ABI 保持一致。RTLZZ 接入仍由根目录的 `rtlgen_rtlzz.cpp` 和 `rtlzz_bridge.cpp` 实现。

## src/rtlgen_rtlzz.cpp

**文件功能**：将 RTLGen 生成并经 APIInline 处理的 logic C++ 交给 RTLZZ 转换为 RTL并追加到 skeleton。

**主要函数**
- `appendLogicRTL(...)`：调用 RTLZZ 生成普通 logic 和各独立流水线 RTL，将流水线嵌入命名 generate 作用域，回填边界输出复位字面量，并汇集报告。仅含流水线的模块也执行此步骤。
- `appendTextAsLines(...)`：将 RTLZZ 输出文本追加为代码行。

## src/rtlzz_bridge.cpp

**文件功能**：封装对 RTLZZ 编译接口的调用，并将其进度事件呈现为 stdout 上的单行动态状态。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：读取 logic C++，为 RTLZZ 安装带模块名的进度回调，以 `\r` 原地刷新当前阶段/优化轮次，结束或异常时收尾换行，并生成 SystemVerilog 文本。流水线使用原生后端，内部级数为 `latency−1`，传递专用 valid 端口配置；先常量编译输入复位源，再根据划分后的 DAG 求值内部和输出复位值。

## src/rtlzz_bridge.hpp

**文件功能**：声明 RTLZZ 桥接函数、流水线配置和结果结构。`RTLzzLogicRTLResult` 包含 RTL、调试报告及输出复位值。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：声明 logic C++ 到 RTL 文本的转换入口。

## src/simgen.h

**文件功能**：声明仿真代码生成接口和生成结果结构。

**主要函数/类型**
- `StaticModuleCodeHpp`：保存模块声明/实现代码及 debug map。
- `StaticTestHarnessCodeHpp`：保存测试 harness 声明/实现代码。
- `genStaticModuleCodeHpp(...)`：声明模块仿真代码生成入口。
- `genStaticTestHarnessCodeHpp(...)`：声明测试 harness 代码生成入口。
- `genStaticTestMainHpp(...)`：声明 main 代码生成入口。

## src/simgen/

**文件功能**：生成 C++ 仿真模块、工程头文件和测试 harness。公共入口与结果结构保留在 `src/simgen.h`。

| 实现文件 | 主要函数与职责 |
|---|---|
| `common.cpp` | `genCurrentTimeString`、内部 `genHeaderPrelude` 与共享子实例命名辅助。 |
| `headers.cpp` | `genStaticConfigHeaderCode`、`genStaticBundle`、`genStaticBundleHeaderCode`、`genStaticGlobalHelperHeaderCode`、`genStaticProjectHeaderCode`。 |
| `module.cpp` | `genStaticModuleCodeHpp`；局部声明、Tick／helper、功能阶段编排及最终声明／实现组装；在模块自身执行节点调用隔离的流水线计算作用域，读取旧缓冲队尾，提交阶段推进 `latency−1` 级数据和 valid 缓冲。输入全部复位后执行一次组合函数，设置输出复位值并填满所有缓冲；构造和再次复位均无条件执行。有 valid 时跳过无效输入计算和无效数据搬移，valid 在全部数据搬移后推进，无需填充计数。 |
| `transactions.cpp` | `emitTransactions`；Request、Service、Query 包装及边界 Service 转发。 |
| `resources.cpp` | `emitResources` 为 LINKEDLIST 生成节点池实例、复位和周期提交，为 SET / MAP 系列生成逐字段键比较、KeyHash 和带独立读写端口数的 VulMap 模板实例，并处理状态组件、复位值零初始化、用户复位、周期提交与资源清单；为流水线端点声明独立底层存储和半寄存器包装，输入加入常规复位，输出复位交由流水线计算函数设置。 |
| `hierarchy.cpp` | `emitHierarchy`；具体子实例类型、坐标模板、请求连接与子接口引出；通配 QUERY 生成无参快照函数，以通配维度嵌套返回 std::array。 |
| `tracing.cpp` | `emitTracing`；trace 注册、阵列坐标过滤和周期采样；流水线端点直接追踪底层存储，避免向用户开放输入读接口。 |
| `harness.cpp` | `genStaticTestHarnessCodeHpp`、`genStaticTestHarnessHpp`、`genStaticTestMainHpp`；测试绑定、trace／断点集成及 main。 |
| `detail.hpp` | `simgen::detail::ModuleGenContext`；持有完整具体生成视图、类名及各代码段／调试映射，生命周期覆盖所有阶段。 |

RTL 与仿真继续共用现有 bundle 生成接口，没有新增公共生成框架。

## src/stringop.hpp

**文件功能**：提供字符串 trim、空白跳过和 split 工具。

**主要函数**
- `ltrim_inplace(...)`：原地移除左侧空白。
- `rtrim_inplace(...)`：原地移除右侧空白。
- `trim_inplace(...)`：原地移除两侧空白。
- `trim(...)`：返回去除两侧空白的新字符串。
- `skip_spaces(...)`：从指定位置跳过空白字符。
- `split(...)`：按字符或字符串分隔符拆分字符串。

## src/toposort.hpp

**文件功能**：提供带诊断信息的有向图拓扑排序工具。

**主要函数/类型**
- `TopoGraph`：维护节点、边和拓扑排序状态。
- `addNode(...)`：加入排序节点。
- `addEdge(...)`：加入依赖边。
- `sort()`：执行拓扑排序并检测环。
- `getSorted()`：返回排序结果。
- `getCycle()`：返回检测到的环路径。

## src/trace.cpp

**文件功能**：解析 trace 规则并为每个模块实例选择需要记录的展平信号。

**主要函数**
- `parseTraceMatcher(...)`：解析单条 trace 匹配表达式。
- `parseTraceOptions(...)`：根据工程层次和匹配规则生成 trace 表。
- `matchPathSegments(...)`：按路径段和通配符匹配实例或信号路径。
- `extractInstanceIndexFilter(...)`：解析数组实例 trace 的索引过滤条件。

## src/trace.hpp

**文件功能**：定义 trace 匹配规则、trace 信号和 trace 表。

**主要函数/类型**
- `VulTraceMatcher`：表示实例路径和信号路径匹配规则。
- `VulTracedSignal`：表示一个被 trace 的展平信号及其位宽和实例过滤。
- `VulTraceTable`：表示实例 ID 到 trace 信号列表的映射。
- `parseTraceMatcher(...)`：声明 trace 规则解析入口。
- `parseTraceOptions(...)`：声明 trace 表生成入口。

## src/type.cpp

**文件功能**：实现标识符合法性检查、标识符替换和基础类型判断。

**主要函数**
- `isValidIdentifier(...)`：检查字符串是否为合法且非保留的标识符。
- `identifierReplace(...)`：按标识符边界替换名称。
- `isBasicVulType(...)`：判断类型名是否为 VUL 基础类型。

## src/type.h

**文件功能**：定义基础别名和类型检查工具接口。

**主要函数/类型**
- `Comment`：表示源码注释文本。
- `DataType`：表示类型名字符串。
- `isValidIdentifier(...)`：声明标识符合法性检查。
- `identifierReplace(...)`：声明标识符替换工具。
- `isBasicVulType(...)`：声明基础类型判断工具。

## src/validate.cpp

**文件功能**：校验模块和全局符号、接口与连接；流水线名称和端点参加模块级重名及全局名称冲突检查。

## src/vcpp.cpp

**文件功能**：保留工程解析公共入口。

- `parseVcppStaticProject(...)`：转调 `vulcpp/project_parser.cpp` 中的 `parseVcppStaticProjectImpl(...)`。
- 模块／测试宏处理器分别位于 `vulcpp/module_handlers.*` 和 `vulcpp/test_handlers.*`。

## src/vcpp.hpp

**文件功能**：声明 VUL C++ 工程解析入口。

**主要函数**
- `parseVcppStaticProject(...)`：从工程目录、顶层模块和测试文件解析静态工程。

## src/vulcpp/common.cpp / common.hpp

**文件功能**：声明解析共享工具；识别顶层赋值、右侧 COORD 标记及方括号维度列表。

## src/vulcpp/declaration_args.cpp / declaration_args.hpp

**文件功能**：声明 API 的共享参数规格与归一化入口。

- `normalizeDeclaration(...)`：统一名称／类型／属性的固定顺序及显式命名，拒绝重复参数、位置／命名混用错误、旧宏和同义属性；输出处理器所需的位置前缀与命名属性，保留隐式握手和原始源码位置。
- 规范化 PIPELINE 必需的 name/latency 属性；嵌套端点由 `module_handlers.cpp` 解析后复用声明属性规则。
- `PARAM(name)=COORD(dim)` 按参数名去重，使普通赋值与坐标绑定互斥。
- 全局 header、模块、版本化接口／实现、测试入口与 TOP／PROJECT 路径扫描共享该入口；`common.cpp` 负责顶层赋值识别与方括号维度列表校验。
- 用户语法以 `doc/userguide/0-declarations.md` 为参数表；`vullib/defhelper.hpp` 仅覆盖基础位置写法的编辑期类型辅助。
- `regression/declaration_api.py` 验证参数语法、移除诊断及 C++20 编辑期声明；`regression/generator_declaration_api.py` 验证完整生成流程。

## src/vulcpp/module_handlers.cpp / module_handlers.hpp

**文件功能**：`VCPPModuleLinkedList` 收集默认和分端口属性并登记实例名。处理模块声明，将坐标 PARAM 降低为坐标绑定模型。检查 PIPELINE 端点种类、用户复位块限制、valid 配对和模块级名称唯一性；IREG／OREG 禁止 dims，OREG 禁止 ports；仅允许在模块实现及选定 VERSION 声明流水线。

## src/vulcpp/project_parser.cpp

**文件功能**：读取 VULC++ 工程、递归实例化模块，并建立仿真 harness 与顶层的连接。

- header 按命令行项目目录 → Main PROJECT → Top 文件级 PROJECT → Top 所在目录回退；全缺失时警告并跳过。`VulStaticProject::project_dir_path` 保存最终目录，供子模块和工具资源复制共用。`module_parser.cpp` 在全局 header 解析前扫描文件级 PROJECT，并在 VERSION 选择前移除该元数据。`regression/generator_project_paths.py` 验证搜索优先级、回退、无 header 警告和两个工具的可运行输出。
- `parseVcppStaticProjectImpl(...)`：解析工程并逐坐标展开具体实例，落实 `PARAM(name)=COORD(dim)` 坐标绑定和普通参数覆盖，保留声明路径用于共享模板文件；构建用于更新顺序分析的 TestMain；子 Request 驱动的顶层内部 Service 不添加虚构的外部调用源。

## src/vullib.hpp

**文件功能**：定义生成输出时需要复制的 VUL runtime 文件清单。

**主要函数/类型**
- `VulLibFiles` 和 `VulRTLLibFiles` 分别列出 C++ 和 RTL 运行库，包括 `map.hpp`、`map.sv`、`linkedlist.hpp` 和 `linkedlist.sv`。

## tools/vulrtlgen.cpp

**文件功能**：RTL 生成命令行入口；实现去重签名包含流水线端点、延迟、源码与复位配置，保存各独立编译单元的调试产物，release 清理覆盖全部产物。


## src/vulcpp/source_files.hpp

**文件功能**：集中定义 `.uh/.vul/.utb`、大小写敏感的角色校验、旧头文件识别及 VUL include 分类。工程入口和低层模块／测试解析入口均在读取内容前校验文件角色。

- `project_parser.cpp` 只收集 `.uh` 和递归搜索同名 `.vul`；旧 header 报迁移错误，旧模块仅用于缺失文件诊断。
- `test_parser.cpp` 过滤引号／尖括号中的 VUL include，避免带路径的 `.uh` 等进入生成 C++。
- `regression/generator_source_extensions.py` 验证新后缀、角色错误、include、生成链路、debug map 和发布副本；`regression/generator_project_paths.py` 验证公共解析入口、全局 header 依赖及工程路径规则。
- `doc/migrations/vul-extensions-files.tsv` 保存全部静态 VUL 文件的旧／新路径；`doc/migrations/vul-extensions.md` 记录迁移边界、审计和验证结果。

## SET / MAP 运行库、回归与示例

声明入口为 `src/vulcpp/declaration_args.cpp` 和 `src/vulcpp/module_handlers.cpp`。临时声明与静态布局分别保存在 `src/module.h` 的 `VulTempMap` 和 `VulStaticMap`。四个关键字共用上述生成流程。

| 文件 | 职责 |
| --- | --- |
| `vullib/map.hpp` | `VulMap` 的 C++ 周期模型，按端口保存请求和结果，按编号提交写入并更新替换顺序。 |
| `vullib/map.sv` | 同名 SystemVerilog 组件，逐组按写端口编号计算下一状态，按读端口独立生成组合或同步响应。 |
| `regression/generator_maps.py` | 对两个生成器检查非法尺寸、端口数、策略、读写模式和 KeyHash 诊断，验证读写端口越界会在编译期报错。 |
| `regression/maps/header.uh` | 组相联表回归的工程头，导入编辑器宏。 |
| `regression/maps/Maps.vul` | 并行驱动四类表，覆盖结构体、宽哈希、两种同步优先级和三种替换策略。 |
| `regression/maps/Main.utb` | 用有序列表和直接映射参考表进行 30,000 周期随机对拍，包括中途复位。 |
| `regression/maps_mp/header.uh` | 多端口回归工程头，导入编辑器宏。 |
| `regression/maps_mp/Ports.vul` | 以三读两写驱动四类表，逆序调用端口以验证优先级。 |
| `regression/maps_mp/Main.utb` | 按键记录时间戳，逐周期验证端口返回、同组替换、清空和复位。 |
| `example/map_cache/header.uh` | Cache 示例的工程头，导入编辑器宏。 |
| `example/map_cache/Cache.vul` | 两路组相联写穿透 Cache 和后备存储，使用两读两写端口并行处理 `prefetch` 和 `access_word`。 |
| `example/map_cache/Main.utb` | 检查并行回填、同地址预取与写入冲突、冷缺失、更新、LRU 驱逐、回填与组间隔离。 |
| `doc/userguide/11-map.md` | 声明、接口、时序、替换规则和运行命令。 |

## 集合与链表联合回归

| 文件 | 职责 |
| --- | --- |
| `regression/collections/header.uh` | 联合回归工程头，导入编辑器宏。 |
| `regression/collections/Collections.vul` | 从双向链表两端取出结构体，通过嵌套调用写入同一 SYNCMAP 的不同端口。 |
| `regression/collections/Main.utb` | 逐周期验证混合优先级、零值命中、有符号键的选组、同键覆盖、空闲端口和复位。 |

## LINKEDLIST 运行库、回归与示例

| 文件 | 职责 |
| --- | --- |
| `vullib/linkedlist.hpp` | `VulLinkedList` 的 C++ 模型，维护双向节点池、空闲链、分端口请求和同步结果，按配置提交。 |
| `vullib/linkedlist.sv` | 同名 RTL 模块，依次处理读优先端、两端插入、写优先端，再寄存节点状态和端口响应。 |
| `vullib/defhelper.hpp` | `LINKEDLIST` 宏与 `VulIDELinkedList` 提供编辑器类型和模板方法提示。 |
| `regression/generator_linkedlist.py` | 两种生成器的非法容量、端口配置、优先级、禁用端口和越界调用检查。 |
| `regression/linkedlist/header.uh` | 链表回归的工程头，导入编辑器宏。 |
| `regression/linkedlist/Lists.vul` | 并行驱动四种配置，覆盖混合优先级、结构体、单节点、单向 FIFO 与写优先。 |
| `regression/linkedlist/Main.utb` | 用四个独立的 `std::deque` 模型逐周期核对节点值、有效位、插入确认、长度及空满状态。 |
| `example/work_list/header.uh` | 任务调度示例工程头，导入编辑器宏。 |
| `example/work_list/WorkList.vul` | 紧急任务头插，普通任务尾插，本地执行单元和空闲执行单元从两端取走任务。 |
| `example/work_list/Main.utb` | 核对争用最后一个任务、两端并行操作、满表拒绝和重试。 |
| `doc/userguide/12-linkedlist.md` | 声明、端口、三阶段冲突顺序、边界示例和运行方法。 |
