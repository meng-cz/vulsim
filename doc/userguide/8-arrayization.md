# 8. VUL 阵列化子实例

本章介绍 VulCPP 中的阵列化相关能力，重点包括：
- 阵列化子实例的定义
- 阵列化子实例之间、子实例与父模块之间的事务连接
- `USE_CHILD_SERVICE` 在阵列化场景下的用法
- `simgen` 与 `rtlgen` 对阵列化子实例的处理方式

需要注意的是，本章讨论的是**子模块实例的阵列化**。请求端口、服务端口、寄存器数组、类型别名数组等能力仍按前文章节中的规则使用。


## CHILD_INSTANCE(module, name, dims=[N0], ...)

定义一个一维阵列化子实例：
- `module`：子模块类型名
- `name`：子实例名
- `N0`：第 0 维大小，必须是可静态求值的常量表达式
- `...`：可选的参数覆盖列表，与 `CHILD_INSTANCE` 相同

示例：

```cpp
CHILD_INSTANCE(LineNode, lane, dims=[LEN]);
```

上例定义了一个名为 `lane` 的一维子实例阵列，包含 `LEN` 个 `LineNode` 节点。


## CHILD_INSTANCE(module, name, dims=[N0, N1], ...)

定义一个二维阵列化子实例：
- `module`：子模块类型名
- `name`：子实例名
- `N0`：第 0 维大小，必须是可静态求值的常量表达式
- `N1`：第 1 维大小，必须是可静态求值的常量表达式
- `...`：可选的参数覆盖列表，与 `CHILD_INSTANCE` 相同

示例：

```cpp
CHILD_INSTANCE(DiagNode, mesh, dims=[HEI, WID]);
```

上例定义了一个 `HEI x WID` 的二维子实例阵列 `mesh`。


## 子实例索引表达式

在阵列化子实例相关语法中，实例名后可以带有索引表达式：

```cpp
lane[0]
lane[LEN - 1]
mesh[1][0]
mesh[HEI - 1][WID - 1]
```

索引表达式必须能够在静态解析阶段被检查，并且维度数必须与实例声明一致。

在连接规则中，还支持三类特殊索引符号：
- `$`：第一维循环变量
- `?`：第二维循环变量
- `*`：模块边界连接中的维度通配符；边界事务及子服务引出可同时选择多个维度

其中：
- `$` 和 `?` 仅用于**规则化阵列连接**
- `*` 仅用于**子实例与父模块边界之间的连接**
- 当前最多支持一个 `*`

对于内部规则连接，`$` 和 `?` 的约束分为源侧与目的侧两部分：
- 在**源实例侧**，`$` 和 `?` 不能出现在表达式中，只能单独作为某一维本身出现
- 因此 `[$][?]` 与 `[?][$]` 都合法，但 `[$+1][?]`、`[$+?][0]`、`[2*$][?]` 在源侧都不合法
- 在**目的实例侧**，`$` 和 `?` 可以出现在任意合法常量表达式中，例如 `$+1`、`$+?`、`WID-1-?`
- 目的侧表达式在实际连接时还会叠加索引范围判断，只有范围内的节点才会真正生成连接


## USE_CHILD_SERVICE(instance, serv, alias, ...)

声明把子实例中的服务事务端口引出为父模块内部可直接调用的隐式 request：
- `instance`：子实例名，标量实例可直接写名字，阵列化子实例可写带索引表达式的实例名
- `serv`：子实例中的服务事务端口名
- `alias`：在父模块逻辑代码中使用的名字
- `...`：与该服务端口一致的 `ARG(...)` / `RESP(...)` 参数列表

与旧语法相比，这里新增了显式的 `alias` 参数。

### 标量或单点引出

```cpp
USE_CHILD_SERVICE(lane[0], left_in, lane0_in, ARG(uint32_t) data);
```

这会在父模块行为代码中引出一个可直接调用的名字：

```cpp
lane0_in(5);
```

### 通配一维引出

如果在阵列化子实例上使用 `*`，则引出的隐式 request 本身也是阵列化的：

```cpp
USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_in, ARG(uint32_t) data);
```

这会在父模块逻辑中引出一个按维度编号访问的名字：

```cpp
mesh_in<0>(1);
mesh_in<1>(10);
```

上例中，`mesh[*][0]` 表示把第一列所有节点的 `left_in` 服务端口引出为一个长度为 `HEI` 的阵列化隐式 request。


### 多维批量引出

```cpp
CHILD_INSTANCE(Node, mesh, dims=[2,3]);
USE_CHILD_SERVICE(mesh[*][*], receive, mesh_receive);
```

