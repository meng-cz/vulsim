# 泺源 VUL 工具链源码索引

## 工程解析与生成调用链

1. [src/vulcpp/convert.hpp](src/vulcpp/convert.hpp) 的 `convertProject` 将文本工程转换为 [src/vulir/model.hpp](src/vulir/model.hpp) 定义的未求值声明树。[src/vulir/operations.hpp](src/vulir/operations.hpp) 的 `vulir::Project` 持有工程并提供编辑和查询接口。
2. [src/vulir/project.cpp](src/vulir/project.cpp) 的 `elaborate` 通过 [src/elaboration/session.cpp](src/elaboration/session.cpp) 的 `BuildSession` 解析来源，经 [src/vulir/bind.cpp](src/vulir/bind.cpp) 的 `bindModule` 调用 [src/types/specialize.cpp](src/types/specialize.cpp) 绑定实参和类型。[src/component/generator_provider.cpp](src/component/generator_provider.cpp) 根据冻结的接口和目标选择实现。
3. [src/module/instantiate.cpp](src/module/instantiate.cpp) 的 `instantiateModule` 静态化实例。[src/instance_graph.cpp](src/instance_graph.cpp) 展开连接，[src/validate.cpp](src/validate.cpp) 的 `validateStaticProject` 校验符号和连接，[src/module/scheduling.cpp](src/module/scheduling.cpp) 的 `setupUpdateSequence` 划分时钟域并安排更新。分析、校验和生成共用 [src/port_shape.cpp](src/port_shape.cpp) 的事务形状规则。
4. [src/vulir/generation.cpp](src/vulir/generation.cpp) 的 `prepare` 和 [src/vulir/staticizer/candidate.cpp](src/vulir/staticizer/candidate.cpp) 的 `captureStatic` 共用 [src/vulir/static/capture_records.cpp](src/vulir/static/capture_records.cpp)，捕获执行记录与输入字节。[src/vulir/static/model.hpp](src/vulir/static/model.hpp) 定义只读的 `StaticProject`。
5. [src/vulir/static/emit.cpp](src/vulir/static/emit.cpp) 的 `assemble` 从只读表恢复每次生成所需的状态，供直接生成与离线重放共用。[src/vulir/static/emit_sim.cpp](src/vulir/static/emit_sim.cpp) 和 [src/vulir/static/emit_rtl.cpp](src/vulir/static/emit_rtl.cpp) 分别调用 [src/simgen/emit.cpp](src/simgen/emit.cpp) 的 `emitSim` 和 [src/rtlgen/emit.cpp](src/rtlgen/emit.cpp) 的 `emitRtl`。

## 工程工具与共享接口

| 源文件 | 主要函数与职责 |
| --- | --- |
| [tools/vulcpp2ir.cpp](tools/vulcpp2ir.cpp) | `parse` 读取参数，`report` 输出诊断。检查转换结果后原子写出，`exportBinding` 为包单元计算摘要并导出绑定。 |
| [tools/draft_host.hpp](tools/draft_host.hpp)、[tools/draft_host.cpp](tools/draft_host.cpp) | `parseCommand` 解析参数，`DraftHost` 装入声明和依赖，`options` 生成目标选项。 |
| [tools/vulir2static.cpp](tools/vulir2static.cpp) | 通过 `DraftHost` 取得修订，调用 `captureStatic` 校验候选并交给 `saveStatic` 保存。 |
| [tools/build_host.hpp](tools/build_host.hpp)、[tools/build_host.cpp](tools/build_host.cpp) | `Session` 向 `DraftHost` 注入工程与包文本读取器，组织生成和快照导出。`replay` 重放构建快照，`buildStatic` 消费静态快照。 |
| [tools/vulbuild.cpp](tools/vulbuild.cpp)、[tools/vulserver.cpp](tools/vulserver.cpp) | 命令行和本地服务共用 `Session` 处理生成与导出请求。 |
| [tools/config_dir.hpp](tools/config_dir.hpp)、[tools/output_dir.hpp](tools/output_dir.hpp) | `configDirectory` 解析配置目录，`prepareOutputDirectory` 检查并准备输出目录。 |
| [src/vulir/identifiers.cpp](src/vulir/identifiers.cpp) | `validId` 与 `validName` 分别校验节点标识和名称。 |
| [src/vulir/static/reader.hpp](src/vulir/static/reader.hpp) | 声明 `StaticSnapshot`、`loadStatic` 和 `saveStatic`，读端验证快照及输入摘要。 |
| [src/vulir/static.hpp](src/vulir/static.hpp)、[src/vulir/static/dispatch.cpp](src/vulir/static/dispatch.cpp) | `emitStatic` 按封存的目标分派 `emitStaticSim` 和 `emitStaticRtl`。 |
| [src/vulir/static_capture.hpp](src/vulir/static_capture.hpp) | 声明 `freezeStatic`，串联捕获、保存、读回、标识核对和试生成。 |
| [src/cxx_compiler.hpp](src/cxx_compiler.hpp) | `cxxCompiler` 为 [tools/vulcomp-core.cpp](tools/vulcomp-core.cpp) 的模型检查和 [src/vulir/static/driver_headers.cpp](src/vulir/static/driver_headers.cpp) 的驱动预处理解析编译器路径。`cxxCompilerScript` 为仿真和 Verilator 驱动生成相同的选择逻辑。 |
| [src/driver_validation.cpp](src/driver_validation.cpp) | `validateRtlDriver` 检查 RTL 驱动与工程、目标选项是否匹配。 |
| [src/emission/headers.cpp](src/emission/headers.cpp)、[src/emission/ports.cpp](src/emission/ports.cpp)、[src/emission/clocks.cpp](src/emission/clocks.cpp) | 为仿真与 RTL 驱动生成共享的类型声明、事务接口和时钟掩码。 |
| [src/bundle_cpp.hpp](src/bundle_cpp.hpp)、[src/bundle_cpp.cpp](src/bundle_cpp.cpp) | `genStaticBundle` 为静态分析和两个后端生成 C++ 类型声明。 |

## [src/apiinline/apiinline.cpp](src/apiinline/apiinline.cpp)

**文件功能**：串联各类 API inline pass，将模块逻辑代码中的 VUL API 调用替换为端口读写代码。

**主要函数**
- `inlineAPIs(...)`：依次执行 Register、集合与调度组件、ASYNC 端口方法、Queue、Memory、Request 的 API inline，生成文件级 helper 函数并仅在用户逻辑中替换 API 调用点，同时保留调试行号映射。
- 每次 `inlineAPIs` 创建一个 `InlineTokenCache`。寄存器、集合、队列、存储、请求和模板调用规范化共享当前版本的源码及 Token。
- `inlineCollectionAPIs(...)` 复用同一份词法分析结果处理 SET、MAP、LINKEDLIST、PRIORITYQUEUE、PRIORITYMAP 和 IDPOOL 调用，仅替换对象和方法名，保留端口模板实参、嵌套调用参数与调试映射。

## [src/apiinline/apiinline.hpp](src/apiinline/apiinline.hpp)

**文件功能**：声明 API inline 总入口和 `keyHashHelper`、`mapHelpers`、`linkedListHelpers`、`priorityQueueHelpers`、`idPoolHelpers`。

**主要函数和类型**
- `inlineAPIs(...)`：对逻辑 HLS 代码执行所有已支持 API 的 inline 替换。

## [src/apiinline/bram.cpp](src/apiinline/bram.cpp)

**文件功能**：实现 BRAM 和 ROM API 调用到 HLS 端口读写的 inline 替换。

**主要函数**
- `inlineMemoryAPIs(...)`：扫描逻辑代码中的 BRAM 和 ROM 对象调用并替换为端口操作。
- `unpackHelper(...)`：生成将 packed `Int<N>` 还原为内存数据类型的文件级 helper 函数。
- `memoryPortHelpers(...)`：生成 BRAM 和 ROM 请求、读数据和写数据的文件级函数模板，直接访问全局端口，并将端口号保留为编译期非类型模板参数。
- `emitPack(...)`：生成将内存写入值打包为 `Int<N>` 的代码。
- `bram1rwReqBlock(...)`：生成 1RW BRAM 请求端口赋值代码块。
- `bramWriteBlock(...)`：生成多端口 BRAM 写请求代码块。
- `readReqBlock(...)`：生成 BRAM 和 ROM 读请求代码块。
- `readDataExpr(...)`：生成 BRAM 和 ROM 读返回值表达式。

## [src/apiinline/bram.hpp](src/apiinline/bram.hpp)

**文件功能**：声明 BRAM 和 ROM API inline 接口。

**主要函数**
- `inlineMemoryAPIs(...)`：对内存相关 API 调用执行端口化替换。

## [src/apiinline/linked_list.cpp](src/apiinline/linked_list.cpp)

**文件功能**：`linkedListHelpers` 生成两端的同步请求、结果和状态查询函数。头尾端口按方向合并为数组，模板约束检查每端的端口范围，关闭的端口组不生成接口。

## [src/apiinline/map.cpp](src/apiinline/map.cpp)

**文件功能**：`keyHashHelper` 为组相联表和优先级组件生成类型化的输入哈希函数。`mapHelpers` 检查读写端口范围，生成键值打包、读写请求和结果解包代码。

## [src/apiinline/schedulers.cpp](src/apiinline/schedulers.cpp)

**文件功能**：生成优先级组件和编号池的端口操作，约束端口号的模板实参。

- `priorityQueueHelpers` 生成排序键计算、读写请求和原始键解包代码。仅 PRIORITYMAP 提供附带值接口。
- `idPoolHelpers` 生成分配、归还与空闲计数接口。

## [src/apiinline/queue.cpp](src/apiinline/queue.cpp)

**文件功能**：实现 Queue 和 QueueMP API 调用到 HLS 端口读写的 inline 替换。

**主要函数**
- `inlineQueueAPIs(...)`：扫描并替换队列 API 调用。
- `unpackValueHelper(...)`：生成队列出队 packed 数据到原类型的文件级解包 helper。
- `emitPackValue(...)`：生成队列入队值到 packed 数据的打包代码。
- `enqNextBlock(...)`：生成 `enqnext` 对入队端口的赋值代码。
- `frontExpr(...)`：生成 `front` 读取表达式。
- `frontAssignBlock(...)`：将多出队 `front()` 的整数组赋值改写为逐元素赋值。
- `frontHelper(...)`：生成队列 `front` 返回值的文件级 helper。
- `queuePortHelpers(...)`：生成 ready、valid、enq、deq 和 clear 的文件级 helper，直接访问新 ABI 的全局端口变量；多端口计数按 RTL 原生位宽读取后扩展为 API 的 `uint32_t`。
- `deqNextBlock(...)`：生成 `deqnext` 对出队 ready 端口的赋值代码。

## [src/apiinline/queue.hpp](src/apiinline/queue.hpp)

**文件功能**：声明 Queue API inline 接口。

**主要函数**
- `inlineQueueAPIs(...)`：对队列相关 API 调用执行端口化替换。

## [src/apiinline/register.cpp](src/apiinline/register.cpp)

**文件功能**：实现 Register API 调用到 HLS 端口读写的 inline 替换。流水线输入只生成写接口，输出只生成读接口，拒绝访问另一侧及额外控制接口。

**主要函数**
- `inlineRegisterAPIs(...)`：扫描并替换寄存器读写 API。
- `readRegisterHelper(...)`：生成从寄存器 packed 读端口还原原类型的文件级 helper。
- `registerWriteHelper(...)`：生成寄存器 `setnext` 文件级函数模板，保持 `value` 等 API 语义参数名、直接访问全局写端口，并保留编译期写端口模板参数。
- `registerControlHelpers(...)`：生成寄存器 `holdnext` 和 `resetnext` 文件级 helper。
- `writeRegisterBlock(...)`：生成 `setnext` 写使能和写数据端口赋值代码。
- `controlRegisterBlock(...)`：生成 `holdnext` 和 `resetnext` 控制端口赋值代码。
- `inlineRegisterReadsInExpr(...)`：在表达式内部替换寄存器读操作。

## [src/apiinline/register.hpp](src/apiinline/register.hpp)

**文件功能**：声明 Register API inline 接口。

**主要函数**
- `inlineRegisterAPIs(...)`：对寄存器相关 API 调用执行端口化替换。

## [src/apiinline/register_usage_check.hpp](src/apiinline/register_usage_check.hpp)

**文件功能**：`checkRegisterAPIUsage` 检查寄存器 API 调用，按寄存器汇总使用情况。

## [src/apiinline/request.cpp](src/apiinline/request.cpp)

**文件功能**：实现 Request 和 Service API 调用到握手端口和参数端口的 inline 替换。

