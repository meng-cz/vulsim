# src 代码索引

本索引按主项目 `src/` 下的 C++ 源文件和头文件组织。相关工具、示例和回归入口附在对应模块下。

文本前端 [vulcpp/](src/vulcpp/convert.hpp) 将源码转换为未求值的 [VULIR 声明树](src/vulir/model.hpp)，可独立导出[交换文件](doc/vulir/10-exchange.md)或装入内存编辑器 [vulir::Project](src/vulir/operations.hpp)。Core 从 [elaborate](src/vulir/project.cpp) 进入，在 `types/` 绑定类型和实参。`elaboration/` 解析来源并冻结规格，按需调用 `component/` 中的实现规则及生成器。`module/` 静态化并调度，[中间层](doc/vulir/13-staticizer.md)捕获 [StaticProject](src/vulir/static/model.hpp) 和文件字节。`simgen/` 和 `rtlgen/` 共用与离线读包相同的装配入口。`cppparse/` 提供源码扫描，`instance_graph` 展开连接，`port_shape` 由分析、验证和生成器共享。接口说明见 [VULIR 工程接口](doc/vulir/README.md)。

子项目各自维护文件级索引，可直接查阅 [rtlzz](rtlzz/index.ai.md)、[fase-rv64](fase-rv64/index.ai.md) 和 [rvcorevul](rvcorevul/index.ai.md)。

## CMakeLists.txt

[主项目构建](CMakeLists.txt) 按前端、模型、Core 和各输出后端组织静态库。单配置构建未指定构建类型和 C++ 优化级别时，GCC / Clang 默认使用 `-O2` 并保留断言。生成的仿真程序由 [emitSim](src/simgen/emit.cpp) 单独配置编译选项和头文件依赖。

