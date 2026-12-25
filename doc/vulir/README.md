# VULIR 0.1 工程接口

VULIR 用一棵有序的声明树表示 VUL 设计。文本前端把源码读入 `vulir::Project`，编辑器也可以用 C++ 命令从空工程创建同样的设计。Core 按选定的入口绑定参数、展开实例并检查连接，两个后端共享这份展开逻辑。

第一次使用可以从 [06 计数器示例](06-example.md) 开始。查某个组件的字段时，从 [02 设计组件](02-components.md) 找到 `kind`，再按 [03 工程操作](03-operations.md) 中的参数创建或修改节点。

## 目录

| 章节 | 解决的问题 |
| --- | --- |
| [01 工程与数据模型](01-model.md) | 4 种单元分别保存什么，如何区分 ID、模块名、入口和导入槽 |
| [02 设计组件与声明节点](02-components.md) | 57 种节点对应哪些 VulCPP 声明，允许放在哪里，需要哪些字段 |
| [03 工程操作与撤销重做](03-operations.md) | 如何原子提交批次、切换模块查找器、在工厂失败后重试撤销或重做、注册可逆操作 |
| [04 工程状态、检查与诊断](04-validation.md) | 怎样区分 `Editable`、`Valid` 和 `Buildable`，如何按错误码和结构路径定位问题 |
| [05 入口、展开与生成](05-generation.md) | 怎样设置 Top、依赖和目标，如何从返回值重建仿真或 RTL 工程 |
| [06 计数器示例](06-example.md) | 从空工程出发，制造并撤销一次端口不匹配，再生成两种工程 |
| [07 构建快照](07-snapshot.md) | 封存未展开的设计、脱离原目录重放、分开链接两个后端 |
| [08 设计浏览、编辑与结构引用](08-editor.md) | 按字段及深度查询、局部修改、移动和复制子树、查看引用、编辑连接与实例 |
| [09 编辑器工作区](09-workspace.md) | 字段发现、严格读取、批量编辑、结构改名、来源导航、草稿保存与依赖装入 |

## 选择链接目标

在仓库的 [CMake 工程](../../CMakeLists.txt) 中使用 C++20。按调用的接口链接对应目标，CMake 会带入传递依赖。

| 组件 | CMake 目标 | 常用入口 |
| --- | --- | --- |
| 声明树和工程编辑 | `vulir_model` | [数据结构](../../src/vulir/model.hpp)、[命令和历史](../../src/vulir/operations.hpp)、[格式与语法检查](../../src/vulir/validate.hpp) |
| 草稿编解码与编辑计划 | `vulir_model` | [encodeDraft、decodeDraft](../../src/vulir/draft.hpp)、[EditPlan](../../src/vulir/edit_plan.hpp) |
| VulCPP 文本前端 | `vulcpp_frontend` | [readUnit、matchReload](../../src/vulcpp/reader.hpp)、[readProject](../../src/vulcpp/project_parser.hpp) |
| 语义检查和实例展开 | `vulcore` | [Project::check、Project::analyze、elaborate](../../src/vulir/project.hpp) |
| 快照捕获和独立重放 | `vulcore` | [captureSnapshot、saveSnapshot、loadSnapshot、analyzeSnapshot](../../src/vulir/snapshot.hpp) |
| C++ 仿真生成 | `vulsim_backend` | [Project::simgen](../../src/simgen/project.cpp) |
| SystemVerilog 生成 | `vulrtl_backend` | [Project::rtlgen](../../src/rtlgen/project.cpp) |
| 按选项选择后端的状态检查 | `vulsim_backend` 和 `vulrtl_backend` | [Project::assess](../../src/vulir/project.hpp) |
| 命令行工程查找与组件包读取 | `vuldriver` | [parseVcppStaticProject](../../src/vcpp.cpp) |

只做内存编辑时，包含 `vulir/operations.hpp` 就能使用 `Project`、`execute`、`checkFormat` 和 `checkSyntax`。分析或生成时包含 `vulir/project.hpp`。只使用一个后端时，可直接从该后端的返回值读取工程状态。

本手册描述当前的 C++ 接口和同版本构建快照。命令行仍使用 `vulsimgen`、`vulrtlgen` 和原有组件工具。快照是同版本内部格式，不提供稳定交换协议或二进制 ABI。预制件的发布和使用见[预制件手册](../userguide/10-components.md)。

[开始阅读 01 工程与数据模型](01-model.md)
