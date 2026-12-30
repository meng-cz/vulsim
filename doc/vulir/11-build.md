# 11 命令行构建与本地服务

[目录](README.md) · [上一章](10-exchange.md) · [快照格式和依赖](07-snapshot.md)

`vulbuild` 从工程 Draft、BuildSnapshot 或 [Static](12-static.md) 生成工程。`vulserver` 在本地进程内保留当前设计，接受 VulCPP 和工程 VULIR，支持重复生成和导出 BuildSnapshot。服务通过标准输入和输出通信，不监听网络端口。只使用可信的请求、设计、资源、预制件和快照。请求可以访问本地文件，生成工程可以包含用户代码。

## 命令行输入与输出

`vulbuild` 和 `vulserver` 从可执行文件所在目录查找 `vullib/` 和 `config/`。命令行及 JSON 请求中的相对路径以进程工作目录为准。完整示例见 [FULL 安装与直接生成](../development/vulir.md#安装与直接生成)。

| 调用 | 输入与结果 |
| --- | --- |
| `vulbuild --ir FILE --backend sim\|rtl\|circt -o OUT` | 按给定目标和依赖生成工程 |
| `vulbuild --ir FILE --backend sim\|rtl\|circt --emit-static -o OUT` | [正式冻结](12-static.md#冻结与生成)，读回候选并试生成成功后发布 Static |
| `vulbuild --static DIR -o OUT` | 消费 [Static](12-static.md) 正式包或 [`vulir2static` 捕获的候选](13-staticizer.md)，直接生成工程 |
| `vulbuild --snapshot DIR -o OUT` | 按 [BuildSnapshot](07-snapshot.md) 的原目标重新展开并生成工程 |

`--ir FILE` 模式读取[工程声明文档](10-exchange.md)，不从来源表重读工程或查找缺失模块。`--unit` 导出的独立单元缺少工程入口，不能直接构建。必须指定 `--backend sim|rtl|circt`。所有模式都要指定 `-o/--out DIR`。仿真需要测试台，RTL 可以只指定顶层。CIRCT 需要 PATH 中的 `circt-opt`。生成与导出的目标目录须为新目录或空目录，不能与组件包重叠。命令失败返回非零退出码，诊断写入标准错误。

`--static` 和 `--snapshot` 互斥，均只能再指定输出目录。

## 绑定预制件和 ROM

- `-c/--component PATH` 导入单个模块、包目录或归档，`-C/--component-lib DIR` 搜索预制件库。两者均可重复使用。工具不自动授权预制件生成器。
- `vulbuild --ir` 普通生成和正式冻结默认用文本读取器加载包内单元。一旦给出任意一份 `--unit-binding FILE`，两种操作都只使用[预转换单元](13-staticizer.md#包单元绑定)，缺少匹配项即报错。独立 `vulir2static` 始终只用预转换单元，即使由 FULL 构建也一样。
- `--trust DIR` 或 `--trust DIGEST` 授权已审查的生成器，`--cache DIR` 设置缓存，见[动态接口和生成实现](13-staticizer.md#动态接口和生成实现)。`--vullib DIR`、`--config-dir DIR` 覆盖运行库和配置目录。`--header NAME=FILE` 绑定[私有驱动头](12-static.md#测试驱动的私有头)。
- `--asset SLOT=PATH` 为一个 ROM 资源槽指定文件，可重复指定不同槽。槽名见文档的 `document.imports` 中 `kind` 为 `asset` 的记录。只需为实际使用的 ROM 提供映射。显式文件在加载时复制到临时目录，输出沿用文件名。两个不同文件若同名会冲突，需要先为它们选择不同的文件名。

## 本地 JSON Lines 协议

`vulserver` 无需参数。每行发送一个 UTF-8 JSON 对象，用字符串 `op` 指定下表的操作。请求拒绝重复键、未知字段和 NUL。首次生成或导出前必须成功 `load`。服务按顺序处理并立即输出一行响应。普通成功返回 `{"ok":true}`。导出成功另有 `snapshot` 字段，值为快照 ID。失败返回 `{"ok":false,"error":"诊断信息"}`。调用方逐行检查 `ok`。单次失败后仍可使用原设计。关闭标准输入后服务退出。

| 操作 | 字段和效果 |
| --- | --- |
| `load` | 用字符串 `ir` 指定工程文档，或用 `main`、`top` 至少一项指定 VulCPP 入口，可另给 `project` 搜索目录。两类输入互斥。装入和语法检查成功后替换当前设计。实例展开和后端检查留到生成或导出时执行。 |
| `simgen` | 用字符串 `out` 指定仿真工程目录。 |
| `rtlgen` | 用字符串 `out` 指定 RTL 工程目录。可加布尔字段 `circt`，默认 `false`。 |
| `export` | 用 `backend` 选择 `sim`、`rtl` 或 `circt`，将该目标的构建快照写入 `out`。 |

两种 `load` 均可添加字符串数组 `components` 和 `libraries`，分别对应 `-c` 和 `-C`。对象 `assets` 以槽名为键、文件路径为值。VulCPP 入口默认使用源码声明的 ROM 路径。预制件和未显式绑定的源码资源在生成或导出时仍须可访问。

例如，`{"op":"load","ir":"design.json"}` 成功返回 `{"ok":true}`。随后发送 `{"op":"export","backend":"rtl","out":"snapshot"}`，成功响应将包含 `snapshot` 字段。该字段的值是 ID，目录名由请求中的 `out` 指定。

## 服务退出后重放

`--snapshot DIR` 只接受 `-o/--out`，使用同版本工具链，按快照内封存的声明、组件、资源和运行库重新展开和生成，无需原工程、组件包或 ROM。调试路径可变成逻辑名称。外部工具及系统头文件仍由使用环境提供。

完整交接示例见[服务退出后重放](../development/vulir.md#服务退出后重放)。
