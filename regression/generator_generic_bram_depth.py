#!/usr/bin/env python3
"""The generic RTL BRAM keeps the exact element count of a VUL BRAM."""
from pathlib import Path
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
TOP = """BRAM(mem, Int<8>, 13, read_ports=2, write_ports=1);
TICK_IMPL() {
    mem.write<0>(Int<4>(12), Int<8>(42));
    mem.readreq<0>(Int<4>(12));
}
QUERY(word, Int<8>) { return mem.readdata<0>(); }
"""
MAIN = """TOP("./Top.vul");
PROJECT(".");
QUERY(word, Int<8>);
SIMULATION() {
    sim_reset();
    sim_nextcycle();
    sim_nextcycle();
    if (word() != Int<8>(42)) std::abort();
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="vul-bram-depth-") as temp:
        project = Path(temp)
        (project / "header.uh").touch()
        (project / "Top.vul").write_text(TOP, encoding="ascii")
        (project / "Main.utb").write_text("#include <cstdlib>\n" + MAIN, encoding="ascii")
        output = project / "rtl"
        subprocess.run([ROOT / "build/vulrtlgen", "-l", ROOT / "vullib", "-m",
                        project / "Main.utb", "-o", output], check=True)
        rtl = (output / "sim/top.sv").read_text(encoding="utf-8")
        match = re.search(r"VulBRAM\s*#\((.*?)\)\s+mem__inst\s*\(", rtl, re.S)
        assert match is not None, "Expected the generic BRAM instance"
        assert re.search(r"\.AddrWidth\(4\)", match[1]), match[1]
        assert re.search(r"\.Depth\(13\)", match[1]), match[1]
        subprocess.run(["bash", output / "run.sh"], check=True)
    print("GENERIC_BRAM_DEPTH=PASS depth=13 address_bits=4")


if __name__ == "__main__":
    main()
