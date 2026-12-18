# `vullib/runtime/vcdrecord.hpp` 开发文档

`vullib/runtime/trace.hpp` 声明采样接口和断点条件。`vullib/runtime/main.cpp` 将采样请求转交给 `GlobalVCDRecord`。只有全局提交才推进波形时间，调用 `sim_exit()` 时只刷出已提交的数据。

## 1. 组件概览

```cpp
struct TraceBreakConditionSpec {
    std::string signal_name;
    std::string expected_bits;
    std::string expected_display;
    std::string comparison = "==";
    bool is_signed = false;
    bool require_sample = false;
};

class GlobalVCDRecord {
public:
    GlobalVCDRecord();
    ~GlobalVCDRecord();

    uint32_t registe(const std::string &signal_name, uint32_t signal_width, bool transaction = false);
    void set_break_history_cycles(uint64_t cycle_count);
    void add_break_point(const std::vector<TraceBreakConditionSpec> &conditions,
                         const std::string &expr_text);
    void init(const std::string &filename, uint64_t cycle_time, uint64_t write_interval);
    void record(uint32_t signal_id, uint64_t signal_value);
    void record(uint32_t signal_id, std::span<const uint64_t> signal_value);
    void record(uint32_t signal_id, const std::vector<uint64_t> &signal_value);
    void discard_transactions();
    void commit();
    void close();
};
```

## 2. 状态机

内部状态：

```cpp
enum class State {
    Registering,
    Recording,
    Closed,
};
```

### 2.1 状态约束

- `registe()`、`set_break_history_cycles()`、`add_break_point()`、`init()`
  - 只能在 `Registering`
- `record()`、`discard_transactions()`、`commit()`
  - 只能在 `Recording`
- `close()`
  - 任意状态都可调用；若已经 `Closed` 则直接返回

### 2.2 `close()` 之后

- `close()` 会把状态置为 `Closed`。
- 当前实现不会回到 `Registering`。
- 因此同一个对象关闭后不能重新注册信号并再次 `init()` 复用。

## 3. 信号注册

### 3.1 `registe(name, width, transaction = false)`

- 该接口名称拼写就是 `registe`，这是现有 API 名的一部分。
- 要求：
  - `signal_name` 非空
  - `signal_width > 0`
- `transaction=true` 表示该信号属于一次调用。第一次提交时没有调用就记录零。
- 返回一个连续分配的 `signal_id`，从 0 开始递增。

### 3.2 VCD 标识符生成

- 内部使用可打印 ASCII `[33, 126]` 做 base-94 编码。
- `signal_id` 越大，生成的 `vcd_id` 越长。

## 4. 初始化与文件输出

### 4.1 `init(filename, cycle_time, write_interval)`

- 要求：
  - 必须至少已注册一个信号
  - `filename` 非空
  - `cycle_time > 0`
- 初始化后：
  - `cycle_count_ = 0`
  - 清空内存缓冲 `buffer_`
  - 清空断点历史 `history_`

### 4.2 普通模式

- 若当前没有断点，则进入普通写文件模式。
- `init()` 会立即打开目标文件，并写入 VCD header 与 `$dumpvars` 初值。
- 初始值写为：
  - 宽度 1：`x`
  - 宽度 > 1：全 `x`

### 4.3 断点模式

- 只要注册过至少一个断点，`init()` 就进入断点模式。
- 在断点模式下：
  - 不会打开 `filename`
  - 不会实时写普通 VCD 文件
  - 仅在命中断点后由用户交互决定是否导出缓冲波形

### 4.4 `write_interval`

- `write_interval == 0`
  - 普通模式下 `commit()` 不自动 flush
  - 数据仅在 `close()` 时 flush
- `write_interval > 0`
  - 普通模式下每逢 `cycle_count % write_interval == 0` 自动 flush

## 5. `record()` 语义

## 5.1 `record(signal_id, uint64_t)`

- 只能用于 `signal_width <= 64` 的信号。
- 若 `signal_width > 64`，抛异常。
- 若 `signal_width < 64`，会检查高位是否越界。
- 若 `signal_width == 64`，不做额外掩码检查。
- 比较数值，首次采样或数值变化时才加入 `changed_`。事务采样还会标记本周期字段有效。

