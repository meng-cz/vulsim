# 11. SET / MAP 组相联集合与映射

VulCPP 提供四种按键查找的内置组件。只需要判断键是否存在时使用集合，还需要取出对应的值时使用映射。

| 读结果可用时间 | 只保存键 | 保存键和值 |
| --- | --- | --- |
| 当周期（组合读） | `SET` | `MAP` |
| 下一周期（同步读） | `SYNCSET` | `SYNCMAP` |

四种组件的写操作均在下一周期生效。

## 11.1 组件定义

在模块实现或选定的 `VERSION` 内声明，类型和配置常量的写法与 `QUEUE` 相同。

```cpp
SET(active, Int<12>, ways=4, sets=8);
MAP(lines, uint32_t, uint64_t, ways=2, sets=16, policy=lru, KeyHash(uint32_t, key >> 3));
SYNCSET(pending, uint16_t, ways=8, mode=write_first);
SYNCMAP(data, uint32_t, uint64_t, sets=32, mode=read_first, read_ports=3, write_ports=2);
```

| 属性 | 默认值 | 作用 |
| --- | --- | --- |
| `name`、`key` | 必填 | 实例名和键类型 |
| `value` | 仅 `MAP`、`SYNCMAP` 必填 | 值类型，可使用结构体 |
| `ways` | 1 | 每组路数 |
| `sets` | 1 | 组数 |
| `policy` | `fifo` | 组满时的替换策略，也可选 `lru` 或 `mru` |
| `hash` | 整数键本身 | `hash=KeyHash(类型, 表达式)` 可简写为 `KeyHash(类型, 表达式)` |
| `mode` | `read_first` | 仅同步组件支持，也可选 `write_first` |
| `read_ports` | 1 | 读端口数，至少为 1 |
| `write_ports` | 1 | 写端口数，至少为 1 |

`ways` 和 `sets` 均为正整数常量表达式，支持非二次幂。容量为两者的乘积，须能用 32 位有符号整数表示。一路表示直接映射，一组表示全相联。

## 11.2 键和哈希函数

```cpp
STRUCT(Tag) {
    uint16_t asid;
    uint32_t page;
};
MAP(tlb, Tag, uint32_t, ways=4, sets=12, policy=lru,
    KeyHash(uint32_t, key.page ^ key.asid));
```

上例使用 `Tag` 作为键，用页号与地址空间编号的异或结果选择组。即使两个键选中同一组，也只有 `asid` 和 `page` 都相同时才会命中。

内置整数、`Int<N>` 及其标量别名默认使用键本身选组。其他类型的键即使只有一组也必须提供 `KeyHash`。

1. 第一个参数指定哈希结果类型，必须是内置整数、`Int<N>` 或它们的标量别名。
2. 第二个参数是单行、无副作用的 C++ 表达式，`key` 代表只读键。表达式末尾不写分号，生成 RTL 时还须符合 RTLZZ 支持的 C++ 语法。
3. 按[声明参数表](0-declarations.md)写齐前面的参数时，`KeyHash(...)` 可以作为位置参数。跳过可选参数时，可以用 `KeyHash(...)` 简写 `hash=KeyHash(...)`，后续参数须显式命名。

同一键在读写时必须得到相同的哈希值。表达式结果先转换为指定类型，再将完整位模式作为无符号数对 `sets` 取余。组内比较完整键，哈希相同的不同键可以共存。

### 哈希冲突与 RTL 存储

RTL 在读写端口用组合逻辑计算哈希。若显式哈希的位宽小于原始键的位宽，组件会为每项保存短标签。匹配时同时检查标签和完整键。哈希与原始键等宽或更宽时，组件只将哈希用于选组，省去额外的标签存储。

原始键、附带值与替换状态分开存储，按组号和路号关联。`SET` 和 `SYNCSET` 不需要值存储。更新与删除都要比较完整键，组满后仍按指定策略替换。若需要按哈希值的大小取出记录，参见[优先队列与优先级映射](13-priorityqueue.md)。

## 11.3 读写接口与时序

| 组件 | 发起读 | 获取结果 | 插入或更新 |
| --- | --- | --- | --- |
| `SET` | `bool ok = active.read(k);` | 当周期的 `ok` | `active.writenext(k);` |
| `MAP` | `bool ok = lines.read(k);` | 当周期的 `ok` 和 `lines.value()` | `lines.writenext(k, v);` |
| `SYNCSET` | `pending.readnext(k);` | 下一周期的 `pending.hit()` | `pending.writenext(k);` |
| `SYNCMAP` | `data.readnext(k);` | 下一周期的 `data.hit()` 和 `data.value()` | `data.writenext(k, v);` |

