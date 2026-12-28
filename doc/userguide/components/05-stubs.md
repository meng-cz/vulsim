# 05. 从模板开发和维护预制件

[返回预制件文档索引](../10-components.md)

## 1. 创建可运行的预制件

在仓库根目录下运行以下命令。示例先建一个一拍寄存器，再用同一测试台检查仿真和 RTL 在 37 位输入时是否逐拍一致。

```bash
tool="$PWD/build/vulcomp"
work=$(mktemp -d)
pkg="$work/Shift"
"$tool" new Shift --template dual -o "$pkg"
"$tool" diff Shift -c "$pkg" --type 'T=Int<37>' --seed 13 --cycles 3 --json
```

成功时报告含有 `"status": "PASS"` 和 `"events": 3`。默认比较仿真、原生 RTL 和 CIRCT RTL。环境中未配置 CIRCT 时可添加 `--no-circt`。

| `new --template` | 适用场景与实现文件 |
| --- | --- |
| `shared`（默认） | 一份 `behavior.vul` 同时用于仿真和 RTL，可在原目录增量更新。 |
| `dual` | 仿真使用 `sim/Shift.vul`，RTL 使用 `rtl/Shift.sv`。两份实现都带有可运行的寄存器行为，并支持后文的增量更新。 |
| `cpp-model` | 仿真使用 `sim/Shift.hpp` 中的 C++ 周期模型，RTL 使用独立的 `rtl/Shift.sv`。 |
| `generator` | 在 `generate.py` 中用 [Python SDK](09-protocol-v1.md#python-sdk) 构造 `VulModule` 对象，为两个后端生成 VUL 实现。阅读脚本后，在验证、测试或生成时用 `--trust "$pkg"` 授权该目录。 |
| `single` | 生成 `Shift.vul`，包括 `INTERFACE()` 和共享行为。等价于 `--single`，不创建测试目录。输出文件名需与模块名匹配。 |

新建目录模板会生成 `interface.vul`、`manifest.json`、顶层接线文件和 `tests/Main.utb`。已存在的目标路径会报错。默认类型为 `uint32_t`，可在 `new` 时用 `--type 'T=Int<37>'` 设置接口默认值。在 `test`、`diff` 或 `validate` 中传入的类型只影响本次运行。

`shared` 和 `dual` 会保留骨架基线。`cpp-model` 和 `generator` 的手写 C++ 或 Python 代码不受骨架管理。修改这两类接口后，可在单独的空目录生成参考骨架，手动更新自己的实现。`single` 的接口和逻辑在同一个文件里，也需要手动编辑。

### 让测试台跟随实参

组件用 `EXPORT_TYPE(VulDataType, T)` 公开实际类型。测试顶层用 `EXPORT_TYPE(VulTestPayload, TYPEOF(dut, VulDataType))` 继续导出该类型。Main 用 `TYPEOF(top, VulTestPayload)` 声明事务和查询，测试数据则通过 `decltype(value())` 推导。换成用户自己的结构体时，测试台无需重复写位宽或拆装字段。

```bash
cat >"$work/Types.uh" <<'EOF'
CONFIG(Bits, 32);
ENUM(Kind) { A, B };
STRUCT(Payload) { Int<Bits+5> x; Kind k; bool valid; };
EOF
"$tool" diff Shift -c "$pkg" --header "$work/Types.uh" --type T=Payload \
  --seed 13 --cycles 3 --json
```

`--header` 指向外部工程头文件，每次使用该类型时都要提供。若类型由包自身定义，应把头文件加入包内并在清单中声明 `interface_headers`。改造模板时，保留上述导出关系或按新接口更新测试顶层。

测试驱动从 `vul_test::seed()`、`vul_test::cycles()` 取得本轮配置，使用 `vul_test::sample<Word>(seed, i)` 生成确定性样本。若结构体各字段之间有协议约束，可在这一行替换为自定义样本生成函数。每次提交后，`VUL_EXPECT_EQ` 检查当拍结果，`VUL_EVENT` 记录用于后端比较的值。换成流水线、握手或多端口协议时，需同步更新参考模型和事件采样时机。

## 2. 从接口继承签名并维护骨架

### 实现服务和查询

在公开接口写一次参数、类型、事务顺序与属性。实现文件可以直接使用业务参数名。以带可选服务的接口为例，以下两个文件各自包含一段代码。

`interface.vul` 中声明公开端口。

```cpp
TYPE_PARAMETER(T, uint32_t);
BOOL_PARAMETER(ENABLE, true);
WHEN(ENABLE) {
    SERVICE(echo, handshake=true, dims=[2], priority=5, ARG(T) data, RESP(T) result);
    QUERY(active, bool, debug=true);
}
```

`sim/Echo.vul` 中只填写行为。

```cpp
WHEN(ENABLE) {
    SERVICE_IMPL(echo, ready=true) { result = data; }
    QUERY_IMPL(active) { return true; }
}
```

`SERVICE_IMPL` 继承参数名、类型、顺序、数组维度、优先级与握手属性。握手服务必须提供 `ready=条件`，无握手服务省略该属性。`QUERY_IMPL` 继承返回类型与 `debug` 标记。工具先选择版本并求出当前配置的 `WHEN` 分支，再将实现绑定到同名的有效声明。未声明、重复实现、缺失实现或握手不匹配会报错。也可继续使用写完整签名的 `SERVICE` 和 `QUERY` 实现，编译器仍会检查一致性。

### 给已有接口生成骨架

```bash
out="$work/stubs"
"$tool" stub Shift -c "$pkg" --type 'T=Int<37>' -o "$out"
```

省略 `-o` 时输出到当前目录下的 `名字-stubs`。`--type`、`--param`、`--option` 可用于检查指定配置。静态接口的骨架保留泛型声明与尚未启用的 `WHEN` 分支。仅有必填 `TYPE_PARAMETER(T)` 而没有默认类型时，可以先生成通用骨架。此时若未提供实参，`semantic_key` 为 `null`，请在确定实际参数后执行验证。

| 生成文件 | 使用方式 |
| --- | --- |
| `sim/名字.vul` | 为每个 `SERVICE_IMPL` 和 `QUERY_IMPL` 填写行为，替换握手服务的 `ready=false`。请求和异步端口由公开接口引入。 |
| `rtl/名字.sv` | 保留模块名、端口和参数，替换驱动零值的占位逻辑，补上复位、时序和握手。文件中的参数默认值供独立语法检查。 |
| `manifest.stub.json` | 核对候选清单后，把需要的实现条目合入包的 `manifest.json`。目录包另存的骨架需配上原有接口、公开头文件、测试台和依赖。 |
| `interface.vul` | 仅从含 `INTERFACE()` 的单文件模块生成时额外输出。 |
| `.vulcomp-stubs.json` | 保存上次生成的原始骨架，供后续三方合并。建议和开发源码一起纳入版本控制，不要手改。 |

可以先指定 `--backend sim`，之后在同一输出目录增加 `--backend rtl`。工具会合并已生成的后端集合，并扩充未编辑过的候选清单。若已编辑过清单，请先用 `--diff` 审阅，再明确指定 `--update`。普通重复生成保留现有实现文件。`written` 和 `preserved` 分别列出写入和保留的路径。

### 接口变更后的增量更新

下面直接更新刚才的 `dual` 目录包。工具识别创建时的基线，维护包内的仿真文件、RTL 文件和 `manifest.json`。由终端向导创建的目录也支持这一流程。对于默认的 `shared` 模板，工具只更新 `behavior.vul`，保留清单和单一共享实现。若在独立输出目录维护候选骨架，改用 `-o "$out"`。

三种维护命令省略 `-o` 时优先使用包内基线。例如 `vulcomp stub "$pkg" --check` 可直接检查新建的目录包。若当前目录的 `名字-stubs` 与包内同时存在基线，请用 `-o` 指明目标。

```bash
echo 'QUERY(extra, uint32_t);' >> "$pkg/interface.vul"
"$tool" stub Shift -c "$pkg" -o "$pkg" --diff
"$tool" stub Shift -c "$pkg" -o "$pkg" --update
"$tool" stub Shift -c "$pkg" -o "$pkg" --check
```

- `--check` 仅读取。接口导致的骨架变化、缺失文件或缺失基线会以 `E_STALE` 退出，便于 CI 检查。单独修改已有行为不算接口变化。
- `--diff` 仅读取。终端显示明文统一格式补丁，有冲突时显示生成器提议的差异。`--json` 和 `--report` 输出的 `diff` 把整份补丁存为一个代码对象，`changes` 和 `conflicts` 列出受影响的文件。单独指定 `--report` 时终端仍显示明文。
- `--update` 比较原始骨架、当前源码和新骨架，只合并不重叠的改动。有重叠修改或未受管理且内容不同的文件时返回 `E_CONFLICT`，整组文件保持不变。此时可将新骨架生成到空目录，对照补丁处理冲突，备份手写代码后再重试。

补齐新增端口的逻辑后，还需对各参数组合运行 `validate` 与 `diff`。`stub --check` 仅验证骨架与接口的同步状态，手写实现的正确性由编译和行为测试验证。

### 基线与 JSON 补丁中的代码

`.vulcomp-stubs.json` 新写入的 `format_version` 为 2。`bases` 按相对路径保存文件，VulCPP 和 C++ 源文件及头文件各自使用一个代码对象，清单和 SystemVerilog 仍为原文字符串。独立源码文件和包清单的格式不变。

请把 `stub` 报告放在组件包和骨架输出目录之外，例如 `"$tool" stub "$pkg" --diff --report "$work/reports/shift.json"`。报告须独立于单文件组件、头文件和配置等输入，不能使用符号链接或已有多个硬链接的文件。工具在更新前检查路径，冲突时报 `E_ARG`。即使参数互斥、选项拼错或清单、基线损坏，也只向能确认独立的路径写入失败报告，原始诊断仍会显示在终端。

省略 `-o` 且未能确定模块名时，工具不会向当前目录下形如 `名字-stubs` 的候选输出目录写入失败报告，以保护尚未建立基线的手写文件。这里的名字须符合模块标识符规则。

读取代码时，逐个对象查看 `lang`。`vulcpp` 表示直接使用 JSON 字符串 `text`，`vulcppb64` 表示将 `text` 按标准 Base64 解码一次取得 UTF-8 原文。两种写法可以混用。工具写出时，含 CR 或 LF 的原文使用 Base64，其他内容使用明文。没有差异时，JSON 补丁为 `"diff":{"lang":"vulcpp","text":""}`。补丁的文件头和所有变更行一起编码，解码后与终端标准输出逐字节一致。

旧版基线 `format_version: 1` 中的裸代码字符串按原文读取，已有代码对象仍按各自的 `lang` 读取。`--check` 和 `--diff` 保留旧基线，成功执行 `--update` 时升级到版本 2。即使接口未变，也可以用该命令升级。版本 2 的代码位置必须使用对象。重复键、未知标签或非法载荷会中止更新并报告 JSON 路径，例如 `/bases/sim~1Shift.vul/text` 中的 `~1` 表示文件名里的斜杠。

## 3. 读懂参数和条件端口

试着给 [FIFO 接口](../../../example-component/FIFO/interface.vul) 生成一组骨架。

```bash
"$tool" stub FIFO -C example-component --param ENABLE_FLUSH=false -o "$work/fifo"
cat "$work/fifo/manifest.stub.json"
```

VUL 实现保留 `WHEN(ENABLE_FLUSH)`。SV 的端口列表在模块声明时固定，生成器将各分支需要的引脚合在一个模块里。清单的 `parameters` 传递实参、派生值、类型位宽和各选项是否选中。比如 `VUL_BITS_T` 来自 `bitwidth(T)`，`VUL_MODE_FALL_THROUGH` 来自 `MODE == FALL_THROUGH`。数组长度和复杂类型宽度由编译器根据具体接口计算。

下面是候选清单中 SV 实现的部分映射。

```json
{
  "port_shapes": {
    "count__query__": {"input": false, "width": "BITS_count__query__"},
    "flush__vld__": {"input": true, "enabled": "HAS_flush__vld__"}
  }
}
```

- `port_shapes` 的键为 SV 物理引脚名。每项的 `input` 表示相对于 SV 模块的方向。`pin` 可另指公开的 VUL 引脚名，省略时两者同名。若不同分支的同名引脚方向改变或在标量和数组之间切换，生成器会为这些情况分配不同的物理引脚。
- `width` 填要接收打包位宽的 SV 参数名。FIFO 深度 16 时，`BITS_count__query__` 为 5。指定 `array: true` 时必须同时填写 `count` 参数名，取值为各维长度的乘积。SV 端口采用 `[数量]` 的展开顺序。
- `enabled` 指定可选引脚的使能参数名。公开接口存在对应引脚时取 1。裁掉 `flush` 后，`HAS_flush__vld__` 为 0，额外的 SV 输入由适配层接零，额外的输出留空。停用引脚的 `width` 和 `count` 映射取 1，以保持合法的声明。使用这些引脚的逻辑也要检查使能。
- 同一个 SV 参数只能绑定一次。若已经在 `port_shapes` 中处理某个引脚，不要重复用 `ports` 重命名或接常量。
- 有 `REQUEST` 时，SV 占位实现保持请求无效。候选清单中 `dependencies.calls` 的 `"tick":"*"` 表示允许时序逻辑发起所有当前启用的请求。编写实际行为时，按调用关系填写服务到请求的映射，以及 `combinational` 组合依赖。每个请求都要有已声明的调用方。

动态 `describe` 可以随实参计算出新的端口名和数量。请先审阅脚本，再用 `--trust` 授权。工具仅为本次描述得到的端口集合生成骨架，返回 `generic: false` 和 `specialization`。候选清单保留原有的描述脚本入口，使用 `when` 限制参数值、选项和类型名称。将实现移回包目录时须保留描述脚本和依赖。

```bash
"$tool" stub GeneratedCounter -C example-component --trust example-component/GeneratedCounter \
    --param 'LOOKAHEAD=1+2' -o "$work/lookahead3"
```

这次会生成 `count` 和 `ahead1` 至 `ahead3`。需要任意配置时，请用[生成器协议和 SDK](09-protocol-v1.md)逐配置生成，或把有限端口集合写成带 `WHEN` 的静态公开接口。

## 4. 用终端向导创建模板

在交互式终端运行以下任一命令。第一条从空白接口开始，第二条预填可编辑的模块名和输出目录。

```bash
build/vulcomp new --interactive
build/vulcomp new Stage --interactive -o ./pkg
```

省略 `-o` 时，输出目录跟随模块名。父目录须已存在。向导只接受可选名称和输出目录，请在表单中设置参数和实现，不能同时使用 `--template`、`--param`、`--type`、`--backend` 或 `--json` 等选项。

1. 用方向键选择字段，按 Enter 编辑。在 `Edit header.uh` 中输入多行 CONFIG、STRUCT、ENUM 或 ALIAS 声明。即便端口未使用某个结构体，向导也会检查成员类型和数组长度。先声明成员所引用的类型。
2. 在主界面按 `p` 添加参数和默认表达式，按 `r`、`s`、`q` 分别添加 REQUEST、SERVICE 和 QUERY。事务可设置握手和数组维度，维度用逗号分隔，标量留空。服务还可设置优先级。用 `a` 依次添加 ARG 或 RESP，向导保留字段顺序。查询需填写返回类型。
3. 按 `e` 添加 ASYNCENQ，按 `x` 添加 ASYNCDEQ。设置元素类型和每次调用的通道数，留空时由实际连接推导。按 `d` 删除选中的参数、端口或事务字段。按 F2 接受表单编辑。
4. 默认只生成仿真实现。需要 SystemVerilog 时，打开 `Include RTL template`。在主界面按 F2 校验并预览，按 Enter 查看文件，按 Esc 返回修改或取消。再次在预览列表中按 F2 确认写入。若目标已存在或为符号链接，向导会拒绝覆盖，保留草稿供修改。

确认后，包中包含 `header.uh`、`interface.vul`、正式清单 `manifest.json`、更新基线 `.vulcomp-stubs.json`、`sim/模块名.vul` 和可选的 `rtl/模块名.sv`。向导不生成测试台。请补全握手就绪条件和实际行为，并编写测试台。用 `build/vulcomp stub ./pkg --check` 检查第二个示例的骨架是否与接口同步。新旧向导创建的包都支持[增量更新](#接口变更后的增量更新)。

只有交互模式需要 Python 的 `curses` 模块和终端。可以运行 `python3 -c 'import curses'` 检查模块。普通 `build/vulcomp new Stage` 始终直接创建默认模板。旧命令 `build/vul-comp-creater` 作为兼容脚本保留一个发布周期，无参运行会提示迁移并启动同目录的 `vulcomp new --interactive`。