**主要函数**
- 文件内的 `parseRequestCall(...)` 在共用解析结果上调用 `splitTopLevelArgs`，拆出各个实参。
- `inlineRequestAPIs(...)`：扫描并替换普通 request 和 service 调用。
- `inlinePipelineRequests(...)`：替换静态分析记录的调用前缀，保留原始实参中的嵌套请求。开启顺序检查时，生成的 helper 通过引用更新同一笔输入上一次调用的级数。
- `emitRequestBody(...)`：生成一次请求调用的 valid、参数和返回值端口操作。
- `requestHelperDef(...)`：为握手与非握手请求统一生成文件级 helper，直接访问全局请求端口；arrayed Request 的槽位保持为编译期非类型模板参数。
- `requestReadyPrelude(...)`：生成直接作为 if 条件的请求调用预处理代码。
- `requestCallExpr(...)`：生成请求调用表达式或 helper 调用表达式。

## [src/apiinline/request.hpp](src/apiinline/request.hpp)

**文件功能**：声明 Request 和 Service API inline 接口。

**主要函数**
- `inlineRequestAPIs(...)`：对请求和服务相关 API 调用执行端口化替换。
- `inlinePipelineRequests(...)` 声明流水线专用的调用替换接口。

## [src/apiinline/utils.cpp](src/apiinline/utils.cpp) 和 [src/apiinline/render.cpp](src/apiinline/render.cpp)

**文件功能**：[src/apiinline/utils.cpp](src/apiinline/utils.cpp) 共享文本处理、Clang 词法分析和调试映射工具。[src/apiinline/render.cpp](src/apiinline/render.cpp) 为 RTL 后端处理位段表达式、字段打包与解包、默认值和模板 lambda 改写。

**主要函数**
- `parseRequestCall(...)` 在 [src/apiinline/utils.hpp](src/apiinline/utils.hpp) 声明，解析请求模板下标和实参起止位置，供中间层流水线分析与 RTL 内联共用。
- `joinLines(...)`：将代码行拼接为完整源码字符串。
- `splitLinesKeepEnds(...)`：按行拆分源码并保留换行符。
- `uintExtractExpr(...)`：生成 `Int<N>` 的 `at` 位段访问表达式。
- `castToLvalueTypeExpr(...)`：生成旧式按目标左值类型转换的表达式。
- `packedSlice`、`packPort` 生成 SET、MAP、LINKEDLIST、PRIORITYQUEUE 和 PRIORITYMAP 共用的位段访问与按端口打包逻辑。
- `packFlatFieldValueExpr(...)`：根据 `FlatField` 生成结构体字段打包到 `Int<N>` 的表达式。
- `unpackFlatFieldValueExpr(...)`：根据 `FlatField` 生成 packed 位段还原为结构体成员的表达式。
- `flatFieldValueExpr(...)`：将展平字段名映射为相对某个根对象的访问表达式。
- `enumDefaultValueExpr(...)`：计算 enum 类型的默认初始成员表达式。
- `defaultValueExprForType(...)`：生成类型默认值表达式。
- `findMatching(...)`：在 token 序列中查找匹配括号位置。
- `splitTopLevelArgRanges(...)` 按顶层逗号切分 `TokenRange`。寄存器实参和嵌套数组下标直接引用原 Token 区间，`splitTopLevelArgs(...)` 为需要文本的调用者提取字符串。
- `tokenizeWithLibclang(...)` 在没有 AST 访问回调时调用 `lexTokens`，用 Clang 的 C++20 原始词法器读取注释、字面量和标识符，保留字节偏移。传入回调时创建翻译单元，供流水线条件求值等语义分析使用。
- `InlineTokenCache::get` 逐段核对源码字节，分行变化不影响命中。改写后首次读取会重新分词并替换旧版本。引用和区间只在当前版本有效。
- `applyReplacementsWithDebug` 稳定排序替换项，按输出行维护映射。同一插入点的各组辅助函数可通过 `Replacement::origin` 分别指定资源声明位置。
- `normalizeTemplateLambdaCalls(...)`：识别生成的泛型 lambda，并将其 显式模板调用规范为 C++20 的 `template operator()` 语法。

## [src/apiinline/utils.hpp](src/apiinline/utils.hpp)

**文件功能**：声明 API inline 共用数据结构和工具函数。

**主要函数和类型**
- `TokenInfo` 保存文本、类型及源码起止字节偏移。`TokenRange` 是只读区间，`InlineTokenCache::Snapshot` 持有整段源码及对应的 Token。
- `Replacement`：描述一次源码替换的起止位置和替换文本。
- `InlineCode`：保存 inline 后代码行及其 debug 映射。
- `tokenizeWithLibclang(...)` 声明词法分析入口及可选的 AST 访问回调。

## [src/apiinline/render.hpp](src/apiinline/render.hpp)

- `packFlatFieldValueExpr(...)`：声明字段打包表达式生成函数。
- `unpackFlatFieldValueExpr(...)`：声明字段解包表达式生成函数。
- `normalizeTemplateLambdaCalls(...)`：声明生成泛型 lambda 调用语法的规范化入口。

## [src/breakpoint.hpp](src/breakpoint.hpp)

**文件功能**：解析断点表达式并将其转换为 trace 系统可使用的位串比较条件。

**主要函数和类型**
- `VulBreakConditionSpec`：表示一个断点条件中的信号、期望位串和显示值。
- `VulBreakPointSpec`：表示一个完整断点表达式及其条件列表。
- `collectBreakTargets(...)`：用精确实例路径查找已追踪信号及运行时名称，保留字段类型和有符号信息。
- `parseBreakExpression(...)`：解析单条断点表达式。
- `parseBreakSpecs(...)`：解析命令行或文件中的断点配置。
- `breakpointParseLiteralToBits(...)`：将断点字面量转换为固定宽度二进制字符串。`breakpointValue` 处理有符号范围与补码。

## [src/bundlelib.cpp](src/bundlelib.cpp) 和 [src/types/bundle_declarations.cpp](src/types/bundle_declarations.cpp)

**文件功能**：对 VULIR 的 struct、enum、alias 节点求值并展平。

**主要函数**
- 结构体成员的文本解析位于 [src/vulcpp/ir_fields.cpp](src/vulcpp/ir_fields.cpp)，[src/types/bundle_declarations.cpp](src/types/bundle_declarations.cpp) 实现签名解析和声明静态化，读取有序的 VULIR 成员列表。
- `parseTypeSignature(...)`：解析类型签名并识别 `Int<N>`。
- `staticalizeBundle(...)` 直接读取节点中的成员、维度和枚举值，生成静态类型定义。
- `mergeStaticBundleLibs(...)`：合并全局和局部 bundle 库。
- `get_basic_width(...)`：计算基础类型位宽。
- `flatten_member(...)`：递归展平成 packed 字段列表。
- `flatten_bundle(...)`：将 struct、alias 或 enum 展平成 `FlatField` 列表；标量与嵌套枚举统一按实际显式和隐式成员值计算位宽，至少一位以表示零。

## [src/bundlelib.h](src/bundlelib.h)

**文件功能**：定义 VUL 类型系统中 bundle、成员、enum 和展平字段的数据结构。

**主要函数和类型**
- `VulStaticTypeSignature`：表示静态类型签名及 `Int<N>` 位宽。
- `VulStaticBundle`：表示静态 struct、enum 或 alias 定义。
- `FlatField`：表示展平后的字段路径、位宽、offset、有符号标志、fixint 标志和 enum 类型名。
- `flatten_type_signature(...)`：按类型签名生成展平字段列表。
- `flatten_bundle(...)`：声明 bundle 展平入口。
- `flatten_member(...)`：声明成员展平入口。

## [src/configexpr.cpp](src/configexpr.cpp)

**文件功能**：实现配置表达式的词法分析、语法分析和求值。

**主要函数**
- `tokenizeConfigValueExpression(...)`：将配置表达式拆成 token，识别整数与布尔字面量。
- `parseConfigValueExpression(...)`：将 token 序列解析为 AST。
- `evaluateConfigValueExpression(...)`：计算配置表达式 AST 的整数值。

## [src/configexpr.hpp](src/configexpr.hpp)

**文件功能**：声明配置表达式解析器的数据结构和接口。

**主要函数和类型**
- `Token`：表示配置表达式 token。
- `ASTNode`：表示配置表达式 AST 节点。
- `tokenizeConfigValueExpression(...)`：声明配置表达式词法分析入口。
- `parseConfigValueExpression(...)`：声明配置表达式语法分析入口。
- `evaluateConfigValueExpression(...)`：声明配置表达式求值入口。

## [src/configlib.cpp](src/configlib.cpp)

**文件功能**：使用已绑定的配置值计算常量表达式。

**主要函数**
- `calculateConstexprValue(...)`：在给定配置库下计算常量表达式值。

## [src/configlib.h](src/configlib.h)

**文件功能**：定义静态配置表和求值接口。未绑定的配置保存在 VULIR 节点中。

**主要函数和类型**
- `VulStaticConfigLib`：表示静态配置名到整数值的映射。
- `calculateConstexprValue(...)`：声明配置表达式求值入口。

## [src/cppparse.hpp](src/cppparse.hpp)

**文件功能**：声明轻量 C++ 和宏源码解析工具。

**主要函数和类型**
- `LinePosition`：表示源码行列位置。
- `MatchMacroResult`：表示一次宏匹配结果。
- `BlockResult`：表示括号代码块范围。
- `MacroEntry`：表示解析出的宏调用条目，`arg_pos` 保存各参数起始位置，用于定位嵌套端点诊断。
- `parseMacroFragment(...)`：声明无分号宏片段解析入口。
- `findAllMacroEntries(...)`：声明宏扫描入口。

## 源码行处理与宏扫描

[src/cppparse/source.hpp](src/cppparse/source.hpp) 声明前端与 Core 共享的文件行处理工具，`TrimResult` 保存去注释后的代码和行号映射。[src/cppparse.hpp](src/cppparse.hpp) 中的宏条目和扫描器由文本前端使用。

| 实现文件 | 主要函数与职责 |
|---|---|
| [src/cppparse/source.cpp](src/cppparse/source.cpp) | `readFileLines` 和 `stripComments` 保留从零开始的原始行号映射。块注释用空格占位以保留词法边界和字节列。 |
| [src/cppparse/scanning.cpp](src/cppparse/scanning.cpp) | `findNext`、`findNextBraceBlock`、`matchMacros`、`codeblockContainsFunctionCall`；轻量扫描。 |
| [src/cppparse/macro_entries.cpp](src/cppparse/macro_entries.cpp) | `findAllMacroEntries`、`findAllMacroEntriesPreservingLinePositions`、`parseMacroFragment`；解析无分号的流水线嵌套端点，处理嵌套参数、字面量、数字分隔符及宏体位置，词法辅助留在匿名命名空间。 |

## [src/debugmap.hpp](src/debugmap.hpp)

**文件功能**：维护生成代码行到原始代码位置的调试映射。

**主要函数**
- `vulDebugAppendLine(...)`：追加一行代码及其 debug 位置。
- `vulDebugAppendLines(...)`：批量追加代码及 debug 位置。
- `vulDebugBuildGeneratedMap(...)`：构建最终行号映射。
- `vulDebugNormalize(...)`：规整代码行和 debug 映射长度。
- `vulDebugSplitLines` 将多行片段拆为实际输出行并同步复制源位置，使 C++ 行号和 RTL 嵌入偏移一致。
- `vulDebugWriteMapToFile(...)`：写出 debug map 文件。

## [src/errormsg.cpp](src/errormsg.cpp)

- `getGlobalErrorContextStack()` 返回当前线程的错误上下文栈。
- `VulErrorContextGuard` 在构造时压栈，析构时出栈。
- `VulException` 在构造时复制当前上下文并调用 `buildWhat` 格式化错误。

## [src/errormsg.hpp](src/errormsg.hpp)

**文件功能**：定义错误对象、异常类型和 RAII 错误上下文工具。

**主要函数和类型**
- `ErrorMsg`：保存错误码和错误消息。
- `VulException`：携带上下文栈的运行时异常。
- `VulErrorContextGuard`：进入作用域时压入错误上下文，离开时弹出。
- `EStr(...)`：构造 `ErrorMsg`。

## [src/instance_graph.cpp](src/instance_graph.cpp) 和 [src/instance_graph.h](src/instance_graph.h)

展开具体实例和事务端点。后端分组接口见 [src/emission/groups.hpp](src/emission/groups.hpp)，实现见 [src/emission_groups.cpp](src/emission_groups.cpp)。

