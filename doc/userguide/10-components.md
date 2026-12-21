# 10. 导入预制件

预制件为 VULC++ 工程提供可由 `CHILD_INSTANCE` 实例化的模块。包内声明 VULC++ 接口，并提供 VULC++ 仿真实现。包也可以提供可综合的 SystemVerilog 实现。工程里只要有一个已实例化的预制件缺少 RTL，`vulrtlgen` 就会报告包名和实例路径并退出。

## 在工程中使用

`vulsimgen` 和 `vulrtlgen` 均接受以下可重复参数。相对路径以命令的当前目录为基准。

| 参数 | 含义 |
| --- | --- |
| `-c <path>`、`--component <path>` | 导入一个预制件目录或 `.vulcomp` 文件 |
| `-C <dir>`、`--component-lib <dir>` | 递归搜索库目录下含 `manifest.json` 的子目录和 `.vulcomp` 文件，可按优先级重复指定 |

例如，`-C ./local -C ./vendor` 先查找本地库，再查找供应商库。要直接使用某个包目录，请用 `-c` 指向它。

工具解析参数时按清单里的 `module` 建立索引。库中无法解析的清单、版本不支持、模块名非法或缺少仿真实现声明的条目会被跳过。此时只读取清单，压缩包无需完整解压。工具从顶层沿当前选定版本的 `CHILD_INSTANCE` 查找用到的包，再加载其公开头文件、接口和实现信息。未使用的包不会引入全局符号，也不会因缺少实现文件导致生成失败。

- 同一实际路径只算一个包。一个库内的不同包同名时，工具在解析参数时立即报错，即使工程没有用到该模块。
- 多个库提供同名模块时，仅在工程用到该模块时警告一次。警告列出选用和忽略的包路径。工具使用命令行中最先提供该模块的库。如果选中的包加载失败，工具会报错。
- 显式指定的 `-c` 包与其他不同路径的包同名，或包名与项目模块名冲突时，工具仍会报错。

```cpp
CHILD_INSTANCE(OffsetRelay, relay, dims=[2], PARAM(OFFSET)=5, PARAM(LANE)=COORD(0));
```

参数默认值、覆盖、坐标绑定、子实例数组、`USE_CHILD_SERVICE`、`USE_CHILD_QUERY` 和 `CONNECT_*` 沿用普通子模块规则。顶层模块使用工程中的 `.vul` 文件。预制件在仿真中可以包含包内子模块。

在仓库根目录运行以下命令可分别验证行为仿真和 RTL 仿真。

```sh
build/vulsimgen -m example/component_relay/Main.utb \
    --component example-component/OffsetRelay -o build/relay-sim
bash build/relay-sim/run.sh

build/vulrtlgen -m example/component_relay/Main.utb \
    --component-lib example-component -o build/relay-rtl
bash build/relay-rtl/run.sh
```

两边都打印 `component relay: 15 26 15 26`。仅提供仿真实现的 `SimCounter` 可搭配 `example/component_sim_only/Main.utb` 运行。

## 用终端向导创建模板

构建时安装 ncurses 开发库（含宽字符支持），然后在交互式终端运行 `build/vul-comp-creater`。工具默认在当前目录下创建与模块同名的包目录。可在界面中指定其他输出目录，父目录须已存在。

- 用方向键选择字段，按 Enter 编辑。主界面的 `p`、`r`、`s`、`q` 分别添加参数、REQUEST、SERVICE 和 QUERY，`d` 删除选中的条目。
- 按 `e` 添加 ASYNCENQ，按 `x` 添加 ASYNCDEQ。选择元素类型和每次调用的通道数。要生成 RTL 模板，须填写这两个字段，向导按参数默认值计算位宽。只生成仿真模板时可以留空，由实际连接推导。
- 在事务表单中用 `a` 添加 ARG／RESP，用 `d` 删除选中的参数。数组维度填写逗号分隔的表达式，标量留空。可在 `Edit header.uh` 中编辑 CONFIG、STRUCT、ENUM 和 ALIAS 等声明。
- 按 F2 接受表单编辑。主界面按 F2 校验并预览，预览中按 Enter 查看文件、按 F2 写入包目录。Esc 返回或取消。已存在的目标目录会报错，草稿会留在向导中。
- 可通过 `Include RTL template` 开关附带 SystemVerilog 模板。请补完仿真与 RTL 中的 TODO，填写握手就绪条件和实际行为，并根据参数覆盖调整 RTL 中依赖参数的位宽、维度和默认值。

