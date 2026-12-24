# 06 计数器示例

[目录](README.md) · [上一章](05-generation.md) · [下一章](07-snapshot.md)

这个示例用 C++20 直接构造 VULIR。它先检查一处端口位宽不匹配，撤销修改后生成 C++ 仿真和纯硬件 RTL。示例只在内存中读取返回文件。

## 完整程序

下面的程序只需链接 `vulsim_backend` 和 `vulrtl_backend`。从仓库根目录运行，默认读取 `vullib/` 和 `config/`。程序先把计数器改成 13 位再撤销，恢复与测试台匹配的 8 位宽度。仿真采用已保存的入口，RTL 生成仅在本次调用中去掉测试台。

```cpp
#include "vulir/project.hpp"
#include <iostream>
#include <stdexcept>

int main() try {
    using namespace vulir;
    Project p;
    auto check = [](const Diagnostic &d) {
        if (!d.ok())
            throw std::runtime_error(std::string(d.name()) + " " + d.path + " " + d.message);
    };
    auto run = [&](const VulOperation &op) {
        auto result = p.execute(op);
        check(result.status);
        return result;
    };

    Unit counter{"module", "mod.Counter", "Counter"};
    counter.decls = {
        {"parameter", "width", {{"name", "WIDTH"}, {"default", "8"}}},
        {"register", "reg", {{"name", "value"}, {"type", "Int<WIDTH>"}}},
        {"tick", "step"},
        {"query", "read", {{"name", "readValue"}, {"type", "Int<WIDTH>"}}}
    };
    counter.decls[1].reset = Code{"value = 254u;"};
    counter.decls[2].body = Code{"value.setnext(value.get() + 1);"};
    counter.decls[3].body = Code{"return value.get();"};
    run(AddUnit{counter});

    Unit bench{"harness", "bench"};
    bench.includes = {"cstdio"};
    bench.decls = {{"query", "bench.read", {{"name", "readValue"}, {"type", "Int<8>"}}}};
    run(AddUnit{bench});
    Node test{"simulation", "bench.run"};
    test.body = Code{R"(
        sim_reset();
        for (int i = 0; i < 4; ++i) {
            std::printf("%u\n", readValue().to<unsigned>());
            sim_nextcycle();
        }
    )"};
    run(AddNode{"bench", test});
    run(SelectTop{"Counter", "bench"});

    auto width = run(GetNode{"width"}).get<Node>();
    width.attrs["default"] = "13";
    run(UpdateNode{width});
    auto draft = p.assess(ProjectState::Valid);
    if (draft.ok() || draft.state != ProjectState::Editable)
        throw std::runtime_error("expected an 8-bit test port to reject a 13-bit query");
    check(p.undo());
    check(p.checkSyntax());
    auto analysis = p.analyze();
    check(analysis.status);

    auto sim = p.simgen();
    check(sim.status);
    BuildOptions hardware;
    hardware.entry = Entry{"Counter"};
    auto rtl = p.rtlgen(hardware);
    check(rtl.status);
    std::cout << sim.files.at("run.sh") << rtl.files.at("top.sv");
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
```

程序打印生成的脚本和 RTL。运行生成的仿真工程后，计数器依次读出 `254 255 0 1`。[生成回归](../../regression/vulir_generation.cpp) 展示了把返回值写回磁盘的完整步骤。

## 观察结果

| 执行位置 | 预期结果 |
| --- | --- |
| `UpdateNode{width}` 之后 | 位宽从 8 变为 13，设计仍可编辑。测试台的 `readValue` 仍返回 8 位，`assess(ProjectState::Valid)` 失败，状态为 `Editable`。 |
| `undo()` 和 `analyze()` 之后 | 位宽恢复为 8，语义检查通过，`analysis.state` 为 `Valid`。 |
| `simgen()` 之后 | 仿真工程生成成功，`sim.state` 为 `Buildable`，`sim.files` 包含 `run.sh`。 |
| `rtlgen(hardware)` 之后 | 本次只选择硬件顶层，`rtl.files` 包含 `top.sv`。工程里保存的入口仍然带有 `bench`。 |

## 运行仓库中的对应测试

在仓库根目录按[构建说明](../../README.md)完成构建后，运行下列命令。

```bash
python3 regression/vulir.py
```

[专项回归](../../regression/vulir.py) 会分别重建并运行 C++ 和 Verilator 仿真工程，检查相同的计数器回绕结果，同时比较内存设计与文本前端生成的 RTL。测试依赖和覆盖范围见[回归说明](../../regression/README.md)。

[目录](README.md) · [上一章](05-generation.md) · [下一章](07-snapshot.md)
