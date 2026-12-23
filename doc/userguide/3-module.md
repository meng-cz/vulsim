# 3. VulCPP 模块定义

在 VulCPP 中，模块是构建硬件设计的基本单元。每个模块通常由一个同名 C++ 头文件定义，文件中包含模块参数、接口、状态组件、子实例、连接关系和行为代码。


模块实现文件可声明一次 `PROJECT("..")` 或 `PROJECT(path="..")`，指定相对于本文件目录的项目根目录。它是文件级声明，可放在 `INTERFACE` 前，不能放入 `INTERFACE` / `VERSION` 块。只有作为 Top 的模块中的声明参与本次工程目录选择，子模块中的声明不改变工程目录。

## 3.1 通用参数约定

固定参数支持显式 `key=value`，完整列表见 [声明 API 参数表](0-declarations.md)。位置参数必须在命名参数之前；命名参数可以按任意顺序填写。省略可选参数使用默认值，跳过中间参数时应显式命名后续参数。

```cpp
REGISTER(counter, uint32_t, 2);
REGISTER(counter, uint32_t, ports=2);
REGISTER(name=counter, ports=2, type=uint32_t);
```

重复属性、未知键、空参数、不合法的位置／命名混合均报错。

## 3.2 模块实现版本选择

模块可以使用 `INTERFACE` / `USE_VERSION` / `VERSION` 将对外接口和具体实现分开。模块文件中没有 `INTERFACE()` 时，解析器按单版本流程处理整个模块文件；一旦定义了 `INTERFACE()`，模块接口必须全部放在 `INTERFACE()` 中。

版本化模块的顶层宏顺序必须是：

```cpp
INTERFACE() {
    PARAMETER(...);
    REQUEST(...);
    SERVICE(...);
}

USE_VERSION(version_name);

VERSION(version_name) {
    ...
}

VERSION(other_version) {
    ...
}
```

除文件级 `PROJECT` 外，`INTERFACE()` 必须是模块中的第一个顶层宏，并且必须位于所有实现代码之前。`USE_VERSION(name);` 用于选择当前实际使用的实现版本；如果使用 `USE_VERSION`，它必须紧跟在 `INTERFACE()` 之后，后面必须定义至少一个 `VERSION(name) { ... }`，并且被 `USE_VERSION` 选中的版本必须存在。

`INTERFACE()` 中可声明数值、布尔、类型及选项参数、约束、派生量、公开导出，以及 `REQUEST`、`ASYNCENQ`、`ASYNCDEQ` 和不带行为代码块的 `SERVICE`、`QUERY`。可用 `WHEN` 控制声明是否生效。

```cpp
INTERFACE() {
    PARAMETER(WIDTH, 32);
    REQUEST(out, ARG(uint32_t) data);
    SERVICE(in, handshake=1, ARG(uint32_t) data);
    QUERY(status, uint32_t);
}
```

`INTERFACE` 中的 `SERVICE` 和 `QUERY` 仅为前置声明（参考后续 SERVICE 定义），不提供实现代码块。

实现块可以省去签名，直接使用 `SERVICE_IMPL(name)` 或 `QUERY_IMPL(name)`。握手服务写成 `SERVICE_IMPL(name, ready=条件)`。工具在选择版本和求值 `WHEN` 后查找前置声明，继承参数的名称、类型、方向和顺序，以及数组维度、优先级、查询调试属性。没有握手的服务不能指定 `ready`。没有 `INTERFACE()` 的普通模块也能继承前面已声明的服务和查询。

```cpp
INTERFACE() {
    SERVICE(store, handshake=true, ARG(uint32_t) data);
    QUERY(load, uint32_t);
}
REGISTER(word, uint32_t);
SERVICE_IMPL(store, ready=true) { word.setnext(data); }
QUERY_IMPL(load) { return word.get(); }
```

如果定义了 `INTERFACE()` 但没有定义 `USE_VERSION(...)`，这是合法的；此时不能再定义任何 `VERSION(...)`，`INTERFACE()` 后面的顶层宏整体构成默认实现版本。

实现版本中可以包含具体实现，例如 `CONFIG`、`STRUCT`、`REGISTER`、`WIRE`、`BRAM`、`QUEUE`、`ASYNCQUEUE`、`LINKEDLIST`、`MAP`、`PRIORITYQUEUE`、`PRIORITYMAP`、`IDPOOL`、`CHILD_INSTANCE`、`CONNECT_*`、`SERVICE(...) { ... }` 和 `TICK_IMPL() { ... }`。无论是默认实现还是 `VERSION(name)`，都不能重新声明 `PARAMETER`、`REQUEST`、`ASYNCENQ` 或 `ASYNCDEQ`；`SERVICE` 和 `QUERY` 必须提供代码块，并且必须对应 `INTERFACE` 中已经声明过的同名接口。所选实现必须实现全部 QUERY 声明，且返回类型必须匹配。

解析时，工具会把 `INTERFACE()` 的内容和所选实现内容按顺序拼接后送入普通模块解析流程。因此接口中的 `SERVICE` 声明和实现中的 `SERVICE` 实现仍遵循普通前置声明规则：`ARG/RESP` 的数量、类型和名字、`dims`、`handshake` 必须一致；如果声明中显式写了 `priority=`，实现也必须写同样的 priority 值。嵌套域中的错误位置和 RTL debug 信息仍保留用户源文件中的原始行号。

默认实现示例：

```cpp
INTERFACE() {
    PARAMETER(WIDTH, 32);
    REQUEST(done);
    SERVICE(start, handshake=1);
}

REGISTER(count, uint32_t) {
    count = 0;
}

SERVICE(start, handshake=1, ready=true) {
    count.setnext(count + 1);
    done();
}
```

显式版本选择示例：

```cpp
INTERFACE() {
    PARAMETER(WIDTH, 32);
    REQUEST(done);
    SERVICE(start, handshake=1);
}

USE_VERSION(selected);

VERSION(simple) {
    SERVICE(start, handshake=1, ready=true) {
        done();
    }
}

VERSION(selected) {
    REGISTER(count, uint32_t) {
        count = 0;
    }

    SERVICE(start, handshake=1, ready=((count & 1) == 0)) {
        done();
    }

    TICK_IMPL() {
        count.setnext(count + 1);
    }
}
```

## 3.3 Header / 类型定义

`CONFIG`、`STRUCT`、`ENUM` 和 `ALIAS` 可以出现在项目 `header.uh` / `header/` 中或模块文件中。项目头中的名字全局可见，模块中的名字只在该模块内可见。泛型形参属于模块。

