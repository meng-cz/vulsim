# 预制件示例库

从仓库根目录运行以下命令。使用安装包时，在安装目录中把 `build/` 换成 `./`。

```bash
build/vulcomp list -C example-component
build/vulcomp inspect FIFO -C example-component --type 'T=Int<37>' --param DEPTH=16 --json
build/vulcomp explain FIFO -C example-component --backend rtl
build/vulcomp diff FIFO -C example-component --seed 37
build/vulcomp diff TaggedRegister -C example-component --matrix -j2
```

| 入口 | 适合参考的写法 |
| --- | --- |
| [TaggedRegister](TaggedRegister/README.md) | 接口继承、类型导出、参数表达式、泛型断言与跨类型测试矩阵 |
| [DelayLine.vul](DelayLine.vul) | 单文件类型参数、寄存器、空拍保持 |
| [RegFile.vul](RegFile.vul) | 端口数组、派生地址宽度、多写冲突、公开类型 |
| [FIFO](FIFO/README.md) | 可选 flush、联合仲裁、C++ 模型、共享 VUL 与参数化 SV |
| [ReductionTree](ReductionTree/README.md) | 共享静态接口，生成可综合 VUL 或专用 SV，处理奇数路输入和延迟 |
| [BankedMemory](BankedMemory/README.md) | 生成私有 Bank、轮询授权、带标签返回和独立记分板 |
| [GeneratedCounter](GeneratedCounter/README.md) | Python 生成器入门，用 `VulInterface` 和 `VulModule` 返回动态接口与 VUL 实现，另提供 SV 实现 |
| [OffsetRelay](OffsetRelay/manifest.json) | 兼容旧格式，演示 C++ 辅助文件、私有子模块与手写 SV |
| [StepCounter](StepCounter/manifest.json) | 按坐标选择多种有序实现，按使用情况合并文件 |
| [AsyncRelay](AsyncRelay/interface.vul) | 异步端口与独立时钟 |
| [SimCounter](SimCounter/manifest.json) | 仅仿真实现和缺失 RTL 时的诊断 |

在[调用方示例](../example/component_v1/typed_fifo/Top.vul)中，可以把项目自定义的嵌套结构体和父模块的参数表达式传给 FIFO。单文件消费者与运行命令见[泛型模块示例](../example/component_v1/README.md)。目录包可以附带自己的 `tests/Main.utb`。自测会运行本地代码。请先审阅包内容，对使用生成脚本的开发包显式指定 `--trust 已审阅的目录`。库根的 [vul-library.json](vul-library.json) 启用单文件索引。目录包内的实现、私有子模块和测试文件不参与单文件发现。