若 `receive` 为标量服务，`mesh_receive` 的形状为 `[2,3]`；若子服务自身声明 `dims=[4]`，引出形状为 `[2,3,4]`。裸调用 `mesh_receive(args, responses)` 批量遍历全部端口，单点调用分别使用 `mesh_receive<I,J>` 或 `mesh_receive<I,J,K>`。

形状按“通配维度的声明顺序 + 子事务自身维度”组合。所有目标子事务必须具有相同形状、ARG／RESP 类型和握手签名，不支持不规则数组或自动类型转换。QUERY 通配引出支持多个通配维度，返回按通配形状嵌套的 `std::array` 快照，使用普通无参调用；维度不属于函数调用。


## 阵列化连接规则

阵列化子实例的事务连接仍然使用以下宏：
- `CONNECT_CR_CS(srcmod, srcreq, dstmod, dstserv)`
- `CONNECT_CR_S(srcmod, srcreq, dstserv)`
- `CONNECT_CR_R(srcmod, srcreq, dstreq)`
- `CONNECT_S_CS(srcserv, dstmod, dstserv)`

其中：
- `CR` 表示 child request
- `CS` 表示 child service
- `S` 表示 parent service
- `R` 表示 parent request

### 1. 阵列内部规则连接

阵列内部规则连接通常使用 `$`、`?` 来描述一组有规律的边：

```cpp
CONNECT_CR_CS(lane[$], right_out, lane[$+1], left_in);
```

表示把所有 `lane[i]` 的 `right_out` 连接到 `lane[i+1]` 的 `left_in`。

二维情况示例：

```cpp
CONNECT_CR_CS(mesh[$][?], right_out, mesh[$+1][?+1], left_in);
```

表示把所有 `mesh[i][j]` 的 `right_out` 连接到 `mesh[i+1][j+1]` 的 `left_in`。

还可以在部分维度上写常量：

```cpp
CONNECT_CR_CS(mesh[0][?], right_out, mesh[0][?+1], left_in);
```

表示仅连接第 0 行上的相邻节点。

目的侧也可以使用更一般的表达式：

```cpp
CONNECT_CR_CS(mesh[$][?], out, mesh[$+?][0], in);
```

这条规则是合法的。其含义是：
- 源侧使用 `[$][?]` 定义两个循环变量
- 目的侧第 0 维索引为 `$+?`
- 目的侧第 1 维索引恒为 `0`

生成连接时，工具会把源节点的坐标代入目的侧表达式。目的侧任一维的结果越界时，跳过这个源节点对应的连接。

目的侧表达式也可以引用配置常量。例如，下面的规则让各节点向前一个节点发送数据。

```cpp
CONFIG(STEP, 1);
CONNECT_CR_CS(lane[$], back, lane[$-STEP], reflect);
```

这里 `lane[1]` 连接到 `lane[0]`。对于 `lane[0]`，目的下标为 `-1`，因此需要单独处理它的 `back` 请求。工具会对完整表达式求值，例如 `[$+2-1]` 与 `[$+1]` 指向同一节点。

### 2. 阵列到父模块 service

当子实例 request 连接到父模块 service 时，可以在子实例一侧使用 `*`：

```cpp
CONNECT_CR_S(mesh[*][WID-1], right_out, output);
```

含义是：
- 选择 `mesh` 的最后一列节点
- 把每个节点的 `right_out` 聚合为一个阵列化 request
- 再连接到父模块中同维度的阵列化 service `output`

如果 `mesh` 的维度为 `[HEI][WID]`，则这里得到的是一个长度为 `HEI` 的事务阵列。

### 3. 阵列到父模块 request

```cpp
CONNECT_CR_R(mesh[HEI-1][0], right_out, spill);
```

表示把左下角节点的 `right_out` 暴露为父模块的 `spill` request。

### 4. 父模块 service 到阵列子实例

```cpp
CONNECT_S_CS(input, mesh[0][0], left_in);
```

表示把父模块中的 service `input` 连接到 `mesh[0][0]` 的 `left_in`。


## 索引变量的含义

在规则化连接中：
- `$` 和 `?` 表示的是两类循环变量本身，而**不强制绑定到源实例中的固定维度位置**
- 因此源侧写成 `mesh[$][?]` 或 `mesh[?][$]` 都是合法的
- `$` 始终引用源侧由 `$` 所在维度提供的索引值
- `?` 始终引用源侧由 `?` 所在维度提供的索引值

例如：