- `materializeConcreteConnections(...)`：绑定源坐标并通过 `evaluateIndex` 求值目标索引，展开多维边界通配与子事务维度到扁平事务索引，落实隐式子服务 REQUEST 的完整形状；分析、验证和两种生成器使用相同连接结果。
- `groupModuleDefinitions(...)` 核对先序编号，按规范路径和已验证的 `variant` 分组。变体由 [src/vulir/static/tree.cpp](src/vulir/static/tree.cpp) 确定，校验见 [src/vulir/static/topology.cpp](src/vulir/static/topology.cpp)。
- [src/concrete_children.cpp](src/concrete_children.cpp) 的 `ConcreteChildIndex` 按具体实例名索引直接子节点，供连接展开、校验、调度与 RTL 布线共用。
- `materializeLocalConnections(...)`：只展开当前模块的连接和子服务端口，记录由子请求驱动的本地端口。构造仿真顶层时仅需处理新增的连接。

## 模块数据模型

[src/module.h](src/module.h) 保留聚合入口。主项目内部按用途包含下表中的头文件，模块签名、实例路径等非模板实现独立编译。

| 头文件及实现 | 主要类型与职责 |
| --- | --- |
| [src/module/common.hpp](src/module/common.hpp) 和 [src/module/common.cpp](src/module/common.cpp) | 名称、实例与逻辑块编号、`VulDebugLoc`、`VulDebugLine` 和 `VulRegisterRole`。后者还实现连接格式化与比较、时钟复位计数。 |
| [src/module/declaration.hpp](src/module/declaration.hpp) | `VulBoundModule` 仅保存特化后需要实例化的声明和绑定结果。未选分支留在 VULIR 中。`VulTempAsyncPort`、`VulTempAsyncQueue` 保存异步端口和队列别名。 |
| [src/module/transactions.hpp](src/module/transactions.hpp) 和 [src/module/signatures.cpp](src/module/signatures.cpp) | `VulBoundPort` 保留 VULIR 的有序字段。`VulStaticReqServ` 负责静态签名的格式化与匹配。 |
| [src/module/connections.hpp](src/module/connections.hpp) | `VulConnIndexExpr` 保存索引表达式，`VulReqServConnection` 记录两端实例、端口及下标。 |
| [src/module/resources.hpp](src/module/resources.hpp) | 具体寄存器、连线、BRAM、ROM、队列、链表、组相联表、优先队列和编号池。`VulStaticKeyed` 保存展平字段，`VulStaticPriorityQueue::storeKey` 判断是否保留原始键。`VulAsyncPort`、`VulAsyncRoute` 记录异步端口和转接关系。 |
| [src/module/schedule.hpp](src/module/schedule.hpp) | `VulLogicBlock`、`VulTickBlock`、`VulClockPlan`、`VulQueueClocks`、`ServiceCallback` 和调度入口 `setupUpdateSequence`。 |
| [src/module/instance.hpp](src/module/instance.hpp) 和 [src/module/instance.cpp](src/module/instance.cpp) | `VulStaticModuleInstance` 保存层次、参数变体和物理实例编号、定义、具体连接、静态资源及更新顺序。包选型只保存在分析工程中。`concreteInstanceName` 区分多维坐标与名称中的下标后缀。[src/vulir/static/names.hpp](src/vulir/static/names.hpp) 统一定义名、`__v` 后缀和驱动可见路径。[src/emission/names.hpp](src/emission/names.hpp) 和 [src/emission/names.cpp](src/emission/names.cpp) 提供具体类名及仿真和 RTL 输出路径。 |
| [src/module/harness.hpp](src/module/harness.hpp) | `VulStaticTestHarnessModule` 保存测试台声明与实现。 |
| [src/module/instantiate.hpp](src/module/instantiate.hpp) | 声明 `bindChildAsyncFacts` 和 `instantiateModule`。 |
| [src/module/call_analysis.hpp](src/module/call_analysis.hpp) | 声明静态调用分析所用的源码拼接、编译期分支过滤和调用索引提取接口。 |

- 工程通过 `top_module_instance` 和可选的 `sim_top` 持有根节点。`children` 持有子实例，`parent` 为弱引用。允许根节点时用 `parent` 的 `lock()`，必须存在父节点时用 `requireParent()`。`visitToRoot` 逐层读取祖先。
- 实例保存 `clock_div`、`clock_domain` 和 `clock_phase`。`clockBoundary()` 确定本域更新图边界及全局调度入口，`requestPipelineLastStage` 根据有效调用及写回计算最后等待级，`maxRequestPipelineLatency()` 只统计本时钟域。
- `VulTempPipeline` 保存延迟、端点、函数体、源码位置及 `decomp` 常量表达式。`VulStaticPipeline` 保存求值结果、请求级数、调用与外层返回位置。`VulPipelineCall` 记录调用范围、实参起点、数组下标和具体端口。

## 显式分级流水线 STAGED_PIPELINE

- [src/types/specialize.cpp](src/types/specialize.cpp) 先按 `WHEN` 选择嵌套声明，再展开依赖子实例的类型。[src/elaboration/staged_handlers.cpp](src/elaboration/staged_handlers.cpp) 解析实体端点、级和边界，保留局部 STATE 初值及函数行号。[src/module/staged.hpp](src/module/staged.hpp) 用生产级的 `outputs` 保存相邻边界，允许非相邻边界复用名称。
- [src/elaboration/session.cpp](src/elaboration/session.cpp) 在 `materializeConcreteConnections` 后调用 [src/module/staged.cpp](src/module/staged.cpp) 的 `lowerStagedPipelines`。通过实际子服务端口补齐别名、握手和坐标，绑定字段类型及可见范围。[src/module/staged_analysis.cpp](src/module/staged_analysis.cpp) 复用 [src/bundle_cpp.cpp](src/bundle_cpp.cpp) 的类型声明，用 Clang AST 区分输入、输出、STATE 和控制调用，用 CFG 跟踪推进出口的已定义叶字段、握手响应和状态写端口。
- [src/module/staged_interfaces.cpp](src/module/staged_interfaces.cpp) 剔除静态舍弃分支，转换整线控制与成组推送。[src/module/staged_entry.hpp](src/module/staged_entry.hpp) 沿分支、跳转和循环跟踪入口资格及已执行的推送。`Lowering::stageTick` 从老到年轻生成逐级普通函数和控制连线，生产侧统一写消费级占用，STATE 复用寄存器的复位优先级。两个后端共用这些函数及寄存器，固定延迟 PIPELINE 继续使用原有路径。
- [src/rtlgen/declarations.cpp](src/rtlgen/declarations.cpp) 的 `_procConstAndBundle` 为 RTL 逻辑和复位表达式生成具名的 `int64_t` 配置常量。[src/rtlgen/emit.cpp](src/rtlgen/emit.cpp) 的 `emitModule` 在发布模式下清理临时声明。
- [src/module/scheduling_actions.cpp](src/module/scheduling_actions.cpp) 对含显式级的本地域按动作排序，将具体服务约束投影至调用根。[src/module/scheduling_signals.hpp](src/module/scheduling_signals.hpp)、[src/module/scheduling_signals.cpp](src/module/scheduling_signals.cpp) 单独分析控制和事务组合依赖。[src/simgen/clocks.cpp](src/simgen/clocks.cpp) 依次执行根动作，[src/rtlgen/transactions.cpp](src/rtlgen/transactions.cpp) 按模块内依赖排列服务与各级组合逻辑。
- [src/module/staged_analysis.cpp](src/module/staged_analysis.cpp) 收集阻塞时可达的请求槽。[src/module/scheduling_actions.cpp](src/module/scheduling_actions.cpp) 的 `scheduleActions` 记录动作顺序、连线读写优先级与潜在重复调用。[src/module/stage_sites.hpp](src/module/stage_sites.hpp) 的 `stageStopSites` 分配停顿点编号，[src/simgen/module.cpp](src/simgen/module.cpp) 按追踪计划插入采样，[tools/vul_pipeline_profile.py](tools/vul_pipeline_profile.py) 的 `profile` 按实例统计停顿。
- [src/transaction_journal.hpp](src/transaction_journal.hpp) 统一两个驱动的事务字段键与位宽。[src/simgen/harness.cpp](src/simgen/harness.cpp) 和 [src/rtlgen/verilator.cpp](src/rtlgen/verilator.cpp) 在测试台边界插入记录代码。[vullib/runtime/journal.hpp](vullib/runtime/journal.hpp) 的 `Journal` 处理事务记录、核对与回放，[vullib/vul_test.hpp](vullib/vul_test.hpp) 提供定延迟返回的额度断言。
- [src/apiinline/register.cpp](src/apiinline/register.cpp) 递归处理寄存器数组的下标读取。[src/rtlgen/common.cpp](src/rtlgen/common.cpp) 的 `UserIdentifiers` 为保留字及冲突名称分配 SV 名。[src/rtlgen_rtlzz.cpp](src/rtlgen_rtlzz.cpp) 输出映射，将 RTLzz 错误位置反查到生成前的源码。

## 模块静态化和调度

| 实现文件 | 主要函数与职责 |
|---|---|
| [src/module/instantiate.cpp](src/module/instantiate.cpp) | `instantiateModule` 从 `bindings` 中的 `parameters` 和已绑定常量构造表达式作用域，求值局部类型，编排包括异步队列在内的静态化阶段，拒绝流水线函数及用户代码引用生成器保留的内部存储名称。 |
| [src/module/pipeline.cpp](src/module/pipeline.cpp) | `analyzePipelines` 检查请求声明、驱动归属和转发冲突。`pipelineTokens` 借助 Clang 求值局部编译期条件。`analyzeBody` 识别调用及外层返回，按实参先于外层请求的顺序记录调用，排除编译期舍弃分支后检查重复调用。 |
| [src/module/transactions.cpp](src/module/transactions.cpp) | `staticalizeReqServ` 求值端口维度和字段类型，建立交错 ARG 和 RESP 的位置索引。`staticalizeTransactions` 匹配 Service／QUERY 声明与实现，检查 QUERY 返回类型和实现唯一性，合并声明与实现中的 debug 属性，保留逻辑块编号与 priority。 |
| [src/module/resources.cpp](src/module/resources.cpp) | `staticalizeResources` 求值寄存器、连线、存储组件和流水线的参数。检查容量、组路数、端口数、替换与调度策略，合并链表两端的属性。`keyed` 统一校验 KeyHash 并展平键值字段。检查端点类型、请求引用和级数范围，为无写回流水线推导延迟。按实例求值 `decomp` 并限制为 0 或 1。 |
| [src/module/async.cpp](src/module/async.cpp) | `staticalizeAsync` 检查分频接口、队列配置、别名独占和只读上下文。`bindAsyncQueues` 按层级传递类型和宽度，检查方向及端口单一绑定。`planClocks` 按上游源、倍率和相位自顶向下分配时钟，自底向上解析终端时钟和必要的 RTL 布线。[src/emission/clocks.cpp](src/emission/clocks.cpp) 的 `testConstants` 生成两类测试台一致的源掩码。 |
| [src/module/children.cpp](src/module/children.cpp) | `staticalizeChildren`；子实例时钟源、分频倍率、相位范围、维度与统一 PARAM 赋值，`PARAM(name)=COORD(dim)` 降低为坐标绑定。 |
| [src/module/connections.cpp](src/module/connections.cpp) | `parseConnIndexExpr` 区分通配符、循环变量和待求值下标。`staticalizeConnections` 解析连接索引并检查源侧循环变量绑定，保留目的侧完整表达式供展开时求值，处理通配边界连接与子接口引出；QUERY 支持多通配，记录返回值外层形状与逐实例槽位。 |
| [src/module/call_analysis.cpp](src/module/call_analysis.cpp) | `joinCode` 保留源码行映射。`activeConstexprCode` 在源码不含 `constexpr` 时直接返回，否则按区间搜索并屏蔽舍弃分支。`TransactionText` 一次屏蔽字面量，`indices` 按端口名查找调用，`lineIndex` 提供诊断行号。 |
| [src/module/scheduling_stages.hpp](src/module/scheduling_stages.hpp) | 定义各阶段传递的 `Domain`、`CallGraph`、`TickCallers`、`OrderGraph` 和 `LocalOrders`。逻辑块编号的高 32 位为实例 ID，低 32 位为 0 表示 Tick，其余为服务槽位。 |
| [src/module/scheduling.cpp](src/module/scheduling.cpp) | `setupUpdateSequence` 分时钟域调用 `setupLocalSequence`。`indexDomain` 广度优先收集本域实例和独立时钟边界，索引端口、别名与服务。`Domain::resolve` 沿转发连接按声明顺序展开广播目标。 |
| [src/module/scheduling_calls.cpp](src/module/scheduling_calls.cpp) | `buildCallGraph` 在单次时钟域分析中使用 `CallCache`，按模块特化和 Tick 序号或服务名与槽号复用 `findCalls` 得到的调用位置、行号和坐标表达式。`scanCalls` 在每个物理实例上重新绑定端口、别名与连接，外部实现读取声明的调用关系。`analyzeCalls` 检查调用环、重复调用及多更新源，按调用顺序排列测试台回调，返回各服务的 Tick 调用者。流水线请求单独检查，不产生 Tick 优先级约束。 |
| [src/module/scheduling_order.cpp](src/module/scheduling_order.cpp) | `priorityEdges` 根据服务优先级和 Tick 调用者生成约束。`projectEdges` 将约束投影到最近公共祖先。`sortUpdates` 对本地 Tick 和继承时钟的直接子实例做拓扑排序，每次选当前就绪的最小实例 ID，成环时报告实例和调用关系。 |
| [src/module/detail.hpp](src/module/detail.hpp) | `vulmodule::detail::InstantiationContext` 与内部阶段声明，含异步端口静态化和具体子实例解析。共享目标实例、临时模块、配置／类型库和逻辑块编号。 |

