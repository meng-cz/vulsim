"""Parameter provenance and path-specific specialization through nested arrays."""
import json


PROBE = """INTERFACE() {
    TYPE_PARAMETER(T,uint32_t);
    PARAMETER(N,2);
    PARAMETER(ID,0);
    BOOL_PARAMETER(EXTRA,false);
    OPTION_PARAMETER(MODE,NORMAL,NORMAL,FAST);
    DERIVED(SUM, N + ID + (EXTRA?1:0) + (MODE==FAST?2:0));
    EXPORT_TYPE(Result,Int<bitwidth(T)+ID>);
    EXPORT_VALUE(Score, SUM);
    QUERY(read_value,Result);
}
QUERY(read_value, Result){ return Score; }
"""
HOLDER = """PARAMETER(BASE,3);
MODULE_ALIAS(MyProbe,Probe,TYPE(T)=Int<BASE+4>, PARAM(N)=BASE*2);
CHILD_INSTANCE(MyProbe,cells,dims=[2,2],PARAM(ID)=COORD(1));
ALIAS(Seen,TYPEOF(cells[1][1],Result));
CONFIG(Expect,VALUEOF(cells[1][1],Score));
USE_CHILD_QUERY(cells[1][1],read_value,target,Seen);
QUERY(value,uint32_t){ return target().to<uint32_t>() + Expect + bitwidth(Seen); }
"""
TOP = """PARAMETER(BATCH,2);
CHILD_INSTANCE(Holder,holders,dims=[BATCH]);
USE_CHILD_QUERY(holders[*],value,read_holders,uint32_t);
QUERY(first,uint32_t){return read_holders()[0];}
QUERY(second,uint32_t){return read_holders()[1];}
"""
MAIN = r"""TOP("Top.vul");
PARAMETER(BATCH,1+1);
QUERY(first,uint32_t);
QUERY(second,uint32_t);
SIMULATION() {
    sim_nextcycle();
    printf("EVENT root values %u %u\n",first(), second());
    assert(first()==22 && second()==41);
}
"""