## 包布局与清单

模块名以 `manifest.json` 中的 `module` 为准，用于 `CHILD_INSTANCE` 和输出目录。包目录名、`.vulcomp` 文件名及入口文件名可以各自命名。模块名使用 ASCII 字母、数字和下划线，首字符为字母或下划线。目录包与 ZIP 包使用相同的相对路径。ZIP 根目录直接包含 `manifest.json`、`header.uh` 和 `interface.vul`。

```text
OffsetRelay/
├── manifest.json
├── header.uh
├── interface.vul
├── sim/
│   ├── OffsetRelay.vul
│   ├── RelayAdder.vul
│   ├── relay_math.hpp
│   └── relay_math.cpp
└── rtl/
    ├── OffsetRelay.sv
    └── offset_relay_math.svh
```

| 必需文件 | 用途 |
| --- | --- |
| `manifest.json` | 记录包格式版本、模块名和实现文件 |
| `header.uh` | 按[项目头文件语法](2-header.md)声明全局常量和类型。没有全局定义时可留空 |
| `interface.vul` | 声明仿真和 RTL 共用的参数与端口 |
| 仿真入口 `.vul` | 提供根仿真实现，每项实现用 `source` 指定路径 |

以下是 [OffsetRelay 的清单](../../example-component/OffsetRelay/manifest.json)。

```json
{
  "format_version": 1,
  "module": "OffsetRelay",
  "simulation": {
    "source": "sim/OffsetRelay.vul"
  },
  "rtl": {
    "source": "rtl/OffsetRelay.sv"
  }
}
```

| 清单字段 | 要求 |
| --- | --- |
| `format_version` | 必填，整数 `1` |
| `module` | 必填，指定包的公开模块名 |
| `simulation` | 必填，单个实现对象或非空的有序实现数组，每项用 `source` 指向仿真入口 `.vul` |
| `rtl` | 可选，单个实现对象或非空的有序实现数组，每项用 `source` 指向 RTL 入口 `.sv` |

仅仿真包省略整个 `rtl` 字段。清单中的路径相对于包根目录，使用 `/` 分隔。文件须存在且为普通文件。工具拒绝绝对路径、含 `.` 或 `..` 的路径、符号链接和重复条目。

可以用以下命令打包并导入示例。

```sh
(cd example-component/OffsetRelay && zip -r ../../build/OffsetRelay.vulcomp .)
build/vulsimgen -m example/component_relay/Main.utb \
    --component build/OffsetRelay.vulcomp -o build/relay-from-zip
bash build/relay-from-zip/run.sh
```

## 按实例参数选择实现

同一个预制件的所有实现共用 `header.uh` 和 `interface.vul`。可以只给其中一个后端配置多种实现。生成器展开每个实例时，先确定 `PARAM` 覆盖值和 `COORD` 绑定值，再按公开接口的声明顺序求值。已有覆盖值的参数直接使用该值，其余参数按默认表达式计算，可以引用前面参数的实际值。最后用求值结果匹配当前后端的候选项。选择在生成时完成，无需运行时分支。

[StepCounter](../../example-component/StepCounter/manifest.json) 在接口中声明 `PARAMETER(STEP, 1)` 和 `PARAMETER(DELTA, STEP * 2)`。当增量为零时，仿真和 RTL 均直接返回零，其他实例使用累加器。两个后端可以采用不同的规则顺序。

```json
{
  "format_version": 1,
  "module": "StepCounter",
  "simulation": [
    {
      "when": [{"parameter": "DELTA", "op": "==", "value": 0}],
      "source": "sim/Constant.vul",
      "files": []
    },
    {
      "source": "sim/Counting.vul",
      "files": ["sim/Accumulator.vul"]
    }
  ],
  "rtl": [
    {
      "when": [{"parameter": "DELTA", "op": "!=", "value": 0}],
      "module": "StepCounterActive",
      "source": "rtl/Active.sv",
      "files": ["rtl/step.svh"]
    },
    {
      "module": "StepCounterZero",
      "source": "rtl/Zero.sv",
      "files": []
    }
  ]
}
```