[src/instance_graph.cpp](src/instance_graph.cpp) 的 `materializeConcreteConnections` 展开具体连接，事务调用维度规则复用 [src/port_shape.cpp](src/port_shape.cpp)。

## [src/port_shape.cpp](src/port_shape.cpp) 和 [src/port_shape.h](src/port_shape.h)

**文件功能**：共享多维事务形状与调用降低规则。

- `portCoordinates(...)`、`portSubscript(...)` 和 `portIndexExpression(...)`：按最后一维变化最快转换坐标、参数访问和扁平编号。
- `portArrayType(...)` 构造嵌套数组类型。[src/emission/ports.hpp](src/emission/ports.hpp) 和 [src/emission/ports.cpp](src/emission/ports.cpp) 的 `portRequestFacade(...)` 构造显式坐标和批量 REQUEST 接口。仿真引出的子服务通过 `runtimeBulkBody` 和 `portRuntimeSubscript` 按扁平槽号循环访问多维参数。批量 ARG 取值副本、RESP 保持引用，握手返回逐端口结果。
- `portCallSlots(...)`：静态校验调用坐标或展开全部调用端点。
- `lowerPortIndexDims(...)`：将 Service 的 `IDX_DIM` 降低为一致的坐标常量表达式。

## 泛型绑定与组件展开

- [src/types/argument_expressions.hpp](src/types/argument_expressions.hpp) 保存尚未求值的命令行实参。[src/types/binding.hpp](src/types/binding.hpp) 定义分类实参、参数声明、绑定上下文、已绑定的类型和导出值。[src/types/specialize.hpp](src/types/specialize.hpp)、[src/types/specialize.cpp](src/types/specialize.cpp) 处理模块别名、默认值依赖、条件声明、约束、类型标识符替换与对子实例导出的引用。测试台和命令行共用求值器，保留数值与布尔类型。
- [src/types/array_aliases.hpp](src/types/array_aliases.hpp) 的 `ArrayAliases` 根据元素类型和维度选择数组别名。[src/types/canonicalize_ports.cpp](src/types/canonicalize_ports.cpp) 的 `canonicalizePorts` 统一事务字段、查询返回值和异步接口中的类型名。
- [src/types/layout.hpp](src/types/layout.hpp)、[src/types/layout.cpp](src/types/layout.cpp) 复用静态类型库计算有符号性、数组维度、字段位移与传递类型表。
- [src/elaboration/session.hpp](src/elaboration/session.hpp)、[src/elaboration/session.cpp](src/elaboration/session.cpp) 的 `BuildSession` 由 VULIR 工程展开与作者工具共用。按来源和实参缓存声明，结合 ASYNC 事实冻结接口，选择实现，展开具体实例并收集资源、解析清单和统计。仅对指定公开包应用测试实参覆盖，逐实例记录路径、包摘要和绑定结果。
- [src/elaboration/definition.hpp](src/elaboration/definition.hpp) 转引 [src/module/definition.hpp](src/module/definition.hpp)。`Definition` 保存 `SpecId`、`DefinitionId`、实现种类、外部符号及调用关系。[src/elaboration/spec.cpp](src/elaboration/spec.cpp) 生成规范化接口、参数 schema、类型表和行为契约。
- [src/elaboration/external.cpp](src/elaboration/external.cpp) 校验调用摘要和外部符号，生成 C++ 模型的静态适配代码。[src/elaboration/dependencies.cpp](src/elaboration/dependencies.cpp) 沿连接、模型摘要和原生调用查找组合环。[src/elaboration/sv.cpp](src/elaboration/sv.cpp) 计算物理端口，用实际接线和 Verilator 核对 SV 声明。
- [src/component/generator.hpp](src/component/generator.hpp)、[src/component/generator.cpp](src/component/generator.cpp) 管理 `describe` 和 `generate` 任务、授权、含 SDK 两个 Python 源文件摘要的缓存键与验证后发布。[src/component/generator_detail.hpp](src/component/generator_detail.hpp)、[src/component/generator_io.cpp](src/component/generator_io.cpp) 实现内容摘要、临时目录、进程和日志管理。[src/component/generator_provider.cpp](src/component/generator_provider.cpp) 负责目标条件求值、规则选择和排除原因。[src/component/generator_model.cpp](src/component/generator_model.cpp) 在复制生成式 C++ 模型时按产物摘要隔离同名模板、辅助单元和宏。
- [tools/component_options.hpp](tools/component_options.hpp) 提供两后端和作者工具的公共选项。[tools/component_debug.hpp](tools/component_debug.hpp) 保存临时源码并重定位调试行号映射。[tools/vulcomp-core.cpp](tools/vulcomp-core.cpp) 调用原生会话并输出 JSON。[tools/vulcomp](tools/vulcomp) 提供命令行、模板、归档和差分流程。[sdk/vulcomp_sdk.py](sdk/vulcomp_sdk.py) 实现 Python 生成器协议。
- [src/elaboration/stub.hpp](src/elaboration/stub.hpp) 和 [src/elaboration/stub.cpp](src/elaboration/stub.cpp) 从尚未特化的公开声明提取接口树。[tools/vulcomp_stub.py](tools/vulcomp_stub.py) 输出 VUL 和 SV 骨架及候选清单。[src/elaboration/sv.cpp](src/elaboration/sv.cpp) 根据冻结接口解析 `port_shapes`。

## 预制件作者工具与 SDK

- [src/component/manifest.cpp](src/component/manifest.cpp) 按内嵌的 `manifestSchema` 检查分层字段、扩展键和拼写。包摘要与发布归档共同使用 [src/component/generator_io.cpp](src/component/generator_io.cpp) 的有序目录清单。
- [src/types/binding_trace.hpp](src/types/binding_trace.hpp) 保存声明和实参来源，[src/elaboration/binding_trace.cpp](src/elaboration/binding_trace.cpp) 输出表达式、依赖、坐标、覆盖前的绑定和位置。[src/elaboration/instance_selector.hpp](src/elaboration/instance_selector.hpp) 解析逻辑路径，[src/module/children.cpp](src/module/children.cpp) 传递稀疏坐标覆盖。
- [src/vulcpp/declaration_args.cpp](src/vulcpp/declaration_args.cpp) 处理声明参数。[src/elaboration/versioning.cpp](src/elaboration/versioning.cpp) 和 [src/elaboration/module_handlers.cpp](src/elaboration/module_handlers.cpp) 校验并继承 SERVICE_IMPL 和 QUERY_IMPL 声明。[src/vulir/harness.cpp](src/vulir/harness.cpp) 在顶层绑定后解析测试端口的 TYPEOF 并核对双方的静态签名。
- [tools/vulcomp](tools/vulcomp) 的 `parse_command`、`dispatch` 和 `pack` 负责参数解析、命令分派和归档。[tools/vulcomp_common.py](tools/vulcomp_common.py) 的 `core` 与 `write_json` 处理原生工具调用和原子写出。[tools/vulcomp_config.py](tools/vulcomp_config.py) 的 `load`、`annotate` 与 `matrix` 实现配置优先级、来源标记、矩阵展开和作业合并。[tools/vulcomp_run.py](tools/vulcomp_run.py) 的 `harness` 生成临时父模块，`build_and_run` 按阶段编译并跨种子复用，`compare` 逐事件比较后端结果并报告差异。
- [tools/vulcomp_new.py](tools/vulcomp_new.py) 提供五类模板和泛型测试台，生成器模板直接返回 `VulModule`。[tools/vulcomp_stub.py](tools/vulcomp_stub.py) 的 `render` 生成 VUL 和 SV 骨架，`state_text` 与 `_merge` 负责基线、差异与三方合并。
- [tools/vulcomp_wizard.py](tools/vulcomp_wizard.py) 的 `wizard` 按需加载 `curses`，编辑草稿并逐文件预览。[tools/vulcomp_new.py](tools/vulcomp_new.py) 的 `preview` 与 `publish` 组织临时包，复用骨架渲染器并在确认后写入。[tools/vulcomp-core.cpp](tools/vulcomp-core.cpp) 按头文件声明顺序检查成员类型和维度，再调用 `BuildSession::stub`。
- [sdk/vulcomp_sdk.py](sdk/vulcomp_sdk.py) 是生成器的 Python 导入入口。它解析 `Spec`、类型布局和事务，实现 `describe`、`generate` 与 `run`，检查 `VulModule` 的继承签名并写出 V1 协议结果，兼容原有 `Module` 的 `emit_*` 接口。
- [sdk/vulcomp_vul.py](sdk/vulcomp_vul.py) 定义 `VulInterface`、公开声明、行为节点、表达式、语句和子模块连接，负责将对象渲染为 VUL。
- [tools/vulcomp_dev.py](tools/vulcomp_dev.py) 的 `dispatch` 分派 `_replay`、`_compat`、`_migrate` 和 `_ide`，处理结果重放、兼容性检查、迁移和编辑器集成。
- [vullib/vul_test.hpp](vullib/vul_test.hpp) 提供确定性输入、无填充编码、握手事件和断言。[src/emission/headers.cpp](src/emission/headers.cpp) 为结构体和枚举生成测试辅助函数，[src/rtlgen/verilator.cpp](src/rtlgen/verilator.cpp) 和仿真驱动共用。[src/simgen/module.cpp](src/simgen/module.cpp) 和 [src/simgen/harness.cpp](src/simgen/harness.cpp) 按物理行输出调试映射。

## 预制件导入与实现选择

**文件功能**：发现和校验预制件目录与 ZIP 包，管理解包目录的生命周期，并复制后端清单中的文件。

- [src/component/package.hpp](src/component/package.hpp) 和 [src/component/package.cpp](src/component/package.cpp) 的 `Imports` 索引已启用的单文件、库目录和 ZIP 清单，按实际路径去重，拒绝库内重名。跨库同名候选保留参数顺序，`Imports::load` 按需警告并加载首个包。
- [src/vulcpp/reader.cpp](src/vulcpp/reader.cpp) 的 `readUnit` 生成模块或独立预制件接口。[src/vulir/bind.cpp](src/vulir/bind.cpp) 的 `bindModule` 处理公开接口预览和实现绑定。
- [src/component/package.cpp](src/component/package.cpp) 的 `readImplementations(...)` 读取单入口或有序候选数组。[src/component/generator_provider.cpp](src/component/generator_provider.cpp) 的 `selectProvider(...)` 按冻结参数和当前目标匹配条件。`Package::selectedFiles(...)` 去重选中文件并合并 SV 编译顺序。
- `Selection::resolveSimulationFile(...)` 在当前实现的文件范围内解析 C++ 头文件和 ROM 数据。[src/simgen/emit.cpp](src/simgen/emit.cpp) 的 `emitSim` 复制仿真依赖并生成编译命令，[src/rtlgen/emit.cpp](src/rtlgen/emit.cpp) 的 `emitRtl` 按具体定义区分外部 SV 与待综合 VUL 并输出文件清单。[src/rtlgen/connections.cpp](src/rtlgen/connections.cpp) 用命中实现的 SV 名称例化模块。

## [src/project.h](src/project.h)

`VulStaticProject` 是上层分析结果。下层仅依赖 [src/emission_project.hpp](src/emission_project.hpp) 的 `VulEmissionProject`，由 [src/vulir/static/emit.cpp](src/vulir/static/emit.cpp) 的 `assemble` 为每次生成单独创建。

