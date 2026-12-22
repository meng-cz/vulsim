# 带标签的泛型寄存器

[公开接口](interface.vul) 声明数据类型、标签宽度和两个查询。[行为](behavior.vul) 只写状态和方法体。标签和数据同时在一个有效沿后可读。[顶层](tests/Top.vul) 把实际类型导出给[测试台](tests/Main.utb)。测试台先检查本拍仍能读取旧标签，再核对下一拍的两个字段。

在仓库根目录执行以下命令。

~~~bash
build/vulcomp inspect TaggedRegister -C example-component \
  --config example-component/TaggedRegister/tests/packet.json
build/vulcomp diff TaggedRegister -C example-component --matrix -j2 \
  --report build/tagged-results.json
~~~

[矩阵](tests/matrix.json) 选择 37 位整数和[用户定义的 75 位嵌套结构体](tests/header.uh)。标签位宽表达式为 1 加上数据位宽整除 8，分别得到 5 和 10。每组编译后执行种子 37、38，每个种子 16 拍。完整差分共编译 6 次，运行 12 次。使用 --no-circt 可以只比较行为仿真和原生 RTL。

[单一配置](tests/packet.json) 保留表达式和头文件相对路径，适合独立检查用户类型。改为实际项目数据时，按业务不变量调整样本和期望值。