- 按数组顺序选取第一个满足条件的实现。省略 `when` 表示无条件匹配，只能放在末尾。可以省略兜底项，届时没有命中的实例会报错，诊断包含后端、实例路径和实际参数值。
- `when` 是非空数组，所有比较都必须成立。`parameter` 引用公开接口中的 `PARAMETER`，`value` 为有符号 64 位 JSON 整数。`op` 支持 `==`、`!=`、`<`、`<=`、`>` 和 `>=`。例如，用下面的条件选择步长在 1 到 4 之间且增量为正的实例。

```json
{
  "when": [
    {"parameter": "STEP", "op": ">=", "value": 1},
    {"parameter": "STEP", "op": "<=", "value": 4},
    {"parameter": "DELTA", "op": ">", "value": 0}
  ],
  "source": "sim/Counting.vul",
  "files": ["sim/Accumulator.vul"]
}
```

### 文件范围和编译顺序

每项的 `files` 列出相对于包根目录的辅助文件，入口由 `source` 自动加入。数组项省略 `files` 等效于 `[]`。单个对象省略 `files` 时沿用原有的入口目录递归发现规则，显式指定 `files` 即可限定范围。

| 后端 | 可列入 `files` 的文件 |
| --- | --- |
| `simulation` | 包内子模块 `.vul`、C++ 辅助源码 `.cpp` 和头文件 `.hpp`、ROM 数据 `.hex` 和 `.mem` |
| `rtl` | 辅助源码 `.sv`、头文件 `.svh` 和 `.vh`、数据 `.hex` 和 `.mem` |

工具在加载用到的包时检查清单中的路径、文件和条件参数名。生成时只使用当前后端命中的实现。不同实现可以有同名的私有 VUL 模块，每个实现按自己的文件列表解析。显式列出的 ROM 数据按当前 `.vul` 所在目录、包根目录的顺序解析，输出保留包内相对路径。共享文件按路径去重。C++ 辅助符号和 SV 模块名须能共同编译。

RTL 每项可通过 `module` 指定实际例化的 SV 顶层名，默认取包的公开模块名。同时选中的不同入口文件须使用不同的 SV 顶层名。工具按每项 `files` 中的顺序编译辅助 `.sv`，再编译该项入口。多项共享源码时会合并顺序约束，出现循环则报错。

### 运行示例

[示例工程](../../example/component_variants/README.md) 的 [Top.vul](../../example/component_variants/Top.vul) 声明了一个三元素数组。

```cpp
CHILD_INSTANCE(StepCounter, lanes, dims=[3], PARAM(STEP)=COORD(0));
```

三个实例的 `DELTA` 分别为 0、2、4。如果再指定 `PARAM(DELTA)=0`，三个实例会全部选中常量实现。保持示例原样运行，两条路径都应依次输出 `0 0 0`、`0 2 4`、`0 4 8` 三组计数值。

```sh
build/vulsimgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-sim
bash build/step-sim/run.sh
build/vulrtlgen -m example/component_variants/Main.utb -c example-component/StepCounter -o build/step-rtl
bash build/step-rtl/run.sh
```

## 包头与全局符号

`header.uh` 须自包含，导出的符号在项目中全局可见。包头与项目头的同名符号在声明种类和定义一致时合并，否则报错。

| 声明 | 比较内容 |
| --- | --- |
| `CONFIG` | 求值结果 |
| `ENUM` | 成员名、顺序和实际值 |
| `STRUCT` | 成员名、顺序、类型和数组维度 |
| `ALIAS` | 目标类型和数组维度 |

两个已使用的预制件在包头中定义同名符号时，工具报告重名。

## 公开接口与仿真实现

`interface.vul` 顶层使用无实现体的 `PARAMETER`、`REQUEST`、`SERVICE`、`QUERY`、`ASYNCDEQ` 和 `ASYNCENQ` 声明公开接口。属性和类型沿用[声明 API](0-declarations.md)。握手 SERVICE 在接口中声明 `handshake=true`，仿真方法在实现中提供 `ready` 条件。

