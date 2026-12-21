# 流水线操作延迟配置

`vulrtlgen` 读取配置目录中的 `pipeline-delays.xml`。同一次生成的所有 PIPELINE 共用这份配置。原生 RTL 和 `--circt` 使用同一个调度器。延迟值采用相对单位，适合在同一份配置下比较方案。实际时钟周期还要结合目标器件的综合与静态时序报告判断。

## 选择配置目录

默认目录是可执行文件旁的 `config/`。CMake 构建时将源码树的 `config/` 复制到构建目录，完整构建还会打包到 `install/config/`。手动移动生成器时，请同时移动此目录，或用 `-d DIR`、`--config-dir DIR` 指定目录。相对参数按当前工作目录解析。运行库仍由 `-l` 指定，默认是 `./vullib`。

以下命令在源码树根目录运行。建议将修改保存在独立目录中，避免重新构建时覆盖。

```bash
cfg=$(mktemp -d)
cp config/pipeline-delays.xml "$cfg/"
# 编辑 "$cfg/pipeline-delays.xml" 后生成四级乘加
build/vulrtlgen -d "$cfg" -m example/pipeline_decomp/Main.utb -o build/mac-custom -f
grep '^pipeline ' build/mac-custom/sim/top.sv.dbg
build/vulsimgen --config-dir "$cfg" -m example/pipeline_decomp/Main.utb -o build/mac-sim -f
```

`vulrtlgen` 在清理输出目录和并行生成模块前读取并校验 XML，出错时报告配置路径。`vulsimgen` 预留同名参数，仅检查显式指定的目录存在，当前不读取 XML。两者均拒绝用配置目录或其上级目录作为输出目录。

## XML 结构

下面是一份可直接使用的简化配置。完整的 46 个操作名及推荐起始系数见源码树的 `config/pipeline-delays.xml`。

```xml
<?xml version="1.0" encoding="UTF-8"?>
<pipeline-delays version="1" timing_relaxation_ratio="0.05">
  <default base="1"/>
  <operation name="Assign"/>
  <operation name="Add" minimum="0.25" base="0.0625"
             per_bit="0.013671875" per_level="0.03125"/>
  <operation name="Multiply" minimum="1" base="0.15"
             per_root_product="0.075" per_compressor_level="0.125"
             per_fanout_level="0.025"/>
</pipeline-delays>
```

- 根元素必须指定 `version="1"`。`timing_relaxation_ratio` 可省略，默认值 0.05 允许寄存器优化阶段将最长级延迟增加至基准的 105%。填 0 时不允许增加。
- `default` 最多一个，适用于所有未列出的操作。省略它时必须列出全部操作。每条 `operation` 独立定义完整规则，省略的系数均为 0。因此上例中 Assign 的代价为 0，Subtract 的代价为 1。
- 名称区分大小写。系数和放宽比例均为有限的非负数，支持科学计数法，不带单位。文件大小上限为 1 MiB。解析器拒绝未知字段、重复规则、未知操作名、嵌套规则、命名空间和 DOCTYPE。

## 计算节点延迟

令 `L(n) = ceil(log2(n))`，当 n ≤ 1 时取 0。每个操作的逻辑延迟先取下限，再加扇出开销。

```text
logic = base + per_bit * W + per_level * L(W)
      + per_input * max(N - 1, 0) + per_select_level * S
      + per_root_product * P + per_compressor_level * C
delay = max(minimum, logic) + per_fanout_level * L(F)
```

| 系数 | 对应的电路特征 |
| --- | --- |
| `base`、`minimum` | 固定开销和逻辑延迟下限 |
| `per_bit`、`per_level` | 位宽 W 的线性项和树深项。默认取结果位宽。比较、逻辑和归约取输入与结果的最大位宽。移位及动态位段读写取第一个操作数位宽 |
| `per_input` | 从第二个输入开始计费。N 默认取操作数个数。Mux 取 2，Case 取分支数加默认分支，Lookup 和 ArrayAccess 取各维长度之积 |
| `per_select_level` | 选择层数 S。Mux 取 1，Case 和动态查表取 L(N)。移位和动态位段读写取 L(W) 与索引位宽的较小值。字面量索引或移位量对应 0 层。其他操作取 0 |
| `per_root_product` | 乘法的 P 为 sqrt(A × B)。在保持符号语义且不跨越端口的前提下去掉冗余扩展，再将两侧有效位宽 A、B 分别限制在结果位宽内 |
| `per_compressor_level` | 乘法部分积的 3 进 2 压缩层数 C。从 min(A, B) 行开始，每层减少 floor(行数 / 3) 行，直到剩下至多两行。其他操作的 P 和 C 均为 0 |
| `per_fanout_level` | F 为插入流水线寄存器前，当前候选计算图中该节点输出被有效下游操作数引用的次数 |

输入端口与纯常量子图对事务路径的延迟贡献为 0。调度器沿级内依赖累加延迟，并行路径取最大值，跨过寄存器后重新计算。比如按完整默认配置，64 位比较 `Equal` 的代价为 0.3 + 6 × 0.15 = 1.2，即使结果只有一位。

## 查看调度和拆分

`decomp=0` 和 `decomp=1` 都用上述模型分配流水级。启用[算术拆分](3-module.md)且有内部寄存器时，调度器还会用同一模型筛选高代价操作、比较候选图和未拆分图。选择不会改变声明的拍数和请求级。搜索范围有限，不能保证全局最优。

在非发布构建的 `sim/top.sv.dbg` 中检查以下字段。

- `delay_model` 和 `timing_relaxation_ratio` 给出使用的文件和放宽比例。
- `intact_delay` 和 `rewrites` 给出拆分搜索前的最长级估算与实际改写数。`tiles` 表示乘法分块，`segments` 按低位到高位列出加减法段宽。
- `baseline_delay` 是选定计算图在寄存器优化前的最长级估算。`allowed_delay` 的初始值为 `baseline_delay × (1 + timing_relaxation_ratio)`。实际发生拆分时，上限还受 `intact_delay` 约束。
- `stage` 从 0 开始，`final_delay` 是优化后各级延迟的最大值。`baseline_register_bits` 和 `register_bits` 记录优化前后的内部寄存器位数。

用默认配置生成上面的四级乘加时，97 × 73 位乘法分为 1 × 4 块，最长级估算从 7.711 降至 4.120。为了验证配置是否生效，可以将自定义目录里的 XML 临时换成下列测试配置，重新生成后检查 `rewrites=0` 和 `final_delay=9.000000`。这里每个部分积和完整乘法一样昂贵，其余操作均免费，拆分无法降低延迟。实际设计建议从完整配置出发，按目标工艺校准参数。

```xml
<pipeline-delays version="1">
  <default/>
  <operation name="Multiply" base="9"/>
</pipeline-delays>
```