**主要类型**
- `VulStaticProject` 保存顶层模块、全局配置、全局 bundle、全局 helper、测试模块和 ZIP 临时目录。`components` 索引全部导入包，`used_components` 按包或生成产物目录保存当前后端合并后的文件清单，`component_lock` 保存解析结果。
- `selections` 以分析实例的 `instance_id` 索引 `Selection`。用 `selection(instance)` 取得所选包和实现。分析 ID 与 Static 的先序编号彼此独立，后端装配的实例不持有选型对象。
- 解析完成后，`top_module_instance` 指向设计顶层。有测试台时，[src/vulir/project.cpp](src/vulir/project.cpp) 额外通过 `sim_top` 持有包含 TestMain 和设计顶层的合成根节点。

## [src/resource_utils.hpp](src/resource_utils.hpp)

**文件功能**：`findShallowestProjectResource` 在工程目录中查找匹配资源，优先选择目录层级最浅的文件。

## [src/rtlgen.h](src/rtlgen.h)

**文件功能**：声明 RTLGen 结果结构和 RTL 生成入口。

**主要函数和类型**
- `RTLGenResult`：保存 skeleton、logic、debug map、资源文件列表及多个流水线编译单元。
- `SignalTrace` 和 `RTLGenResult::signal_traces` 按带作用域的 SV 声明名保存 RTL 行号、关联方式和去重后的源位置。
- `PipelineKind` 区分普通计算流水线和含请求的流水线。`PipelineRTLUnit` 保存独立流水线源码、端口布局、延迟、`decomp` 开关和映射；`reset_source` 和 `reset_top` 用于求值输入初值，`input_valid_name` 和 `output_valid_name` 指定普通流水线的 valid 端口，`port_stages` 记录事务端口在计算图中的固定级数。
- `LogicRTLResult::output_reset_values`：按 OREG 名返回推导复位值，类型为 `map<string, vector<uint64_t>>`，低位 limb 在前，数组按逐元素布局拼接。
- `LogicSubModuleName(...)`：生成逻辑子模块名称。
- `genModuleRTL(...)`：声明唯一的 RTL skeleton 和 APIInline 生成入口。
- `appendLogicRTL(...)`：声明调用 RTLZZ 追加 logic RTL 的入口。
- `genVerilatorTestMainCpp(...)`：声明 Verilator 测试代码生成入口。

## [src/rtl_ports.hpp](src/rtl_ports.hpp) 和 [src/rtl_ports.cpp](src/rtl_ports.cpp)

头文件转引 [src/vulir/static/ports.hpp](src/vulir/static/ports.hpp) 的共享端口约定。`reqservVldPort`、`reqservRdyPort`、`reqservArgPort` 和 `queryPort` 生成端口名，`asyncPortBase`、`asyncPins` 与 `AsyncPin` 定义异步端口的名称、方向和位宽。[src/vulir/static/pins.hpp](src/vulir/static/pins.hpp) 的 `svPins` 据此生成物理引脚表。`isSvTie`、`mappedSvPin` 与 `svInstance` 处理常量绑定位、引脚映射和外部模块例化。

## RTL 与 Verilator 驱动生成

**文件功能**：生成 RTL skeleton、经 API inline 的 HLS logic 和 Verilator 测试桥接。公共入口保留在 [src/rtlgen.h](src/rtlgen.h)。

| 实现文件 | 主要函数与职责 |
|---|---|
| [src/rtlgen/project.cpp](src/rtlgen/project.cpp) | `Project::rtlgen` 选择 RTL 后端，由 [src/vulir/static/emit_rtl.cpp](src/vulir/static/emit_rtl.cpp) 的 `generateRtl` 读取捕获的流水线时序模型。 |
| [src/rtlgen/emit.cpp](src/rtlgen/emit.cpp) | 调用 `validateRtlDriver` 检查测试驱动选项。`emitRtl` 按具体模块生成 RTL，处理外部组件、调试文件、运行库及可选的 Verilator 驱动。 |
| [src/rtlgen/module.cpp](src/rtlgen/module.cpp) | `genModuleRTL`；直接读取静态模块和已展开的连接、编排处理阶段、在逻辑入口前插入异步端口辅助函数、组装输出和调试映射；为每条流水线构造独立 `PipelineRTLUnit`，复制 `decomp` 并复用类型打包布局。输出局部值不初始化，由 RTLZZ 检查完整定义；普通流水线把 valid 端口交给 RTLZZ，含请求时复用 REQUEST 内联和参数打包。 |
| [src/rtlgen/pipeline_requests.cpp](src/rtlgen/pipeline_requests.cpp) | `emitPipelineRequests` 为流水线生成请求端口、级数锚点、有效位移位寄存器及请求使能逻辑。非发布模式下逐次比较同一笔输入的调用级数，在末级检查逆序标志。 |
| [src/rtlgen/declarations.cpp](src/rtlgen/declarations.cpp) | `_procConstAndBundle`、`_procWires`；常量、类型、helper 和 wire。 |
| [src/rtlgen/registers.cpp](src/rtlgen/registers.cpp) | `_procRegisters`；寄存器端口、RTL 实例、零初始化及用户复位块；流水线输入保留仲裁和复位，普通输出复位值由 RTLZZ 报告回填，含请求的输出清零并按末级有效位写回。 |
| [src/rtlgen/transactions.cpp](src/rtlgen/transactions.cpp) | `_procRequests`、`_procServicesAndTicks`、`_procQueries` 生成事务端口、逻辑入口及 priority。发布模式跳过调试 QUERY 的端口和实现。 |
| [src/rtlgen/connections.cpp](src/rtlgen/connections.cpp) | `_procChildrenAndConnection` 按子实例参数选择 RTL 模块，绑定子时钟和异步端口，生成独立线网与 Service／Query 引出。通配 QUERY 逐实例解包到快照数组，发布模式跳过调试 QUERY 的连线和别名。 |
| [src/rtlgen/schedulers.cpp](src/rtlgen/schedulers.cpp) | `_procSchedulers` 为 PRIORITYQUEUE 和 PRIORITYMAP 配置原始键保留、排序位宽与可选值端口，生成编号池实例和连线。 |
| [src/rtlgen/linked_lists.cpp](src/rtlgen/linked_lists.cpp) | `_procLinkedLists` 生成 VulLinkedList 实例、读写请求、返回数据、插入确认、清空和计数端口。 |
| [src/rtlgen/maps.cpp](src/rtlgen/maps.cpp) | `_procMaps` 为四类组相联表生成读写端口数组、逐端口缺省驱动及参数化 VulMap 实例，按哈希宽度和组件类型选择短标签和值存储。 |
| [src/rtlgen/async.cpp](src/rtlgen/async.cpp) | `emitAsyncQueues` 在顶层生成共用分频树，按实际时钟源选择同步或双时钟 FIFO。`emitCaller` 生成计数、掩码重载与数据打包。`bindAsyncChild` 向子树传递所需时钟与有效信号，转接原始读写请求。 |
| [src/rtlgen/queues.cpp](src/rtlgen/queues.cpp) | `_procQueues`；Queue／QueueMP 端口及 RTL 实例，计数输入使用硬件计数位宽。 |
| [src/rtlgen/memories.cpp](src/rtlgen/memories.cpp) | `_procBRAMAndROM` 生成存储器端口和实例。普通模式登记 ROM 资源文件，发布模式由 `emitROMData` 解析初始化数据并生成 SystemVerilog 常量数组。 |
| [src/rtlgen/verilator.cpp](src/rtlgen/verilator.cpp) | `genVerilatorTestMainCpp`；测试绑定、数组事务与复位，按同一边沿掩码同步驱动外部时钟，宽端口按 Verilator 存储布局转换。在 `sim_execute` 期间按具体端口的调用顺序执行 Tick 和同级流水线请求。在同一周期的多次求值间保留握手结果和响应，构造和复位期间不执行回调。 |
| [src/rtlgen/common.hpp](src/rtlgen/common.hpp) 和 [src/rtlgen/common.cpp](src/rtlgen/common.cpp) | `ArgPort`、字段表达式和参数展平。`addArrayPort` 为链表、组相联表、优先队列和编号池生成 HLS 数组、初始化及 RTL 连线，声明在 [src/rtlgen/detail.hpp](src/rtlgen/detail.hpp)。 |
| [src/rtlgen/detail.hpp](src/rtlgen/detail.hpp) | `rtlgen::detail::RTLGenContext`、内部处理阶段；集中持有代码缓冲区、异步端口辅助函数和调试映射。 |

**顺序约束**：先收集事务／连接／资源逻辑并检查 Register API 使用情况，再处理寄存器；API inline 完成后插入寄存器复位计算。文件级全局端口与方向 pragma 的 ABI 保持一致。RTLZZ 接入仍由 [src/rtlgen_rtlzz.cpp](src/rtlgen_rtlzz.cpp) 和 [src/rtlzz_bridge.cpp](src/rtlzz_bridge.cpp) 实现。

## [src/rtlgen_rtlzz.cpp](src/rtlgen_rtlzz.cpp)

**文件功能**：将 RTLGen 生成并经 APIInline 处理的 logic C++ 交给 RTLZZ 转换为 RTL 并追加到 skeleton。

**主要函数**
- `appendLogicRTL(...)`：调用 RTLZZ 生成普通 logic 和各独立流水线 RTL，将流水线嵌入命名 generate 作用域，回填边界输出复位字面量，并汇集报告。每条流水线独立传递 `decomp`，共享只读的 `PipelineTimingConfig`。输入复位探测使用独立的默认配置。仅含流水线的模块也执行此步骤。
- `appendTextAsLines(...)`：将 RTLZZ 输出文本追加为代码行。
- `declaredSignal`、`indexSignals` 和 `finalizeDebug` 在框架及各 RTLzz 编译单元嵌入时合并真实信号名、流水线作用域、端口绑定、生成行和 VUL 源位置。单独标记直接使用点推导和外围流水线声明。
- [src/rtlgen/detail.hpp](src/rtlgen/detail.hpp) 的 `EmissionScope` 给各资源、事务和连接新增的代码片段补上声明位置，保留用户语句与复位体位置。[src/elaboration/context.cpp](src/elaboration/context.cpp)、[src/elaboration/module_handlers.cpp](src/elaboration/module_handlers.cpp) 和 [src/vulir/headers.cpp](src/vulir/headers.cpp) 记录命名声明、连接、tick 与全局辅助代码的位置。[src/module/instantiate.cpp](src/module/instantiate.cpp) 和 [src/module/transactions.cpp](src/module/transactions.cpp) 将这些信息传到静态实例。
- [src/rtlzz_bridge.cpp](src/rtlzz_bridge.cpp) 在调试模式使用 `TextAndStructured`，按编译单元过滤位置，用 `signal_lines`、`binding_lines` 分别记录内部名和外部绑定的 C++ 行号。

## [tools/vulsimgen.cpp](tools/vulsimgen.cpp)

- `runVulSimGen` 解析仿真、追踪和断点选项，调用 `parseVcppStaticProject`，处理报告和输出目录，经 [src/vulir/generation.cpp](src/vulir/generation.cpp) 的 `prepare` 捕获并装配后调用 [src/vulir/static/emit_sim.cpp](src/vulir/static/emit_sim.cpp) 的 `generateSim`。
- [src/simgen/emit.cpp](src/simgen/emit.cpp) 的 `writeBuildScript` 分模式生成编译和链接规则，按编译参数、目标文件和头文件依赖判断增量更新范围。`emitSim` 负责仿真代码、驱动和运行库的输出。

## [tools/vulrtlgen.cpp](tools/vulrtlgen.cpp) 和 [tools/vul-signal-tracer.cpp](tools/vul-signal-tracer.cpp)

- `runVulRTLGen` 解析参数并调用 `parseVcppStaticProject` 展开工程，处理报告和输出目录，经 [src/vulir/generation.cpp](src/vulir/generation.cpp) 的 `prepare` 捕获并装配后调用 [src/vulir/static/emit_rtl.cpp](src/vulir/static/emit_rtl.cpp) 的 `generateRtl`。[src/rtlgen/emit.cpp](src/rtlgen/emit.cpp) 的 `emitRtl` 按具体模块输出信号名、作用域、声明行和源位置的映射。
- [tools/vul-signal-tracer.cpp](tools/vul-signal-tracer.cpp) 的 `parse`、`findSignal`、`resolve` 和 `trace` 处理参数、模块与作用域匹配、源码树重定位和源行展示。

## [src/pipeline_config.hpp](src/pipeline_config.hpp) 和 [src/pipeline_config.cpp](src/pipeline_config.cpp)