```cpp
PARAMETER(OFFSET, 1);
PARAMETER(LANE, 0);
REQUEST(relay, ARG(uint32_t) data);
SERVICE(push, handshake=true, ARG(OffsetRelayWord) word);
QUERY(snapshot, OffsetRelayWord);
```

入口仿真文件直接编写实现，公开端口和参数统一声明在 `interface.vul`。仿真根模块使用清单指定的入口文件和模块名，同名的其他 `.vul` 文件无法替换入口。工具按普通 `INTERFACE()` 规则校验实现的名称和签名，并从 `.vul` 逻辑推导出站 REQUEST 调用关系。迁移旧的 `cpp-source` 包时，提供 VULC++ 入口并删除接口中的 `REQUEST_CALLER`。

```cpp
CHILD_INSTANCE(RelayAdder, adder, PARAM(INCREMENT)=OFFSET+LANE);
USE_CHILD_SERVICE(adder, add, add_offset, ARG(uint32_t) value, RESP(uint32_t) result);
REGISTER(current, uint32_t);

SERVICE(push, ready=word.value != 0, ARG(OffsetRelayWord) word) {
    uint32_t result = 0;
    add_offset(word.value, result);
    current.setnext(result);
    relay(result);
}

QUERY(snapshot, OffsetRelayWord) {
    return OffsetRelayWord{current.get()};
}
```

包内 `CHILD_INSTANCE` 按选中实现的 `files` 查找 `.vul` 文件。自动发现模式会搜索入口所在目录及其子目录。内部模块按文件名解析，同一实现内重名和递归实例化会报错。包内模块可以采用普通 `INTERFACE()` 写法。ROM 初始化资源从当前包中查找，复制到输出目录的 `components/<模块名>/` 下。

`vulsimgen` 为根模块及包内子实例生成标准 `.decl.hpp` 和 `.impl.hpp`。生成的构建脚本使用普通仿真入口编译。预制件的 VULC++ 仿真实现和包内仿真层级均视为不可综合。RTL 的模块边界由 `interface.vul` 给出，实现由 `rtl` 清单提供。

## 在仿真中使用 C++ 辅助代码

每个实现有一个仿真入口。OffsetRelay 示例将辅助 `.hpp` 和 `.cpp` 与 `.vul` 一同放在 `sim/`。自动发现模式递归查找仿真入口所在目录下的 `.hpp` 和 `.cpp`，将这些文件复制到 `components/<模块名>/` 并保留包内相对路径。`build.sh`、`run.sh`、`release.sh` 和 `debug.sh` 都会编译并链接发现的每个 `.cpp`。

根模块及包内子模块可在文件顶层用无条件的 `#include "相对路径.hpp"` 引用当前实现的头文件。工具先按当前 `.vul` 文件所在目录解析，再按包根目录解析，并将引用写入对应的生成 `.decl.hpp`。头文件由 C++ 编译器处理，可为行为实现提供普通 C++ 类型和函数。VULC++ 接口及硬件资源类型仍按 VULC++ 规则声明。出站 REQUEST 调用写在 `.vul` 行为中，以便调度器分析。

## 异步时钟域预制件

[AsyncRelay](../../example-component/AsyncRelay/interface.vul) 在独立时钟源的二分频域处理请求，输入、输出分别连接一个 [ASYNCQUEUE](15-asyncqueue.md)。以下声明直接写在 `interface.vul` 的顶层。

```cpp
PARAMETER(OFFSET, 1);
ASYNCDEQ(rx, type=uint32_t, width=2);
ASYNCENQ(tx, type=uint32_t, width=3);
QUERY(processed, uint32_t);
```

[父模块](../../example/component_async/Top.vul) 负责选择时钟并提供队列。同一个预制件可以在不同实例中使用不同的时钟源。指定 `clock_domain` 或 `clock_div > 1` 时，公开接口只允许参数、QUERY 和异步端口。

