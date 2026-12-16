# 10. 导入预制件

预制件为 VULC++ 工程提供可由 `CHILD_INSTANCE` 实例化的模块。包内声明 VULC++ 接口，并提供 VULC++ 仿真实现。包也可以提供可综合的 SystemVerilog 实现。工程里只要有一个已实例化的预制件缺少 RTL，`vulrtlgen` 就会报告包名和实例路径并退出。

## 在工程中使用

`vulsimgen` 和 `vulrtlgen` 均接受以下可重复参数。相对路径以命令的当前目录为基准。

| 参数 | 含义 |
| --- | --- |
| `-c <path>`、`--component <path>` | 导入一个预制件目录或 `.vulcomp` 文件 |
| `-C <dir>`、`--component-lib <dir>` | 导入直属的 `.vulcomp` 文件和根目录含 `manifest.json` 的子目录 |

同一个包通过不同参数导入时按实际路径去重。不同包之间、包与项目模块之间出现模块名冲突时，工具报错。工具读取所有导入包的公开头文件和接口，并复制已实例化包在当前后端所需的文件。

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
| 仿真入口 `.vul` | 提供根仿真实现，具体路径由 `simulation.source` 指定 |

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
| `simulation.source` | 必填，指向唯一仿真入口 `.vul` |
| `rtl.source` | 提供 `rtl` 时必填，指向 RTL 入口 `.sv` |

仅仿真包省略整个 `rtl` 字段。清单中的路径相对于包根目录，使用 `/` 分隔。文件须存在且为普通文件。工具拒绝绝对路径、含 `.` 或 `..` 的路径、符号链接和重复条目。

可以用以下命令打包并导入示例。

```sh
(cd example-component/OffsetRelay && zip -r ../../build/OffsetRelay.vulcomp .)
build/vulsimgen -m example/component_relay/Main.utb \
    --component build/OffsetRelay.vulcomp -o build/relay-from-zip
bash build/relay-from-zip/run.sh
```

## 包头与全局符号

`header.uh` 须自包含，导出的符号在项目中全局可见。包头与项目头的同名符号在声明种类和定义一致时合并，否则报错。

| 声明 | 比较内容 |
| --- | --- |
| `CONFIG` | 求值结果 |
| `ENUM` | 成员名、顺序和实际值 |
| `STRUCT` | 成员名、顺序、类型和数组维度 |
| `ALIAS` | 目标类型和数组维度 |

不同预制件的包头之间出现同名定义时，工具报告重名。

## 公开接口与仿真实现

`interface.vul` 顶层使用无实现体的 `PARAMETER`、`REQUEST`、`SERVICE` 和 `QUERY` 声明公开接口。属性和类型沿用[声明 API](0-declarations.md)。握手 SERVICE 在接口中声明 `handshake=true`，仿真方法在实现中提供 `ready` 条件。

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

包内 `CHILD_INSTANCE` 只在入口文件所在目录及其子目录中查找当前包的 `.vul` 文件。内部模块按文件名解析，包内重名和递归实例化会报错。包内模块可以采用普通 `INTERFACE()` 写法。ROM 初始化资源从当前包中查找，复制到输出目录的 `components/<模块名>/` 下。

`vulsimgen` 为根模块及包内子实例生成标准 `.decl.hpp` 和 `.impl.hpp`。生成的构建脚本使用普通仿真入口编译。预制件的 VULC++ 仿真实现和包内仿真层级均视为不可综合。RTL 的模块边界由 `interface.vul` 给出，实现由 `rtl` 清单提供。

## 在仿真中使用 C++ 辅助代码

`simulation.source` 仍是唯一仿真入口。示例将辅助 `.hpp` 和 `.cpp` 与 `.vul` 一同放在 `sim/`。工具递归发现仿真入口所在目录下的 `.hpp` 和 `.cpp`，将这些文件复制到 `components/<模块名>/` 并保留包内相对路径。`build.sh`、`run.sh`、`release.sh` 和 `debug.sh` 都会编译并链接发现的每个 `.cpp`。

根模块及包内子模块可在文件顶层用无条件的 `#include "相对路径.hpp"` 引用自动发现的头文件。工具先按当前 `.vul` 文件所在目录解析，再按包根目录解析，并将引用写入对应的生成 `.decl.hpp`。头文件由 C++ 编译器处理，可为行为实现提供普通 C++ 类型和函数。VULC++ 接口及硬件资源类型仍按 VULC++ 规则声明。出站 REQUEST 调用写在 `.vul` 行为中，以便调度器分析。

## SystemVerilog 实现

`rtl.source` 中的顶层模块名必须与 `manifest.module` 一致，端口包括 `clk`、低有效 `rstn` 和公开接口对应的信号。RTL 参数与 VULC++ 接口中的 `PARAMETER` 同名，由父模块传入每个实例求值后的参数。接口信号遵循与普通生成模块相同的规则。

| 信号 | SERVICE 方向 | REQUEST 方向 |
| --- | --- | --- |
| `<port>__vld__` | 输入 | 输出 |
| `<port>__rdy__`（握手端口） | 输出 | 输入 |
| `<port>_<ARG 名>__` | 输入 | 输出 |
| `<port>_<RESP 名>__` | 输出 | 输入 |

QUERY 为输出 `<port>__query__`。结构体字段按声明顺序从低位向高位打包。事务数组用展开后的非打包数组维度表示，索引与 VULC++ 展平规则一致。辅助 SystemVerilog 模块名应在整个综合工程中唯一。

普通 RTL 后端和 `--circt` 均直接例化包中模块。工具递归发现 RTL 入口所在目录下的 `.sv`、`.svh` 和 `.vh`，并复制到 `components/<模块名>/`。

普通模式在输出根目录生成 `components.f`，供 Verilator 脚本自动读取。文件中用 `+incdir+` 指定包根目录，先按包内路径排序列出辅助 `.sv`，再列出入口源码。

`--release` 模式只保留 RTL 源码和头文件，将同样的包含路径和源码顺序打印到终端。运行综合工具时，从输出根目录按打印顺序加入预制件源码，再加入其余工程 RTL。例如，`OffsetRelay` 需要将 `components/OffsetRelay` 加入包含路径，编译 `components/OffsetRelay/rtl/OffsetRelay.sv`。
