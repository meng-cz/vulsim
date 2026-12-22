# BankedMemory

[默认配置](interface.vul) 将 2048 个 512 位字交织映射到 8 个 Bank，总容量 128 KiB。11 位字地址低 3 位选 Bank，高 8 位选行。每个 Bank 包含 256 行，使用一个 1R1W 的同步 BRAM。

[生成器](generate.py) 为各 Bank 实例复用同一份私有 `Bank.vul`。父层广播请求并收集授权。各实例独立保存存储、读写轮询指针、在途标签和返回数据。

推荐将父模块和私有模块分别构造为 `VulModule`。本例用 `spec.services["issue"].arguments` 取得公开参数的名称、方向和实际类型，在首位加入 `VulArg` 表示 Bank 编号。`VulService` 和 `VulUseChildService` 复用这组参数。父模块用 `VulServiceImpl`、`VulQueryImpl` 继承公开签名，返回时通过 `private_modules={"Bank.vul": bank}` 一并交付私有模块。SDK 负责写出两个模块的源文件。

## 协议

`issue(rv, ra, tags, wv, wa, wd, read_grants, write_grants)` 每拍收集所有读写请求并返回授权。每组信号按端口编号从低位往高位排列。

| 字段 | 默认总宽度 | 每路含义 |
| --- | ---: | --- |
| `rv`、`read_grants` | 4 | 请求有效、读授权 |
| `ra` | 44 | 11 位读地址 |
| `tags` | 64 | 16 位读标签 |
| `wv`、`write_grants` | 2 | 请求有效、写授权 |
| `wa` | 22 | 11 位写地址 |
| `wd` | 1024 | 512 位写数据 |
| `responses()` | 2116 | 每路从低位起为 512 位数据、16 位原标签、1 位有效标记 |

- 每个 Bank 每拍最多接受一读一写，两个方向独立轮询。成功授权后指针移到该端口的下一个位置。未获授权的请求由调用方重试。
- 同址读写采用 WriteFirst，通过旁路传回当拍写入值。第 `n` 拍获读授权后，在第 `n+READ_LATENCY` 拍的原读通道返回，默认两拍。调用方每拍接收结果。
- 复位清空在途响应并把轮询起点恢复为端口 0。存储内容未定义，读取前须先写入。

## 运行

在仓库根目录检查脚本后再授权运行。

```sh
build/vulcomp inspect BankedMemory -C example-component --json
build/vulcomp diff BankedMemory -C example-component --trust example-component/BankedMemory --seed 37
python3 regression/generator_components_v1.py --case A42 --seed 37
python3 regression/generator_components_v1.py --case A44 --seed 37
```

[测试台](tests/Main.utb) 用平坦数组、逐 Bank 轮询和到期队列独立预测授权、返回时间、标签及全部 512 位数据。定向刺激先写入首尾若干行，再使所有端口持续竞争同一地址，随后发出跨 Bank 的并行读写。随机序列覆盖复位、空拍和混合竞争。A44 在测试台的观测边界分别注入额外一拍延迟和错误授权，预期首次差异发生在第 18 拍与第 17 拍。