```cpp
CHILD_INSTANCE(AsyncRelay, worker, clock_domain=io, clock_div=2, PARAM(OFFSET)=17);
ASYNCQUEUE(commands, uint32_t, 5, deq_width=2, enq=send);
ASYNCQUEUE(replies, uint32_t, 3, enq_width=3, deq=receive);
CONNECT_ASYNCQUEUE(worker.rx, commands.deq);
CONNECT_ASYNCQUEUE(worker.tx, replies.enq);
```

[仿真实现](../../example-component/AsyncRelay/sim/AsyncRelay.vul) 在 `TICK_IMPL` 中直接读取 `rx.valid()` 和 `tx.ready()`，确认输出空间足够后才取走输入并发送结果。无需重复声明异步端口，也无需手动推进时钟或同步标记。跨域 QUERY 只用于观察。

[SystemVerilog 实现](../../example-component/AsyncRelay/rtl/AsyncRelay.sv) 的 `clk` 接收实例的实际时钟。每个端口有前缀 `__vul_async_port_<端口名>_`，下表给出信号后缀和相对预制件的方向。B 表示单个元素的打包位宽，W 表示该端口的通道数。

| 后缀 | 位宽 | ASYNCDEQ | ASYNCENQ |
|---|---|---|---|
| `count` | 8 | 输入，可读元素数 | 输入，可写元素数 |
| `fire` | 1 | 输出，本拍取走全部有效元素 | 输出，本拍按 mask 写入 |
| `data` | B × W | 输入 | 输出 |
| `mask` | W | 无 | 输出，位 0 选择第 0 路 |

第 0 路位于数据总线最低 B 位。预制件在自己的有效时钟沿完成传输。空读、写入数量超过可写数量均为非法操作。手写 SV 时请保证端口位宽与最终连接一致，尤其是从队列推导类型和宽度的接口。跨时钟域的同步由外部队列完成。

在仓库根目录运行以下命令可验证双向传输。给 `vulrtlgen` 增加 `--circt` 可验证另一条 RTL 路径。

```sh
build/vulsimgen -m example/component_async/Main.utb -c example-component/AsyncRelay -o build/relay-async-sim
bash build/relay-async-sim/run.sh
build/vulrtlgen -m example/component_async/Main.utb -C example-component -o build/relay-async-rtl
bash build/relay-async-rtl/run.sh
```

## SystemVerilog 实现

RTL 入口中的顶层模块名必须与该项的 `module` 一致，省略时使用包的公开模块名，端口包括 `clk`、低有效 `rstn` 和公开接口对应的信号。RTL 参数与 VULC++ 接口中的 `PARAMETER` 同名，由父模块传入每个实例求值后的参数。接口信号遵循与普通生成模块相同的规则。

| 信号 | SERVICE 方向 | REQUEST 方向 |
| --- | --- | --- |
| `<port>__vld__` | 输入 | 输出 |
| `<port>__rdy__`（握手端口） | 输出 | 输入 |
| `<port>_<ARG 名>__` | 输入 | 输出 |
| `<port>_<RESP 名>__` | 输出 | 输入 |

QUERY 为输出 `<port>__query__`。结构体字段按声明顺序从低位向高位打包。事务数组用展开后的非打包数组维度表示，索引与 VULC++ 展平规则一致。辅助 SystemVerilog 模块名应在整个综合工程中唯一。

普通 RTL 后端和 `--circt` 均直接例化包中模块。自动发现模式递归查找 RTL 入口所在目录下的 `.sv`、`.svh` 和 `.vh`，并复制到 `components/<模块名>/`。

普通模式在输出根目录生成 `components.f`，供 Verilator 脚本自动读取。文件中用 `+incdir+` 指定包根目录。自动发现模式先按包内路径排序列出辅助 `.sv`，再列出入口源码。

`--release` 模式将同样的包含路径和源码顺序打印到终端。除 RTL 源码和头文件外，发布目录还会保留命中实现显式列出的 `.hex` 和 `.mem` 数据文件。数据文件按包内路径复制，不加入源码编译列表。运行综合工具时，从输出根目录按打印顺序加入预制件源码，再加入其余工程 RTL。例如，`OffsetRelay` 需要将 `components/OffsetRelay` 加入包含路径，编译 `components/OffsetRelay/rtl/OffsetRelay.sv`。
