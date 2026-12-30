# VULIR 0.1 工程接口

VULIR 用一棵有序的声明树表示 VUL 设计。前端将源码导出为 [Draft](10-exchange.md)，编辑器也可用 C++ 命令从空工程创建同样的设计。[中间层](13-staticizer.md)用 Core 绑定参数、选择实现、展开实例并调度，将静态模型和所需文件封存为 [VULIR-Static](12-static.md)。仿真和 RTL 后端各自可直接读取并生成工程。三层可以分别构建，也可以在 FULL 中用内存传递数据。

[06 计数器示例](06-example.md)给出最小输入和预期结果。查某个组件的字段时，从 [02 设计组件](02-components.md) 找到 `kind`，再按 [03 工程操作](03-operations.md) 中的参数创建或修改节点。

分层构建、外部 C++ 工程和服务交接见 [VULIR 接入指南](../development/vulir.md)。验证和维护步骤见[回归说明](../../regression/README.md#vulir-专项)。

## 目录

| 章节 | 解决的问题 |
| --- | --- |
| [01 工程与数据模型](01-model.md) | 4 种单元分别保存什么，如何区分 ID、模块名、入口和导入槽 |
| [02 设计组件与声明节点](02-components.md) | 57 种节点对应哪些 VulCPP 声明，允许放在哪里，需要哪些字段 |
| [03 工程操作与撤销重做](03-operations.md) | 如何原子提交批次、切换模块查找器、在工厂失败后重试撤销或重做、注册可逆操作 |
| [04 工程状态、检查与诊断](04-validation.md) | 怎样区分 `Editable`、`Valid` 和 `Buildable`，如何按错误码和结构路径定位问题 |
| [05 入口、展开与生成](05-generation.md) | 怎样设置 Top、依赖和目标，如何从返回值重建仿真或 RTL 工程 |
| [06 计数器示例](06-example.md) | 修改位宽、撤销和生成后应得到哪些状态、文件和读数 |
| [07 构建快照](07-snapshot.md) | 捕获、存取与重放的接口、格式版本和完整性约束 |
| [08 设计浏览、编辑与结构引用](08-editor.md) | 按字段及深度查询、局部修改、移动和复制子树、查看引用、编辑连接与实例 |
| [09 编辑器工作区](09-workspace.md) | 字段发现、严格读取、批量编辑、结构改名、来源导航、草稿保存与依赖装入 |
| [10 VulCPP 转换与 VULIR 声明交换](10-exchange.md) | `vulcpp2ir` 的参数与结果，按[格式规范](vulir.schema.json)导出并读回[声明文档](example.vulir.json) |
| [11 命令行构建与本地服务](11-build.md) | 使用 `vulbuild` 和 `vulserver` 绑定资源、生成工程、导出和重放目标快照 |
| [12 VULIR-Static 静态快照](12-static.md) | 固定一条路线，连同已展开的硬件、执行顺序和生成输入交付，在新进程中直接生成工程 |
| [13 从 Draft 独立生成 Static 候选](13-staticizer.md) | 用 `vulir2static` 或 C++ 接口捕获候选，绑定组件单元与动态请求 |

## 选择链接目标

在仓库的 [CMake 工程](../../CMakeLists.txt) 中使用 C++20。按调用的接口链接对应目标，CMake 会带入传递依赖。

| 组件 | CMake 目标 | 常用入口 |
| --- | --- | --- |
| 声明树和文档编解码 | `vulir_document` | [数据结构](../../src/vulir/model.hpp)、[字段规范](../../src/vulir/document_schema.hpp)、[格式与语法检查](../../src/vulir/validate.hpp)、[encodeDraft、decodeDraft](../../src/vulir/draft.hpp) |
| VulCPP 独立转换 | `vulcpp_to_vulir` | [convertUnit、convertProject、convertPackageUnit](../../src/vulcpp/convert.hpp) |
| 工程编辑 | `vulir_model` | [命令和历史](../../src/vulir/operations.hpp)、[EditPlan](../../src/vulir/edit_plan.hpp) |
| 将文本工程装入编辑器 | `vulcpp_frontend` | [readProject、readHeaders](../../src/vulcpp/project_parser.hpp)、[matchReload](../../src/vulcpp/reader.hpp) |
| 语义检查和实例展开 | `vulcore` | [Project::check、Project::analyze、elaborate](../../src/vulir/project.hpp) |
| 快照捕获和独立重放 | `vulcore` | [captureSnapshot、saveSnapshot、loadSnapshot、analyzeSnapshot](../../src/vulir/snapshot.hpp) |
| 静态清单格式检查与代码解码 | `vulstatic_format` | [checkStaticShape、normalizeStatic](../../src/vulir/static/codec.hpp) |
| 独立捕获和校验候选 | `vul_staticizer` | [captureStatic](../../src/vulir/staticizer.hpp)、[bindPackageUnits](../../src/vulir/staticizer/bindings.hpp) |
| 静态快照冻结与试生成 | `vulstatic_capture`（FULL） | [freezeStatic](../../src/vulir/static_capture.hpp) |
| 读包与另存 | `vulstatic_reader` | [loadStatic、saveStatic](../../src/vulir/static/reader.hpp)、[只读表](../../src/vulir/static/model.hpp) |
| 单后端离线生成 | `vulstatic_sim` 或 `vulstatic_rtl` | [emitStaticSim、emitStaticRtl](../../src/vulir/static.hpp) |
| 按静态目标分派 | `vulstatic`（FULL） | [emitStatic](../../src/vulir/static.hpp) |
| C++ 仿真生成 | `vulsim_backend` | [Project::simgen](../../src/simgen/project.cpp) |
| SystemVerilog 生成 | `vulrtl_backend` | [Project::rtlgen](../../src/rtlgen/project.cpp) |
| 工程状态检查 | `vulcore`，请求 `Buildable` 时还需对应的 `vulsim_backend` 或 `vulrtl_backend` | [Project::assess](../../src/vulir/assess.cpp) |
| 命令行工程查找与组件包读取 | `vuldriver` | [parseVcppStaticProject](../../src/vcpp.cpp) |

只做内存编辑时，包含 `vulir/operations.hpp` 就能使用 `Project`、`execute`、`checkFormat` 和 `checkSyntax`。分析或生成时包含 `vulir/project.hpp`。只使用一个后端时，可直接从该后端的返回值读取工程状态。

交换声明使用 [VULIR-Draft v2](10-exchange.md)，读入时兼容 v1。离线重放带依赖的构建使用[同版本快照](07-snapshot.md)。只读包或单独交付一个后端时，选择 [READER、STATIC_SIM 或 STATIC_RTL](../development/vulir.md#选择构建配置)。预制件的发布和使用见[预制件手册](../userguide/10-components.md)。

[开始阅读 01 工程与数据模型](01-model.md)
