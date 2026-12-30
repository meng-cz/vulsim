# 10. 预制件简介与文档索引

预制件是可在多个工程中复用的模块，可以用单个泛型 `.vul` 文件、目录包或 `.vulcomp` 归档发布。使用者通过 `CHILD_INSTANCE` 实例化模块，按公开接口设置参数、连接端口。仿真与 RTL 可以共享一份 VUL 实现，也可以由工具按目标和参数选择不同实现。

以下专题中，以 `build/` 开头的命令从仓库根目录运行。使用独立安装包时，先进入包根目录，将这些命令中的 `build/` 换成 `./`。

例如，运行 `build/vulcomp inspect FIFO -C example-component --param DEPTH=16 --json`，即可查看深度为 16 的 FIFO 的参数和端口。在父模块中用 `CHILD_INSTANCE(FIFO, queue, PARAM(DEPTH)=16);` 声明实例。运行 `vulsimgen` 或 `vulrtlgen` 时，用 `-C example-component` 搜索整个库，或用 `-c example-component/FIFO` 直接指定这个包。

## 在工程中使用预制件

- [01. 从空工程开始](components/01-examples.md) — 跟随 FIFO 示例查询接口、接线并用测试台验证行为。
- [02. 导入与配置](components/02-usage.md) — 了解库搜索顺序，传入参数表达式和自定义类型，验证实际配置。
- [03. 参数追踪与实例配置](components/03-bindings.md) — 查看求值过程，覆盖单个实例，保存和复用配置。

## 开发和发布预制件

- [04. 作者工作流](components/04-workflow.md) — 从公开规格、行为实现和测试逻辑出发，进行分层验证、矩阵测试和差分测试。
- [05. 模板与骨架维护](components/05-stubs.md) — 用模板创建可运行的包，或用终端向导自定义接口，预览并增量更新骨架。
- [06. 接口与后端实现](components/06-implementations.md) — 编写 VUL、C++ 模型和 SystemVerilog 实现，处理周期契约和异步时钟域。
- [07. 打包、清单与实现选择](components/07-packages.md) — 声明实现和依赖，配置生成器授权，打包发布。
- [08. 开发工具](components/08-dev.md) — 配置编辑器，使用 Python 对象构建并调试泛型预制件，检查接口兼容性和迁移版本。
- [09. 编写和调试预制件生成器](components/09-protocol-v1.md) — 授权脚本，用 [Python SDK](components/09-protocol-v1.md#python-sdk) 构造接口和行为，排查生成失败。

## 参考资料

- [预制件示例库](../../example-component/README.md) 按使用场景列出可运行的示例。
- [生成器文件协议 V1](../component/protocol-v1.md) 定义请求、响应和包内容摘要。格式见[包清单 Schema](../component/manifest.schema.json) 和[生成器协议 Schema](../component/protocol-v1.schema.json)。
