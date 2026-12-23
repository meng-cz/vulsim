#!/usr/bin/env python3
"""Exercise the optional scheduling report, stage profiles and cross-driver journal."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"


def run(args, fail="", **env):
    clean = {k: v for k, v in os.environ.items() if k not in ("VUL_RECORD", "VUL_CHECK", "VUL_REPLAY")}
    result = subprocess.run(args, cwd=ROOT, env={**clean, **env}, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, timeout=300)
    if (fail and (result.returncode <= 0 or fail not in result.stdout)) or (not fail and result.returncode):
        raise AssertionError(f"{args}: expected {fail or 'success'}\n{result.stdout[-2400:]}")
    return result.stdout


def verify(work):
    direct = ROOT / "regression/staged_pipeline/Main.utb"
    sim = work / "sim"
    log = run([BUILD/"vulsimgen", "-m", direct, "--explain", "--trace", "top.p", "-o", sim])
    assert "W_SP_REPLAY" in log and "stall_site top.p.fetch 2" in log, log
    (work/"schedule.log").write_text(log)
    run([sim/"run.sh"])
    report = run([sys.executable, BUILD/"vul_pipeline_profile.py", sim/"trace.vcd",
                  "--explain", work/"schedule.log"])
    assert "top.p.fetch\tstall_site\t2\t9\t3\t3\t" in report and "Top.vul:14:" in report, report
    assert "top.p.wb\tstall_site\t1\t3\t3\t2\t" in report, report

    sample = ROOT / "regression/staged_pipeline_cases/alternatives"
    source = work/"sample"
    shutil.copytree(sample, source)
    main = source/"Main.utb"
    # Names may differ from the module's port fields. The journal keys use
    # hardware names. Change only the driven payloads, not host decisions.
    text = main.read_text().replace("word", "cond").replace("reply", "outValue")
    text = text.replace("x = t;", 'x = t + (std::getenv("DISTURB") ? 1U : 0U);')
    text = text.replace("control(pause);", 'control(std::getenv("DISTURB") ? !pause : pause);')
    text = text.replace("sim_nextcycle();", """sim_nextcycle();
        vul_test::check_pipeline_credits<2>(t, answer(), answer(), answer(), 0);
        if (std::getenv("DISTURB")) { answer(); readyValue(); }
        else { readyValue(); answer(); }""")
    main.write_text(text)
    journal = work/"events.tsv"
    modes = ["sim", "rtl"]
    if os.environ.get("VUL_REGRESSION_CIRCT") != "0":
        modes.append("circt")
    for mode in modes:
        dest = work/("log-" + mode)
        tool = BUILD / ("vulsimgen" if mode == "sim" else "vulrtlgen")
        flags = ["--circt"] if mode == "circt" else []
        log = run([tool, *flags, "--explain", "--journal", "-m", main, "-o", dest])
        assert "W_SP_REPLAY" not in log, log
        script = [dest/"run.sh"]
        if mode == "sim":
            run(script, VUL_RECORD=journal)
            lines = journal.read_text().splitlines()
            assert "1\tservice.deliver[0].accepted\t0" in lines
            assert any("query.answer" in s for s in lines)
            assert any("service.deliver[0].resp.reply" in s for s in lines)
            assert not any(s.startswith("1\tservice.deliver[0].resp") for s in lines)
            broken = work/"broken.tsv"
            broken.write_text("\n".join(lines[:-1])+"\n")
            run(script, "missing event end", VUL_CHECK=broken)
            broken.write_text(journal.read_text()+"junk\n")
            run(script, "unexpected records after end", VUL_REPLAY=broken)
            run(script, "choose one", VUL_RECORD=journal, VUL_CHECK=journal)
        run(script, VUL_CHECK=journal)
        run(script, "request.control[0].arg.pause", VUL_CHECK=journal, DISTURB="1")
        run(script, VUL_REPLAY=journal, DISTURB="1")

    rows = source/"Rows.vul"
    rows.write_text(rows.read_text().replace("SERVICE(fetch,", """WIRE(written, bool) { written = false; }
REGISTER(saved, bool);
TICK_IMPL() { saved.setnext(written); }
SERVICE(fetch, priority=-10,""").replace("word = odd", "written = true; word = odd"))
    log = run([BUILD/"vulsimgen", "-m", main, "--explain", "-o", work/"late"])
    assert "W_WIRE_LATE written" in log and "priority=-10" in log, log


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vul-stage-debug-") as tmp:
        verify(Path(tmp))
    print("pipeline diagnostics PASS")
