# VUL 预制件生成器文件协议 V1

VUL 工具在构建机上通过 UTF-8 JSON 文件调用生成器。清单的 `format_version` 与协议的 `protocol_version` 都是整数 1，两者独立演进。调用方和生成器必须使用受支持的协议版本。生成器无需链接编译器或依赖 Python。

- [清单 Schema](manifest.schema.json) 定义包与生成器入口。
- [协议 Schema](protocol-v1.schema.json) 定义请求、描述结果和生成结果。路径、模块身份、依赖、类型和实际接口还须通过工具校验。
- [Python SDK](../userguide/components/09-protocol-v1.md#python-sdk) 提供等价的对象接口。其他语言可直接读写下述文件。

## 调用阶段

1. 库索引只读名称和清单。静态接口由 VUL 前端解析。动态接口的参数声明也必须完全静态可读。
2. 实参绑定后，仅对动态接口调用 `describe`。工具将返回的声明连同静态参数声明交给同一解析器，检查约束、派生、导出和端口并冻结规格。单独预览允许存在尚未从连接推导出的 ASYNC 字段。
3. 工具按后端和清单顺序选中第一条匹配规则。在规格完整且需要生成实现时，才执行该规则的 `generate`。出错直接停止。一个包可以对不同后端或目标选择不同实现。
4. 每次调用使用新工作目录。生成器应在收到的输出位置写完文件后退出，成功状态码为 0。工具校验文件和协议，将代码送入所选后端的正常处理路径。脚本不参与仿真周期。

使用生成器须先[授权](../userguide/components/09-protocol-v1.md#运行与授权)。进程失败、超时或结果校验失败均终止当前操作。标准输出和错误输出仅供诊断。

## 清单

清单根对象和新版实现规则允许用 `x-组织名` 或 `extensions` 对象存储自有元数据。工具不会将这些键解释为规则。旧版 `simulation` 和 `rtl` 规则仍按原来的固定字段集解析。测试矩阵和调用方配置单独保存。

静态接口的 `interface` 为相对路径。动态接口使用含 `parameters` 和 `describe` 的对象，见 [Gauge 清单](../userguide/components/09-protocol-v1.md#为计数器声明入口)。描述和生成阶段可以共用一个程序，也可分别指定。

`parameters` 按定义顺序列出。每个参数包含 `name` 和 `kind`。整数、布尔、类型和选项对应 `int`、`bool`、`type`、`option`。默认值可写 JSON 整数、布尔或 VUL 表达式字符串。类型参数省略 `default` 表示必填。选项还需 `options` 字符串数组及有效默认值。

`produces` 必须显式列出可能返回的种类。VUL 可用于任意后端，SV 仅用于 rtl，cpp_model 仅用于 sim。规则的 `when` 可用常量表达式、`MODE == NORMAL`、`bitwidth(T)`、`T.width`、`T.signed`、`T.kind`、`T.name` 和目标属性。示例为 `target.vendor == 'vendor_a' && bitwidth(T) <= 64`。target 公开 backend、route、vendor、family 和布尔 release。describe 无权根据目标改变接口。

跨包引用使用包内别名。下例的生成代码可写 `CHILD_INSTANCE(Stage, d);`。被引用包应能通过相同的 `-c` 或 `-C` 搜索到。版本字符串要求精确匹配，记录中可加 `digest` 锁定内容。单文件包的版本为 1.0.0。

```json
{"dependencies":{"Stage":{"module":"DelayLine","version":"1.0.0"}}}
```

## 独立可执行程序

工具把脚本或可执行文件的路径与参数分别传给进程，下面的绝对路径仅作示意。

```sh
generator --input /work/request.json --output /work/spec.json
generator --input /other/request.json --output /other/generated
```

请求中以下字段适用于两个阶段。

| 字段 | 内容 |
| --- | --- |
| protocol_version、operation | 整数 1 以及 describe 或 generate |
| component、version、semantic_key | 模板名、包版本、与实例路径无关的语义摘要 |
| parameters、options、derived | 按名字索引的整数和布尔实参、选项名、派生值 |
| types、type_table | 类型参数名到布局、类型名到布局的字典 |
| exports | types 为公开布局字典，values 为公开常量字典 |

布局包含 name、width、kind、signed。width 为硬件打包位数。struct 的 fields 按源声明顺序排列，记录 name、type、offset、width、dimensions，offset 从最低位起算。alias 的 element 指向 type_table 条目，dimensions 保留数组形状。enum 的 values 保留各项名字、顺序和数值。每个引用均由前端从已解析类型生成。禁止使用宿主内存布局推算宽度。

响应必须回写整数 `protocol_version: 1`。不可添加响应种类未声明的顶层字段。

### describe

额外输入 `schema` 为规范化参数模式。输出位置为文件，`interface` 为 VUL 接口文本，参数声明由工具追加到文本之前。可选的 `constraints` 为检查结果数组，任一 `ok` 为 false 时以对应消息终止。下例返回一个只读查询。

```json
{"protocol_version":1,"interface":"QUERY(count, uint32_t);",
 "constraints":[{"ok":true,"message":"STEP must be in [0, 65535]"}]}
```

### generate

额外输入为规则 `provider`、稳定的专用标识符 `module`、`target` 以及冻结的 `spec`。spec 具有 requests、services、queries、async_ports、timing、exports 和空的 incomplete 列表。事务保留 handshake、dimensions 及按声明顺序排列的 arguments。声明了优先级的服务还会携带 priority。每项参数具有 type、width、direction 和 name，direction 为 ARG 或 RESP。标量 dimensions 是空数组，与 [1] 不同。async_ports 的 direction 为 enq 或 deq，width 为通道数，element_width 为单个元素的位宽。

输出位置为预先建立的目录，在其下写入 `result.json` 和实际文件。生成器无法通过结果覆盖公开规格。入口、辅助文件和私有模块均用目录内相对路径，用斜杠分隔。禁止绝对路径、空段、点号段、越界、反斜杠、符号链接、设备文件和重复文件。协议 JSON 文件上限 16 MiB。

```json
{"protocol_version":1,"kind":"vul","entry":"model.vul",
 "private_modules":["Bank.vul"],"files":["helper.hpp","data.mem"]}
```

VUL 的入口只写实现体。私有文件名的主干就是模块名，不能覆盖依赖别名。工具会检查实现签名。files 可列出明确依赖的头文件和编译单元，headers、data 也可单列。

```json
{"protocol_version":1,"kind":"sv","module":"Gauge_g…","entry":"gauge.sv",
 "sources":["helpers.sv","gauge.sv"],"files":["defs.svh"],"parameters":{},"ports":{}}
```

示例中的省略号仅作示意，实际 `module` 必须等于输入指定的完整名称。sources 为有序编译单元，入口必须出现一次。建议用相同的名称后缀区分专用辅助模块。参数固化时留空映射。方向和握手引脚遵守 [SystemVerilog 端口规则](../userguide/components/06-implementations.md#systemverilog-实现)。发出 REQUEST 的实现还需声明 dependencies。

实参绑定之后，SV 接口检查覆盖引脚名、方向、位宽、展开后的数组维度和缺失的 include 文件。事务数组沿用 SV 的 `pin[N]` 声明，索引从 0 递增。接口检查只证明该配置可以接入，时序行为须通过测试台验证。普通 `inspect` 无需 Verilator。

```json
{"protocol_version":1,"kind":"cpp_model","entry":"model.hpp","class":"Model",
 "sources":["math.cpp"],"methods":{"count":"read_count"},
 "dependencies":{"calls":{},"combinational":{},"state":"committed"}}
```

cpp_model 使用与静态清单相同的[类模板和调度摘要](../userguide/components/06-implementations.md#c-行为模型与周期契约)。`calls` 从调用方映射到可能发出的 REQUEST 名称数组，`combinational` 从输出映射到输入依赖。必须声明 `"state":"committed"`，同一周期内的查询只能观察已提交的状态。缺失必要依赖将导致调度诊断。

## 生成式 C++ 模型的兼容性

使用同一配置的不同实例保有独立状态。不同配置可以复用类名、方法名和局部辅助文件名。入口文件结束时恢复头文件保护宏和辅助头中的宏。SDK 和独立程序遵守相同的规则，`vulcomp generate` 导出生成器原文。

请将 `#include` 写在文件顶层。用 `Model` 和 `increment` 这样的名字引用本配置内的符号，前导 `::` 会查找全局作用域。标准库头和工程公共声明仍在全局作用域中。需要提供全局符号的代码（如 `extern "C"` 定义）须由作者保证链接名唯一。静态清单直接引用的 C++ 模型继续使用原有作用域。

## 包内容摘要

目录包和归档使用相同的文件集合。排除包根的 `.vulcomp-stubs.json` 和指定的缓存目录。包内容摘要按相对文件名升序，将每个 UTF-8 文件名、一个零字节、该文件 SHA-256 的小写十六进制串依次拼接，最后对整串计算 SHA-256。单文件组件直接计算文件 SHA-256。解包临时路径和时间戳不影响结果。