### CONFIG(name, value)

定义一个常量：

```cpp
CONFIG(WIDTH, 32);
CONFIG(LEN, WIDTH / 8);
```

`value` 是常量表达式，类型按 `int64_t` 处理。全局 header 中的 `CONFIG` 会对所有模块可见；模块内 `CONFIG` 只在当前模块内可见。

### PARAMETER(name, value)

定义一个可由子实例化处覆盖的模块参数：

```cpp
PARAMETER(WIDTH, 32);
```

实例化模块时可以通过 `CHILD_INSTANCE(..., PARAM(WIDTH)=64)` 覆盖默认值。`PARAMETER` 的值同样按常量表达式处理。

### 模块的泛型参数与导出

泛型声明既能放在普通模块里，也能放在独立的包接口中。模块有 `INTERFACE()` 时，公开参数、导出和端口写在接口块中。以下例子摘自 [RegFile](../../example-component/RegFile.vul)，按默认配置有 128 行，地址为 7 位。

```cpp
INTERFACE() {
    TYPE_PARAMETER(T, uint32_t);
    PARAMETER(DEPTH, 128);
    PARAMETER(READ_PORTS, 8);
    PARAMETER(WRITE_PORTS, 4);
    REQUIRE(DEPTH > 1 && (DEPTH & (DEPTH - 1)) == 0,
            "DEPTH must be a power of two >= 2");
    DERIVED(ADDR_WIDTH, clog2(DEPTH));
    EXPORT_TYPE(Address, Int<ADDR_WIDTH>);
    EXPORT_VALUE(Size, DEPTH);
    SERVICE(read, dims=[READ_PORTS], ARG(Address) addr, RESP(T) data);
    SERVICE(write, dims=[WRITE_PORTS], ARG(Address) addr, ARG(T) data);
}
```

- `TYPE_PARAMETER(T)` 要求调用方提供 `TYPE(T)=实际类型`。有第二项时使用该默认类型。实参可以是原生整数、`Int<N>`、`STRUCT`、`ENUM` 或 `ALIAS`。父模块局部声明的类型也可以传给子模块。类型参数在行为代码里可直接用作类型名。
- `BOOL_PARAMETER(ENABLE_FLUSH, false)` 用 `PARAM(ENABLE_FLUSH)=true` 或布尔表达式覆盖。整数常量即使等于 1 也不隐式转为布尔参数。
- `OPTION_PARAMETER(MODE, NORMAL, NORMAL, FALL_THROUGH)` 的第二项是默认值，从第三项开始列出可选值。调用方使用 `OPTION(MODE)=FALL_THROUGH`，实现中可写 `MODE == FALL_THROUGH`。多个选项可共用候选名，列举顺序可以不同。只保证按名字比较，请勿依赖候选项的内部整数编码。
- `REQUIRE(表达式, "原因")` 在构建时检查约束。工具按依赖关系优先检查有效域，例如计算 `128/BANKS` 前先检查 `BANKS > 0`。`DERIVED` 只读，`EXPORT_TYPE` 和 `EXPORT_VALUE` 仅向调用方开放指定名称。派生量和导出值保留表达式的布尔或整数类型。
- 显式实参按调用方作用域求值，默认值按定义处作用域求值。显式覆盖后跳过对应默认表达式。编译期表达式中的 `&&`、`||` 和 `?:` 采取短路求值，未选分支不会触发子实例导出查询或类型绑定。参数、局部常量和导出按依赖关系计算。引用环报告 `E_CYCLE`。当前不接受以模块作为实参。

以下父模块用别名固定元素类型和深度，再给两个实例分别绑定读端口数。每个实例有独立状态。

```cpp
MODULE_ALIAS(Buffer, RegFile, TYPE(T)=Int<37>, PARAM(DEPTH)=64);
CHILD_INSTANCE(Buffer, front, PARAM(READ_PORTS)=2);
CHILD_INSTANCE(Buffer, back, PARAM(READ_PORTS)=4);
ALIAS(Index, TYPEOF(front, Address));
CONFIG(CAPACITY, VALUEOF(front, Size));
REGISTER(last_address, Index);
```

`MODULE_ALIAS` 不创建实例。可以先绑定部分参数，其余参数留到 `CHILD_INSTANCE`，已绑定项不能再次指定。`TYPEOF(front, Address)` 在这里得到 `Int<6>`，`VALUEOF(front, Size)` 得到 64。数组实例须给出全部坐标，如 `TYPEOF(lanes[1], Count)`，不能写 `lanes[*]`。当父模块的某个实参又依赖同一个子实例的导出时，工具会报告依赖环。

### 多层传参

普通模块、单文件预制件和目录包的 VUL 实现都能向下一层转发实参。下例在父模块中把已有类型 `P` 封入局部结构体，并计算子模块的数值、布尔和选项参数。

```cpp
TYPE_PARAMETER(P);
PARAMETER(SCALE, 3);
BOOL_PARAMETER(ENABLED, true);
OPTION_PARAMETER(MODE, SLOW, SLOW, FAST);
DERIVED(FLAG, ENABLED && MODE == FAST);
STRUCT(Envelope) { P payload; Int<SCALE+4> tag; };
CHILD_INSTANCE(Bridge, first, TYPE(T)=Envelope, PARAM(N)=SCALE*2+1,
               PARAM(ON)=FLAG, OPTION(MODE)=MODE);
```

如果 `Bridge` 再写 `PARAM(N)=N+2`，其中右侧的 `N` 来自 `Bridge` 的已绑定参数。按上例默认值，第一层得到 7，下一层得到 9。下一层写 `TYPE(T)=T` 时会继续使用原结构体，保留其声明来源、字段和数组维度。传递同一类型时无需在中间层重新声明结构体。

### 条件声明

`WHEN(常量表达式) { ... }` 在展开期选择声明。未启用分支仍检查声明语法，其中的名字、连接和子模块不会加入实例。端口可选时，应在声明、实现与父级调用三个位置使用一致的条件。下面是 [FIFO](../../example-component/FIFO/interface.vul) 的一个可选端口及父模块的接法。

```cpp
// FIFO 接口
BOOL_PARAMETER(ENABLE_FLUSH, false);
WHEN(ENABLE_FLUSH) { SERVICE(flush); }
```

```cpp
// FIFO 行为
WHEN(ENABLE_FLUSH) {
    SERVICE(flush, priority=4) { clearing = true; }
}
```