`PipelineTimingConfig` 保存配置来源、各操作的系数和时序容差。`loadPipelineConfig` 读取 JSON 延迟模型，检查版本、重复键、操作名与系数，按 `default` 补全未指定的操作。主进程在创建工作进程和清理输出目录之前读取一次。

## [src/rtlzz_bridge.cpp](src/rtlzz_bridge.cpp)

**文件功能**：封装对 RTLZZ 编译接口的调用，并将其进度事件呈现为 stdout 上的单行动态状态。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：读取 logic C++，为 RTLZZ 安装带模块名的进度回调，原地刷新当前阶段和优化轮次，结束或异常时收尾换行，并生成 SystemVerilog 文本。流水线使用所选原生或 CIRCT 后端，内部级数为 `latency−1`。普通计算流水线传递 valid 配置和输入复位值，含请求时传递事务端口的零起始级数。将 `decomp`、JSON 延迟模型和时序容差传入 `rtlzz::CompileOptions`，向调试报告写入未拆分的估算延迟、选用的拆分和各级延迟。

## [src/rtlzz_bridge.hpp](src/rtlzz_bridge.hpp)

**文件功能**：声明 RTLZZ 桥接函数、配置和结果结构。`RTLzzCompileConfig` 汇集编译选项，内含流水线级数、算术拆分开关、初值和端口配置 `RTLzzPipelineConfig`。`RTLzzLogicRTLResult` 包含 RTL、调试报告及输出复位值。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：声明 logic C++ 到 RTL 文本的转换入口。

## [src/simgen.h](src/simgen.h)

**文件功能**：声明仿真代码生成接口和生成结果结构。

**主要函数和类型**
- `StaticModuleCodeHpp`：保存模块声明与实现代码及 debug map。
- `StaticTestHarnessCodeHpp`：保存测试台 声明与实现代码。
- `genStaticModuleCodeHpp(...)`：声明按参数分组的模块仿真代码生成入口。
- `genStaticTestHarnessCodeHpp(...)`：声明测试台 代码生成入口。
- `genStaticTestMainHpp(...)`：声明 main 代码生成入口。

## C++ 仿真代码生成

**文件功能**：生成 C++ 仿真模块、工程头文件和测试台。公共入口与结果结构保留在 [src/simgen.h](src/simgen.h)。

| 实现文件 | 主要函数与职责 |
|---|---|
| [src/simgen/project.cpp](src/simgen/project.cpp) | `Project::simgen` 选择仿真后端，生成包含测试台的工程。 |
| [src/simgen/emit.cpp](src/simgen/emit.cpp) | `emitSim` 使用已解析的追踪和断点计划，按实例生成仿真模块、测试台和编译规则，复制运行库。 |
| [src/emission/common.cpp](src/emission/common.cpp) | `genHeaderPrelude` 生成不依赖系统时间的 C++ 文件头。 |
| [src/simgen/async.cpp](src/simgen/async.cpp) | `emitAsync` 生成队列对象、别名、端点传递和初始化绑定。 |
| [src/simgen/clocks.cpp](src/simgen/clocks.cpp) | `emitClockSchedule` 按时钟分组直接调用顶层及独立调度的子实例。计算和提交共用边沿快照，按两侧有效沿的并集统一提交队列，最后推进相位。 |
| [src/simgen/array.cpp](src/simgen/array.cpp) | `ChildLayout` 按具体类分组，记录每个物理实例在组内的下标。`emitChildStorage` 生成连续对象数组、初始化、复位和提交循环。`emitSchedule` 按已分析的顺序合并连续调度。本地顺序仅包含继承时钟的子实例。所有子实例保留初始化和复位。`indexExpression` 选择常量、等差下标或静态表。 |
| [src/emission/headers.hpp](src/emission/headers.hpp) 和 [src/emission/headers.cpp](src/emission/headers.cpp) | 仿真与 Verilator 驱动共用 `genStaticConfigHeaderCode`、`genStaticBundleHeaderCode`、`genStaticGlobalHelperHeaderCode` 和 `genStaticProjectHeaderCode`。 |
| [src/simgen/module.cpp](src/simgen/module.cpp) | `genStaticModuleCodeHpp` 为每组参数生成一个类，组装声明、实现与局部 Tick 调度。授权测试台直接访问嵌套实例，只在域内存在需要跨级等待的请求流水线时生成调度器。普通流水线用长度为 `latency−1` 的环形缓冲保存各输出和 valid，执行时读最老槽位，提交时覆盖该槽位并推进共享游标。无效输入只更新 valid，复位时计算初值并填满所有槽位。 |
| [src/simgen/pipeline.cpp](src/simgen/pipeline.cpp) | `emitRequestPipeline` 在有效请求均位于第一级且没有延迟写回时直接调用同步函数。未使用和 `if constexpr` 舍弃的请求不占等待级。可能执行的后级调用或延迟 OREG、OVALID 写回使用协程保存输入副本和局部变量，首次挂起时取得时间轮索引。`checkpoints` 生成请求包装函数，两条路径都按值保存 ARG、按引用保存 RESP，先求实参再调用。只有流水线外层的 return 转到写回位置。 |
| [src/simgen/transactions.cpp](src/simgen/transactions.cpp) | `emitTransactions`；Request、Service、Query 包装及边界 Service 转发，阵列内的请求携带运行时对象下标，直接调用父类包装函数。共享子类对应多种父类时用 `std::visit` 选择父类。`ServiceCallGuard` 为模块和 Main 生成按端口检查的每周期调用断言，定义 `NDEBUG` 后省去标记存储和清理。 |
| [src/simgen/resources.cpp](src/simgen/resources.cpp) | `emitResources` 生成状态组件实例、复位代码、周期提交和资源清单。预制件显式列出的 ROM 数据从静态文件表恢复，生成代码引用逻辑相对路径。`keyTraits` 为组相联表和优先级组件生成哈希函数，为组相联表生成完整键比较。流水线端点使用独立存储和半寄存器包装，普通输出由流水线计算函数复位。 |
| [src/simgen/hierarchy.cpp](src/simgen/hierarchy.cpp) | `emitHierarchy`；为父类中每种子类的每个 REQUEST 生成一个包装函数。`emitNeighborDispatch` 处理相邻偏移和边界端口，`emitRoutes` 保持广播顺序，`emitDispatch` 合并目标相同的调用。同一子服务数组的恒等映射直接转发编译期下标，其余子服务和通配 QUERY 共用数组下标映射。 |
| [src/simgen/tracing.cpp](src/simgen/tracing.cpp) | `emitTracing`；合并共享实例的采样点，按实例编号注册路径。`PortTrace::begin` 和 `PortTrace::end` 在调用前采集输入，返回后采集握手结果和 RESP，包括握手被拒绝的周期。寄存器在提交后采样，复位时跨时钟域递归采样。 |
| [src/simgen/harness.cpp](src/simgen/harness.cpp) | `genStaticTestHarnessCodeHpp`、`genStaticTestHarnessHpp`、`genStaticTestMainHpp`；测试绑定、trace／断点集成及 main。接入全局时钟调度与队列提交。调试构建中 Main 的服务在判断握手前检查调用次数，提交和复位时清空标记。仅在本域最大请求流水线延迟大于 1 时配置共享协程调度器的环形队列，提交时推进时钟，复位时清空任务。 |
| [src/simgen/detail.hpp](src/simgen/detail.hpp) | `simgen::detail::ModuleGenContext`；引用参数组的代表实例和追踪表，声明异步端口生成阶段，保存子实例布局、父类集合、类名及各代码段／调试映射，生命周期覆盖所有阶段。 |

## [src/stringop.hpp](src/stringop.hpp)

**文件功能**：提供字符串 trim、空白跳过和 split 工具。

**主要函数**
- `ltrim_inplace(...)`：原地移除左侧空白。
- `rtrim_inplace(...)`：原地移除右侧空白。
- `trim_inplace(...)`：原地移除两侧空白。
- `trim(...)`：返回去除两侧空白的新字符串。
- `skip_spaces(...)`：从指定位置跳过空白字符。
- `split(...)`：按字符或字符串分隔符拆分字符串。

## [src/toposort.hpp](src/toposort.hpp)

`topologicalSort` 根据节点集合与有向边计算入度，使用 Kahn 算法生成拓扑序。若无法排出全部节点，函数返回空指针，并将剩余入度大于零的节点写入 `out_loop_nodes`。

## [src/trace.cpp](src/trace.cpp)

**文件功能**：解析 trace 规则并为每个模块实例选择需要记录的展平信号。

**主要函数**
- `parseTraceMatcher(...)`：解析单条 trace 匹配表达式。
- `parseTraceOptions(...)`：根据工程层次和匹配规则生成 trace 表。
- `parsePath(...)` 和 `matches(...)` 按层级、下标和通配符匹配具体实例、寄存器数组、事务端口和参数叶字段。

## [src/trace.hpp](src/trace.hpp)

**文件功能**：定义 trace 匹配规则、trace 信号和 trace 表。

**主要函数和类型**
- `VulTraceMatcher`：表示实例路径和信号路径匹配规则。
- `VulTracedSignal`：保存展平路径、位宽、整数属性、端口下标和 `TraceKind` 信号类别。
- `VulTraceTable`：表示实例 ID 到 trace 信号列表的映射。
- `parseTraceMatcher(...)`：声明 trace 规则解析入口。
- `parseTraceOptions(...)`：声明 trace 表生成入口。

## [src/type.cpp](src/type.cpp)

**文件功能**：实现标识符合法性检查、标识符替换和基础类型判断。

**主要函数**
- `isValidIdentifier(...)`：检查字符串是否为合法且非保留的标识符。
- `identifierReplace(...)`：按标识符边界替换名称。
- `isBasicVulType(...)`：判断类型名是否为 VUL 基础类型。

## [src/type.h](src/type.h)

**文件功能**：定义基础别名和类型检查工具接口。

**主要函数和类型**
- `Comment`：表示源码注释文本。
- `DataType`：表示类型名字符串。
- `isValidIdentifier(...)`：声明标识符合法性检查。
- `identifierReplace(...)`：声明标识符替换工具。
- `isBasicVulType(...)`：声明基础类型判断工具。

## [src/validate.cpp](src/validate.cpp) 和 [src/validate.hpp](src/validate.hpp)

**文件功能**：校验模块和全局符号、接口与连接；异步队列、端口、本地别名、流水线名称和端点参加模块级重名及全局名称冲突检查。

## [src/vcpp.cpp](src/vcpp.cpp) 和 [src/vcpp.hpp](src/vcpp.hpp)

`parseVcppStaticProject(...)` 保留既有签名。它把导入范围交给文本前端，将 VULIR、工程单元查找器、组件包单元读取器和构建选项交给 Core。`readPackage` 使用已选择的实现解析包内 C++ 依赖。构建组件模板和检查接口也走同一声明树。

## VULIR 模型、编辑与快照