[仿真](src/simgen/emit.cpp)和 [Verilator](src/rtlgen/emit.cpp) 构建脚本、[组件模型检查](tools/vulcomp-core.cpp)及[驱动头预处理](src/vulir/static/driver_headers.cpp)共用 [cxx_compiler.hpp](src/cxx_compiler.hpp)，与[回归脚本](regression/tools/cxx.py)一样默认使用 `clang++-18`。[`VUL_CXX`](README.md#c-编译器路径) 仅指定 Clang++ 18 的路径，不影响工具链自身的 CMake 构建。

在探测工具链前按 `VUL_BUILD_PROFILE` 选择配置。[独立前端](doc/vulir/10-exchange.md) `FRONTEND` 只构建转换所需库和 CLI。`MODEL` 构建轻量模型和编辑消费者，`CORE` 增加独立分析、快照和重放消费者，两者均不引入文本前端。`STATICIZER` 在 Core 和读写库上构建独立的 Draft 到 Static 转换器，配置在注册文本工程加载、后端装配与 RTLzz 之前结束。分层源码清单见 [profiles.py](regression/vulir_static/profiles.py)，物理隔离和两次交接见 [isolation.py](regression/vulir_static/isolation.py)。[静态消费配置](doc/vulir/12-static.md#选择构建配置) `READER`、`STATIC_SIM`、`STATIC_RTL` 分别提供完整读包、仿真和 RTL 离线生成。默认 `FULL` 包含上述目标、冻结、RTLzz、两个后端和资源分发。独立构建见[快照手册](doc/vulir/07-snapshot.md)、[前端回归](regression/vulcpp2ir.py)和[模型及 Core 裁剪测试](regression/vulcore_consumer/profiles.py)。

| 目标 | 源码范围和使用方 |
| --- | --- |
| `vul_common`、`vulir_document` | 基础库共享源文件行处理、基本类型和错误上下文。文档库提供节点与字段规范、来源定位、诊断、格式与语法检查、参数工具及 JSON 编解码。 |
| `vulcpp_to_vulir`、`vulcpp2ir` | [子目录目标](src/vulcpp/CMakeLists.txt)负责工程发现、宏扫描、声明规范化和文档构造。转换库仅依赖文档层及其传递依赖。[CLI](tools/vulcpp2ir.cpp) 负责参数、检查、诊断和原子写出。仅导出包单元绑定时调用 `sha256sum`。 |
| `vul_staticizer`、`vulir2static` | [中间层入口](tools/vulir2static.cpp)经 `vul_draft_host` 链接 `vul_staticizer`。后者只依赖 `vulcore`、`vulstatic_reader`，完成候选捕获和校验。[Draft 宿主](tools/draft_host.cpp)解析参数、装入文件并绑定依赖，供 FULL 复用。 |
| `vul_build_host`、`vulbuild`、`vulserver` | [命令行](tools/vulbuild.cpp)和[本地服务](tools/vulserver.cpp)共用[组合宿主](tools/build_host.cpp)，由它注入 VulCPP 工程和包文本读取器，组织生成与快照重放。见[使用说明](doc/vulir/11-build.md)和[多路线回归](regression/tools/design_routes.py)。 |
| `vulstatic_format`、`vulstatic_reader` | [轻量格式库](src/vulir/static/reader.cmake)只依赖文档层，MODEL 可构建。[名称校验](src/vulir/identifiers.cpp)单独编译，读包和离线生成客户端无需链接 Draft 的 `checkSyntax`、`validateSourceUnit`。[读写库](src/vulir/static/reader.hpp)用 OpenSSL Crypto 检查摘要，独立读包可用 READER 配置。 |
| `vulstatic_assembly`、`vulstatic_sim`、`vulstatic_rtl` | [装配库和单后端](src/vulir/static/CMakeLists.txt)从只读表恢复每次生成的具体状态。仿真目标提供 `emitStaticSim`，RTL 目标提供 `emitStaticRtl` 并引入 `predicate-expand-objects`。见[裁剪构建回归](regression/vulir_static/profiles.py)。 |
| `vulstatic`、`vulstatic_capture` | FULL 中的[组合消费者](src/vulir/static.hpp)按目标分派两个后端，供 `vulbuild --static` 使用。[冻结入口](src/vulir/static_capture.hpp)调用同一中间层，保存、读回、核对 ID 并试生成一次，供 `vulbuild --ir … --emit-static` 使用。 |
| `vulir_model` | 在文档层之上提供操作注册、工程编辑、查询与历史。 |
| `vulcpp_frontend` | 在 FULL 中组合转换库和模型库，保留文本工程装入、惰性查找和重解析匹配。 |
| `vulcore` | 消费 VULIR，负责类型、预制件、实例展开、调度、语义检查、可达性分析和构建快照。 |
| `vuldriver` | 为既有程序入口组合前端、Core 和包内源码读取器。 |
| `vul_emission_model`、`vulgen_headers` | 前者共享具体实例、布局、端口形状、词法分析和 [RTL 驱动校验](src/driver_validation.cpp)。后者用 [headers.cpp](src/emission/headers.cpp)、[ports.cpp](src/emission/ports.cpp) 和 [clocks.cpp](src/emission/clocks.cpp) 为两个后端生成 C++ 声明。 |
| `vulstatic_prepare` | [普通构建适配](src/vulir/generation.cpp)与冻结共用记录捕获、输入封存和观测解析。 |
| `vulsim_backend`、`vulrtl_backend` | 分别为 `Project::simgen`、`Project::rtlgen` 和原 BuildSnapshot API 组合上层适配与所选后端。 |

[stage_assets.cmake](cmake/stage_assets.cmake) 用 `vul_stage_assets` 为配置、运行库、示例、文档和组件工具分别声明文件依赖。`copy_install_dir` 从构建目录增量更新 `install/` 下的资源和可执行文件。新增或删除源文件会触发重新配置，按目标比对前后两次清单。FULL 构建按 `CMakeFiles/component_tools.files` 清理构建目录和 `install/` 中上次已登记、本次不再分发的组件工具副本。[relocate_guide_links.cmake](cmake/relocate_guide_links.cmake) 按文件调整手册链接。[资源构建回归](regression/generator_build_resources.py) 检查重复构建、增删改、缺失副本恢复、退役脚本清理及无关文件保留。

## src/apiinline/apiinline.cpp

**文件功能**：串联各类 API inline pass，将模块逻辑代码中的 VUL API 调用替换为端口读写代码。

**主要函数**
- `inlineAPIs(...)`：依次执行 Register、集合与调度组件、ASYNC 端口方法、Queue、Memory、Request 的 API inline，生成文件级 helper 函数并仅在用户逻辑中替换 API 调用点，同时保留调试行号映射。
- 每次 `inlineAPIs` 创建一个 `InlineTokenCache`。寄存器、集合、队列、存储、请求和模板调用规范化共享当前版本的源码及 Token。
- `inlineCollectionAPIs(...)` 复用同一份词法分析结果处理 SET / MAP、LINKEDLIST、PRIORITYQUEUE、PRIORITYMAP 和 IDPOOL 调用，仅替换对象和方法名，保留端口模板实参、嵌套调用参数与调试映射。

## src/apiinline/apiinline.hpp

**文件功能**：声明 API inline 总入口和 `keyHashHelper`、`mapHelpers`、`linkedListHelpers`、`priorityQueueHelpers`、`idPoolHelpers`。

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

**文件功能**：`keyHashHelper` 为组相联表和优先级组件生成类型化的输入哈希函数。`mapHelpers` 检查读写端口范围，生成键值打包、读写请求和结果解包代码。

## src/apiinline/schedulers.cpp

**文件功能**：生成优先级组件和编号池的端口操作，约束端口号的模板实参。

- `priorityQueueHelpers` 生成排序键计算、读写请求和原始键解包代码。仅 PRIORITYMAP 提供附带值接口。
- `idPoolHelpers` 生成分配、归还与空闲计数接口。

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

## src/apiinline/register_usage_check.hpp

**文件功能**：`checkRegisterAPIUsage` 检查寄存器 API 调用，按寄存器汇总使用情况。

## src/apiinline/request.cpp

**文件功能**：实现 Request/Service API 调用到握手端口和参数端口的 inline 替换。

**主要函数**
- 文件内的 `parseRequestCall(...)` 在共用解析结果上调用 `splitTopLevelArgs`，拆出各个实参。
- `inlineRequestAPIs(...)`：扫描并替换普通 request/service 调用。
- `inlinePipelineRequests(...)`：替换静态分析记录的调用前缀，保留原始实参中的嵌套请求。开启顺序检查时，生成的 helper 通过引用更新同一笔输入上一次调用的级数。
- `emitRequestBody(...)`：生成一次请求调用的 valid、参数和返回值端口操作。
- `requestHelperDef(...)`：为握手与非握手请求统一生成文件级 helper，直接访问全局请求端口；arrayed Request 的槽位保持为编译期非类型模板参数。
- `requestReadyPrelude(...)`：生成直接作为 if 条件的请求调用预处理代码。
- `requestCallExpr(...)`：生成请求调用表达式或 helper 调用表达式。

## src/apiinline/request.hpp

**文件功能**：声明 Request/Service API inline 接口。

**主要函数**
- `inlineRequestAPIs(...)`：对请求/服务相关 API 调用执行端口化替换。
- `inlinePipelineRequests(...)` 声明流水线专用的调用替换接口。

## src/apiinline/utils.cpp 和 src/apiinline/render.cpp

**文件功能**：[utils.cpp](src/apiinline/utils.cpp) 共享文本处理、Clang 词法分析和 debug map 工具。[render.cpp](src/apiinline/render.cpp) 仅由 RTL 后端编译，负责位段表达式、字段打包与解包、默认值和模板 lambda 改写。

**主要函数**
- `parseRequestCall(...)` 在 `utils.hpp` 声明，解析请求模板下标和实参起止位置，供中间层流水线分析与 RTL 内联共用。
- `joinLines(...)`：将代码行拼接为完整源码字符串。
- `splitLinesKeepEnds(...)`：按行拆分源码并保留换行符。
- `uintExtractExpr(...)`：生成 `Int<N>.at<hi, lo>()` 位段访问表达式。
- `castToLvalueTypeExpr(...)`：生成旧式按目标左值类型转换的表达式。
- `packedSlice`、`packPort` 生成 SET / MAP、LINKEDLIST、PRIORITYQUEUE 和 PRIORITYMAP 共用的位段访问与按端口打包逻辑。
- `packFlatFieldValueExpr(...)`：根据 `FlatField` 生成结构体字段打包到 `Int<N>` 的表达式。
- `unpackFlatFieldValueExpr(...)`：根据 `FlatField` 生成 packed 位段还原为结构体成员的表达式。
- `flatFieldValueExpr(...)`：将展平字段名映射为相对某个根对象的访问表达式。
- `enumDefaultValueExpr(...)`：计算 enum 类型的默认初始成员表达式。
- `defaultValueExprForType(...)`：生成类型默认值表达式。
- `findMatching(...)`：在 token 序列中查找匹配括号位置。
- `splitTopLevelArgRanges(...)` 按顶层逗号切分 `TokenRange`。寄存器实参和嵌套数组下标直接引用原 Token 区间，`splitTopLevelArgs(...)` 为需要文本的调用者提取字符串。
- `tokenizeWithLibclang(...)` 在没有 AST 访问回调时调用 `lexTokens`，用 Clang 的 C++20 原始词法器读取注释、字面量和标识符，保留字节偏移。传入回调时创建翻译单元，供流水线条件求值等语义分析使用。
- `InlineTokenCache::get` 逐段核对源码字节，分行变化不影响命中。改写后首次读取会重新分词并替换旧版本。引用和区间只在当前版本有效。[词法专项](regression/apiinline_tokens.cpp) 对比两条路径并检查同长度改写、嵌套参数及缓存失效，由 [apiinline_tokens.py](regression/apiinline_tokens.py) 运行。
- `applyReplacementsWithDebug` 稳定排序替换项，按输出行维护映射。同一插入点的各组辅助函数可通过 `Replacement::origin` 分别指定资源声明位置。
- `normalizeTemplateLambdaCalls(...)`：识别生成的泛型 lambda，并将其 `name<...>(...)` 调用规范为 C++20 的 `name.template operator()<...>(...)`。

## src/apiinline/utils.hpp

**文件功能**：声明 API inline 共用数据结构和工具函数。

**主要函数/类型**
- `TokenInfo` 保存文本、类型及源码起止字节偏移。`TokenRange` 是只读区间，`InlineTokenCache::Snapshot` 持有整段源码及对应的 Token。
- `Replacement`：描述一次源码替换的起止位置和替换文本。
- `InlineCode`：保存 inline 后代码行及其 debug 映射。
- `packFlatFieldValueExpr(...)`：声明字段打包表达式生成函数。
- `unpackFlatFieldValueExpr(...)`：声明字段解包表达式生成函数。
- `tokenizeWithLibclang(...)` 声明词法分析入口及可选的 AST 访问回调。
- `normalizeTemplateLambdaCalls(...)`：声明生成泛型 lambda 调用语法的规范化入口。

## src/breakpoint.hpp

**文件功能**：解析断点表达式并将其转换为 trace 系统可使用的位串比较条件。

**主要函数/类型**
- `VulBreakConditionSpec`：表示一个断点条件中的信号、期望位串和显示值。
- `VulBreakPointSpec`：表示一个完整断点表达式及其条件列表。
- `collectBreakTargets(...)`：用精确实例路径查找已追踪信号及运行时名称，保留字段类型和有符号信息。
- `parseBreakExpression(...)`：解析单条断点表达式。
- `parseBreakSpecs(...)`：解析命令行或文件中的断点配置。
- `breakpointParseLiteralToBits(...)`：将断点字面量转换为固定宽度二进制字符串。`breakpointValue` 处理有符号范围与补码。

## src/bundlelib.cpp 和 src/types/bundle_declarations.cpp

**文件功能**：对 VULIR 的 struct、enum、alias 节点求值并展平。

**主要函数**
- 结构体成员的文本解析位于 [ir_fields.cpp](src/vulcpp/ir_fields.cpp)，[bundle_declarations.cpp](src/types/bundle_declarations.cpp) 实现下列签名解析和声明静态化，读取有序的 VULIR 成员列表。
- `parseTypeSignature(...)`：解析类型签名并识别 `Int<N>`。
- `staticalizeBundle(...)` 直接读取节点中的成员、维度和枚举值，生成静态类型定义。
- `mergeStaticBundleLibs(...)`：合并全局和局部 bundle 库。
- `get_basic_width(...)`：计算基础类型位宽。
- `flatten_member(...)`：递归展平成 packed 字段列表。
- `flatten_bundle(...)`：将 struct、alias 或 enum 展平成 `FlatField` 列表；标量与嵌套枚举统一按实际显式/隐式成员值计算位宽，至少一位以表示零。

## src/bundlelib.h

**文件功能**：定义 VUL 类型系统中 bundle、成员、enum 和展平字段的数据结构。

**主要函数/类型**
- `VulStaticTypeSignature`：表示静态类型签名及 `Int<N>` 位宽。
- `VulStaticBundle`：表示静态 struct、enum 或 alias 定义。
- `FlatField`：表示展平后的字段路径、位宽、offset、有符号标志、fixint 标志和 enum 类型名。
- `flatten_type_signature(...)`：按类型签名生成展平字段列表。
- `flatten_bundle(...)`：声明 bundle 展平入口。
- `flatten_member(...)`：声明成员展平入口。

## src/configexpr.cpp

**文件功能**：实现配置表达式的词法分析、语法分析和求值。

**主要函数**
- `tokenizeConfigValueExpression(...)`：将配置表达式拆成 token，识别整数与布尔字面量。
- `parseConfigValueExpression(...)`：将 token 序列解析为 AST。
- `evaluateConfigValueExpression(...)`：计算配置表达式 AST 的整数值。

## src/configexpr.hpp

**文件功能**：声明配置表达式解析器的数据结构和接口。

**主要函数/类型**
- `Token`：表示配置表达式 token。
- `ASTNode`：表示配置表达式 AST 节点。
- `tokenizeConfigValueExpression(...)`：声明配置表达式词法分析入口。
- `parseConfigValueExpression(...)`：声明配置表达式语法分析入口。
- `evaluateConfigValueExpression(...)`：声明配置表达式求值入口。

## src/configlib.cpp

**文件功能**：使用已绑定的配置值计算常量表达式。

**主要函数**
- `calculateConstexprValue(...)`：在给定配置库下计算常量表达式值。

## src/configlib.h

**文件功能**：定义静态配置表和求值接口。未绑定的配置保存在 VULIR 节点中。

**主要函数/类型**
- `VulStaticConfigLib`：表示静态配置名到整数值的映射。
- `calculateConstexprValue(...)`：声明配置表达式求值入口。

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

[source.hpp](src/cppparse/source.hpp) 声明前端与 Core 共享的文件行处理工具。`src/cppparse.hpp` 中的宏条目和扫描器由文本前端使用。

| 实现文件 | 主要函数与职责 |
|---|---|
| `source.cpp` | `readFileLines` 和 `stripComments` 保留从零开始的原始行号映射。块注释用空格占位以保留词法边界和字节列。 |
| `scanning.cpp` | `findNext`、`findNextBraceBlock`、`matchMacros`、`codeblockContainsFunctionCall`；轻量扫描。 |
| `macro_entries.cpp` | `findAllMacroEntries`、`findAllMacroEntriesPreservingLinePositions`、`parseMacroFragment`；解析无分号的流水线嵌套端点，处理嵌套参数、字面量、数字分隔符及宏体位置，词法辅助留在匿名命名空间。 |

## src/debugmap.hpp

**文件功能**：维护生成代码行到原始代码位置的调试映射。

**主要函数**
- `vulDebugAppendLine(...)`：追加一行代码及其 debug 位置。
- `vulDebugAppendLines(...)`：批量追加代码及 debug 位置。
- `vulDebugBuildGeneratedMap(...)`：构建最终行号映射。
- `vulDebugNormalize(...)`：规整代码行和 debug 映射长度。
- `vulDebugSplitLines` 将多行片段拆为实际输出行并同步复制源位置，使 C++ 行号和 RTL 嵌入偏移一致。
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

展开具体实例和事务端点。后端所用的索引与分组实现见 [emission_groups.cpp](src/emission_groups.cpp)。

- `materializeConcreteConnections(...)`：绑定源坐标并求值目标索引，展开多维边界通配与子事务维度到扁平事务索引，落实隐式子服务 REQUEST 的完整形状；分析、验证和两种生成器使用相同连接结果。
- `groupModuleDefinitions(...)` 核对先序编号，按规范路径和已验证的 `variant` 分组。变体由[上层捕获](src/vulir/static/tree.cpp)确定，校验见 [topology.cpp](src/vulir/static/topology.cpp)。
- [`ConcreteChildIndex`](src/concrete_children.cpp) 按具体实例名索引直接子节点，供连接展开、校验、调度与 RTL 布线共用。
- `materializeLocalConnections(...)`：只展开当前模块的连接和子服务端口，记录由子请求驱动的本地端口。构造仿真顶层时仅需处理新增的连接。

## src/module.h 与 src/module/ 数据模型

[module.h](src/module.h) 保留聚合入口。主项目内部按用途包含下表中的头文件，模块签名、实例路径等非模板实现独立编译。

| 头文件及实现 | 主要类型与职责 |
| --- | --- |
| [common.hpp](src/module/common.hpp) / `common.cpp` | 名称、实例与逻辑块编号、`VulDebugLoc`、`VulDebugLine` 和 `VulRegisterRole`。`common.cpp` 还实现连接格式化与比较、时钟复位计数。 |
| [declaration.hpp](src/module/declaration.hpp) | `VulBoundModule` 仅保存特化后需要实例化的声明和绑定结果。未选分支留在 VULIR 中。`VulTempAsyncPort`、`VulTempAsyncQueue` 保存异步端口和队列别名。 |
| [transactions.hpp](src/module/transactions.hpp) / `signatures.cpp` | `VulBoundPort` 保留 VULIR 的有序字段。`VulStaticReqServ` 负责静态签名的格式化与匹配。 |
| [connections.hpp](src/module/connections.hpp) | `VulConnIndexExpr` 保存索引表达式，`VulReqServConnection` 记录两端实例、端口及下标。 |
| [resources.hpp](src/module/resources.hpp) | 具体寄存器、连线、BRAM、ROM、队列、链表、组相联表、优先队列和编号池。`VulStaticKeyed` 保存展平字段，`VulStaticPriorityQueue::storeKey` 判断是否保留原始键。`VulAsyncPort`、`VulAsyncRoute` 记录异步端口和转接关系。 |
| [schedule.hpp](src/module/schedule.hpp) | `VulLogicBlock`、`VulTickBlock`、`VulClockPlan`、`VulQueueClocks`、`ServiceCallback` 和调度入口 `setupUpdateSequence`。 |
| [instance.hpp](src/module/instance.hpp) / `instance.cpp` | `VulStaticModuleInstance` 保存层次、参数变体和物理实例编号、定义、具体连接、静态资源及更新顺序。包选型只保存在分析工程中。`concreteInstanceName` 区分 `arr[0][0]` 与 `arr__0[0]`。[共享命名规则](src/vulir/static/names.hpp)统一定义名、`__v` 后缀和驱动可见路径。[后端命名接口](src/emission/names.hpp)提供具体类名及仿真和 RTL 输出路径。 |
| [harness.hpp](src/module/harness.hpp) | `VulStaticTestHarnessModule` 保存测试台声明与实现。 |
| [instantiate.hpp](src/module/instantiate.hpp) | 声明 `bindChildAsyncFacts` 和 `instantiateModule`。 |
| [call_analysis.hpp](src/module/call_analysis.hpp) | 声明静态调用分析所用的源码拼接、编译期分支过滤和调用索引提取接口。 |

- 工程通过 `top_module_instance` 和可选的 `sim_top` 持有根节点。`children` 持有子实例，`parent` 为弱引用。允许根节点时用 `parent.lock()`，必须存在父节点时用 `requireParent()`。`visitToRoot` 逐层读取祖先。
- 实例保存 `clock_div`、`clock_domain` 和 `clock_phase`。`clockBoundary()` 确定本域更新图边界及全局调度入口，`requestPipelineLastStage` 根据有效调用及写回计算最后等待级，`maxRequestPipelineLatency()` 只统计本时钟域。
- `VulTempPipeline` 保存延迟、端点、函数体、源码位置及 `decomp` 常量表达式。`VulStaticPipeline` 保存求值结果、请求级数、调用与外层返回位置。`VulPipelineCall` 记录调用范围、实参起点、数组下标和具体端口。

## 显式分级流水线 STAGED_PIPELINE

- [特化](src/types/specialize.cpp)先按 `WHEN` 选择嵌套声明，再展开依赖子实例的类型。[声明处理](src/elaboration/staged_handlers.cpp)解析实体端点、级和边界，保留局部 STATE 初值及函数行号。[共享表示](src/module/staged.hpp)用生产级的 `outputs` 保存相邻边界，允许非相邻边界复用名称。
- [实例展开](src/elaboration/session.cpp)在 `materializeConcreteConnections` 后调用 [lowerStagedPipelines](src/module/staged.cpp)。通过实际子服务端口补齐别名、握手和坐标，绑定字段类型及可见范围。[staged_analysis.cpp](src/module/staged_analysis.cpp)复用 [bundle_cpp.cpp](src/bundle_cpp.cpp) 的类型声明，用 Clang AST 区分输入、输出、STATE 和控制调用，用 CFG 跟踪推进出口的已定义叶字段、握手响应和状态写端口。
- [staged_interfaces.cpp](src/module/staged_interfaces.cpp)剔除静态舍弃分支，转换整线控制与成组推送。[staged_entry.hpp](src/module/staged_entry.hpp)沿分支、跳转和循环跟踪入口资格及已执行的推送。`Lowering::stageTick` 从老到年轻生成逐级普通函数和控制连线，生产侧统一写消费级占用，STATE 复用寄存器的复位优先级。两个后端共用这些函数及寄存器，固定延迟 PIPELINE 继续使用原有路径。
- [declarations.cpp](src/rtlgen/declarations.cpp)生成每个模块的 `.logic.cpp.config.hpp`，确保 RTL 计算和复位表达式都能使用具名的 `int64_t` 配置常量。[emitModule](src/rtlgen/emit.cpp) 在发布模式下清理该中间文件。
- [scheduling_actions.cpp](src/module/scheduling_actions.cpp)对含显式级的本地域按动作排序，将具体服务约束投影至调用根。[scheduling_signals.cpp](src/module/scheduling_signals.cpp)单独分析控制和事务组合依赖。[clocks.cpp](src/simgen/clocks.cpp)依次执行根动作，[transactions.cpp](src/rtlgen/transactions.cpp)按模块内依赖排列服务与各级组合逻辑。仿真波形可选 `p.ex.state.age`、`p.ex.fire`、`p.ex.out.b.tag` 等逻辑路径。
- `src/module/staged_analysis.cpp` 收集阻塞时可达的请求槽。`scheduling_actions.cpp` 在 `--explain` 下报告调度顺序、连线读写优先级与潜在重复调用。停顿点编号由 `src/module/stage_sites.hpp` 统一分配，`src/simgen/module.cpp` 只在打开相应追踪时插入采样，`tools/vul_pipeline_profile.py` 按实例统计。
- `src/transaction_journal.hpp` 统一两个驱动的 `--journal` 字段键与位宽。`src/simgen/harness.cpp` 和 `src/rtlgen/verilator.cpp` 在测试台边界插入记录代码。`vullib/runtime/journal.hpp` 处理 VUL_RECORD、VUL_CHECK、VUL_REPLAY，`vullib/vul_test.hpp` 提供定延迟返回的额度断言。操作方式见[调试手册](doc/userguide/9-debugging.md)。
- `src/apiinline/register.cpp` 递归处理寄存器数组的下标读取。`src/rtlgen/common.cpp` 的 UserIdentifiers 为保留字及冲突名称分配 SV 名。`src/rtlgen_rtlzz.cpp` 输出映射，将 RTLzz 错误位置反查到生成前的源码。专项见 `regression/generator_pipeline_rtl_fixes.py`、`regression/generator_pipeline_debug.py` 与 `regression/generator_release.py`。
- [用户手册](doc/userguide/3-module.md#311-显式分级流水线-staged_pipeline) · [入口重试](example/staged_pipeline/README.md) · [无入口寄存器](regression/staged_pipeline/Main.utb) · [三路验收与诊断](regression/generator_staged_pipeline.py)

## src/module/ 静态化和调度

| 实现文件 | 主要函数与职责 |
|---|---|
| `instantiate.cpp` | `instantiateModule` 从 `bindings.parameters` 和已绑定常量构造表达式作用域，求值局部类型，编排包括异步队列在内的静态化阶段，拒绝流水线函数及用户代码引用生成器保留的内部存储名称。 |
| `pipeline.cpp` | `analyzePipelines` 检查请求声明、驱动归属和转发冲突。`pipelineTokens` 借助 Clang 求值局部编译期条件。`analyzeBody` 识别调用及外层返回，按实参先于外层请求的顺序记录调用，排除编译期舍弃分支后检查重复调用。 |
| `transactions.cpp` | `staticalizeReqServ` 求值端口维度和字段类型，建立交错 ARG/RESP 的位置索引。`staticalizeTransactions` 匹配 Service／QUERY 声明与实现，检查 QUERY 返回类型和实现唯一性，合并声明与实现中的 debug 属性，保留逻辑块编号与 priority。 |
| `resources.cpp` | `staticalizeResources` 求值寄存器、连线、存储组件和流水线的参数。检查容量、组路数、端口数、替换与调度策略，合并链表两端的属性。`keyed` 统一校验 KeyHash 并展平键值字段。检查端点类型、请求引用和级数范围，为无写回流水线推导延迟。按实例求值 `decomp` 并限制为 0 或 1。 |
| `async.cpp` | `staticalizeAsync` 检查分频接口、队列配置、别名独占和只读上下文。`bindAsyncQueues` 按层级传递类型和宽度，检查方向及端口单一绑定。`planClocks` 按上游源、倍率和相位自顶向下分配时钟，自底向上解析终端时钟和必要的 RTL 布线。[`testConstants`](src/emission/clocks.cpp) 生成两类测试台一致的源掩码。 |
| `children.cpp` | `staticalizeChildren`；子实例时钟源、分频倍率、相位范围、维度与统一 PARAM 赋值，`PARAM(name)=COORD(dim)` 降低为坐标绑定。 |
| `connections.cpp` | `concreteChildExpr` 求值具体子实例坐标。`staticalizeConnections` 解析连接索引并检查源侧循环变量绑定，保留目的侧完整表达式供展开时求值，处理通配边界连接与子接口引出；QUERY 支持多通配，记录返回值外层形状与逐实例槽位。 |
| `call_analysis.cpp` | `joinCode` 保留源码行映射。`activeConstexprCode` 在源码不含 `constexpr` 时直接返回，否则按区间搜索并屏蔽舍弃分支。`TransactionText` 一次屏蔽字面量，`indices` 按端口名查找调用，`lineIndex` 提供诊断行号。 |
| `scheduling_stages.hpp` | 定义各阶段传递的 `Domain`、`CallGraph`、`TickCallers`、`OrderGraph` 和 `LocalOrders`。逻辑块编号的高 32 位为实例 ID，低 32 位为 0 表示 Tick，其余为服务槽位。 |
| `scheduling.cpp` | `setupUpdateSequence` 分时钟域调用 `setupLocalSequence`。`indexDomain` 广度优先收集本域实例和独立时钟边界，索引端口、别名与服务。`Domain::resolve` 沿转发连接按声明顺序展开广播目标。 |
| `scheduling_calls.cpp` | `buildCallGraph` 在单次时钟域分析中使用 `CallCache`，按模块特化和 Tick 序号或服务名与槽号复用 `findCalls` 得到的调用位置、行号和坐标表达式。`scanCalls` 在每个物理实例上重新绑定端口、别名与连接，外部实现读取声明的调用关系。`analyzeCalls` 检查调用环、重复调用及多更新源，按调用顺序排列测试台回调，返回各服务的 Tick 调用者。流水线请求单独检查，不产生 Tick 优先级约束。 |
| `scheduling_order.cpp` | `priorityEdges` 根据服务优先级和 Tick 调用者生成约束。`projectEdges` 将约束投影到最近公共祖先。`sortUpdates` 对本地 Tick 和继承时钟的直接子实例做拓扑排序，每次选当前就绪的最小实例 ID，成环时报告实例和调用关系。 |
| `detail.hpp` | `vulmodule::detail::InstantiationContext` 与内部阶段声明，含异步端口静态化和具体子实例解析。共享目标实例、临时模块、配置／类型库和逻辑块编号。 |

具体连接由 `materializeConcreteConnections` 展开，事务调用维度规则复用 `port_shape`。[调度阶段测试](regression/scheduling_stages.cpp) 构造内存实例树直接检查各阶段，由 [scheduling_stages.py](regression/scheduling_stages.py) 接入回归。

## src/port_shape.cpp / src/port_shape.h

**文件功能**：共享多维事务形状与调用降低规则。

- `portCoordinates(...)` / `portSubscript(...)` / `portIndexExpression(...)`：按最后一维变化最快转换坐标、参数访问和扁平编号。
- `portArrayType(...)` / `portRequestFacade(...)`：构造嵌套数组类型，以及显式坐标／批量 REQUEST 接口。仿真引出的子服务通过 `runtimeBulkBody` 和 `portRuntimeSubscript` 按扁平槽号循环访问多维参数；批量 ARG 取得值副本、RESP 保持引用、握手返回逐端口结果。
- `portCallSlots(...)`：静态校验调用坐标或展开全部调用端点。
- `lowerPortIndexDims(...)`：将 Service 的 `IDX_DIM` 降低为一致的坐标常量表达式。

## 泛型绑定与组件展开

- `src/types/argument_expressions.hpp` 保存尚未求值的命令行实参。 `src/types/binding.hpp` 定义分类实参、参数声明、绑定上下文、已绑定的类型和导出值。 `src/types/specialize.hpp`、`src/types/specialize.cpp` 处理模块别名、默认值依赖、条件声明、约束、类型标识符替换与对子实例导出的引用。测试入口和命令行沿用同一求值器，保留数值与布尔类型。
- `src/types/layout.hpp`、`src/types/layout.cpp` 复用静态类型库计算有符号性、数组维度、字段位移与传递类型表。
- `src/elaboration/session.hpp`、`src/elaboration/session.cpp` 的 BuildSession 由 VULIR 工程展开与作者工具共用。按来源和实参缓存声明，结合 ASYNC 事实冻结接口，选择实现，展开具体实例并收集资源、解析清单和统计。测试时只对指定公开包应用实参覆盖，逐实例记录路径、包摘要和绑定结果。
- `src/elaboration/definition.hpp` 保存 SpecId、DefinitionId、实现种类、外部符号及调用关系。`src/elaboration/spec.cpp` 生成规范化接口、参数 schema、类型表和行为契约。
- `src/elaboration/external.cpp` 校验调用摘要和外部符号，生成 C++ 模型的静态适配代码。`src/elaboration/dependencies.cpp` 沿连接、模型摘要和原生调用查找组合环。`src/elaboration/sv.cpp` 计算物理端口，用实际接线和 Verilator 核对 SV 声明。
- `src/component/generator.hpp`、`src/component/generator.cpp` 管理 describe/generate 任务、授权、含 SDK 两个 Python 源文件摘要的缓存键与验证后发布。`src/component/generator_detail.hpp`、`src/component/generator_io.cpp` 实现内容摘要、临时目录、进程和日志管理。`src/component/generator_provider.cpp` 负责目标条件求值、规则选择和排除原因。 `src/component/generator_model.cpp` 在复制生成式 C++ 模型时按产物摘要隔离同名模板、辅助单元和宏。
- `tools/component_options.hpp` 提供两后端和作者工具的公共选项。 `tools/component_debug.hpp` 保存临时源码并重定位调试行号映射。`tools/vulcomp-core.cpp` 调用原生会话并输出 JSON。`tools/vulcomp` 提供命令行、模板、归档和差分流程。`sdk/vulcomp_sdk.py` 实现 Python 生成器协议，见 `doc/userguide/components/09-protocol-v1.md` 和 `doc/component/protocol-v1.schema.json`。
- `src/elaboration/stub.hpp` 和 `src/elaboration/stub.cpp` 从尚未特化的公开声明提取接口树。 `tools/vulcomp_stub.py` 输出 VUL 和 SV 骨架及候选清单。`src/elaboration/sv.cpp` 根据冻结接口解析 `port_shapes`。 `regression/tools/component_stubs.py` 测试骨架复用与文件保护，操作说明见 `doc/userguide/components/05-stubs.md`。
- `example/component_v1/typed_fifo/header.uh` 声明嵌套结构体及布尔常量，同目录 `Top.vul` 通过别名和表达式配置 FIFO，`Main.utb` 逐字段验证 75 位数据和实例导出的容量。
- `example-component/README.md` 按作者场景列出案例。`example-component/vul-library.json` 开启单文件索引。`DelayLine.vul` 演示类型参数，`RegFile.vul` 演示派生位宽及端口数组。结构体样例在 `example/component_v1/delay/header.uh`。消费工程位于 `example/component_v1/{delay,regfile}/Top.vul` 和同目录的 `Main.utb`。
- `example-component/FIFO/interface.vul` 声明可选清空及联合进出队接口。`FIFO.vul`、`sim/FIFO.hpp`、`rtl/FIFO.sv` 分别实现共享 VUL、静态模型和参数化 RTL。`manifest.json` 选择目标和依赖摘要。`tests/Lane.vul` 包装不同配置，`tests/Top.vul` 合并端口，`tests/Main.utb` 验证进出队事件。
- `example-component/{ReductionTree,BankedMemory}/interface.vul` 声明配置、派生值与接口。各自的 `generate.py` 生成归约树或带私有 Bank 的层次结构。`example-component/GeneratedCounter/generate.py` 演示动态接口。`ReductionTree/tests/ReductionLane.vul` 对齐不同位宽及延迟的观察端口。各目录的 `manifest.json` 记录入口，`tests/Top.vul` 和 `tests/Main.utb` 提供测试封装和事件流。
- `regression/generator_components_v1.py` 按阶段和用例运行 37 项验收，按回归级别确定后端，供 `--list`、用例和 JSON 报告共用。两级分工见 `regression/README.md`。`regression/tools/component_integration.py` 覆盖资源、调度、发布与 CLI，`component_generics.py` 验证泛型与类型布局，`component_providers.py` 验证外部实现、授权和缓存，`component_cycles.py` 按级别选择实现和随机序列，执行事件比较、记分板与故障注入。`regression/tools/compare_component_sim.py` 交替运行两个构建并比较生成程序的机器码摘要。验收记录见 `doc/userguide/components/10-refactor-status.md` 和 `doc/component/acceptance.json`。使用者与作者参考见 `doc/userguide/10-components.md` 和 `doc/userguide/components/01-examples.md`。

## 预制件作者工具与回归

- `doc/userguide/10-components.md` 是预制件简介与文档索引。专题目录 `doc/userguide/components/` 从 01 独立编号，其中 `02-usage.md` 说明导入与测试，`07-packages.md` 说明清单、发布和实现选择，`06-implementations.md` 说明 VUL、C++、异步接口与 SystemVerilog。
- `cmake/relocate_guide_links.cmake` 在构建和安装时调整各级文档到示例、SDK 和 Schema 的相对路径，并处理 `doc/component/protocol-v1.md`、`doc/component/refactor-status.md` 的兼容链接。`regression/tools/component_integration.py` 的 A55 在源码、构建和安装目录检查专题编号、索引和链接。
- `src/component/manifest.cpp` 读取由 `src/component/manifest_schema.hpp.in` 嵌入的 `doc/component/manifest.schema.json`，检查分层字段、扩展键和拼写。包摘要与发布归档共同使用 `src/component/generator_io.cpp` 的有序目录清单。
- `src/types/binding_trace.hpp` 保存声明和实参来源，`src/elaboration/binding_trace.cpp` 输出表达式、依赖、坐标、覆盖前的绑定和位置。`src/elaboration/instance_selector.hpp` 解析逻辑路径，`src/module/children.cpp` 传递稀疏坐标覆盖。
- `src/vulcpp/declaration_args.cpp` 处理声明参数。`src/elaboration/versioning.cpp` 和 `module_handlers.cpp` 校验并继承 SERVICE_IMPL 和 QUERY_IMPL 声明。`src/vulir/harness.cpp` 在顶层绑定后解析测试端口的 TYPEOF 并核对双方的静态签名。
- `tools/vulcomp` 解析命令、校验目标、核验归档和写入报告。`tools/vulcomp_common.py` 处理原生工具调用及原子 JSON 输出。`tools/vulcomp_config.py` 实现配置优先级、来源标记、测试矩阵和作业合并。`tools/vulcomp_run.py` 生成临时父模块，按阶段执行编译、种子复用、事件对比和失败重现。
- `tools/vulcomp_new.py` 提供五类模板和泛型测试台，生成器模板直接返回 `VulModule`。`tools/vulcomp_stub.py` 共享 VUL 和 SV 渲染器，管理 `.vulcomp-stubs.json` 基线、差异与三方合并。
- [创建向导](doc/userguide/components/05-stubs.md#4-用终端向导创建模板)由 `vulcomp new --interactive` 启动。`tools/vulcomp_wizard.py` 按需加载 Python `curses`，编辑草稿并逐文件预览。`tools/vulcomp_new.py` 组织临时包，复用骨架渲染器并在确认后写入。`tools/vulcomp-core.cpp` 的 `preview-new` 按头文件声明顺序检查成员类型和维度，再调用 `BuildSession::stub`。
- `sdk/vulcomp_sdk.py` 是生成器的 Python 导入入口。它解析 `Spec`、类型布局和事务，实现 `describe`、`generate` 与 `run`，检查 `VulModule` 的继承签名并写出 V1 协议结果，兼容原有 `Module.emit_*`。
- `sdk/vulcomp_vul.py` 定义 `VulInterface`、公开声明、行为节点、表达式、语句和子模块连接，负责将对象渲染为 VUL。动态端口示例见 `example-component/GeneratedCounter/generate.py`，静态接口与私有模块示例见 `example-component/ReductionTree/generate.py`、`example-component/BankedMemory/generate.py`。
- `tools/vulcomp_dev.py` 实现 replay、compat、migrate、ide。操作指南为 `doc/userguide/components/04-workflow.md`、`doc/userguide/components/03-bindings.md` 和 `doc/userguide/components/08-dev.md`。
- `vullib/vul_test.hpp` 提供确定性输入、无填充编码、握手事件和断言。`src/emission/headers.cpp` 为结构体和枚举生成测试辅助函数，`src/rtlgen/verilator.cpp` 和仿真驱动共用。`src/simgen/module.cpp` 和 `src/simgen/harness.cpp` 按物理行输出调试映射。
- `example-component/TaggedRegister/manifest.json`、`interface.vul`、`behavior.vul` 分别定义实现选择、接口和寄存器行为。`tests/Top.vul` 导出类型，`tests/Main.utb` 检查有效沿前后行为，`tests/header.uh`、`tests/packet.json`、`tests/matrix.json` 提供用户结构体、配置及跨类型矩阵。操作示例见同目录 `README.md`。
- `regression/tools/component_author.py`、`regression/tools/component_bindings.py`、`regression/tools/component_dev.py`、`regression/tools/component_workflow.py` 分别负责 A61 模板、A62 坐标特化、A63 结构化生成器、旧接口兼容及开发工具、A64 发布诊断和 A65 测试矩阵。两个级别从 `regression/generator_components_v1.py` 的 P6 阶段调用。
- `regression/generator_component_wizard.py` 分别用伪终端运行 `build/` 和 `build/install/` 下的 `vulcomp new --interactive`，检查草稿校验、目录保护和骨架更新。用 `regression/component_wizard/` 的两套 v1 样本核对生成文件和解码后的 v2 骨架基线。

## src/component/

**文件功能**：发现和校验预制件目录与 ZIP 包，管理解包目录的生命周期，并复制后端清单中的文件。

- `package.hpp` / `package.cpp` 的 `Imports` 索引已启用的单文件、库目录和 ZIP 清单，按实际路径去重，拒绝库内重名。跨库同名候选保留参数顺序，`Imports::load` 按需警告并加载首个包。
- [readUnit](src/vulcpp/reader.cpp) 生成模块或独立预制件接口。[bindModule](src/vulir/bind.cpp) 处理公开接口预览和实现绑定。
- `example-component/AsyncRelay/interface.vul` 声明异步读写端及查询，`header.uh` 使用内建类型，`manifest.json` 选择入口。`sim/AsyncRelay.vul` 和 `rtl/AsyncRelay.sv` 分别在 VUL 和 SV 中按容量读写并压紧稀疏输出。
- `example/component_async/Top.vul` 将预制件接到两个双时钟队列。`Main.utb` 逐时隙核对两级同步、背压和传输顺序。`regression/generator_components.py` 的 `test_async_ports` 覆盖目录、压缩包和库导入、接口诊断及发布 RTL。
- `package.cpp` 中的 `readImplementations(...)` 读取单入口或有序候选数组。`selectProvider(...)` 按冻结参数和当前目标匹配条件。`Package::selectedFiles(...)` 去重选中文件并合并 SV 编译顺序。
- `Selection::resolveSimulationFile(...)` 在当前实现的文件范围内解析 C++ 头文件和 ROM 数据。[emitSim](src/simgen/emit.cpp) 复制仿真依赖并生成编译命令，[emitRtl](src/rtlgen/emit.cpp) 按具体定义区分外部 SV 与待综合 VUL 并输出文件清单。`src/rtlgen/connections.cpp` 用命中实现的 SV 名称例化模块。
- [StepCounter 清单](example-component/StepCounter/manifest.json) 按 [interface.vul](example-component/StepCounter/interface.vul) 的 `DELTA` 选择 `sim/Constant.vul` 或 `sim/Counting.vul`，后者例化 `sim/Accumulator.vul`。RTL 入口为 `rtl/Zero.sv` 和 `rtl/Active.sv`，后者包含 `rtl/step.svh`。
- [示例顶层](example/component_variants/Top.vul) 用坐标绑定步长，[测试台](example/component_variants/Main.utb) 逐周期输出计数值。[预制件回归](regression/generator_components.py) 覆盖多实现共存、私有模块隔离、依赖顺序、发布文件和清单错误。

## src/project.h

`VulStaticProject` 是上层分析结果。下层仅依赖 [VulEmissionProject](src/emission_project.hpp)，由 [assemble](src/vulir/static/emit.cpp) 为每次生成单独创建。

**主要类型**
- `VulStaticProject` 保存顶层模块、全局配置、全局 bundle、全局 helper、测试模块和 ZIP 临时目录。`components` 索引全部导入包，`used_components` 按包或生成产物目录保存当前后端合并后的文件清单，`component_lock` 保存解析结果。
- `selections` 以分析实例的 `instance_id` 索引 `Selection`。用 `selection(instance)` 取得所选包和实现。分析 ID 与 Static 的先序编号彼此独立，后端装配的实例不持有选型对象。
- 解析完成后，`top_module_instance` 指向设计顶层。有测试台时，`src/vulir/project.cpp` 额外通过 `sim_top` 持有包含 TestMain 和设计顶层的合成根节点。[生命周期回归](regression/instance_lifetime.py) 调用 [instance_lifetime](regression/instance_lifetime.cpp)，在同一进程检查带测试台、纯 RTL 和展开中途失败三种情形的实例释放。

## src/resource_utils.hpp

**文件功能**：`findShallowestProjectResource` 在工程目录中查找匹配资源，优先选择目录层级最浅的文件。

## src/rtlgen.h

**文件功能**：声明 RTLGen 结果结构和 RTL 生成入口。

**主要函数/类型**
- `RTLGenResult`：保存 skeleton、logic、debug map、资源文件列表及多个流水线编译单元。
- `SignalTrace` 和 `RTLGenResult::signal_traces` 按带作用域的 SV 声明名保存 RTL 行号、关联方式和去重后的源位置。
- `PipelineKind` 区分普通计算流水线和含请求的流水线。`PipelineRTLUnit` 保存独立流水线源码、端口布局、延迟、`decomp` 开关和映射；`reset_source` / `reset_top` 用于求值输入初值，`input_valid_name` / `output_valid_name` 指定普通流水线的 valid 端口，`port_stages` 记录事务端口在计算图中的固定级数。
- `LogicRTLResult::output_reset_values`：按 OREG 名返回推导复位值，类型为 `map<string, vector<uint64_t>>`，低位 limb 在前，数组按逐元素布局拼接。
- `LogicSubModuleName(...)`：生成逻辑子模块名称。
- `genModuleRTL(...)`：声明唯一的 RTL skeleton/APIInline 生成入口。
- `appendLogicRTL(...)`：声明调用 RTLZZ 追加 logic RTL 的入口。
- `genVerilatorTestMainCpp(...)`：声明 Verilator 测试代码生成入口。

## src/rtl_ports.hpp / src/rtl_ports.cpp

预制件展开与 RTL 生成共用的端口约定。`reqservVldPort`、`reqservRdyPort`、`reqservArgPort` 和 `queryPort` 生成端口名，`asyncPortBase`、`asyncPins` 与 `AsyncPin` 定义异步端口的名称、方向和位宽。

## src/rtlgen/

**文件功能**：生成 RTL skeleton、经 API inline 的 HLS logic 和 Verilator 测试桥接。公共入口保留在 `src/rtlgen.h`。

| 实现文件 | 主要函数与职责 |
|---|---|
| [project.cpp](src/rtlgen/project.cpp) | `Project::rtlgen` 选择 RTL 后端，生成时读取本次捕获的 `pipeline-delays.json`。 |
| [emit.cpp](src/rtlgen/emit.cpp) | `validateRtlDriver` 检查测试驱动选项。`emitRtl` 按具体模块生成 RTL，处理外部组件、调试文件、运行库及可选的 Verilator 驱动。 |
| `module.cpp` | `genModuleRTL`；直接读取静态模块和已展开的连接、编排处理阶段、在逻辑入口前插入异步端口辅助函数、组装输出和调试映射；为每条流水线构造独立 `PipelineRTLUnit`，复制 `decomp` 并复用类型打包布局。输出局部值不初始化，由 RTLZZ 检查完整定义；普通流水线把 valid 端口交给 RTLZZ，含请求时复用 REQUEST 内联和参数打包。 |
| `pipeline_requests.cpp` | `emitPipelineRequests` 为流水线生成请求端口、级数锚点、有效位移位寄存器及请求使能逻辑。非发布模式下逐次比较同一笔输入的调用级数，在末级检查逆序标志。 |
| `declarations.cpp` | `_procConstAndBundle`、`_procWires`；常量、类型、helper 和 wire。 |
| `registers.cpp` | `_procRegisters`；寄存器端口、RTL 实例、零初始化及用户复位块；流水线输入保留仲裁和复位，普通输出复位值由 RTLZZ 报告回填，含请求的输出清零并按末级有效位写回。 |
| `transactions.cpp` | `_procRequests`、`_procServicesAndTicks`、`_procQueries` 生成事务端口、逻辑入口及 priority。发布模式跳过调试 QUERY 的端口和实现。 |
| `connections.cpp` | `_procChildrenAndConnection` 按子实例参数选择 RTL 模块，绑定子时钟和异步端口，生成独立线网与 Service／Query 引出。通配 QUERY 逐实例解包到快照数组，发布模式跳过调试 QUERY 的连线和别名。 |
| `schedulers.cpp` | `_procSchedulers` 为 PRIORITYQUEUE / PRIORITYMAP 配置原始键保留、排序位宽与可选值端口，生成编号池实例和连线。 |
| `linked_lists.cpp` | `_procLinkedLists` 生成 VulLinkedList 实例、读写请求、返回数据、插入确认、清空和计数端口。 |
| `maps.cpp` | `_procMaps` 为四类组相联表生成读写端口数组、逐端口缺省驱动及参数化 VulMap 实例，按哈希宽度和组件类型选择短标签和值存储。 |
| `async.cpp` | `emitAsyncQueues` 在顶层生成共用分频树，按实际时钟源选择同步或双时钟 FIFO。`emitCaller` 生成计数、掩码重载与数据打包。`bindAsyncChild` 向子树传递所需时钟与有效信号，转接原始读写请求。 |
| `queues.cpp` | `_procQueues`；Queue／QueueMP 端口及 RTL 实例，计数输入使用硬件计数位宽。 |
| `memories.cpp` | `_procBRAMAndROM` 生成存储器端口和实例。普通模式登记 ROM 资源文件，发布模式由 `emitROMData` 解析初始化数据并生成 SystemVerilog 常量数组。 |
| `verilator.cpp` | `genVerilatorTestMainCpp`；测试绑定、数组事务与复位，按同一边沿掩码同步驱动外部时钟，宽端口按 Verilator 存储布局转换。在 `sim_execute` 期间按具体端口的调用顺序执行 Tick 和同级流水线请求。在同一周期的多次求值间保留握手结果和响应，构造和复位期间不执行回调。 |
| `common.hpp` / `common.cpp` | `ArgPort`、字段表达式和参数展平。`addArrayPort` 为链表、组相联表、优先队列和编号池生成 HLS 数组、初始化及 RTL 连线，声明在 `detail.hpp`。 |
| `detail.hpp` | `rtlgen::detail::RTLGenContext`、内部处理阶段；集中持有代码缓冲区、异步端口辅助函数和调试映射。 |

**顺序约束**：先收集事务／连接／资源逻辑并检查 Register API 使用情况，再处理寄存器；API inline 完成后插入寄存器复位计算。文件级全局端口与方向 pragma 的 ABI 保持一致。RTLZZ 接入仍由根目录的 `rtlgen_rtlzz.cpp` 和 `rtlzz_bridge.cpp` 实现。

## src/rtlgen_rtlzz.cpp

**文件功能**：将 RTLGen 生成并经 APIInline 处理的 logic C++ 交给 RTLZZ 转换为 RTL并追加到 skeleton。

**主要函数**
- `appendLogicRTL(...)`：调用 RTLZZ 生成普通 logic 和各独立流水线 RTL，将流水线嵌入命名 generate 作用域，回填边界输出复位字面量，并汇集报告。每条流水线独立传递 `decomp`，共享只读的 `PipelineTimingConfig`。输入复位探测使用独立的默认配置。仅含流水线的模块也执行此步骤。
- `appendTextAsLines(...)`：将 RTLZZ 输出文本追加为代码行。
- `declaredSignal`、`indexSignals` 和 `finalizeDebug` 在框架及各 RTLzz 编译单元嵌入时合并真实信号名、流水线作用域、端口绑定、生成行和 VUL 源位置。单独标记直接使用点推导和外围流水线声明。
- `src/rtlgen/detail.hpp` 的 `EmissionScope` 给各资源、事务和连接新增的代码片段补上声明位置，保留用户语句与复位体位置。`src/elaboration/context.cpp`、`module_handlers.cpp` 和 `src/vulir/headers.cpp` 记录命名声明、连接、tick 与全局辅助代码的位置。`src/module/instantiate.cpp` 和 `transactions.cpp` 将这些信息传到静态实例。
- `src/rtlzz_bridge.cpp` 在调试模式使用 `TextAndStructured`，按编译单元过滤位置，用 `signal_lines`、`binding_lines` 分别记录内部名和外部绑定的 C++ 行号。

## tools/vulsimgen.cpp

- `runVulSimGen` 解析仿真、追踪和断点选项，调用 `parseVcppStaticProject`，处理报告和输出目录，经 [prepare](src/vulir/generation.cpp) 捕获并装配后调用 [generateSim](src/vulir/static/emit_sim.cpp)。
- [writeBuildScript](src/simgen/emit.cpp) 生成 `build.sh`、`release.sh`、`debug.sh`。三种模式分别在 `.vulsim-build/` 保存编译参数、目标文件、头文件依赖与链接记录。缺少 GNU make 或 `flock` 时回退到全量编译。`run.sh` 调用 `build.sh` 后向可执行程序转发参数。`VULSIM_REBUILD=1` 强制重编当前模式。[增量构建回归](regression/generator_sim_build.py) 检查重复运行、依赖变化和编译失败。

## tools/vulrtlgen.cpp 和 tools/vul-signal-tracer.cpp

- `vulrtlgen` 读取命令行参数、展开工程，处理报告和输出目录，经 [prepare](src/vulir/generation.cpp) 捕获并装配后调用 [generateRtl](src/vulir/static/emit_rtl.cpp)。[emitRtl](src/rtlgen/emit.cpp) 在普通模式为每个具体模块写出同名 `.sv.signals`，包含版本、模块名、作用域信号名、声明行和源位置列表。
- `vul-signal-tracer` 的 `parse`、`findSignal`、`resolve` 和 `trace` 处理参数、模块与作用域匹配、源码树重定位和源行展示。CMake 独立构建工具并放入 `build/install`。用法见[调试手册](doc/userguide/9-debugging.md)。

## src/pipeline_config.hpp / pipeline_config.cpp

`PipelineTimingConfig` 保存配置文件路径、各操作的系数和时序容差。`loadPipelineConfig` 用 nlohmann/json 读取 `pipeline-delays.json`，检查版本、重复键、操作名与系数，按 `default` 补全未指定的操作。主进程在创建工作进程和清理输出目录之前读取一次。

## src/rtlzz_bridge.cpp

**文件功能**：封装对 RTLZZ 编译接口的调用，并将其进度事件呈现为 stdout 上的单行动态状态。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：读取 logic C++，为 RTLZZ 安装带模块名的进度回调，以 `\r` 原地刷新当前阶段/优化轮次，结束或异常时收尾换行，并生成 SystemVerilog 文本。流水线使用所选原生或 CIRCT 后端，内部级数为 `latency−1`。普通计算流水线传递 valid 配置和输入复位值，含请求时传递事务端口的零起始级数。将 `decomp`、JSON 延迟模型和时序容差传入 `rtlzz::CompileOptions`，向调试报告写入未拆分的估算延迟、选用的拆分和各级延迟。

## src/rtlzz_bridge.hpp

**文件功能**：声明 RTLZZ 桥接函数、配置和结果结构。`RTLzzCompileConfig` 汇集编译选项，内含流水线级数、算术拆分开关、初值和端口配置 `RTLzzPipelineConfig`。`RTLzzLogicRTLResult` 包含 RTL、调试报告及输出复位值。

**主要函数**
- `generateLogicRTLWithRTLzz(...)`：声明 logic C++ 到 RTL 文本的转换入口。

## src/simgen.h

**文件功能**：声明仿真代码生成接口和生成结果结构。

**主要函数/类型**
- `StaticModuleCodeHpp`：保存模块声明/实现代码及 debug map。
- `StaticTestHarnessCodeHpp`：保存测试 harness 声明/实现代码。
- `genStaticModuleCodeHpp(...)`：声明按参数分组的模块仿真代码生成入口。
- `genStaticTestHarnessCodeHpp(...)`：声明测试 harness 代码生成入口。
- `genStaticTestMainHpp(...)`：声明 main 代码生成入口。

## src/simgen/

**文件功能**：生成 C++ 仿真模块、工程头文件和测试 harness。公共入口与结果结构保留在 `src/simgen.h`。

| 实现文件 | 主要函数与职责 |
|---|---|
| [project.cpp](src/simgen/project.cpp) | `Project::simgen` 选择仿真后端，生成包含测试台的工程。 |
| [emit.cpp](src/simgen/emit.cpp) | `emitSim` 使用已解析的追踪和断点计划，按实例生成仿真模块、测试台和构建脚本，复制运行库。 |
| [../emission/common.cpp](src/emission/common.cpp) | `genHeaderPrelude` 生成不依赖系统时间的 C++ 文件头。 |
| `async.cpp` | `emitAsync` 生成队列对象、别名、端点传递和初始化绑定。 |
| `clocks.cpp` | `emitClockSchedule` 按时钟分组直接调用顶层及独立调度的子实例。计算和提交共用边沿快照，按两侧有效沿的并集统一提交队列，最后推进相位。 |
| `array.cpp` | `ChildLayout` 按具体类分组，记录每个物理实例在组内的下标。`emitChildStorage` 生成连续对象数组、初始化、复位和提交循环。`emitSchedule` 按已分析的顺序合并连续调度。本地顺序仅包含继承时钟的子实例。所有子实例保留初始化和复位。`indexExpression` 选择常量、等差下标或静态表。 |
| [../emission/headers.hpp](src/emission/headers.hpp) / [headers.cpp](src/emission/headers.cpp) | 仿真与 Verilator 驱动共用 `genStaticConfigHeaderCode`、`genStaticBundle`、`genStaticBundleHeaderCode`、`genStaticGlobalHelperHeaderCode` 和 `genStaticProjectHeaderCode`。只生成工程头文件时可直接包含 `emission/headers.hpp`。 |
| `module.cpp` | `genStaticModuleCodeHpp` 为每组参数生成一个类，组装声明、实现与局部 Tick 调度。授权测试台直接访问嵌套实例，只在域内存在需要跨级等待的请求流水线时生成调度器。普通流水线用长度为 `latency−1` 的环形缓冲保存各输出和 valid，执行时读最老槽位，提交时覆盖该槽位并推进共享游标。无效输入只更新 valid，复位时计算初值并填满所有槽位。 |
| `pipeline.cpp` | `emitRequestPipeline` 在有效请求均位于第一级且没有延迟写回时直接调用同步函数。未使用和 `if constexpr` 舍弃的请求不占等待级。可能执行的后级调用或延迟 OREG、OVALID 写回使用协程保存输入副本和局部变量，首次挂起时取得时间轮索引。`checkpoints` 生成请求包装函数，两条路径都按值保存 ARG、按引用保存 RESP，先求实参再调用。只有流水线外层的 return 转到写回位置。 |
| `transactions.cpp` | `emitTransactions`；Request、Service、Query 包装及边界 Service 转发，阵列内的请求携带运行时对象下标，直接调用父类包装函数。共享子类对应多种父类时用 `std::visit` 选择父类。`ServiceCallGuard` 为模块和 Main 生成按端口检查的每周期调用断言，定义 `NDEBUG` 后省去标记存储和清理。 |
| `resources.cpp` | `emitResources` 生成状态组件实例、复位代码、周期提交和资源清单。预制件显式列出的 ROM 数据从静态文件表恢复，生成代码引用逻辑相对路径。`keyTraits` 为组相联表和优先级组件生成哈希函数，为组相联表生成完整键比较。流水线端点使用独立存储和半寄存器包装，普通输出由流水线计算函数复位。 |
| `hierarchy.cpp` | `emitHierarchy`；为父类中每种子类的每个 REQUEST 生成一个包装函数。`emitNeighborDispatch` 处理相邻偏移和边界端口，`emitRoutes` 保持广播顺序，`emitDispatch` 合并目标相同的调用。同一子服务数组的恒等映射直接转发编译期下标，其余子服务和通配 QUERY 共用数组下标映射。 |
| `tracing.cpp` | `emitTracing`；合并共享实例的采样点，按实例编号注册路径。`PortTrace::begin/end` 在调用前采集输入，返回后采集握手结果和 RESP，包括握手被拒绝的周期。寄存器在提交后采样，复位时跨时钟域递归采样。 |
| `harness.cpp` | `genStaticTestHarnessCodeHpp`、`genStaticTestHarnessHpp`、`genStaticTestMainHpp`；测试绑定、trace／断点集成及 main。接入全局时钟调度与队列提交。调试构建中 Main 的服务在判断握手前检查调用次数，提交和复位时清空标记。仅在本域最大请求流水线延迟大于 1 时配置共享协程调度器的环形队列，提交时推进时钟，复位时清空任务。 |
| `detail.hpp` | `simgen::detail::ModuleGenContext`；引用参数组的代表实例和追踪表，声明异步端口生成阶段，保存子实例布局、父类集合、类名及各代码段／调试映射，生命周期覆盖所有阶段。 |

[请求流水线专项](regression/generator_pipeline_requests.py) 用 `pipeline_requests` 验证同一模块中的同步调用和协程共存，用 `pipeline_bubbles` 的一级配置核对提前返回、握手、空泡、写回和复位。另检查显式长延迟下舍弃的后级调用、仅 OREG 写回和仅 OVALID 写回。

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
- `parsePath(...)` 和 `matches(...)` 按层级、下标和通配符匹配具体实例、寄存器数组、事务端口和参数叶字段。

## src/trace.hpp

**文件功能**：定义 trace 匹配规则、trace 信号和 trace 表。

**主要函数/类型**
- `VulTraceMatcher`：表示实例路径和信号路径匹配规则。
- `VulTracedSignal`：保存展平路径、位宽、整数属性、端口下标和 `TraceKind` 信号类别。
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

## src/validate.cpp / src/validate.hpp

**文件功能**：校验模块和全局符号、接口与连接；异步队列、端口、本地别名、流水线名称和端点参加模块级重名及全局名称冲突检查。

## src/vcpp.cpp / vcpp.hpp

`parseVcppStaticProject(...)` 保留既有签名。它把导入范围交给文本前端，将 VULIR、工程单元查找器、组件包单元读取器和构建选项交给 Core。`readPackage` 使用已选择的实现解析包内 C++ 依赖。构建组件模板和检查接口也走同一声明树。

## src/vulir/

| 入口 | 职责 |
| --- | --- |
| [model.hpp](src/vulir/model.hpp)、[kinds.cpp](src/vulir/kinds.cpp) | VULIR 0.1 的文档、入口、导入槽、来源、四种单元和 57 种声明。节点表定义类别、上下文和标量字段。 |
| [input.hpp](src/vulir/input.hpp) | `Design` 分离文档和外部环境。`UnitView` 只读借用单元和环境。`UnitLookup` 按逻辑模块名提供单元，下次调用前复制为拥有存储的 `UnitBundle`。 |
| [document_schema.hpp](src/vulir/document_schema.hpp)、[document_schema.cpp](src/vulir/document_schema.cpp) | `describeKinds` 和 `describeKind` 公开文档层字段规范。 |
| [schema.hpp](src/vulir/schema.hpp)、[schema.cpp](src/vulir/schema.cpp) | 转引文档字段规范，提供命令、链接能力、严格投影与批内 ID 预留。 |
| [edit_plan.hpp](src/vulir/edit_plan.hpp)、[edit_plan.cpp](src/vulir/edit_plan.cpp) | [编辑器工作区](doc/vulir/09-workspace.md)的结构改名计划、覆盖检查及正反向变更清单。 |
| [code_codec.hpp](src/vulir/code_codec.hpp)、[code_codec.cpp](src/vulir/code_codec.cpp)、[document_json.hpp](src/vulir/document_json.hpp)、[document_json.cpp](src/vulir/document_json.cpp) | `parseCode` 按各段标签读取明文或 Base64，`formatCode` 选择输出表示。`readCodeJson` 和 `writeCodeJson` 按 JSON Pointer 定位错误。草稿、快照共享代码字段遍历，编辑器、分析视图和组件工具复用同一编解码器。 |
| [draft.hpp](src/vulir/draft.hpp)、[draft.cpp](src/vulir/draft.cpp)、[document_records.hpp](src/vulir/document_records.hpp) | [VULIR-Draft v2](doc/vulir/10-exchange.md) 声明交换和草稿读写，兼容 v1。与快照共用库内原始成员映射，读取前先规范化代码。草稿仅持久化 Document。见 [JSON Schema](doc/vulir/vulir.schema.json) 和[固定样本](doc/vulir/example.vulir.json)。 |
| [load_units.cpp](src/vulir/load_units.cpp)、[load_units.hpp](src/vulir/load_units.hpp) | 独立查找并复制选定模块，计划中记录声明 ID 和资源槽的冲突重映射。 |
| [operations.hpp](src/vulir/operations.hpp)、[operations.cpp](src/vulir/operations.cpp) | `Project::execute` 按命令类型创建注册的处理器，查询返回副本。`readRevision` 取得独立设计和本次解析器。`applyBatch` 在工作副本上按序执行，末尾检查一次格式，成功产生一个撤销单元。`trySetProvider`、写入和历史操作在提交前准备模块查找器。普通撤销和重做沿用当前工厂，跨越 `ReplaceDesign` 时交换工厂。失败重试见[模型测试](regression/vulir_editor.cpp)。 |
| [commands.hpp](src/vulir/commands.hpp)、[editor_internal.hpp](src/vulir/editor_internal.hpp) | 编辑器命令、返回值、树内位置和来源管理。按修订复用位置与关系索引，批内只查询工作副本。[queries.cpp](src/vulir/queries.cpp) 按作用域、字段和深度投影，[patch.cpp](src/vulir/patch.cpp) 交换局部字段，[tree.cpp](src/vulir/tree.cpp) 移动、复制、包装与提升节点。 |
| [references.cpp](src/vulir/references.cpp)、[hardware.cpp](src/vulir/hardware.cpp) | 已加载声明的结构引用及覆盖范围，普通和异步连接、实例、绑定、版本和端口编辑。见[编辑器命令](doc/vulir/08-editor.md)和[模型测试](regression/vulir_editor.cpp)。 |
| [diagnostic.hpp](src/vulir/diagnostic.hpp)、[navigation.cpp](src/vulir/navigation.cpp) | `ErrorCode` 统一整数和错误名。`Diagnostic` 携带消息、JSON Pointer、单元及节点 ID。[绑定](src/vulir/bind.cpp)和[特化](src/types/specialize.cpp)通过 [SourceRef](src/vulir/source_ref.hpp) 和 [LocatedError](src/vulir/location_error.hpp) 保留最内层来源。[异步连接](src/module/async.cpp)在生成实例名前检查维数和下标。`locate` 和 `visitElements` 遍历文档定位元素。 |
| [validate.cpp](src/vulir/validate.cpp) | `checkFormat` 接受未完成的树。`checkSyntax` 对所有分支检查版本、作用域、端点、入口、依赖和来源。`validate` 与 `validateUnit` 提供抛异常接口。`checkAll` 有序收集独立错误并报告截断。`headerOrder` 在依赖相同的情况下按原始单元顺序处理。 |
| [declaration.cpp](src/vulir/declaration.cpp)、[fields.cpp](src/vulir/fields.cpp) | 为每次特化生成独立可变的 `Declaration`。普通和异步端点、队列端、子实例选择器及维度直接传到模块静态化。声明序号与源码坐标分开，嵌套作用域、字段、绑定、哈希和复位代码已结构化。 |
| [headers.cpp](src/vulir/headers.cpp)、[bind.cpp](src/vulir/bind.cpp) | 按依赖顺序从头文件节点直接绑定全局常量、类型及辅助代码。对模块和组件接口进行特化，生成 `VulBoundModule`。 |
| [harness.cpp](src/vulir/harness.cpp) | 展开前分别求请求和测试台顶层实参并合并，展开后从节点读取测试台，匹配 REQUEST、SERVICE 及 QUERY 的静态签名。 |
| [project.hpp](src/vulir/project.hpp)、[project.cpp](src/vulir/project.cpp) | Core 提供 [`Project::assess`](src/vulir/assess.cpp)，直接检查 `Editable`、`Valid`。请求 `Buildable` 时通过[仿真](src/vulir/assess_sim.cpp)或 [RTL](src/vulir/assess_rtl.cpp) 能力对象调用后端，缺少对应能力时返回 `IR_UNSUPPORTED`。见[链接说明](doc/vulir/09-workspace.md#字段和能力发现)。`check` 分级检查，独立可综合性检查预留。`analyze` 通过 `elaborate` 展开，按实际实例树返回文档中可达、不可达的模块单元 ID。`BuildOptions` 可临时覆盖入口、配置组件和目标。 |
| [snapshot.hpp](src/vulir/snapshot.hpp)、[snapshot.cpp](src/vulir/snapshot.cpp)、[archive.hpp](src/vulir/archive.hpp) | 封存文档、规范化请求、组件选择、已读单元和二进制依赖。快照新写 v2、兼读 v1，先检查原表示摘要再在副本中解析代码。通过 [BuildSession](src/elaboration/session.cpp) 记录和离线重放，重放禁止执行生成器。 |
| [staticizer.hpp](src/vulir/staticizer.hpp)、[candidate.cpp](src/vulir/staticizer/candidate.cpp) | `captureStatic` 用 [CaptureChecks](src/vulir/capture_checks.hpp) 分析一次，调用 `captureRecords`、构造并校验 `Valid` 候选，复核输入。捕获、正式发布和普通生成的调用次数见 [publication.py](regression/vulir_static/publication.py)。 |
| [unit_binding.hpp](src/vulir/unit_binding.hpp)、[bindings.cpp](src/vulir/staticizer/bindings.cpp) | 前端与中间层共用包单元身份和校验规则。`bindPackageUnits` 注册绑定，按 [PackageRequest](src/component/package.hpp) 匹配角色、路径、实现 ID 和请求键，校验摘要并恢复头文件和 ROM。指定 [`--export-missing-unit DIR`](doc/vulir/13-staticizer.md#动态接口和生成实现) 时，`MissingUnit` 保留缺失单元的字节和请求，CLI 在 `IR_PROVIDER` 时发布到新目录。见[绑定回归](regression/vulir_static/units.py)。 |
| [static/capture.cpp](src/vulir/static/capture.cpp)、[storage.cpp](src/vulir/static/storage.cpp)、[emit.cpp](src/vulir/static/emit.cpp) | FULL 的 `freezeStatic` 只发布读回后试生成成功的快照。候选和磁盘加载共用完整性校验，独立后端按清单装配和生成。 |
| [static/records.hpp](src/vulir/static/records.hpp)、[codec.cpp](src/vulir/static/codec.cpp) | [Schema 生成程序](regression/vulir_static/schema.cpp)和读取器共用字段表。形状检查后核验原始摘要，再规范化 Code 并检查片段和引用。见[样本构造](regression/vulir_static/sample.py)和[损坏输入测试](regression/vulir_static/negative.py)。 |
| [capture_records.cpp](src/vulir/static/capture_records.cpp)、[tree.cpp](src/vulir/static/tree.cpp)、[inputs.cpp](src/vulir/static/inputs.cpp) | 上层捕获定义、实例与执行计划，封存运行库、时序、ROM、组件和观测计划。[driver_headers.cpp](src/vulir/static/driver_headers.cpp) 按[驱动共享规则](src/driver_contract.hpp)模拟生成头可见性，结合 `--header` 和包含目录预处理，再隔离复核。`inputs.driverHeaders` 记录[私有依赖](doc/vulir/12-static.md#测试驱动的私有头)。 |
| [validation_definitions.cpp](src/vulir/static/validation_definitions.cpp)、[topology.cpp](src/vulir/static/topology.cpp)、[files.cpp](src/vulir/static/files.cpp) | 读端校验定义、拓扑和输入引用，观测计划见 [validation_trace.cpp](src/vulir/static/validation_trace.cpp)。 |
| [assemble_definitions.cpp](src/vulir/static/assemble_definitions.cpp)、[assemble_tree.cpp](src/vulir/static/assemble_tree.cpp)、[assemble_inputs.cpp](src/vulir/static/assemble_inputs.cpp) | 按冻结的定义、实例、动作和输入表装配。跨进程回归入口为 [vulir_static.py](regression/vulir_static.py)。 |
| [view.cpp](src/vulir/view.cpp) | `Analysis::view`、`FrozenBuild::view` 返回独立的只读 JSON 视图，可查询实例、绑定、连接、端口、调度和资源摘要。`DesignView` 读入旧视图时将服务 `ready` 字符串分段转为代码对象。`navigation()` 按声明、层级和坐标定位实例、端口及连接，区分实时修订和快照。 |
| [artifacts.hpp](src/vulir/artifacts.hpp)、[delivery.cpp](src/vulir/delivery.cpp) | `deliver` 在独立临时目录生成，`collect` 收集相对路径、文件字节和可执行文件名，归一化临时路径后通过 `MemorySink` 或 `DirectorySink` 交付。 |

[设计组件表](doc/vulir/02-components.md)按种类列出声明字段和允许位置。[工程操作表](doc/vulir/03-operations.md)列出内置命令和自注册方式。[计数器示例](doc/vulir/06-example.md)演示编辑、检查和生成。修改声明时同时核对字段表、文本读取、结构检查、特化和 [VULIR 回归](regression/vulir.py)。

[改名回归](regression/vulir_rename.cpp) 对同一工程运行三路生成，与原始 C++ 事务核对。[模型基准](regression/vulir_bench.cpp) 测量热查询与单改、批改开销。

## src/vulcpp/

- [convert.hpp](src/vulcpp/convert.hpp) 和 [convert.cpp](src/vulcpp/convert.cpp) 的 `convertUnit`、`convertProject`、`convertPackageUnit` 返回独立持有数据的 `Design` 或诊断。包单元用显式逻辑名及角色导出。工程导出在入口之外按模块名收集所有本地模块，头文件与模块分别按物理文件身份去重，同名异文件报错。[跨进程回归](regression/vulcpp2ir.py) 用[独立读取器](regression/vulir_document_reader.cpp)校验文件，并核对[内存文档](regression/vulcpp_reference.cpp)和[后端输出](regression/vulir_import.cpp)。
- [discovery.cpp](src/vulcpp/discovery.cpp) 的 `readEntry` 通过 `module_parser.cpp` 和 `test_parser.cpp` 扫描 TOP 和 PROJECT，确定顶层和工程目录。头文件查找优先级依次为命令行、Main PROJECT、Top PROJECT、Top 所在目录。头文件之间的 include 转成 ID 依赖。`Sources::files` 按模块名建立索引，跳过指定的预制件目录和缓存。
- [project_parser.cpp](src/vulcpp/project_parser.cpp) 的 `readProject` 用一次 `ReplaceDesign` 装入头文件、顶层和可选测试台，清空历史并安装查找器。子模块按需转换和缓存，未引用的重名工程文件保留到引用时诊断。组件重名在导入时检查。见[路径回归](regression/smoke_paths.py)。
- [source_files.hpp](src/vulcpp/source_files.hpp) 校验各文件角色及扩展名，`common.cpp` 读取路径和覆盖参数。[declaration_args.cpp](src/vulcpp/declaration_args.cpp) 规范化位置参数、命名参数和缺省值，拒绝重复绑定与已弃用的拼写。
- [reader.cpp](src/vulcpp/reader.cpp) 的 `readUnit` 递归读取 INTERFACE、VERSION、WHEN 等全部结构块。测试台实参与系统头单独保存。ROM 初始化路径留在环境中，节点仅保存槽名。[reload.cpp](src/vulcpp/reload.cpp) 的 `matchReload` 按图形来源或父级及名称匹配两次读入的声明。
- [ir_fields.cpp](src/vulcpp/ir_fields.cpp) 读取成员、枚举、参数、哈希、交错 ARG/RESP、子实例选择器和异步端点。[pipeline_reader.cpp](src/vulcpp/pipeline_reader.cpp) 读取两种流水线的端点、固定请求级数与 STAGE 起始处的 STATE。

## src/elaboration/ 中的声明处理

- [versioning.cpp](src/elaboration/versioning.cpp) 从已校验的声明数组选择实现，并在 WHEN 求值后核对有效服务和查询。`context.cpp` 维护符号表和调试信息。
- [module_handlers.cpp](src/elaboration/module_handlers.cpp) 和 [ports.cpp](src/elaboration/ports.cpp) 处理已特化的模块字段。Tick 的代码、声明及逐行位置保存在同一个 `VulTickBlock` 中。异步端口、队列及连接由 `async_handlers.cpp` 处理。
- [staged_handlers.cpp](src/elaboration/staged_handlers.cpp) 处理有效级序、局部 STATE 和边界。固定延迟流水线的端点、valid 配对和请求级数由 `module_handlers.cpp` 与 `src/module/resources.cpp` 检查。

## src/vullib.hpp

**文件功能**：定义生成输出时需要复制的 VUL runtime 文件清单。

**主要函数/类型**
- `VulLibFiles` 和 `VulRTLLibFiles` 分别列出 C++ 仿真和硬件 RTL 所需的运行库文件，包括异步队列实现。`VulRTLDriverHeaders` 列出普通模式和 `--test-release` 所需的 Verilator 驱动头文件。两种生成器均按测试台用法复制 `VulTestHeaders`。
- `copyVulLibFiles(...)` 按清单复制运行库。仿真头文件保留相对路径，`main.cpp` 和独立的 `.sv` 文件位于生成目录根部。
- [copy_vullib.cmake](cmake/copy_vullib.cmake) 枚举运行库的 `.h`、`.hpp`、`.cpp` 和 `.sv`，调用 `vul_stage_assets` 按原目录结构更新构建目录与安装包。

## vullib/

| 目录 | 文件与职责 |
|---|---|
| 根目录 | `common.h` 提供基础类型，`fixint.hpp` 实现定宽整数，`vullib.h` 汇总运行库接口。`defhelper.hpp` 和 `run.hpp` 供编辑器解析设计和测试台。 |
| `collections/` | `idpool`、`linkedlist`、`map` 的 C++ 与 SystemVerilog 实现。 |
| `memory/` | `storage.hpp` 实现寄存器和寄存器数组，`ram.hpp` 与 `ram_generic.sv` 提供存储器模型。 |
| `queues/` | `queue`、`priorityqueue`、`asyncqueue` 的 C++ 与 SystemVerilog 实现。 |
| `runtime/` | `main.cpp` 提供仿真入口，`pipeline.hpp` 管理流水线协程，`trace.hpp` 声明采样接口和断点条件，`vcdrecord.hpp` 处理事务清零及断点历史。`update_bits` 原地更新各信号的位串并识别同周期恢复的值，`append_value_change` 直接写入输出缓冲区。普通记录使用 `to_chars` 写时间戳，断点导出复用行缓冲。见 [波形回归](regression/generator_trace.py)。 |

## regression/generator_trace.py

`transaction_case` 验证寄存器和事务逐周期波形、握手、过滤和断点。`array_case` 检查多维转发及停拍。`component_case` 比对泛型 FIFO 内外的响应字段并检查断点触发周期。`generated_case` 和 `runtime_case` 覆盖宽整数、实例路径、运行库输入检查和退出时的波形提交次数。

## regression/vullib/

- `regression/vullib.py` 接入两级回归。按级别编译和运行 C++ 测试，在完整回归中用 Verilator 执行 C++ 与 SV 的逐周期比对。
- `cpp/fixint.cpp`、`cpp/ub_safety.cpp` 和 `cpp/sim_paths.cpp` 检查整数运算、边界行为、编号池和宽键映射。后者同时运行断言版与发布版。
- `cpp/queue_test.cpp` 和 `cpp/queue_ub_stress.cpp` 检查单宽和多宽队列。
- `cpp/ram.cpp`、`cpp/ram_ub_stress.cpp`、`cpp/storage_ub_stress.cpp` 和 `cpp/storage_write_contract.cpp` 检查存储器、寄存器与数组的优先级、随机读写和重复写断言。
- `cpp/pipeline.cpp` 检查流水线调度器的唤醒顺序、跨级延迟和复位。`cpp/vcd.cpp` 检查波形数据位宽及刷盘行为。
- `rtl/Components.sv` 直接实例化运行库的 12 个 SV 模块。`rtl/compare.cpp` 驱动时钟、复位和固定种子请求，逐周期对照 C++ 模型，并单独跟踪异步队列顺序和容量。

## 分频时钟、独立时钟域和 ASYNCQUEUE 配套文件

| 文件 | 职责 |
|---|---|
| `vullib/defhelper.hpp` | 为编辑器提供异步端口、队列及连接宏。 |
| `vullib/queues/asyncqueue.hpp` | `vulasync::Queue` 短队列和环形存储、端点句柄、掩码压紧及调用断言。`Crossing` 以累计数量模拟两级同步。 |
| `vullib/queues/asyncqueue.sv` | `VulClockDivider` 按指定相位产生同源派生时钟。`VulAsyncQueue` 按共同源时钟和两端脉冲读写。`VulCdcQueue` 使用逐槽请求、确认及两级同步器。 |
| `vullib/run.hpp` | 为测试台编辑提供边沿掩码和分阶段调用声明。 |
| `example/cdc/Top.vul` | 在可停钟的分频子树中实例化链路。 |
| `example/cdc/Link.vul` | 指定独立源及分频，连接队列并提供状态观测。 |
| `example/cdc/Producer.vul` | 用数量和稀疏掩码发送连续序号。 |
| `example/cdc/Receiver.vul` | 消费数据并计算顺序摘要。 |
| `example/cdc/Main.utb` | 以对端边沿到期时间核对随机时钟、可读性和容量返回。 |
| `regression/clock_schedule/Top.vul` | 同频错相和显式根时钟实例。 |
| `regression/clock_schedule/Island.vul` | 在域内调用普通子服务，并观察嵌套时钟和独立源。 |
| `regression/clock_schedule/Counter.vul` | 记录所在时钟的有效沿数。 |
| `regression/clock_schedule/Ordered.vul` | 用负优先级服务检查本地执行顺序。 |
| `regression/clock_schedule/Main.utb` | 逐时隙核对相位、停钟、复位和域内服务。 |
| `regression/generator_scheduling_connectivity.py` | 验证调用和优先级环、全局直接调度、分频阵列流水线调度器归属。 |
| `regression/cdc/Top.vul` | 组合异源回复和同源分频数据通路。 |
| `regression/cdc/Feed.vul` | 统计独立时钟接受的序号。 |
| `regression/cdc/Relay.vul` | 在分频域转接两个端口。 |
| `regression/cdc/Echo.vul` | 在独立源的二分频域接收并回复。 |
| `regression/cdc/Main.utb` | 核对停钟转接、同源直传和单槽跨域确认。 |
| `example/asyncqueue/Top.vul` | 组合分频子模块和命令、数据、结果三条队列。 |
| `example/asyncqueue/Sender.vul` | 交替使用数量与稀疏掩码发出数据。 |
| `example/asyncqueue/Relay.vul` | 转接读写端口，嵌套分频并引出查询。 |
| `example/asyncqueue/Receiver.vul` | 按有效数量消费并回送摘要。 |
| `example/asyncqueue/Main.utb` | 以软件队列逐周期核对三条路径的可见状态。 |
| `regression/asyncqueue/header.uh` | 共享结构体载荷 Packet。 |
| `regression/asyncqueue/Top.vul` | 不同深度队列和分频阵列连线。 |
| `regression/asyncqueue/Domain.vul` | 批量消费并连接域内事务。 |
| `regression/asyncqueue/Timed.vul` | 分频域第三级流水线请求。 |
| `regression/asyncqueue/Capture.vul` | 接收请求并保存最近结果。 |
| `regression/asyncqueue/Main.utb` | 核对阵列数据、延迟和复位时序。 |
| `regression/generator_asyncqueue.py` | 非法声明诊断、非法操作断言、嵌套分频与独立时钟仿真及发布配置检查。 |
| `regression/tools/lite.py` | 并行运行日常回归及显式指定并发度的完整回归。优先调度长任务，设置 lite 的 Verilator 编译选项，管理工程日志和组件验收报告。 |