```cpp
// 父模块
BOOL_PARAMETER(CAN_CLEAR, true);
CHILD_INSTANCE(FIFO, q, PARAM(ENABLE_FLUSH)=CAN_CLEAR);
WHEN(CAN_CLEAR) {
    SERVICE(clear);
    CONNECT_S_CS(clear, q, flush);
}
```

禁用时，接口上没有 `flush`。如需保留标量端口，可省略 `dims` 或写 `dims=[]`。`dims=[1]` 表示长度为一的数组，`dims=[0]` 是非法维度。可在调用工具前用 [vulcomp inspect](components/02-usage.md#查询和配置) 查看展开后的签名。

### ALIAS(name, type, dims=[...])

定义类型别名。无 `dims` 时是普通别名，有 `dims` 时是数组别名：

```cpp
ALIAS(Word, uint32_t);
ALIAS(U32x4, uint32_t, dims=[4]);
ALIAS(Matrix, uint8_t, dims=[2, 3]);
```

语法意义上等价于：

```cpp
using Word = uint32_t;
using U32x4 = std::array<uint32_t, 4>;
using Matrix = std::array<std::array<uint8_t, 3>, 2>;
```

### ENUM(name) { ... }

定义枚举类型：

```cpp
ENUM(Op) {
    Add = 0,
    Sub = 1,
};
```
### STRUCT(name) { ... }

定义结构体类型：

```cpp
STRUCT(Packet) {
    uint32_t data;
    bool valid;
};
```

结构体字段可以使用标准整数类型、`bool`、`Int<N>`、`ALIAS`、`ENUM`、或其他 `STRUCT` 类型。


### HELPER() { ... }

定义模块内部使用的辅助函数或纯编译期代码：

```cpp
HELPER() {
inline constexpr uint32_t inc(uint32_t x) {
    return x + 1;
}
}
```

在可综合语法子集下，`HELPER` 中禁止定义运行期变量。需要跨周期保存的状态必须使用 `REGISTER`，需要周期内临时状态必须使用 `WIRE`。

## 3.4 状态组件

### REGISTER(name, type, ports=1, dims=[...]) [{可选复位块}];

定义寄存器或寄存器数组。省略复位块时，声明以分号结束：

```cpp
REGISTER(counter, uint32_t); // 默认复位为 0

REGISTER(scoreboard, bool, dims=[32], ports=2) {
    for (uint32_t i = 0; i < 32; ++i) {
        scoreboard[i] = true; // 复位时所有元素为 true
    }
}
```

参数说明：

- `name`：寄存器名称。
- `type`：寄存器元素类型。
- `ports`：写端口数量，默认 `1`。多端口寄存器通过 `setnext<P>(...)` 指定写端口优先级。
- `dims`：数组维度。省略时是标量寄存器；`dims=[N]` 是一维寄存器数组。
- `{ ... }`：可选复位赋值代码块；省略块的 `REGISTER(...);` 与空块 `REGISTER(...) {}` 等价。

复位值计算时先将整个寄存器对象递归置零，再按源码顺序执行复位块。未赋值的结构体字段、数组元素和 `Int<N>` 位段都保持全 0；`bool` 为 `false`，内置整数和枚举的数值为 0。枚举即使没有值为 0 的成员，默认值仍为数值 0，而非首个枚举成员。

复位块可以只覆盖部分值，也可以读取当前寄存器对象的默认零值，例如：

```cpp
REGISTER(status, Status) {
    status.valid = true; // 其余字段保持 0
}
REGISTER(pipe, uint32_t, dims=[4]) {
    pipe[1] = pipe[0] + 3; // pipe[0] 已为 0；其余元素保持 0
}
```

C++ 仿真创建后的初始值、`sim_reset()`、RTL 硬件复位和寄存器 `resetnext()` 都使用上述复位值。硬件寄存器仍需由复位信号复位，不额外承诺未复位时的上电值。此规则针对寄存器复位对象；普通 C++ 局部变量仍需在读取前定义其值。

标量寄存器使用示例：

```cpp
REGISTER(counter, uint32_t, ports=2) {
    counter = 0;
}

TICK_IMPL() {
    uint32_t now = counter;
    counter.setnext<0>(now + 1);
    counter.setnext<1>(counter.get() + 2); // 等价显式读取
}
```

结构体寄存器建议显式使用 `.get()` 读取字段：

```cpp
STRUCT(Status) {
    uint8_t code;
    bool valid;
};

REGISTER(status, Status) {
    status.code = 0;
    status.valid = false;
}

TICK_IMPL() {
    Status s = status;
    uint8_t code = status.get().code; // status.code 在 C++ 中不能合法重载
}
```

多端口写入示例：

```cpp
REGISTER(value, uint8_t, ports=2) {
    value = 0;
}

SERVICE(write, ARG(uint8_t) data) {
    value.setnext<0>(data);
}

TICK_IMPL() {
    value.setnext<1>(value + 1);
}
```

同一周期中，较小端口编号具有更高优先级。上例中端口 `0` 的写入会覆盖端口 `1`。同一个写端口在同一周期内重复 `setnext` 属于非法用法；非 release 编译通常会触发断言。

数组寄存器示例：

```cpp
REGISTER(pipe, uint32_t, dims=[4], ports=1) {
    for (uint32_t i = 0; i < 4; ++i) {
        pipe[i] = 0;
    }
}

TICK_IMPL() {
    uint32_t v = pipe[0];
    pipe.setnext<0>(1, v + 1);
}
```

### WIRE(name, type) { ... }

定义周期内临时变量：

```cpp
WIRE(hit, bool) {
    hit = false;
}

TICK_IMPL() {
    hit = true;
}
```

`WIRE` 在每个周期开始时按代码块恢复默认值，之后可在当前周期内读写。

## 3.5 事务端口

事务端口分为请求端口 `REQUEST` 和服务端口 `SERVICE`。二者通过 `CONNECT` 建立连接，或者在模块行为代码中直接调用已引入的端口函数。

端口业务参数使用：

- `ARG(type) name`：只读输入参数，调用方驱动被调用方。
- `RESP(type) name`：只写响应参数，被调用方驱动调用方。

### REQUEST(name, handshake=false, dims=[], ARG(...), RESP(...))

定义请求事务端口：

```cpp
REQUEST(output, ARG(Int<25>) data, ARG(Int<7>) tag);
REQUEST(fetch, handshake=1, RESP(uint32_t) data);
REQUEST(lane_out, dims=[LANES], ARG(uint32_t) data);
```

参数说明：

- `handshake`：是否包含 valid-ready 握手返回值，默认 `0`。`handshake=1` 时事务函数调用返回 `bool`。
- `dims`：事务阵列形状，支持多维正整数常量表达式，维度乘积必须能用 `uint32_t` 表示。省略阵列属性时为普通端口。
- `ARG/RESP`：端口参数列表。

等价行为：

```cpp
REQUEST(send, ARG(uint8_t) data);              // void send(const uint8_t &data);
REQUEST(send, handshake=1, ARG(uint8_t) data); // bool send(const uint8_t &data);
```

阵列化请求端口支持显式坐标调用和无模板参数的批量调用：

```cpp
REQUEST(out, dims=[2], ARG(uint32_t) data);

TICK_IMPL() {
    out<0>(1);
    out<1>(2);
}
```

多维示例：

```cpp
REQUEST(fetch, handshake=1, dims=[2,3], ARG(uint32_t) address, RESP(uint32_t) data);

TICK_IMPL() {
    std::array<std::array<uint32_t,3>,2> address{};
    std::array<std::array<uint32_t,3>,2> data{};
    auto accepted = fetch(address, data);
    // accepted 是 std::array<std::array<bool,3>,2>。
    // 等价于
    // accepted[0][0] = fetch<0,0>(address[0][0], data[0][0]);
    // accepted[0][1] = fetch<0,1>(address[0][1], data[0][1]);
    // accepted[0][2] = fetch<0,2>(address[0][2], data[0][2]);
    // accepted[1][0] = fetch<1,0>(address[1][0], data[1][0]);
    // accepted[1][1] = fetch<1,1>(address[1][1], data[1][1]);
    // accepted[1][2] = fetch<1,2>(address[1][2], data[1][2]);
    // 仅在 accepted[i][j] 为真时使用 data[i][j]。
}
```

`fetch<1,2>(address[1][2], data[1][2])` 调用一个端口，参数仍使用原始标量类型。多维索引必须逐维完整给出，不能用一个扁平模板索引代替。裸调用按最后一维变化最快的顺序尝试所有端口，每个端口恰好调用一次；握手拒绝不会停止后续调用。

批量 ARG、RESP 和握手返回值按事务维度在原有类型外侧叠加 `std::array`。ARG 数组按值传递，在入口取得输入副本；RESP 数组按引用传递。实参表达式只求值一次，不支持标量广播。非握手批量调用返回 `void`，无参数事务也可直接裸调用；布尔结果数组不能直接用于 `if` 条件。

### SERVICE(name, handshake=false, dims=[], priority=0, ready=cond, ARG(...), RESP(...)) { ... }

定义服务事务端口：

```cpp
SERVICE(recv, ARG(uint8_t) data) {
    ...
}

SERVICE(deq, ready=q.deqvalid(), RESP(uint32_t) data) {
    data = q.front();
    q.deqnext();
}

SERVICE(write, priority=1, ARG(uint8_t) data) {
    ...
}
```

参数说明：

- `handshake`：是否包含 valid-ready 握手，默认 `0`。
- `ready`：握手 ready 条件。提供 `ready` 时等价于 `handshake=1`；如果显式写 `handshake=1`，必须提供 `ready`。
- `priority`：服务逻辑块的周期内执行顺序。值越大越先执行；正值在 Tick 前，负值在 Tick 后，Tick 的值为 0。同值之间不保证顺序。
- `dims`：服务端口阵列形状，必须与相连 REQUEST 的形状一致。
- `IDX`：当前服务端口的扁平编号；`IDX_DIM(d)`：第 `d` 维坐标，可用于实现和 ready 表达式。`d` 必须是合法的静态维度表达式。SERVICE 不增加批量调用接口。
- `ARG/RESP`：端口参数列表。
- `{ ... }`：事务成功触发时执行的逻辑。

带 ready 条件的服务：

```cpp
SERVICE(recv, handshake=1, ready=((cycle & 1) == 0), ARG(uint8_t) data) {
    sum.setnext(sum + data);
}
```

实现代码中读取 `RESP` 参数是非法的，`RESP` 参数进入逻辑函数时值未定义，只能由服务逻辑写出。

SERVICE 也支持前置声明。前置声明使用不带 `{ ... }` 代码块的 `SERVICE(...);`，用于先声明端口签名，之后必须由同名 `SERVICE(...) { ... }` 实现，或通过 `CONNECT_S_CS` 转发给签名一致的子模块服务；两种实现方式不能同时使用：

```cpp
SERVICE(recv, handshake=1, ARG(uint8_t) data);

SERVICE(recv, handshake=1, ready=q.deqvalid(), ARG(uint8_t) data) {
    ...
}
```

如果写了前置声明，则之后的同名实现必须与声明保持一致：`ARG/RESP` 的数量、类型和名字、`dims`、`handshake` 都必须匹配。

前置声明中不写 `ready=`，因为 ready 条件属于实现逻辑；`handshake=1` 的声明是合法的，对应实现仍必须提供 `ready=`。`priority` 是服务实现语义，声明中可以省略；如果声明中显式写了 `priority=`，则实现必须写出同样的 priority 值。

### 带有优先级的服务事务接口

- `priority`：相对于 Tick 和其他服务的顺序整数值，值越大越先执行，正值表示先于 Tick，负值表示后于 Tick。它不改变寄存器写端口的优先级，也不允许同周期重复写同一个端口。

服务优先级指定了一个周期内服务被触发时的顺序约束。但尽量通过寄存器优先级赋值和合理的模块划分来避免依赖优先级保证行为正确性，因为顺序约束会随着潜在的事务调用被传递，很容易导致循环依赖。

## 3.6 QUERY 与周期行为

### QUERY(name, type, debug=false) { ... }

定义只读查询接口：

```cpp
STRUCT(Status) {
    uint32_t sum;
    bool valid;
};

QUERY(status, Status) {
    Status s;
    s.sum = sum;
    s.valid = true;
    return s;
}
```

带 INTERFACE 的模块必须先在 INTERFACE 中写 `QUERY(name, type);`，随后在默认实现或所选 VERSION 中提供同名、同返回类型的实现。QUERY 声明无代码块；实现必须有代码块。重复声明、重复实现、缺少实现及返回类型不匹配均报错。没有 INTERFACE 的模块仍可直接定义 QUERY，也可使用匹配的前置声明。

QUERY 始终是普通无参函数，不接受 `dims` 或调用模板坐标。返回数组时，通过 ALIAS 定义数组返回类型。

`QUERY` 不参与 `CONNECT` 连接，没有 `ARG/RESP` 参数，代表当前周期稳定状态下的一次无副作用观测。`QUERY` 中只应读取本模块状态、组合线网、内置组件 query 或已引入的子实例 query。

#### 仅用于调试的查询

若只在仿真和调试时需要观测内部状态，可在接口声明中写 `debug=true`。例如，下面的模块对外提供就绪信号，调试时还可以读取完整计数值。

```cpp
INTERFACE() {
    QUERY(ready, bool);
    QUERY(cycle_count, uint32_t, debug=true);
}

REGISTER(cycle, uint32_t);
TICK_IMPL() { cycle.setnext(cycle.get() + 1U); }
QUERY(ready, bool) { return cycle.get() >= 4U; }
QUERY(cycle_count, uint32_t) { return cycle.get(); }
```

`vulsimgen` 和普通的 `vulrtlgen` 都保留这两个查询。`vulrtlgen -r`（`--release`）只生成 `ready` 查询，省略 `cycle_count` 的端口和查询逻辑。两种 RTL 后端的行为相同。

`debug` 默认为 `false`。前置声明和实现可以只在一处指定，若两处都写，取值必须一致。没有前置声明时，可直接写 `QUERY(cycle_count, uint32_t, debug=true) { ... }`。

若父模块通过 `USE_CHILD_QUERY` 引出调试查询，发布模式也会省略对应的连线和别名。调用该别名的父模块查询也应标记为 `debug=true`。发布时保留的逻辑不能依赖调试查询。

### TICK_IMPL() { ... }

定义模块每周期执行的行为：

```cpp
TICK_IMPL() {
    counter.setnext(counter + 1);
}
```

一个模块可以有多个 `TICK_IMPL` 代码块，生成器会把它们都纳入周期行为。

## 3.7 子实例与子接口引入

### CHILD_INSTANCE(module, name, dims=[...], clock_div=1, clock_domain=..., clock_phase=0, PARAM(param)=value, ...)

定义子模块实例：

```cpp
CHILD_INSTANCE(Producer, prod);
CHILD_INSTANCE(LineNode, lane, dims=[LEN]);
CHILD_INSTANCE(DiagNode, mesh, dims=[HEI, WID], PARAM(WIDTH)=32);
```

参数说明：

- `module`：子模块类型名称，可使用局部 `MODULE_ALIAS`、项目中的 `module.vul` 文件或已导入的[预制件](components/02-usage.md#在工程中使用)模块名。
- `name`：子实例名称。
- `dims`：子实例数组维度。省略时为标量子实例。
- `clock_domain` 选择独立的顶层时钟源。默认继承父时钟。显式选择时只能声明 QUERY、ASYNCENQ、ASYNCDEQ 端口。
- `clock_div` 指定相对所选时钟的整数分频倍率。缺省为 1。设置为 N > 1 时，默认从复位释放后的第 N 个上游周期开始，每 N 拍执行一次子模块的计算和提交。此时只允许声明 QUERY、ASYNCENQ 和 ASYNCDEQ 端口，详见[分频时钟域与 ASYNCQUEUE](15-asyncqueue.md)。
- `clock_phase` 指定分频相位，默认 0，满足 `0 <= clock_phase < clock_div`。例如三分频中，相位 1 对应上游第 1、4、7 拍，相位 2 对应第 2、5、8 拍。

显式指定 `clock_domain` 或设置 `clock_div > 1` 时，全局时钟直接驱动子实例的计算和提交。父模块只排列本地 Tick 和继承时钟的普通子实例。服务优先级、调用环和重复调用仍在每个时钟边界内独立检查。
- `PARAM(param)=value` 覆盖整数或布尔参数。使用 `TYPE(T)=Payload` 绑定类型，用 `OPTION(MODE)=NORMAL` 绑定枚举选项。
- `PARAM(param)=COORD(dim)`：将本级数组坐标绑定到子模块已有 `PARAMETER`；可只绑定部分维度，同一 `PARAM(param)` 只能赋值一次，常量赋值与坐标绑定互斥。绑定参数可显式下传，内部坐标不自动成为下级普通参数。详见第 8 章。

当子模块是预制件时，生成器用每个实例求值后的公开参数[选择仿真或 RTL 实现](components/07-packages.md#按实例参数选择实现)。同一数组中的元素可以通过 `COORD` 选中不同实现。

### USE_CHILD_SERVICE(instance, service, alias, dims=[N], ARG(...), RESP(...))

把子实例服务端口引入当前模块行为代码：

```cpp
CHILD_INSTANCE(Consumer, cons);
USE_CHILD_SERVICE(cons, recv, cons_recv, ARG(uint8_t) data);

TICK_IMPL() {
    cons_recv(1);
}
```

可以省略整个业务参数列表，由工具从子服务推断。显式写出时，`ARG`、`RESP` 的方向、顺序和具体类型必须逐一匹配，形参名可不同。握手属性由子服务提供。

阵列化子实例可以使用具体索引或一个 `*` 通配维度：

```cpp
CHILD_INSTANCE(DiagNode, mesh, dims=[HEI, WID]);
USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_in, dims=[HEI], ARG(uint32_t) data);

TICK_IMPL() {
    mesh_in<0>(1); // call mesh[0][0].left_in(1)
    mesh_in<1>(10); // call mesh[1][0].left_in(10)
}
```

`dims=[...]` 用于显式声明通配实例的阵列形状，必须逐维匹配 `instance` 表达式中的 `*` 维度；省略时从通配维度推断。无 `*` 时省略或写 `dims=[]`。子服务自身的事务维度继续由工具追加到引出端口形状。

### USE_CHILD_QUERY(instance, query, alias, type, dims=[...])

把子实例 query 引入当前模块：

```cpp
CHILD_INSTANCE(Node, node);
USE_CHILD_QUERY(node, status, node_status, Status);

QUERY(snapshot, Status) {
    return node_status();
}
```

`type` 始终是子 QUERY 本身的返回类型。具体索引引出保持这个类型；通配引出支持多个 `*`，每个通配维度按实例声明顺序在返回类型外层嵌套一层 `std::array`。显式 `dims=[...]` 必须逐维匹配通配形状，省略时自动推断。

```cpp
CHILD_INSTANCE(Node, mesh, dims=[2,3]);
USE_CHILD_QUERY(mesh[*][*], status, mesh_status, Status);
USE_CHILD_QUERY(mesh[1][*], status, row_status, Status, dims=[3]);

// 普通无参调用，返回快照值：
auto all = mesh_status(); // std::array<std::array<Status,3>,2>
auto row = row_status();  // std::array<Status,3>
Status s = all[1][2];
```

每次调用观测所有匹配实例并返回值副本，最后一维变化最快。子 QUERY 返回类型已有的数组维度保留在更内层，不会展平成一个维度。多次取元素时建议先保存一次快照。旧的 `mesh_status<0>()` 写法不再支持，改为 `mesh_status()[0]` 或保存快照后索引。QUERY 实现自身没有阵列化选项。

## 3.8 连接声明

普通事务连接 API 有四个宏名，差异来自连接两端是否属于子实例或当前模块边界。命名与参数顺序一一对应：

- **C**: Child，子实例名
- **R**: Request，请求端口名
- **S**: Service，服务端口名

### CONNECT_CR_CS(srcchild, srcreq, dstchild, dstserv)

连接子实例 request 到另一个子实例 service：

```cpp
CONNECT_CR_CS(prod, send, cons, recv);
```

### CONNECT_CR_S(srcchild, srcreq, dstserv)

连接子实例 request 到当前模块 service：

```cpp
CONNECT_CR_S(prod, send, recv);
```

### CONNECT_CR_R(srcchild, srcreq, dstreq)

连接子实例 request 到当前模块 request，用于把子实例请求暴露到模块边界：

```cpp
CONNECT_CR_R(cons, output, output);
```

### CONNECT_S_CS(srcserv, dstchild, dstserv)

连接当前模块 service 到子实例 service：

```cpp
CONNECT_S_CS(input, cons, recv);
```

连接两端的事务端口必须存在，`ARG/RESP` 类型和数量必须匹配，握手属性也必须一致。

阵列化内部连接示例：

```cpp
CHILD_INSTANCE(DiagNode, mesh, dims=[HEI, WID]);
CONNECT_CR_CS(mesh[$][?], right_out, mesh[$+1][?+1], left_in);
```

### 连接约束

对于父模块中定义的服务，则必须进行以下处理之一：
1. 被连接到某个子模块的某个服务，且必须具有相同的参数与返回值定义。
2. 被用户代码实现（在 `SERVICE(...) { ... }` 中提供实现代码）。

对于子模块的外部端口中定义的请求，则必须进行以下处理之一：
1. 被连接到某个子模块的某个服务，且必须具有相同的参数与返回值定义。
2. 被连接到本模块的外部端口中的某个请求，且必须具有相同的参数与返回值定义。
3. 被连接到本模块的外部端口中的某个服务，且必须具有相同的参数与返回值定义。

如果一个请求包含返回值或包含握手信号（`has_handshake` 为 `true`），则其仅能被连接到一个服务或代码实现，不允许一对多连接。
反之，如果一个请求不包含返回值且不包含握手信号，则允许一对多连接（广播连接）。

## 3.9 存储组件

选择组件时，先看每次访问如何确定目标。

| 访问方式 | 组件 | 常见用途 |
| --- | --- | --- |
| 按地址读取或写入 | [BRAM / ROM](6-bram.md) | 数据存储、查找表 |
| 按到达顺序取出 | [QUEUE](7-queue.md) | 流水线缓冲 |
| 分频或独立时钟域间按序传输 | [ASYNCQUEUE](15-asyncqueue.md) | 单生产者和单消费者，可分别指定批量宽度 |
| 从头尾两端插入或取出 | [LINKEDLIST](12-linkedlist.md) | 栈、双端队列 |
| 按键判断是否存在或取值 | [SET / MAP 系列](11-map.md) | 去重、缓存查找 |
| 按优先级选取下一项 | [PRIORITYQUEUE / PRIORITYMAP](13-priorityqueue.md) | 就绪任务调度 |
| 分配空闲编号，按编号归还 | [IDPOOL](14-idpool.md) | 事务标签、请求槽位 |

### BRAM(name, type, size, read_ports=1, write_ports=1, mode=generic)

定义块 RAM：

```cpp
BRAM(data_array, uint32_t, 1024);
BRAM(data_array, uint32_t, 1024, read_ports=2, write_ports=1);
BRAM(data_array, uint32_t, 1024, mode=1rw);
```

`mode=generic` 使用显式读写端口数；`mode=1rw` 使用单读写口 BRAM 语义，`read_ports` 和 `write_ports` 均必须为 1。

### ROM(name, data_width, size, read_ports=1, init=path)

定义只读存储器：

```cpp
ROM(inst_rom, 32, 1024, init="program.hex");
ROM(inst_rom, 32, 1024, read_ports=2, init="program.hex");
```

### QUEUE(name, type, depth, enq_width=1, deq_width=1)

定义队列：

```cpp
QUEUE(q, uint32_t, 8);
QUEUE(q, uint32_t, 8, enq_width=3, deq_width=2);
```

普通队列默认单 enq / 单 deq。显式设置 `enq_width` 或 `deq_width` 大于 1 时表示多端口队列。

### LINKEDLIST(name, type, depth, ...)

[多端口双向链表](12-linkedlist.md) 支持头尾两端同步查看、删除和插入。下面的链表在头部配置两个读端口，尾部配置两个写端口，其他端口组沿用默认的一个端口。

```cpp
LINKEDLIST(jobs, uint32_t, 16, head_read_ports=2, tail_write_ports=2,
           head_mode=read_first, tail_mode=write_first, end_priority=head_first);
```

`jobs.pop_head_next<1>()` 请求取出头节点，下周期用 `jobs.head_valid<1>()` 和 `jobs.head_value<1>()` 读取结果。`jobs.push_tail_next<0>(v)` 请求尾插，下周期用 `jobs.tail_accepted<0>()` 确认是否成功。

### SET、MAP、SYNCSET 和 SYNCMAP

组相联表可只保存键，也可同时保存值。组合读当周期返回，同步读下一周期返回。所有写入在下一周期生效。详见[组相联集合与映射](11-map.md)。

```cpp
MAP(lines, uint32_t, uint64_t, ways=2, sets=16, policy=lru,
    read_ports=2, write_ports=2);
SYNCSET(pending, Int<16>, ways=4, mode=write_first);
```

四种表均可像 BRAM 一样配置 `read_ports` 和 `write_ports`，各至少为 1，默认均为 1。用 `lines.read<1>(k)` 和 `lines.value<1>()` 访问读端口 1。省略模板参数时使用端口 0。

### PRIORITYQUEUE 和 PRIORITYMAP

[优先队列与优先级映射](13-priorityqueue.md) 按键确定优先级，同级先入先出。前者只保存键，后者同时保存键和值。非整数键需要 `KeyHash`。

```cpp
PRIORITYQUEUE(ids, uint32_t, 8, order=min_first);
PRIORITYMAP(ready, uint8_t, uint32_t, 8, read_ports=2, order=max_first);
```

用 `ids.pushnext(id)` 或 `ready.pushnext(rank, task)` 请求入队，下一周期查 `accepted()`。用 `ready.popnext<1>()` 请求出队，下一周期 `ready.valid<1>()` 为真时，用 `ready.key<1>()` 取回原始键，`ready.value<1>()` 取回任务。纯键队列只提供 `key()` 读取数据。

### IDPOOL(name, size, ...)

[编号池](14-idpool.md) 适合为事务分配唯一的标签，事务完成后按编号归还。

```cpp
IDPOOL(tags, 16, alloc_ports=2, free_ports=1, policy=round_robin);
```

`tags.allocnext<1>()` 请求分配，下一周期 `tags.allocated<1>()` 为真时使用 `tags.id<1>()` 取得编号。`tags.freenext(id)` 请求归还，下一周期用 `tags.freed()` 检查结果。

## 3.10 流水线块 PIPELINE

`PIPELINE` 在模块实现或选定的 VERSION 中声明一个持续运行的计算流水线。其函数体只能访问输入参数、输出参数、类型、配置常量、header／HELPER 中的帮助函数及本流水线声明的请求。其他 VUL 组件仍须在流水线外访问。

```cpp
PIPELINE(name=example, latency=3,
    IREG(name=source, type=Int<32>, ports=2) { source=1; },
    IVALID(name=source_valid, ports=2),
    OREG(name=result, type=Int<32>),
    OVALID(name=result_valid)
) {
    result = source + Int<32>(1);
}
```

普通计算流水线必须指定 `name, latency`，端点声明放在属性之后并以逗号分隔。latency 可使用 CONFIG、PARAMETER 常量，必须大于零。端点名称属于模块平铺命名空间：普通模块逻辑使用 `source.setnext<P>(value)`、`source_valid.setnext<P>(bool)` 写入输入，使用 `result.get()`、隐式转换、对应类型的只读索引读取输出。输入不提供读取接口，输出不提供写入或 hold/reset 控制接口。

IREG 接受 name、type、ports 和可选复位块。OREG 仅接受 name、type，禁止 ports 和复位块。两者都禁止 dims（包括空列表），且类型必须是非数组类型，不能通过 ALIAS 绕过；允许结构体类型含有数组字段。OREG 的内部写端口固定为一个。

普通计算流水线可省略 IVALID／OVALID，或各声明一个。含请求的流水线还可以只声明 IVALID。它们固定为 bool 标量，不接受类型、维度或初始化块。IVALID 可设置 ports，沿用输入寄存器的仲裁规则；OVALID 只接受 name。

内部 IREG 等价于 const 值参数，OREG 等价于可写引用参数，可以先赋值后读取。IVALID 是可读的 const bool 参数，OVALID 不在函数体作用域内。OVALID 与数据具有相同延迟。rtlgen 要求所有执行路径完整定义 OREG；valid 信号对寄存器的控制会被 PIPELINE 隐式处理，用户不能仅在 valid 为 true 时赋值。simgen 不检查输出完整定义，也不检查可综合性。

### 自动拆分宽整数运算

在端点列表前设置 `decomp=1`，允许 RTLZZ 在这条流水线内把宽整数运算拆成多个可以独立调度的节点。省略该属性或指定 `decomp=0` 时保持运算完整。两种模式都使用[流水线延迟配置](pipeline-delays.md)。该属性接受常量表达式，可引用 CONFIG 和 PARAMETER，求值结果只能是 0 或 1。

```cpp
PIPELINE(mac, latency=4, decomp=1,
    IREG(x, Int<97>), IREG(y, Int<73>), IREG(bias, Int<170>),
    IVALID(iv), OREG(z, Int<170>), OVALID(ov)) {
    z = x.sint() * y + bias;
}
```

这条流水线每拍可接收一笔输入。输入在边沿 k 生效，输出仍在边沿 k+4 生效。原生和 CIRCT RTL 共用一个调度结果。simgen 直接计算原表达式，按声明延迟返回结果，可作为周期对照。用户无需声明部分积寄存器。有效位、空拍、复位和指定的 REQUEST 调用级保持原有语义。省略 latency 的纯请求流水线也能写 `PIPELINE(send, decomp=1, REQUEST(...), ...)`。

| 优化后仍保留的标量运算 | 候选策略 |
| --- | --- |
| 乘法，参与计算的较宽操作数至少 48 位，较窄操作数至少 8 位 | 按位切分一侧或两侧，尝试矩形分块，最多 4×4。仅有符号操作数的最高分块按有符号数处理。部分积按位权对齐，以平衡加法树合并，舍去结果范围外的高位。 |
| 结果至少 64 位的加法、减法、单比特进位的 `AddCarry` | 低位段先算，进位传给高位段。减法使用补码加法。候选包括等宽和不等宽分段，最多 8 段。 |

调度器在优化后的完整依赖图上保留端口级数约束，同时考虑运算前后的组合逻辑。先比较多个运算一起拆分的效果，再逐个调整候选。每条流水线最多搜索 16 个高代价运算。只有预计能降低最长级延迟才采用拆分。单级流水线、常量运算和除法、取余等没有匹配策略的运算保持完整。开启选项不会自动增加 latency。

在非发布版 `sim/top.sv.dbg` 中查找 `pipeline decomp`。多级流水线的 `intact_delay` 给出相同位宽模型下未拆分的最长级估算，`rewrites` 是实际拆分数。`tiles` 为两侧分块数，`segments` 按低位到高位列出段宽。`baseline_delay` 是选定计算图在寄存器优化前的最长级估算，`final_delay` 和 `register_bits` 分别给出最终估算与内部寄存器位数。报告中的 `stage` 从 0 起算，声明中的 REQUEST 级数从 1 起算。

这些数值用于比较候选方案。搜索范围有限，无法保证全局最优。目标器件的 DSP、布线和寄存器开销可能改变实际结果，应通过综合和静态时序分析确认。完整运行方法见[宽整数乘加示例](../../example/pipeline_decomp/README.md)。

### 在指定级调用 REQUEST

先在模块中声明请求的签名，再在流水线的端点列表中用 `REQUEST(name, stage=N)` 指定调用级数。下面的流水线在第 2 级查询单价。只有查询成功，才会在第 4 级提交金额。第 5 级写回票据号，未成交时写回 0。

```cpp
REQUEST(price, handshake=true, ARG(uint32_t) sku, RESP(uint32_t) unit_price);
REQUEST(post, ARG(uint32_t) id, ARG(uint32_t) amount, RESP(uint32_t) receipt);

PIPELINE(checkout, latency=5,
    IREG(item, uint32_t), IREG(count, uint32_t), IVALID(issue),
    REQUEST(price, stage=2), REQUEST(post, stage=4),
    OREG(ticket, uint32_t), OVALID(complete)) {
    uint32_t cost = 0;
    uint32_t number = 0;
    if (count != 0 && price(item, cost)) {
        post(item, count * cost, number);
    }
    ticket = number;
}
```

若一笔有效输入在边沿 k 生效，级数 N 对应边沿 k+N−1 到 k+N 之间的周期。请求的参数、握手结果和响应都属于这个周期。下一笔输入可以在边沿 k+1 生效。

| 时间 | 本笔输入的行为 |
| --- | --- |
| 第 1 级，边沿 k 后 | 读取 item、count 和 issue。issue 为 false 时产生空拍 |
| 第 2 级，边沿 k+1 后 | 数量非零时调用 price，成功时取得 cost |
| 第 4 级，边沿 k+3 后 | price 成功时调用 post，取得 number |
| 边沿 k+5 | ticket 和 complete 生效。complete 表示对应输入有效，成交与否由业务数据表示 |

只需发出请求时，可省略输出寄存器和 latency。下面的流水线共 3 级，每笔有效输入只在第 3 级调用一次 notify。

```cpp
REQUEST(notify, ARG(uint32_t) value);
PIPELINE(send, IREG(data, uint32_t), IVALID(send_valid),
         REQUEST(notify, stage=3)) {
    notify(data);
}
```

- stage 是从 1 开始的整数常量表达式，可引用 CONFIG 和 PARAMETER。省略 latency 时取所有 stage 的最大值，与声明顺序无关。显式指定 latency 时必须满足 `1 <= stage <= latency`。有 OREG 或 OVALID 时必须指定 latency，最后一级可同时请求和写回。
- 对同一笔输入，实际执行的请求级数必须单调不减。可用分支或短路表达式跳过某次调用。不同请求可以同级，后一次可以使用前一次的响应。
- 嵌套调用先求实参，再执行外层请求。例如，`send(permit())` 先取得 `permit()` 的握手结果，等到 `send` 所在级再发送。C++ 不保证同一调用的多个实参按从左到右的顺序求值。有先后依赖时，请把各个实参中的请求拆成独立语句。
- 请求沿用模块的签名、数组下标和连接规则。在流水线中声明的请求由该流水线独占，即使某条路径没有调用它，其他代码块也不能调用它，子模块也不能向它转发请求。数组各端口共用同一个 stage。
- 每个具体端口只能有一处调用。批量调用占用数组的全部端口，不能再按下标调用。`if constexpr` 舍弃的分支不占用端口。普通条件分支仍参与检查，若两个分支要调用同一端口，请先选出参数，再调用一次。仅生成硬件时也遵循此规则。
- 循环中可以调用请求，但同一个具体端口在一个周期内最多调用一次，握手被拒绝也计作一次。生成器不根据循环位置判定调用次数。启用断言的 C++ 仿真会在第二次调用同一服务端口时报告错误。
- 流水线请求及其间接调用的服务不参与模块更新顺序的推导。`SERVICE` 的 `priority` 不能约束流水线和其他服务或 TICK 的相对执行顺序。设计时不得依赖这种先后关系。
- 在流水线函数体中直接调用请求，不能在局部 lambda 内调用。局部 lambda 可以做纯计算，其中的 `return` 只退出 lambda。
- 握手请求被拒绝时返回 false，不重试也不暂停。只在成功分支读取响应。跳过请求或握手失败都不改变输出时机。无 IVALID 时，复位结束后的第一个周期就会接收一笔输入，此时 IREG 仍可能是复位值。
- simgen 根据实际等待点选择执行方式。所有可能执行的请求都在第一级，且没有后续级的 OREG 或 OVALID 写回时，即使显式指定的 `latency` 大于 1，也在当前周期直接执行。未使用的声明和 `if constexpr` 舍弃的调用不产生等待点。普通条件分支中可能执行的后级请求仍需等待。有后级调用或延迟写回时，每笔有效输入由 C++20 协程保存状态并在目标级继续执行。输出始终在相应边沿提交后可见。实际路径逆序时仿真报错。rtlgen 把请求的 valid、参数、ready 和响应端口固定在对应级，自动对齐跨级数据。若前一级信号依赖后一级响应，RTLZZ 会拒绝生成。非发布版 RTL 还会在末级检查同一笔输入的实际请求顺序，发布版不生成这项断言。

完整的结算示例及逐周期检查见 [pipeline_requests](../../example/pipeline_requests/README.md)。

### 周期计数与有效位

若输入寄存器的值在边沿 k 生效，计算结果和对应 valid 在边沿 k+latency 生效于输出寄存器。调用 setnext 本身尚未让输入值生效，必须从提交输入的边沿开始计数。

普通计算流水线由父项目生成两侧寄存器，RTLZZ 插入 latency−1 级内部寄存器。simgen 通过 latency−1 级值缓冲模拟相同延迟，无 valid 时每周期计算，声明 valid 时只对有效输入计算。

流水线每周期推进。OVALID 为 false 时数据不作保证。simgen 中，IVALID 为 false 时跳过组合函数，队尾无效时不写 OREG，但 valid 每周期正常推进。未写入的 IREG 和 IVALID 保持原值；IVALID 不会自动清零，需要发送单周期脉冲时应在下一周期明确写入 false。

### 初始化与复位

IREG 遵循声明复位值，IVALID 初始化及复位为 false。OREG 禁止用户复位块，普通计算流水线用整组输入复位值运行组合函数，推导输出和内部寄存器的初值。

含请求的流水线在复位时清空所有在途输入，OREG 清零，OVALID 为 false。复位不会调用请求，也不会撤销此前已完成的事务。复位后，空拍不会发出请求或改写 OREG。
