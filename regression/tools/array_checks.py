"""Structural checks shared by array generator regressions."""
import re


def check_definitions(out, name, copies, *, rtl):
    """Count real definitions and the number of instances using each type."""
    kind = "module" if rtl else "class"
    suffix = "*.sv" if rtl else "*.decl.hpp"
    text = "\n".join(p.read_text() for p in (out / "sim").rglob(suffix))
    types = re.findall(rf"^{kind}\s+({name}(?:__v\d+)?)(?=[\s(<])", text, re.M)
    if len(types) != len(copies) or len(set(types)) != len(types):
        raise RuntimeError(f"expected {len(copies)} {kind} definitions for {name}, got {types}")
    if rtl:
        pattern = r"^{}\s+\w+\s*\("
        if "__vul_idx_" in text:
            raise RuntimeError("unexpected per-coordinate RTL selector")
        counts = sorted(len(re.findall(pattern.format(t), text, re.M)) for t in types)
    else:
        counts = []
        for t in types:
            arrays = re.findall(rf"std::array<{t}, (\d+)> __vul_cells_{t};", text)
            if f"std::unique_ptr<{t}>" in text or not arrays:
                raise RuntimeError(f"{t} is not stored in a dense array")
            counts.append(sum(map(int, arrays)))
        counts.sort()
    if counts != sorted(copies):
        raise RuntimeError(f"{name} expected instances per definition {copies}, got {counts}")