## 5.2 `record(signal_id, span<const uint64_t>)` 和 vector 重载

- 用于任意宽度，但宽度 `<= 64` 时也允许调用。
- 要求 `vector` 至少提供 `ceil(width / 64)` 个 word。
- 对于宽度 `> 64`：
  - 低 word 在 `words[0]`
  - 高 word 在更高下标
- 若声明宽度之外的高 word 或最高 word 的无效高位存在非零比特，则抛异常。

## 5.3 同一 tick 多次 `record()`

- 当前实现中，同一信号若多次 `record()`，以最后一次成功的采样为准。
- 若最后的值与上一周期相同，不输出变化。

## 6. `commit()` 语义

### 6.1 周期推进

- 每次 `commit()` 先执行 `++cycle_count_`。
- 检查上一周期活跃的事务字段，将本周期没有采样的字段清零。
- 只对 `changed_` 中的信号生成位串。和已提交值 `last_bits` 比较后，普通模式写入输出缓冲，断点模式保存变化并判断条件。

### 6.2 未被 `record()` 的信号

寄存器保持已提交的数值。事务仅在当次全局提交有效，下一周期无调用时回零。无论握手是否成功，调用前采样输入，返回后采样握手结果与响应字段。复位通过 `discard_transactions()` 取消未提交的事务，并重新采集各时钟域寄存器的复位值。

### 6.3 时间戳

- 若本 cycle 有任何变化，则向缓冲写入：

```text
#(cycle_count * cycle_time)
<changes...>
```

- 若本 cycle 没有变化，则不会写时间戳行。

## 7. 断点机制

## 7.1 注册断点

### 接口

```cpp
void add_break_point(const std::vector<TraceBreakConditionSpec> &conditions,
                     const std::string &expr_text);
```

### 规则

- `conditions` 不能为空。
- 每个条件的 `signal_name` 必须对应已注册信号。
- `expected_bits.size()` 必须与信号宽度完全一致。
- 同一组全部条件满足时成立。定宽二进制字符串按高位在前的顺序比较，有符号值在符号位不同时优先判断正负。
- `require_sample` 要求字段在本周期有有效采样。事务参数、响应和握手返回值使用这一标志，空闲时的零不参与比较。

### 说明

- `expr_text` 仅用于命中时打印展示。
- `expected_display` 目前只在生成的配置中保留，不参与逻辑判断。

## 7.2 命中行为

- 命中断点时会在标准输出打印提示。
- 随后进入交互式循环，允许用户选择：
  - `d`：导出缓冲 VCD
  - `c`：继续运行
  - `q`：调用 `close()` 后 `std::exit(0)`

## 7.3 抑制重复命中

- 若断点当前已为真并继续运行，则会进入 `suppress_until_false` 状态。
- 只有该条件先变假，再次变真，才会再次触发。

## 7.4 断点历史

- `history_base_` 保存窗口开始前各信号的值。`history_` 只保存窗口内每个周期的编号及变化的信号 ID 和位串。移出旧周期时，用其变化更新窗口初值。
- 导出使用原始周期编号和窗口初值。断点模式不积累普通文件缓冲。
- 历史深度默认 64，设置值必须大于 0。

## 8. VCD header 与作用域生成

### 8.1 路径拆分

- 信号名中的以下分隔符会被解释为层级路径：
  - `::`
  - `.`

例如：

- `top.core.valid`
- `top::core::valid`

都会形成多层 `$scope module ... $end`。

### 8.2 Header 内容

- `$timescale` 使用 `1ns`，周期长度仅在计算时间戳时乘一次。
- 顶层固定写为：

```text
$scope module logic $end
```

- 同一 scope 内信号按名字字典序输出。

## 9. `close()` 语义

- 若处于普通模式且文件已打开：
  - 先 flush `buffer_`
  - 再关闭文件
- 然后清空注册信号、断点、历史、计数器和缓冲
- 最终进入 `Closed`

析构函数会调用 `close()`，并吞掉所有异常。