| 入口 | 职责 |
| --- | --- |
| [src/vulir/model.hpp](src/vulir/model.hpp)、[src/vulir/kinds.hpp](src/vulir/kinds.hpp)、[src/vulir/kinds.cpp](src/vulir/kinds.cpp) | VULIR 0.1 的文档、入口、导入槽、来源、四种单元和 57 种声明。节点表定义类别、上下文和标量字段。 |
| [src/vulir/input.hpp](src/vulir/input.hpp) | `Design` 分离文档和外部环境。`UnitView` 只读借用单元和环境。`UnitLookup` 按逻辑模块名提供单元，下次调用前复制为拥有存储的 `UnitBundle`。 |
| [src/vulir/arguments.hpp](src/vulir/arguments.hpp)、[src/vulir/arguments.cpp](src/vulir/arguments.cpp) | `parseKeyValueArg`、`splitTopLevelCsv` 和 `appendDimList` 处理命名参数、顶层分隔和维度列表。 |
| [src/vulir/document_schema.hpp](src/vulir/document_schema.hpp)、[src/vulir/document_schema.cpp](src/vulir/document_schema.cpp) | `describeKinds` 和 `describeKind` 公开文档层字段规范。 |
| [src/vulir/schema.hpp](src/vulir/schema.hpp)、[src/vulir/schema.cpp](src/vulir/schema.cpp) | 转引文档字段规范，提供命令、链接能力、严格投影与批内 ID 预留。 |
| [src/vulir/edit_plan.hpp](src/vulir/edit_plan.hpp)、[src/vulir/edit_plan.cpp](src/vulir/edit_plan.cpp) | 编辑器工作区的结构改名计划、覆盖检查及正反向变更清单。 |
| [src/vulir/code_codec.hpp](src/vulir/code_codec.hpp)、[src/vulir/code_codec.cpp](src/vulir/code_codec.cpp)、[src/vulir/document_json.hpp](src/vulir/document_json.hpp)、[src/vulir/document_json.cpp](src/vulir/document_json.cpp) | `parseCode` 按各段标签读取明文或 Base64，`formatCode` 选择输出表示。`readCodeJson` 和 `writeCodeJson` 按 JSON Pointer 定位错误。草稿、快照共享代码字段遍历，编辑器、分析视图和组件工具复用同一编解码器。 |
| [src/vulir/draft.hpp](src/vulir/draft.hpp)、[src/vulir/draft.cpp](src/vulir/draft.cpp)、[src/vulir/document_records.hpp](src/vulir/document_records.hpp) | VULIR-Draft v2 声明交换和草稿读写，兼容 v1。与快照共用库内原始成员映射，读取前先规范化代码。草稿仅持久化 Document。 |
| [src/vulir/load_units.cpp](src/vulir/load_units.cpp)、[src/vulir/load_units.hpp](src/vulir/load_units.hpp) | 独立查找并复制选定模块，计划中记录声明 ID 和资源槽的冲突重映射。 |
| [src/vulir/operations.hpp](src/vulir/operations.hpp)、[src/vulir/operations.cpp](src/vulir/operations.cpp) | `Project::execute` 按命令类型创建注册的处理器，查询返回副本。`readRevision` 取得独立设计和本次解析器。`applyBatch` 在工作副本上按序执行，末尾检查一次格式，成功产生一个撤销单元。`trySetProvider`、写入和历史操作在提交前准备模块查找器。普通撤销和重做沿用当前工厂，跨越 `ReplaceDesign` 时交换工厂。 |
| [src/vulir/commands.hpp](src/vulir/commands.hpp)、[src/vulir/editor_internal.hpp](src/vulir/editor_internal.hpp) | 编辑器命令、返回值、树内位置和来源管理。按修订复用位置与关系索引，批内只查询工作副本。[src/vulir/queries.cpp](src/vulir/queries.cpp) 按作用域、字段和深度投影，[src/vulir/patch.cpp](src/vulir/patch.cpp) 交换局部字段，[src/vulir/tree.cpp](src/vulir/tree.cpp) 移动、复制、包装与提升节点。 |
| [src/vulir/references.cpp](src/vulir/references.cpp)、[src/vulir/hardware.cpp](src/vulir/hardware.cpp) | 已加载声明的结构引用及覆盖范围，普通和异步连接、实例、绑定、版本和端口编辑。 |
| [src/vulir/diagnostic.hpp](src/vulir/diagnostic.hpp)、[src/vulir/navigation.hpp](src/vulir/navigation.hpp)、[src/vulir/navigation.cpp](src/vulir/navigation.cpp) | `ErrorCode` 统一整数和错误名。`Diagnostic` 携带消息、JSON Pointer、单元及节点 ID。[src/vulir/bind.hpp](src/vulir/bind.hpp)、[src/vulir/bind.cpp](src/vulir/bind.cpp) 和 [src/types/specialize.cpp](src/types/specialize.cpp) 通过 [src/vulir/source_ref.hpp](src/vulir/source_ref.hpp) 的 `SourceRef` 和 [src/vulir/location_error.hpp](src/vulir/location_error.hpp) 的 `LocatedError` 保留最内层来源。[src/module/async.cpp](src/module/async.cpp) 在生成实例名前检查维数和下标。`locate` 和 `visitElements` 遍历文档定位元素。 |
| [src/vulir/validation_error.hpp](src/vulir/validation_error.hpp)、[src/vulir/diagnostic.cpp](src/vulir/diagnostic.cpp) | `ValidationError` 保留校验错误，`diagnose` 将异常和上下文转换为 `Diagnostic`。 |
| [src/vulir/validate.hpp](src/vulir/validate.hpp)、[src/vulir/validate.cpp](src/vulir/validate.cpp) | `checkFormat` 接受未完成的树。`checkSyntax` 对所有分支检查版本、作用域、端点、入口、依赖和来源。`validate` 与 `validateUnit` 提供抛异常接口，`validateSourceUnit` 对按需装入的单元执行语法检查。`checkAll` 有序收集独立错误并报告截断。`headerOrder` 在依赖相同的情况下按原始单元顺序处理。 |
| [src/vulir/declaration.hpp](src/vulir/declaration.hpp)、[src/vulir/declaration.cpp](src/vulir/declaration.cpp)、[src/vulir/fields.cpp](src/vulir/fields.cpp) | 为每次特化生成独立可变的 `Declaration`。普通和异步端点、队列端、子实例选择器及维度直接传到模块静态化。声明序号与源码坐标分开，嵌套作用域、字段、绑定、哈希和复位代码已结构化。 |
| [src/vulir/headers.cpp](src/vulir/headers.cpp)、[src/vulir/bind.cpp](src/vulir/bind.cpp) | 按依赖顺序从头文件节点直接绑定全局常量、类型及辅助代码。对模块和组件接口进行特化，生成 `VulBoundModule`。 |
| [src/vulir/harness.cpp](src/vulir/harness.cpp) | 展开前分别求请求和测试台顶层实参并合并，展开后从节点读取测试台，匹配 REQUEST、SERVICE 及 QUERY 的静态签名。 |
| [src/vulir/project.hpp](src/vulir/project.hpp)、[src/vulir/project.cpp](src/vulir/project.cpp) | `check` 分级检查，独立可综合性检查预留。`analyze` 通过 `elaborate` 展开，按实际实例树返回文档中可达、不可达的模块单元 ID。`BuildOptions` 可临时覆盖入口、配置组件和目标。 |
| [src/vulir/assess.hpp](src/vulir/assess.hpp)、[src/vulir/assess.cpp](src/vulir/assess.cpp) | `Project::assess` 直接检查 `Editable` 和 `Valid`。请求 `Buildable` 时调用对应的 `AssessGenerator`，缺少能力时返回 `IR_UNSUPPORTED`。 |
| [src/vulir/assess_sim.cpp](src/vulir/assess_sim.cpp)、[src/vulir/assess_rtl.cpp](src/vulir/assess_rtl.cpp) | `assessSim` 和 `assessRtl` 分别绑定 `Project::simgen` 和 `Project::rtlgen`，缺少后端时为空。 |
| [src/vulir/snapshot.hpp](src/vulir/snapshot.hpp)、[src/vulir/snapshot.cpp](src/vulir/snapshot.cpp)、[src/vulir/archive.hpp](src/vulir/archive.hpp) | 封存文档、规范化请求、组件选择、已读单元和二进制依赖。快照新写 v2、兼读 v1，先检查原表示摘要再在副本中解析代码。通过 [src/elaboration/session.cpp](src/elaboration/session.cpp) 的 `BuildSession` 记录和离线重放，重放禁止执行生成器。 |
| [src/vulir/frozen.hpp](src/vulir/frozen.hpp) | `FrozenBuild::State` 持有快照路径、参数、分析结果、标识和组件活动记录。 |
| [src/vulir/staticizer.hpp](src/vulir/staticizer.hpp)、[src/vulir/staticizer/candidate.cpp](src/vulir/staticizer/candidate.cpp) | `captureStatic` 用 [src/vulir/capture_checks.hpp](src/vulir/capture_checks.hpp) 的 `CaptureChecks` 分析一次，调用 `captureRecords`、构造并校验 `Valid` 候选，复核输入。 |
| [src/vulir/unit_binding.hpp](src/vulir/unit_binding.hpp)、[src/vulir/staticizer/bindings.hpp](src/vulir/staticizer/bindings.hpp)、[src/vulir/staticizer/bindings.cpp](src/vulir/staticizer/bindings.cpp) | 前端与中间层共用包单元身份和校验规则。`bindPackageUnits` 注册绑定，按 [src/component/package.hpp](src/component/package.hpp) 的 `PackageRequest` 匹配角色、路径、实现 ID 和请求键，校验摘要并恢复头文件和 ROM。`MissingUnit` 保留缺失单元的字节和请求，[tools/vulir2static.cpp](tools/vulir2static.cpp) 在 `IR_PROVIDER` 时调用 `MissingUnit::publish`。 |
| [src/vulir/static/capture.cpp](src/vulir/static/capture.cpp)、[src/vulir/static/storage.cpp](src/vulir/static/storage.cpp)、[src/vulir/static/emit.cpp](src/vulir/static/emit.cpp) | `freezeStatic` 只发布读回后试生成成功的快照。候选和磁盘加载共用完整性校验，独立后端按清单装配和生成。 |
| [src/vulir/static/records.hpp](src/vulir/static/records.hpp)、[src/vulir/static/codec.hpp](src/vulir/static/codec.hpp)、[src/vulir/static/codec.cpp](src/vulir/static/codec.cpp) | 定义静态记录字段表和读取器。形状检查后核验原始摘要，再规范化 Code 并检查片段和引用。 |
| [src/vulir/static/capture_records.cpp](src/vulir/static/capture_records.cpp)、[src/vulir/static/tree.cpp](src/vulir/static/tree.cpp)、[src/vulir/static/inputs.cpp](src/vulir/static/inputs.cpp) | 上层捕获定义、实例与执行计划，封存运行库、时序、ROM、组件和观测计划。[src/vulir/static/driver_headers.hpp](src/vulir/static/driver_headers.hpp)、[src/vulir/static/driver_headers.cpp](src/vulir/static/driver_headers.cpp) 按 [src/driver_contract.hpp](src/driver_contract.hpp) 中的规则模拟生成头的可见性，结合显式头文件和包含目录预处理，再隔离复核。`inputs` 的 `driverHeaders` 记录私有依赖。 |
| [src/vulir/static/validation_definitions.cpp](src/vulir/static/validation_definitions.cpp)、[src/vulir/static/topology.cpp](src/vulir/static/topology.cpp)、[src/vulir/static/files.cpp](src/vulir/static/files.cpp) | 读端校验定义、拓扑和输入引用，观测计划见 [src/vulir/static/validation_trace.cpp](src/vulir/static/validation_trace.cpp)。 |
| [src/vulir/static/assemble_definitions.cpp](src/vulir/static/assemble_definitions.cpp)、[src/vulir/static/assemble_tree.cpp](src/vulir/static/assemble_tree.cpp)、[src/vulir/static/assemble_inputs.cpp](src/vulir/static/assemble_inputs.cpp) | 按冻结的定义、实例、动作和输入表装配。 |
| [src/vulir/view.cpp](src/vulir/view.cpp) | `Analysis::view`、`FrozenBuild::view` 返回独立的只读 JSON 视图，可查询实例、绑定、连接、端口、调度和资源摘要。`DesignView` 读入旧视图时将服务 `ready` 字符串分段转为代码对象。`navigation()` 按声明、层级和坐标定位实例、端口及连接，区分实时修订和快照。 |
| [src/vulir/artifacts.hpp](src/vulir/artifacts.hpp)、[src/vulir/delivery.cpp](src/vulir/delivery.cpp) | `deliver` 在独立临时目录生成，`collect` 收集相对路径、文件字节和可执行文件名，归一化临时路径后通过 `MemorySink` 或 `DirectorySink` 交付。 |

## VULIR 生成接口与静态记录

