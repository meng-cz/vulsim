# 07 构建快照

[目录](README.md) · [上一章](06-example.md) · [下一章](08-editor.md)

本章的 [BuildSnapshot](../../src/vulir/snapshot.hpp) 用于同版本的 Linux 构建进程。若要交付已经展开的工程，见[独立捕获 Static](13-staticizer.md)。每个快照对应一个入口、一组顶层实参和一个具体目标。捕获时按实际展开结果记录依赖。重放时从原始声明重新绑定、特化、展开并调度，随后可以交给对应后端生成。只需移动快照目录，原始工程、组件库、组件缓存和捕获进程都可以退出使用。

生产端与消费者使用相同的 LLVM 版本。分开部署时见[独立消费者接入](../development/vulir.md#准备独立消费者)。

## 在 C++ 中调用

以下片段使用 `vulir` 命名空间。生产端持有可编辑的 `Project p`，消费者从磁盘加载。带预制件的文本工程需在捕获端设置 `options.imports`、原有授权和 `options.packages = vulcpp::readPackage`。运行库默认从仓库根的 `vullib` 读取。

```cpp
#include "vulir/snapshot.hpp"
using namespace vulir;

void capture(const Project &p, const std::filesystem::path &path) {
    BuildOptions options;
    options.entry = Entry{"Counter"};
    options.topActuals = {{"WIDTH", "int", "13"}};
    options.backend = VulComponentBackend::RTL;
    auto snapshot = captureSnapshot(p.readRevision(), options);
    saveSnapshot(snapshot, path);
}

DesignView replay(const std::filesystem::path &path, std::ostream &log) {
    auto snapshot = loadSnapshot(path);
    ReplayHost host;
    host.events = &log;
    auto build = analyzeSnapshot(snapshot, nullptr, host);
    MemorySink sink;
    auto status = emitRtl(build, sink);
    if (!status.ok()) raiseDiagnostic(status.status);
    log << sink.output.files.at("top.sv").size() << " bytes\n";
    return build.view();
}
```

- `revision()` 在当前工程内递增。`readRevision()` 复制声明和环境，取得本次查找器。后台任务只使用这份值。文件提供者按次创建惰性缓存，自定义宿主可用 `BuildOptions::providerVersion` 报告输入代次。已导入的头、顶层和测试台以编辑副本为准，重新导入可读取它们的磁盘修改。
- `snapshot.id()` 来自规范化清单和内容摘要。没有编辑时修改 ROM 也会产生新 ID。`snapshot.request()` 返回只读请求。可将预期请求的地址作为 `analyzeSnapshot` 第二个参数，错配会失败。变更入口、参数、后端、路线、发布模式或其他影响生成的选项后应重新捕获。
- `Analysis::requestId` 和 `FrozenBuild::requestId()` 标识进程内的分析调用。流、临时目录、查找器、授权和缓存位置由本次调用提供。重放可设置 `ReplayHost::events`、`explain` 和 `temporaryDirectory`。分析结束后不会保留这些流的指针。
- `FrozenBuild` 持有临时物化文件和本次分析。重复调用 `emitSim` 或 `emitRtl` 时分别复制可变实例树。生成的 C++ 头文件不写入当前时间，跨秒重放也能逐字节核对。内存接收器返回字节和执行位，`DirectorySink(path)` 逐文件处理并整体发布到新目录或空目录。持有 `DesignView` 即可独立查询，不需要保留原始工程和物化目录。
- 捕获、存取和重放错误抛出 `std::exception` 派生异常。生成接口返回 `ProjectStatus`，检查 `ok()` 和 `status.message`。只有成功执行后端才到达 `Buildable`。

## 内容、完整性与边界

`manifest.json` 内联未展开的文档和依赖表。有序声明、分支、绑定、缺省与显式空字段、代码原文均保留。项目惰性模块和包内单元分别保存，包单元键包含包输出路径、角色、模块和实现。生成式组件使用特化键定位已选产物。组件锁在重放后再次比对。`FrozenBuild::componentActivity()` 给出重放的 describe、generate 和缓存命中次数，三项必须全为零。

新捕获的清单使用整数 `format: 2`，读取兼容 `format: 1`。主设计 `design.document`、惰性模块 `modules[*].design.document`、包内单元 `package_units[*].document` 都按[代码对象规则](10-exchange.md#代码对象)读写。快照仍以 `null` 表示未设置的可选字段，显式空代码保留为对象。v1 的 `attrs.ready` 和 `hash.expr` 可以是明文字符串。

捕获时先确定各段代码的表示，再计算 `unitDigests` 和 `snapshotId`。载入时先对原表示检查这些摘要，随后仅在重放副本中解析代码。另存已加载的快照会保留原始清单、版本和 ID。需要按新格式生成副本时，请从设计重新捕获。

`Analysis::view()` 和 `FrozenBuild::view()` 都将 `instances[i].ready[服务名]` 写为代码对象数组，保留各段的顺序、分界和换行。用 `DesignView(json)` 导入旧视图时，数组里的字符串按明文读取，也可以与代码对象混用。`view.json()` 返回规范化的 JSON。

`inputs` 以逻辑相对路径记录执行位和摘要，`blobs/<SHA-256>` 存放二进制文件。包括运行库、RTL 延迟配置、启用的追踪与断点配置、实际资源和选中实现的支持文件。调试路径允许替换。快照没有最终 RTL、仿真工程或展开后的实例树。临时目录在目标的父目录下建立，首次发布用 rename，替换已有快照使用 Linux 的 renameat2 交换目录。保存时请指定独占的快照目录。

只加载可信生产者提供的快照。版本、逻辑路径和摘要检查用于发现不兼容或损坏，内容仍可以包含用户代码。宿主需要提供匹配版本的外部程序及系统头文件。捕获使用文件摘要和目录索引复查，文件系统本身不提供跨文件事务。并发写入频繁的提供者应提供单调变更的代次或只读文件副本。

[目录](README.md) · [上一章](06-example.md) · [下一章](08-editor.md)