- 每个读端口每周期最多发起一次读。`MAP` 先调用 `read(k)`，再用同一端口的 `value()` 取值。
- 每个写端口每周期最多执行一次修改。`writenext` 插入或更新，`erasenext(k)` 删除指定键，`clrnext()` 清空整表。删除不存在的键无影响。
- 未命中时 `value()` 返回零初始化值。表中也可以存 0，判断有效性请用命中位。
- 同步读端口本周期未发出请求时，下周期报告未命中。复位清空表和同步读结果。

例如，表中已有 `k → 7`，本周期同时读 `k` 并写 `k → 9`。

| 组件或模式 | 读到的值 | 结果可用时间 |
| --- | --- | --- |
| `MAP` | 7 | 本周期 |
| `SYNCMAP` 的 `read_first` | 7 | 下周期 |
| `SYNCMAP` 的 `write_first` | 9 | 下周期 |

`read_first` 读取本周期开始时的状态。`write_first` 以全部写端口提交后的状态为准。若同周期先清空又重新插入同一个键，写优先读会命中重新插入的表项。源码中的调用顺序不改变冲突规则。

## 11.4 多端口访问

四种表都支持与 BRAM 相同的 `read_ports`、`write_ports` 正整数常量表达式。读写端口独立编号。接口的模板实参 `P` 是编译期常量，读端口满足 `0 <= P < read_ports`，写端口满足 `0 <= P < write_ports`。省略模板参数等价于 `<0>`。多个端口可以同时访问同一组或同一键。

```cpp
MAP(words, uint32_t, uint32_t, ways=4, sets=8, read_ports=2, write_ports=2);
SYNCMAP(delayed, uint32_t, uint32_t, ways=4, sets=8,
        mode=write_first, read_ports=2, write_ports=2);

TICK_IMPL() {
    bool first = words.read<0>(0);
    bool second = words.read<1>(8);
    uint32_t a = words.value<0>();
    uint32_t b = words.value<1>();
    words.writenext<0>(0, 10);
    words.writenext<1>(8, 20);

    delayed.readnext<0>(0);
    delayed.readnext<1>(8);
    delayed.writenext<0>(0, 30);
    delayed.writenext<1>(0, 40);
    // 同步结果来自上一周期，端口 0 从第二周期开始读到 40。
    bool valid = delayed.hit<0>();
    uint32_t previous = delayed.value<0>();
}
```

- `read<P>(k)` 和 `readnext<P>(k)` 发起读请求。同步组件的 `hit<P>()` 和映射的 `value<P>()` 可以重复读取。
- 写操作按端口号从小到大提交，与源码顺序无关。同键写入时高号端口覆盖低号端口。`erasenext<P>(k)` 删除该端口执行时的键。`clrnext<P>()` 清空全表，因此更低号端口的写入会被清除，更高号端口仍可插入。
- 组合读和同步 `read_first` 都看到全部写入前的表。同步 `write_first` 看到全部写端口提交后的表。

## 11.5 替换策略

写命中直接更新原路。插入时优先选编号最小的空路，组满后按替换策略选择被替换项。每个写端口都能看到低号写端口的修改。本周期的读命中从下一周期起影响替换选择。

- `fifo` 淘汰最早插入的项，读命中和更新不改变插入顺序。
- `lru` 淘汰最久未访问的项。
- `mru` 淘汰最近访问的项。

`lru` 和 `mru` 按读端口号递增记录旧表的读命中，再按写端口号递增记录写入。各组独立维护访问顺序。

例如，某个两路组的访问顺序从旧到新为 A、B。若本周期读 A 并同时插入 C，`lru` 仍淘汰 A。若先读 A、下一周期才插入 C，则淘汰 B。

## 11.6 Cache 示例与回归测试

[Cache.vul](../../example/map_cache/Cache.vul) 用四组两路的 `MAP` 实现每行一个 32 位字的写穿透 Cache。后备存储共 32 个字，示例使用 0 到 124 的四字节对齐地址。读缺失从后备存储取数并回填，写缺失分配缓存行。

预取服务 `prefetch` 使用读写端口 0，正常访存 `access_word` 使用读写端口 1。两者同时缺失时可以并行回填，同地址写入时正常访存优先。

[测试](../../example/map_cache/Main.utb) 交错访问地址 0、16、32 验证 LRU 驱逐，再读地址 16 验证回填。

在仓库根目录构建工具后运行以下命令。

```bash
build/vulsimgen -m example/map_cache/Main.utb -f -o build/map_cache-sim
build/map_cache-sim/run.sh
build/vulrtlgen -m example/map_cache/Main.utb -f -o build/map_cache-rtl
build/map_cache-rtl/run.sh
```

将命令中的测试入口换成 [单端口回归](../../regression/maps/Main.utb) 或 [三读两写回归](../../regression/maps_mp/Main.utb)，即可对四种组件运行 30,000 周期测试。测试程序逐周期与参考模型比较，并在最后检查尚未返回的同步读结果。