| 源文件 | 主要函数与职责 |
| --- | --- |
| [src/vulir/target.hpp](src/vulir/target.hpp)、[src/vulir/emit_options.hpp](src/vulir/emit_options.hpp) | `BuildTarget` 描述后端、路线和设备族，`EmitOptions` 保存生成选项。 |
| [src/vulir/compilation_inputs.hpp](src/vulir/compilation_inputs.hpp)、[src/vulir/emission_inputs.hpp](src/vulir/emission_inputs.hpp) | `CompilationUnit`、`ObservationPlan` 和 `EmissionInputs` 描述编译单元、观测计划和后端输入。 |
| [src/vulir/generation.hpp](src/vulir/generation.hpp)、[src/vulir/emission.hpp](src/vulir/emission.hpp) | `generate` 和 `reuse` 组织工程分析与结果复用，`emitSim` 和 `emitRtl` 接收装配后的工程。 |
| [src/vulir/static/emission.hpp](src/vulir/static/emission.hpp)、[src/vulir/static/bridge.hpp](src/vulir/static/bridge.hpp) | `Emission` 保存具体工程与选项，`assemble` 依次调用 `assembleDefinitions`、`assembleTree` 和 `assembleInputs`。 |
| [src/vulir/static/capture_bridge.hpp](src/vulir/static/capture_bridge.hpp)、[src/vulir/static/capture_definitions.hpp](src/vulir/static/capture_definitions.hpp) | `captureRecords` 收集记录与字节。`TypeTable` 和 `Writer` 负责定义表的类型索引和编码。 |
| [src/vulir/static/definitions.cpp](src/vulir/static/definitions.cpp)、[src/vulir/static/types.cpp](src/vulir/static/types.cpp) | `captureDefinitions` 捕获配置、端口和实现，`Writer` 编码类型、作用域与绑定。 |
| [src/vulir/static/objects.cpp](src/vulir/static/objects.cpp)、[src/vulir/static/logic.cpp](src/vulir/static/logic.cpp) | `captureObjects` 捕获静态资源，`captureLogic` 和 `captureBlock` 编码逻辑与代码块。 |
| [src/vulir/static/concrete.hpp](src/vulir/static/concrete.hpp)、[src/vulir/static/tree.hpp](src/vulir/static/tree.hpp) | 共享实例与维度类型。`instancePath`、`boundary` 和 `domains` 计算实例路径与时钟域边界。 |
| [src/vulir/static/capture_inputs.hpp](src/vulir/static/capture_inputs.hpp)、[src/vulir/static/observation.cpp](src/vulir/static/observation.cpp) | `resolveObservation` 解析观测计划，`copyCompilationInputs` 封存编译依赖。 |
| [src/vulir/static/markers.hpp](src/vulir/static/markers.hpp)、[src/vulir/static/runtime.hpp](src/vulir/static/runtime.hpp) | `stageStop` 标识停顿点，`harnessUsesTestApi` 识别测试台辅助接口，`runtimeFiles` 确定运行库依赖。 |
| [src/vulir/static/inputs.hpp](src/vulir/static/inputs.hpp)、[src/vulir/static/trace.cpp](src/vulir/static/trace.cpp)、[src/vulir/static/assemble_trace.cpp](src/vulir/static/assemble_trace.cpp) | `traceKinds` 定义追踪类别名，`captureTrace` 与 `assembleTrace` 编码并恢复观测计划。 |
| [src/vulir/static/internal.hpp](src/vulir/static/internal.hpp)、[src/vulir/static/storage.hpp](src/vulir/static/storage.hpp) | `SnapshotBuilder` 构造和校验快照，`temporaryDirectory` 与 `digest` 提供临时目录及摘要接口。 |
| [src/vulir/static/validation.hpp](src/vulir/static/validation.hpp)、[src/vulir/static/validation_types.cpp](src/vulir/static/validation_types.cpp) | 声明读端校验阶段，`validateTypes` 和 `validateBindings` 检查类型和绑定。 |
| [src/vulir/static/validation_objects.cpp](src/vulir/static/validation_objects.cpp)、[src/vulir/static/validation_logic.cpp](src/vulir/static/validation_logic.cpp) | `validateObjects` 校验资源，`validateLogic` 检查逻辑块、流水线和偏移。 |
| [src/vulir/static/definitions.hpp](src/vulir/static/definitions.hpp)、[src/vulir/static/assemble_types.cpp](src/vulir/static/assemble_types.cpp) | `Reader` 恢复静态类型签名、作用域和实参绑定。 |
| [src/vulir/static/assemble_objects.cpp](src/vulir/static/assemble_objects.cpp)、[src/vulir/static/assemble_logic.cpp](src/vulir/static/assemble_logic.cpp) | `assembleObjects` 和 `assembleLogic` 将资源和逻辑记录还原到实例。 |

## VulCPP 文本前端

- [src/vulcpp/convert.hpp](src/vulcpp/convert.hpp) 和 [src/vulcpp/convert.cpp](src/vulcpp/convert.cpp) 的 `convertUnit`、`convertProject`、`convertPackageUnit` 返回独立持有数据的 `Design` 或诊断。包单元用显式逻辑名及角色导出。工程导出在入口之外按模块名收集所有本地模块，头文件与模块分别按物理文件身份去重，同名异文件报错。
- [src/vulcpp/discovery.hpp](src/vulcpp/discovery.hpp)、[src/vulcpp/discovery.cpp](src/vulcpp/discovery.cpp) 的 `readEntry` 确定顶层和工程目录。头文件查找优先级依次为命令行、Main PROJECT、Top PROJECT、Top 所在目录。头文件之间的 include 转成 ID 依赖。`Sources::files` 按模块名建立索引，跳过指定的预制件目录和缓存。
- [src/vulcpp/module_parser.hpp](src/vulcpp/module_parser.hpp)、[src/vulcpp/module_parser.cpp](src/vulcpp/module_parser.cpp) 的 `scanModuleProjectPath` 读取模块的 PROJECT。[src/vulcpp/test_parser.hpp](src/vulcpp/test_parser.hpp)、[src/vulcpp/test_parser.cpp](src/vulcpp/test_parser.cpp) 扫描测试台的 TOP 和 PROJECT。
- [src/vulcpp/project_parser.hpp](src/vulcpp/project_parser.hpp)、[src/vulcpp/project_parser.cpp](src/vulcpp/project_parser.cpp) 的 `readProject` 用一次 `ReplaceDesign` 装入头文件、顶层和可选测试台，清空历史并安装查找器。子模块按需转换和缓存，未引用的重名工程文件保留到引用时诊断。组件重名在导入时检查。
- [src/vulcpp/source_files.hpp](src/vulcpp/source_files.hpp) 校验各文件角色及扩展名，[src/vulcpp/common.hpp](src/vulcpp/common.hpp)、[src/vulcpp/common.cpp](src/vulcpp/common.cpp) 读取路径和覆盖参数。[src/vulcpp/declaration_args.hpp](src/vulcpp/declaration_args.hpp)、[src/vulcpp/declaration_args.cpp](src/vulcpp/declaration_args.cpp) 规范化位置参数、命名参数和缺省值，拒绝重复绑定与已弃用的拼写。
- [src/vulcpp/reader.hpp](src/vulcpp/reader.hpp)、[src/vulcpp/reader.cpp](src/vulcpp/reader.cpp) 的 `readUnit` 递归读取 INTERFACE、VERSION、WHEN 等全部结构块。测试台实参与系统头单独保存。ROM 初始化路径留在环境中，节点仅保存槽名。[src/vulcpp/reload.cpp](src/vulcpp/reload.cpp) 的 `matchReload` 按图形来源或父级及名称匹配两次读入的声明。
- [src/vulcpp/ir_fields.hpp](src/vulcpp/ir_fields.hpp)、[src/vulcpp/ir_fields.cpp](src/vulcpp/ir_fields.cpp) 读取成员、枚举、参数、哈希、交错 ARG 和 RESP、子实例选择器和异步端点。[src/vulcpp/pipeline_reader.hpp](src/vulcpp/pipeline_reader.hpp)、[src/vulcpp/pipeline_reader.cpp](src/vulcpp/pipeline_reader.cpp) 读取两种流水线的端点、固定请求级数与 STAGE 起始处的 STATE。

## 特化后的声明处理

- [src/elaboration/versioning.hpp](src/elaboration/versioning.hpp)、[src/elaboration/versioning.cpp](src/elaboration/versioning.cpp) 通过 `selectedBody` 从已校验的声明数组选择实现，并在 WHEN 求值后核对有效服务和查询。[src/elaboration/context.hpp](src/elaboration/context.hpp)、[src/elaboration/context.cpp](src/elaboration/context.cpp) 通过 `VCPPModuleContext` 维护符号表和调试信息。
- [src/elaboration/module_handlers.hpp](src/elaboration/module_handlers.hpp)、[src/elaboration/module_handlers.cpp](src/elaboration/module_handlers.cpp) 通过 `VCPPModuleHandlerRegistry` 分派模块声明。[src/elaboration/ports.hpp](src/elaboration/ports.hpp)、[src/elaboration/ports.cpp](src/elaboration/ports.cpp) 通过 `bindSignature` 绑定端口签名。Tick 的代码、声明及逐行位置保存在 [src/module/schedule.hpp](src/module/schedule.hpp) 的同一个 `VulTickBlock` 中。异步端口、队列及连接由 [src/elaboration/async_handlers.cpp](src/elaboration/async_handlers.cpp) 处理。
- [src/elaboration/staged_handlers.cpp](src/elaboration/staged_handlers.cpp) 处理有效级序、局部 STATE 和边界。固定延迟流水线的端点、valid 配对和请求级数由 [src/elaboration/module_handlers.cpp](src/elaboration/module_handlers.cpp) 与 [src/module/resources.cpp](src/module/resources.cpp) 检查。

## [src/vullib.hpp](src/vullib.hpp)

**文件功能**：定义生成输出时需要复制的 VUL runtime 文件清单。

**主要函数和类型**
- `VulLibFiles` 和 `VulRTLLibFiles` 分别列出 C++ 仿真和硬件 RTL 所需的运行库文件，包括异步队列实现。`VulRTLDriverHeaders`、`VulJournalHeaders` 和 `VulTestHeaders` 分别列出 Verilator 驱动、事务记录和测试台辅助接口所需的头文件。
- `copyVulLibFiles(...)` 按清单复制运行库，保留仿真头文件相对路径，单独处理 [vullib/runtime/main.cpp](vullib/runtime/main.cpp) 和独立 RTL 源文件。

## C++ 与 SystemVerilog 运行库

| 源文件 | 主要类型与职责 |
| --- | --- |
| [vullib/common.h](vullib/common.h)、[vullib/fixint.hpp](vullib/fixint.hpp)、[vullib/vullib.h](vullib/vullib.h) | 分别提供基础类型、定宽整数和运行库聚合入口。 |
| [vullib/defhelper.hpp](vullib/defhelper.hpp) | 为编辑器提供设计声明、异步端口、队列及连接宏。 |
| [vullib/run.hpp](vullib/run.hpp) | 为测试台编辑提供边沿掩码和分阶段调用声明。 |
| [vullib/collections/idpool.hpp](vullib/collections/idpool.hpp)、[vullib/collections/idpool.sv](vullib/collections/idpool.sv) | `VulIDPool` 实现多端口编号分配和归还。 |
| [vullib/collections/linkedlist.hpp](vullib/collections/linkedlist.hpp)、[vullib/collections/linkedlist.sv](vullib/collections/linkedlist.sv) | `VulLinkedList` 实现双向链表两端的读写和仲裁。 |
| [vullib/collections/map.hpp](vullib/collections/map.hpp)、[vullib/collections/map.sv](vullib/collections/map.sv) | `VulMap` 实现组相联集合与映射。 |
| [vullib/memory/storage.hpp](vullib/memory/storage.hpp) | `VulRegister` 和 `VulRegisterArray` 实现寄存器与寄存器数组。 |
| [vullib/memory/ram.hpp](vullib/memory/ram.hpp)、[vullib/memory/ram_generic.sv](vullib/memory/ram_generic.sv) | `VulBRAM1RW`、`VulBRAM` 和 `VulROM` 提供存储器模型。 |
| [vullib/queues/queue.hpp](vullib/queues/queue.hpp)、[vullib/queues/queue.sv](vullib/queues/queue.sv) | `VulQueue`、`VulQueueMP` 实现单端口和多端口队列。 |
| [vullib/queues/priorityqueue.hpp](vullib/queues/priorityqueue.hpp)、[vullib/queues/priorityqueue.sv](vullib/queues/priorityqueue.sv) | `VulPriorityQueue` 实现优先队列和优先级映射。 |
| [vullib/queues/asyncqueue.hpp](vullib/queues/asyncqueue.hpp) | `vulasync::Queue` 管理短队列和环形存储、端点句柄、掩码压紧及调用断言。`Crossing` 以累计数量模拟两级同步。 |
| [vullib/queues/asyncqueue.sv](vullib/queues/asyncqueue.sv) | `VulClockDivider` 按指定相位产生同源派生时钟。`VulAsyncQueue` 按共同源时钟和两端脉冲读写。`VulCdcQueue` 使用逐槽请求、确认及两级同步器。 |
| [vullib/runtime/main.cpp](vullib/runtime/main.cpp)、[vullib/runtime/pipeline.hpp](vullib/runtime/pipeline.hpp) | 前者提供仿真入口，后者通过 `vulpipeline::Scheduler` 调度流水线协程。 |
| [vullib/runtime/trace.hpp](vullib/runtime/trace.hpp)、[vullib/runtime/vcdrecord.hpp](vullib/runtime/vcdrecord.hpp) | 前者声明采样接口和断点条件，后者的 `GlobalVCDRecord` 处理事务清零及断点历史。`update_bits` 原地更新位串并识别同周期恢复的值，`append_value_change` 直接写入输出缓冲区。普通记录使用 `to_chars` 写时间戳，断点导出复用行缓冲。 |