```cpp
CONNECT_CR_CS(mesh[$][?], right_out, mesh[$+1][?+1], left_in);
```

可理解为：

```cpp
for (uint32_t i = 0; i < HEI; ++i) {
    for (uint32_t j = 0; j < WID; ++j) {
        if (i + 1 < HEI && j + 1 < WID) {
            mesh[i][j].right_out -> mesh[i+1][j+1].left_in;
        }
    }
}
```

工具在静态解析阶段检查维数和循环变量的绑定。实例化后，工具按源坐标计算目标坐标，展开每条有效连接。调用图分析、仿真代码生成和 RTL 生成共用这份连接表。


## 坐标绑定到普通参数

数组元素始终是独立硬件实例；用户代码默认不能读取内部坐标。需要坐标时，在父实例声明中绑定子模块接口已有的普通参数：

```cpp
// 子模块
INTERFACE() {
    PARAMETER(ROW, 0);
    PARAMETER(COL, 0);
}

// 父模块
CHILD_INSTANCE(PE, mesh, dims=[M, N], PARAM(ROW)=COORD(0), PARAM(COL)=COORD(1));
```

`PARAM(parameter)=COORD(dimension)` 用于 `CHILD_INSTANCE(..., dims=[...])`。可以不绑定或只绑定部分维度。维度必须在本级数组范围内，目标必须是子模块声明的 `PARAMETER`。同一维度不能重复绑定，绑定参数不能在同一实例声明中再通过 `PARAM(parameter)=expression` 赋值。

绑定替代该实例的参数默认值，支持所有普通参数用途，包括数据宽度、队列深度、下级数组大小、逻辑和复位值。依赖参数的默认表达式按照参数声明顺序求值。

绑定不会自动传递用户参数。若 PE 的下级 FPU 需要它，必须显式写：

```cpp
CHILD_INSTANCE(FPU, fpu, PARAM(CHANNEL)=ROW);
```

## 生成行为

阵列中的每个元素都有独立的寄存器、事务端口和连接。连接检查、调用图分析和优先级调度使用带坐标的完整实例路径，例如 `top::mesh[1][2]`。

生成代码时，同一声明路径下，所有 `PARAMETER` 求值结果都相同的实例共享一个 C++ 类和一个 RTL 模块定义。只有通过 `PARAM(...)=COORD(...)` 传入的坐标才会影响本级参数。连接到不同邻居、位于边界或只追踪部分坐标都不会增加定义数量。

以 2×3 的阵列为例，假设没有其他参数随坐标变化。

| 传给 PE 的参数 | PE 定义数 | 每份定义对应的实例数 |
| --- | ---: | ---: |
| 全部使用默认值 | 1 | 6 |
| `PARAM(ROW)=COORD(0)` | 2 | 3 |
| `PARAM(COL)=COORD(1)` | 3 | 2 |
| 同时绑定行号和列号 | 6 | 1 |

每一级独立判断能否共享。若 PE 按列区分参数，而其下的 `CHILD_INSTANCE(FPU, fpu)` 使用相同的默认参数，所有列仍共用一份 FPU 定义。不同声明路径分别生成。例如 Top 分别声明 `arr1[8]` 和 `arr2[4]`，每个 PE 含一个 FPU，参数都相同时，25 个实例对应 5 份定义，分别是 Top、arr1、arr1/fpu、arr2 和 arr2/fpu。

### simgen

同一声明路径的类定义写入同一组 `.decl.hpp` 和 `.impl.hpp` 文件。父模块把同一类型的子实例连续存放在一个 `std::array` 中，每个对象保存自己在数组中的下标。若只绑定列号，2×3 的阵列会生成 3 个数组，每个数组中有 2 个对象。

在同一父类中，每种子类的每个 REQUEST 只生成一个包装函数。调用时，子实例把运行时下标交给父模块。普通相邻连接通过固定偏移访问目标对象，边界元素转到对应的父模块端口。环绕等不规则连接使用生成时确定的下标表。事务端口的 `IDX` 仍是编译期常量。

以 4×4 的同参数阵列为例，按行存放的元素 `mesh[i][j]` 对应下标 `p = i * 4 + j`。向右、向下各有一个包装函数，内部元素分别访问 `p + 1` 和 `p + 4`。把阵列扩大到 8×8 后，仍然只有这两个包装函数。

仿真按调度结果遍历对象。若优先级要求穿插其他模块的调用，生成器只把调度顺序中连续的同类元素合并成循环。波形和断点仍按完整实例路径选取。

### rtlgen