def check_bindings(ctx):
    suite = ctx.tmp / "bindings"
    suite.mkdir()
    for name, content in [("Probe.vul", PROBE), ("Holder.vul", HOLDER),
                          ("Top.vul", TOP), ("Main.utb", MAIN)]:
        (suite / name).write_text(content)
    probe = suite / "Probe.vul"

    def inspect(expression):
        return json.loads(ctx.run("build/vulcomp", "inspect", "Probe", "-c", probe, "--json",
                                  "--param", "N=" + expression, "--type", "T=Int<7>"))

    standalone = inspect("true ? 2*bitwidth(T) : UNKNOWN")
    assert standalone["semantic_key"] == inspect("14")["semantic_key"]
    history = standalone["binding_trace"]
    assert history["N"]["dependencies"] == {"T": "Int<7>", "bitwidth(T)": 7}
    assert history["MODE"]["origin"] == "default" and history["MODE"]["value"] == "NORMAL"
    archive = suite / "FIFO.vulcomp"
    ctx.run("build/vulcomp", "pack", "example-component/FIFO", "-o", archive, "--json")
    packaged = json.loads(ctx.run("build/vulcomp", "inspect", "FIFO", "-c", archive, "--json"))
    assert packaged["binding_trace"]["DEPTH"]["location"]["file"] == str(archive.resolve()) + "!/interface.vul"

    selected = "sim::top::holders[1]::cells[1][1]"
    relative = "holders[1].cells[1][1]"
    common = ["-m", suite / "Main.utb", "-c", probe, "--test-component", "Probe"]

    def generate(label, *args, error=None, route="sim"):
        tool = "build/vulsimgen" if route == "sim" else "build/vulrtlgen"
        flags = ["--circt"] if route == "circt" else []
        report = suite / (label + ".json")
        ctx.run(tool, *common, *flags, *args, "--report", report, "-o", suite / label, error=error)
        if error is None:
            return json.loads(report.read_text())["instances"]

    # Equal values must reuse the semantic key while preserving site-specific sources.
    rows = generate("equal", "--instance", relative, "--param", "N=6")
    equal = [row for row in rows if row["component"] == "Probe" and row["parameters"]["ID"] == 1]
    assert len(equal) == 4 and len({row["semantic_key"] for row in equal}) == 1
    for row in equal:
        assert row["binding_trace"]["N"]["origin"] == ("cli" if row["path"] == selected else "alias")

    coordinates = ["--param", "ID=COORD(0)", "--param", "N=ID+BASE"]
    rows = generate("coords", "--instance", "holders[1].cells[1][0]", *coordinates)
    trace = next(row["binding_trace"] for row in rows if row["selected"])
    assert trace["N"]["value"] == 4 and trace["N"]["dependencies"] == {"BASE": 3, "ID": 1}
    assert trace["ID"]["coordinate_axis"] == 0 and trace["ID"]["replaces"]["origin"] == "coordinate"
    generate("broadcast", *coordinates, error="E_BIND")
    source = "TYPEOF(cells[0][1],Result)"
    rows = generate("types", "--instance", relative, "--type", "T=" + source, "--param", "N=bitwidth(T)+1")
    trace = next(row["binding_trace"] for row in rows if row["selected"])
    assert trace["T"]["dependencies"] == {source: "Int<8>"}
    assert trace["N"]["value"] == 9 and trace["N"]["dependencies"]["bitwidth(T)"] == 8

    for route in ctx.backends:
        expression = "VALUEOF(cells[0][0],Score)+BASE"
        rows = generate(route, "--instance", selected, "--param", "N=" + expression,
                        "--type", "T=Int<BASE+11>", "--option", "MODE=FAST",
                        "--param", "EXTRA=MODE==FAST", route=route)
        assert [row["path"] for row in rows if row["selected"]] == [selected]
        batch = rows[0]["binding_trace"]["BATCH"]
        assert batch["origin"] == "test" and batch["expression"] == "1+1"
        assert batch["location"]["file"].endswith("Main.utb")
        probes = [row for row in rows if row["component"] == "Probe"]
        assert len(probes) == 8
        for row in probes:
            trace = row["binding_trace"]
            n, coord = trace["N"], trace["ID"]
            assert coord["origin"] == "coordinate" and coord["coordinate_axis"] == 1
            assert coord["value"] == int(row["path"].rsplit("[", 1)[1].rstrip("]"))
            assert n["declaration"]["location"]["file"].endswith("Probe.vul")
            assert n["declaration"]["location"]["line"] == 3
            if row["selected"]:
                assert n["value"] == 9 and n["origin"] == "cli" and n["expression"] == expression
                assert n["dependencies"] == {"BASE": 3, "VALUEOF(cells[0][0],Score)": 6}
                assert n["replaces"]["alias"] == "MyProbe" and n["replaces"]["expression"] == "BASE*2"
                assert trace["T"]["width"] == 14 and trace["Result"]["value"] == "Int<15>"
                assert trace["SUM"]["dependencies"]["EXTRA"] is True
                assert trace["SUM"]["dependencies"]["FAST"] == "FAST"
                assert trace["Score"]["dependencies"] == {"SUM": 13}
            else:
                assert n["origin"] == "alias" and n["value"] == 6 and n["location"]["line"] == 2
                assert n["dependencies"] == {"BASE": 3} and trace["T"]["width"] == 7
        # Runtime checks combine the real query with the TYPEOF/VALUEOF previews.
        assert "EVENT root values 22 41" in ctx.run("bash", suite / route / "run.sh")

    for i, (path, value, error) in enumerate([
        ("", "6", "E_ARG"),
        ("top.holders[3].cells[1][1]", "6", "E_BIND"),
        ("top.holders[1].cells", "6", "E_BIND"),
        ("top.holders[1].cells[1][2]", "6", "E_BIND"),
        ("top.holders[1].cells[*][1]", "6", "E_ARG"),
        ("top." + relative, "VALUEOF(cells[1][1],Score)", "E_CYCLE"),
    ]):
        generate("bad" + str(i), "--instance", path, "--param", "N=" + value, error=error)