每组参数生成一份 RTL 模块，父模块逐个实例化并连接对应的线网。多组参数会生成带后缀的模块和文件。复用模块定义不会减少硬件中的计算单元数量，也不会引入按坐标选择实现的多路选择器。

## 使用示例

### 一维链式阵列

```cpp
REGISTER(cycle, uint32_t) {
    cycle = 0;
}

REQUEST(print, ARG(uint32_t) data);

CHILD_INSTANCE(LineNode, lane, dims=[LEN]);

USE_CHILD_SERVICE(lane[0], left_in, lane0_in, ARG(uint32_t) data);

CONNECT_CR_CS(lane[$], right_out, lane[$+1], left_in);
CONNECT_CR_R(lane[LEN-1], right_out, print);

TICK_IMPL() {
    if (cycle == 0) {
        lane0_in(5);
    }
    cycle.setnext(cycle + 1);
}
```

该例对应 `example/array1d`。

### 二维脉动阵列

```cpp
REQUEST(print, dims=[HEI], ARG(uint32_t) data);
REQUEST(spill, ARG(uint32_t) data);

SERVICE(output, dims=[HEI], ARG(uint32_t) data) {
    if constexpr (IDX == 0) {
        captured0.setnext(data);
    } else if constexpr (IDX == 1) {
        captured1.setnext(data);
    }
}

CHILD_INSTANCE(DiagNode, mesh, dims=[HEI, WID]);

USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_in, ARG(uint32_t) data);

CONNECT_CR_CS(mesh[$][?], right_out, mesh[$+1][?+1], left_in);
CONNECT_CR_S(mesh[*][WID-1], right_out, output);
CONNECT_CR_R(mesh[HEI-1][0], right_out, spill);
```

该例对应 `example/systolic2d`。4 个元素共享一份 DiagNode 定义。测试台逐拍读取 `snapshot()`，检查两个左侧输入、右上角的空闲节点和右下角的对角传输结果。

[有符号 8 位矩阵乘法示例](../../example/systolic_int8/README.md)使用相同的阵列声明方式。16 个 PE 分别保存一个 32 位累加结果，A 沿行向右传递，B 沿列向下传递。父模块负责对齐输入，并用 `USE_CHILD_QUERY(mesh[*][*], result, results, Int<32>)` 读取整张矩阵。


## 约束与注意事项

1. 阵列维度必须是可静态求值的正整数常量表达式。
2. 子实例维度统一使用 `CHILD_INSTANCE(..., dims=[N0,N1,...])` 声明。
3. `$` 只能表示第一维，`?` 只能表示第二维。
4. 在内部规则连接的源实例侧，`$` / `?` 若出现，则必须单独占据一个维度，不能写成带运算的表达式。
5. 在内部规则连接的目的实例侧，`$` / `?` 可以出现在任意合法索引表达式中。
6. `*` 仅允许出现在子实例与父模块边界连接中。
7. 边界事务连接和子服务引出允许多个 `*`；`USE_CHILD_QUERY` 也支持多个通配维度，并把维度叠加到返回类型上。
8. 阵列化子实例若参与连接或 `USE_CHILD_SERVICE`，必须显式写出索引表达式，不能只写实例名。
9. `CONNECT_CR_S(mesh[*][WID-1], right_out, output)` 这种写法要求父模块端口 `output` 本身也是维度匹配的阵列化事务端口。
10. 引出的阵列 REQUEST 支持完整坐标模板调用和裸调用；裸调用的 ARG／RESP 必须为匹配形状的嵌套 `std::array`，最后一维变化最快。
11. 普通事务连接必须匹配各维大小，而不仅是端口总数；边界连接的形状为通配维度与子事务维度的组合。

## QUERY 通配快照

```cpp
CHILD_INSTANCE(Node, mesh, dims=[HEI,WID]);
USE_CHILD_QUERY(mesh[*][*], status, snapshot, Status);
auto values = snapshot();
Status last = values[HEI-1][WID-1];
```

`snapshot()` 返回 `std::array<std::array<Status,WID>,HEI>`。若 Status 已是数组别名，原有维度在更内层保留。`mesh[*][0]` 只在返回值上添加 HEI 维度；具体实例 `mesh[0][0]` 不添加维度。可使用 dims 显式校验通配形状，但不能通过 dims 更改形状。

QUERY 始终是无参、非模板函数；禁止使用 QUERY 的 `dims` 属性或以 `snapshot<...>()` 调用引出的 QUERY。有 INTERFACE 的模块必须在接口块内声明所有 QUERY，并在所选实现中提供匹配实现。
