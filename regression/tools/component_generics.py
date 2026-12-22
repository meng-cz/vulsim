"""Configuration, interface and type regressions used by generator_components_v1."""
import json
import os


def inspect(ctx, source, *args, error=None):
    path = ctx.tmp / "Probe.vul"
    path.write_text("INTERFACE() {\n" + source + "\n}\n")
    log = ctx.run(ctx.root / "build/vulcomp", "inspect", "Probe", "-c", path,
                  *args, "--json", error=error)
    return json.loads(log) if error is None else log


def A21(ctx):
    source = """
        TYPE_PARAMETER(T);
        BOOL_PARAMETER(B, false);
        OPTION_PARAMETER(MODE, SMALL, SMALL, LARGE);
        PARAMETER(N, 1/0);
        DERIVED(W, bitwidth(T)+N+B+(MODE==LARGE));
        QUERY(result, Int<W>);
    """
    args = ("--type", "T=Int<37>", "--param", "N=1")
    assert inspect(ctx, source, *args)["derived"]["W"] == 38
    assert inspect(ctx, source, *args, "--param", "B=true",
                   "--option", "MODE=LARGE")["derived"]["W"] == 40
    for bad in (("--param", "X=1"), ("--param", "B=7"), ("--param", "W=4"),
                ("--option", "MODE=BAD"), ("--type", "T=uint32_t")):
        inspect(ctx, source, *args, *bad, error="E_ARG")
    inspect(ctx, source, "--param", "N=1", error="E_ARG")
    flags = inspect(ctx, """
        BOOL_PARAMETER(A, true);
        BOOL_PARAMETER(B, A ? true : DISCARD);
        DERIVED(flag, A && B);
        EXPORT_VALUE(Enabled, flag);
        DERIVED(W, flag ? 8 : bitwidth(Unknown));
        EXPORT_VALUE(Width, W ? W : VALUEOF(missing, X));
    """)
    assert flags["derived"]["flag"] is True and flags["exports"]["values"]["Enabled"] is True
    assert flags["exports"]["values"]["Width"] == 8
    choices = """
        OPTION_PARAMETER(PATH, SHORT, SHORT, LONG);
        OPTION_PARAMETER(OTHER_PATH, SHORT, LONG, SHORT);
        OPTION_PARAMETER(COLOR, BLUE, BLUE, RED);
        DERIVED(equal, PATH == OTHER_PATH);
        DERIVED(distinct, COLOR != PATH);
    """
    assert inspect(ctx, choices)["derived"] == {"equal": True, "distinct": True}
    assert inspect(ctx, choices, "--option", "OTHER_PATH=LONG")["derived"]["equal"] is False
    inspect(ctx, "OPTION_PARAMETER(NAME, ITEM, ITEM, ITEM);", error="E_ARG")


def A23(ctx):
    spec = inspect(ctx, """
        PARAMETER(DEPTH, 128);
        PARAMETER(R, 8);
        PARAMETER(W, 4);
        DERIVED(A, clog2(DEPTH));
        SERVICE(read, dims=[R], ARG(Int<A>) addr);
        SERVICE(write, dims=[W], ARG(Int<A>) addr, ARG(uint32_t) data);
        SERVICE(a); SERVICE(b, dims=[1]); SERVICE(c, dims=[1,1]);
    """)["spec"]
    ports = {s["name"]: s for s in spec["services"]}
    assert [ports[p]["dimensions"] for p in ("read", "write", "a", "b", "c")] == [[8], [4], [], [1], [1, 1]]
    assert ports["read"]["arguments"][0]["width"] == 7
    rf = json.loads(ctx.run("build/vulcomp", "inspect", "RegFile", "-C", "example-component", "--json"))
    assert rf["exports"]["types"]["Address"]["width"] == 7
    assert rf["exports"]["values"]["Size"] == 128
    main = ctx.root / "example/component_v1/regfile/Main.utb"
    for route in ctx.backends:
        out = ctx.tmp / route
        tool = "build/vulsimgen" if route == "sim" else "build/vulrtlgen"
        flags = ["--circt"] if route == "circt" else []
        ctx.run(tool, "-m", main, "-C", "example-component", "-o", out, *flags)
        env = dict(os.environ, VUL_SEED=str(ctx.seed), VUL_CYCLES="48" if ctx.lite else "1000")
        assert "RegFile PASS" in ctx.run("bash", out / "run.sh", env=env)


def A25(ctx):
    failure = """
        PARAMETER(BANKS, 0);
        DERIVED(ROWS, 2048/BANKS);
        REQUIRE(BANKS > 0, "BANKS must be positive");
    """
    assert "BANKS must be positive" in inspect(ctx, failure, error="E_CONSTRAINT")
    assert "BANKS must be positive" in inspect(ctx, failure + """
        TYPE_PARAMETER(T, Int<128/BANKS>);
        WHEN(ROWS > 0) { SERVICE(fetch, ARG(T) data); }
    """, error="E_CONSTRAINT")
    assert "zero banks" in inspect(ctx, """
        PARAMETER(N, 0);
        DERIVED(BANKS, N);
        REQUIRE(ROWS > 0, "no rows");
        DERIVED(ROWS, 128 / BANKS);
        REQUIRE(BANKS > 0, "zero banks");
        TYPE_PARAMETER(T, Int<ROWS>);
        WHEN(ROWS > 0) { SERVICE(fetch, ARG(T) data); }
    """, error="E_CONSTRAINT")
    assert inspect(ctx, """
        PARAMETER(A, B > 0 ? B+1 : A);
        PARAMETER(B, 3);
        QUERY(x, Int<A>);
        WHEN(false) { DERIVED(dead, 1/0); QUERY(ghost, Undefined); }
    """)["parameters"]["A"] == 4
    inspect(ctx, "WHEN(false) { DERIVED(bad, UNKNOWN +); }", error="E_CONSTRAINT")
    inspect(ctx, "WHEN(false) { QUERY(x, Int<2+>); }", error="E_CONSTRAINT")
    inspect(ctx, "WHEN(false) { REQUEST(x, ARG(Int<2+>) a); }", error="E_CONSTRAINT")
    inspect(ctx, "WHEN(false) { DERIVED(W, bitwidth(Int<2+>)); }", error="E_CONSTRAINT")
    inspect(ctx, "SERVICE(test, dims=[65536,65536]);", error="E_CONSTRAINT")
    inspect(ctx, "DERIVED(A, B + 1); DERIVED(B, A + 1);", error="E_CYCLE")
    inspect(ctx, "DERIVED(A, 9223372036854775807 + 1);", error="E_CONSTRAINT")
    inspect(ctx, "DERIVED(A, -9223372036854775808 / -1);", error="E_CONSTRAINT")
    inspect(ctx, "DERIVED(A, 1 << 64);", error="E_CONSTRAINT")
    _project(ctx, "REGISTER(bank, Int<512>, dims=[4294967295,4294967295]);",
             "SIMULATION() {}", error="E_CONSTRAINT")


def _project(ctx, top, main, backend="sim", error=None, report=None):
    source = ctx.tmp / "example"
    source.mkdir(exist_ok=True)
    (source / "Top.vul").write_text(top)
    (source / "Main.utb").write_text('TOP("Top.vul");\n' + main)
    tool = "vulsimgen" if backend == "sim" else "vulrtlgen"
    flags = ["--circt"] if backend == "circt" else []
    if report:
        flags += ["--report", report]
    out = ctx.tmp / backend
    return ctx.run(ctx.root / "build" / tool, "-m", source / "Main.utb", "-C",
                   ctx.root / "example-component", "-o", out, "-f", *flags, error=error)


def A22(ctx):
    top = """
        ENUM(Tag) { Idle, First=5 };
        ALIAS(Chunks, Int<37>, dims=[2,3]);
        STRUCT(Payload) { Chunks words; Tag tag; int16_t delta; };
        REQUIRE(bitwidth(Payload)==241, "packed width");
        CHILD_INSTANCE(DelayLine, pipe, TYPE(T)=Payload);
        USE_CHILD_SERVICE(pipe, push, send_word, ARG(Payload) data);
        USE_CHILD_QUERY(pipe, output, read_word, Payload);

        SERVICE(push, ARG(Int<37>) input) {
            Payload p{};
            p.words[0][0] = input;
            p.words[1][2] = input + 3;
            p.tag = Tag::First;
            p.delta = -7;
            send_word(p);
        }
        QUERY(first, Int<37>) { return read_word().words[0][0]; }
        QUERY(last, Int<37>) { return read_word().words[1][2]; }
        QUERY(tag_ok, bool) { return uint32_t(read_word().tag) == 5u; }
        QUERY(signed_delta, int32_t) { return read_word().delta; }
    """
    main = """
        REQUEST(push, ARG(Int<37>) input);
        QUERY(first, Int<37>);
        QUERY(last, Int<37>);
        QUERY(tag_ok, bool);
        QUERY(signed_delta, int32_t);
        SIMULATION() {
            for (uint32_t i = 0; i < 37; ++i) {
                Int<37> data = uint64_t(1) << i;
                push(data);
                sim_nextcycle();
                if (first()!=data || last()!=data+3 || !tag_ok() || signed_delta()!=-7) std::exit(1);
            }
            std::puts("typed payload PASS");
        }
    """
    # The multi-level fixture below already compares sim and RTL in lite.
    for backend in (["sim"] if ctx.lite else ctx.backends):
        _project(ctx, top, main, backend)
        assert "typed payload PASS" in ctx.run("bash", ctx.tmp / backend / "run.sh")
    mismatch = """
        STRUCT(Left) { uint32_t x; };
        STRUCT(Right) { uint32_t x; };
        CHILD_INSTANCE(DelayLine, delay, TYPE(T)=Left);
        USE_CHILD_QUERY(delay, output, read_word, Right);
    """
    _project(ctx, mismatch, "SIMULATION() {}", error="E_INTERFACE")
    _project(ctx, mismatch.replace("USE_CHILD_QUERY(delay, output, read_word, Right)",
                                   "USE_CHILD_SERVICE(delay, push, write_word, ARG(Right) data)"),
             "SIMULATION() {}", error="E_INTERFACE")
    (ctx.tmp / "example" / "Other.vul").write_text("""
        STRUCT(Payload) { uint32_t x; };
        SERVICE(push, ARG(Payload) data) {}
    """)
    _project(ctx, """
        STRUCT(Payload) { uint32_t x; };
        CHILD_INSTANCE(Other, delay);
        USE_CHILD_SERVICE(delay, push, write_word, ARG(Payload) data);
    """, "SIMULATION() {}", error="E_INTERFACE")
    _forwarded_types(ctx)


def _forwarded_types(ctx):
    """Main → module → project child → standalone VUL → package interface and body."""
    source = ctx.tmp / "forwarding"
    source.mkdir()
    single = ctx.tmp / "Relay.vul"
    directory = ctx.tmp / "Store"
    directory.mkdir()
    (source / "header.uh").write_text("""
        CONFIG(WORD_BITS, 19);
        CONFIG(WIDE, WORD_BITS > 16);
        CONFIG(HEADER_ON, WIDE);
        CONFIG(ONE, 1);
        ALIAS(Word, Int<WORD_BITS>);
        ALIAS(Row, Word, dims=[2]);
        ALIAS(Grid, Row, dims=[1]);
        ENUM(Kind) { None, Event=5 };
        STRUCT(Packet) { Row words; Kind kind; int8_t delta; };
        ALIAS(InputPacket, Packet);
    """)
    main = """
        TOP("Top.vul");
        BOOL_PARAMETER(ENABLED, SCALE == 3 && bitwidth(P) == 49);
        PARAMETER(SCALE, WORD_BITS - 16);
        TYPE_PARAMETER(P, InputPacket);
        OPTION_PARAMETER(MODE, FAST);
        REQUEST(push, ARG(InputPacket) input, ARG(Grid) grid);
        QUERY(result, Packet);
        QUERY(checksum, uint32_t);
        SIMULATION() {
            for (uint32_t i = 0; i < WORD_BITS; ++i) {
                InputPacket input{};
                input.words[0] = 1u << i;
                input.words[1] = i + 3;
                input.kind = Kind::Event;
                input.delta = -5;
                Grid grid{};
                grid[0][1] = input.words[1];
                push(input, grid);
                sim_nextcycle();
                auto out = result();
                if (out.words[0] != input.words[0] || out.words[1] != input.words[1] ||
                    out.kind != Kind::Event || out.delta != -5 || checksum() != 1234) std::exit(1);
            }
            std::puts("hierarchy PASS");
        }
    """
    top = """
        INTERFACE() {
            TYPE_PARAMETER(P);
            BOOL_PARAMETER(ENABLED, false);
            PARAMETER(SCALE, 10);
            OPTION_PARAMETER(MODE, SLOW, SLOW, FAST);
            DERIVED(FLAG, ENABLED && MODE == FAST);
            SERVICE(push, ARG(P) input, ARG(Grid) grid);
            QUERY(result, P);
            QUERY(checksum, uint32_t);
        }
        ENUM(Tag) { Empty, Valid=3 };
        ALIAS(Pair, Int<SCALE+4>, dims=[2]);
        ALIAS(LocalGrid, Int<19>, dims=[1,2]);
        STRUCT(Meta) { Pair pair; Tag tag; };
        STRUCT(Envelope) { P payload; Meta other; };
        ALIAS(Forward, Envelope);
        MODULE_ALIAS(Forwarder, Bridge, TYPE(T)=Forward, PARAM(N)=SCALE*2+1);
        CHILD_INSTANCE(Forwarder, first, PARAM(ON)=FLAG, PARAM(GLOBAL_FLAG)=HEADER_ON, OPTION(MODE)=MODE);
        USE_CHILD_SERVICE(first, push, send, ARG(Envelope) data);
        USE_CHILD_QUERY(first, result, receive, TYPEOF(first, Result));
        USE_CHILD_QUERY(first, checksum, read_sum, uint32_t);
        REQUIRE(bitwidth(Forward) == 65, "packed envelope");
        SERVICE(push, ARG(P) input, ARG(LocalGrid) grid) {
            Envelope e{};
            e.payload = input;
            e.payload.words[1] = grid[0][1];
            e.other.pair[0] = 31;
            e.other.pair[1] = 33;
            e.other.tag = Tag::Valid;
            send(e);
        }
        QUERY(result, P) { return receive().payload; }
        QUERY(checksum, uint32_t) {
            auto e = receive();
            return read_sum() + e.other.pair[0].to<uint32_t>() + e.other.pair[1].to<uint32_t>() + uint32_t(e.other.tag);
        }
    """
    interface = """
        TYPE_PARAMETER(T);
        BOOL_PARAMETER(ON, false);
        BOOL_PARAMETER(GLOBAL_FLAG, false);
        PARAMETER(N, 1/0);
        OPTION_PARAMETER(MODE, SLOW, FAST, SLOW);
        OPTION_PARAMETER(COPY, FAST, SLOW, FAST);
        DERIVED(FAST_PATH, GLOBAL_FLAG && ON && MODE == FAST && COPY == MODE);
        EXPORT_TYPE(Result, T);
        EXPORT_VALUE(Enabled, FAST_PATH);
        SERVICE(push, ARG(T) data);
        QUERY(result, Result);
        QUERY(checksum, uint32_t);
    """

    def delegate(child):
        return """
            ALIAS(Layer, Result);
            CHILD_INSTANCE(CHILD, next_stage, TYPE(T)=Layer, PARAM(N)=N+2,
                           PARAM(ON)=FAST_PATH, PARAM(GLOBAL_FLAG)=GLOBAL_FLAG, OPTION(MODE)=MODE);
            USE_CHILD_SERVICE(next_stage, push, send, ARG(Result) input);
            USE_CHILD_QUERY(next_stage, result, receive, Layer);
            USE_CHILD_QUERY(next_stage, checksum, read_sum, uint32_t);
            REQUIRE(VALUEOF(next_stage, Enabled), "enabled child");
            SERVICE(push, ARG(T) data) { send(data); }
            QUERY(result, T) { return receive(); }
            QUERY(checksum, uint32_t) { return read_sum(); }
        """.replace("CHILD,", child + ",")

    (source / "Bridge.vul").write_text(interface + delegate("Relay"))
    single.write_text("INTERFACE(){\n" + interface + "}\n" + delegate("Store"))
    (directory / "interface.vul").write_text(interface + "OPTION_PARAMETER(COLOR, BLUE, RED, BLUE);\n")
    (directory / "manifest.json").write_text(json.dumps({
        "format_version": 1, "module": "Store", "version": "1.0.0", "interface": "interface.vul",
        "implementations": [{"id": "native", "backend": ["sim", "rtl"], "kind": "vul", "source": "Store.vul"}]
    }))
    (directory / "Store.vul").write_text("""
        REQUIRE(Enabled && N == 11, "propagated settings");
        REGISTER(saved, Result);
        SERVICE(push, ARG(T) data) { saved.setnext(data); }
        QUERY(result, T) { return saved.get(); }
        QUERY(checksum, uint32_t) { return N * 100 + bitwidth(T) + ON + (MODE == COPY); }
    """)

    def build(route, parent=top, harness=main, error=None):
        (source / "Main.utb").write_text(harness)
        (source / "Top.vul").write_text(parent)
        tool = "vulsimgen" if route == "sim" else "vulrtlgen"
        flags = ["--circt"] if route == "circt" else []
        report = ctx.tmp / f"forwarding-{route}.json"
        out = ctx.tmp / f"forwarding-{route}"
        ctx.run(ctx.root / "build" / tool, "-m", source / "Main.utb", "-c", single, "-c", directory,
                "-o", out, "-f", "--report", report, *flags, error=error)
        if error:
            return
        assert "hierarchy PASS" in ctx.run("bash", out / "run.sh")
        nodes = json.loads(report.read_text())["instances"]
        assert [n["component"] for n in nodes] == ["Top", "Bridge", "Relay", "Store"]
        assert nodes[0]["types"]["P"]["name"] == "Packet"
        for n, depth in zip(nodes[1:], [7, 9, 11]):
            assert n["parameters"]["N"] == depth and n["parameters"]["ON"] is True
            assert n["options"]["MODE"] == "FAST" and n["exports"]["values"]["Enabled"] is True
            assert n["types"]["T"]["width"] == 65
            assert n["spec"]["services"][0]["arguments"][0]["type"] == n["types"]["T"]["name"]
        return [n["semantic_key"] for n in nodes]

    keys = build("sim")
    for route in ctx.backends:
        if route != "sim":
            assert keys == build(route)
    # The parent owns FAST and SLOW. Selecting RED in a child must not
    # reuse the integer assigned to FAST in the parent's interface pass.
    overrides = ctx.tmp / "selection.json"
    ctx.run("build/vulsimgen", "-m", source / "Main.utb", "-c", single, "-c", directory,
            "--test-component", "Store", "--option", "COLOR=RED", "--param", "ON=COLOR != FAST",
            "-o", ctx.tmp / "selection", "--report", overrides)
    selected = json.loads(overrides.read_text())["instances"][-1]
    assert selected["options"]["COLOR"] == "RED" and selected["parameters"]["ON"] is True
    build("sim", harness=main.replace("SCALE == 3 && bitwidth(P) == 49", "ONE"), error="E_ARG")
    build("rtl", harness=main.replace("MODE, FAST", "MODE, UNSUPPORTED"), error="E_ARG")
    build("sim", top.replace("GLOBAL_FLAG)=HEADER_ON", "GLOBAL_FLAG)=ONE"), error="E_ARG")
    build("rtl", top.replace("TYPE(T)=Forward", "TYPE(T)=Missing"), error="E_BIND")
    build("sim", top.replace("dims=[1,2]", "dims=[2,1]"), error="E_INTERFACE")
    build("sim", top.replace("TYPEOF(first, Result)", "TYPEOF(first, T)"), error="E_BIND")


def A24(ctx):
    source = ctx.tmp / "example"
    source.mkdir()
    (source / "Lane.vul").write_text("""
        INTERFACE() {
            TYPE_PARAMETER(T);
            PARAMETER(LANE_ID, 0);
            BOOL_PARAMETER(ENABLE_FLUSH, false);
            EXPORT_TYPE(Count, Int<bitwidth(T)+LANE_ID>);
            EXPORT_VALUE(Size, LANE_ID+1);
            QUERY(count, Count);
            WHEN(ENABLE_FLUSH) { SERVICE(flush); }
        }
        QUERY(count, Count) { return Size; }
        WHEN(ENABLE_FLUSH) { SERVICE(flush) {} }
    """)
    top = """
        MODULE_ALIAS(MyLane, Lane, TYPE(T)=Int<5>);
        CHILD_INSTANCE(MyLane, lanes, dims=[2], PARAM(LANE_ID)=COORD(0));
        CHILD_INSTANCE(MyLane, enabled, PARAM(ENABLE_FLUSH)=true);
        ALIAS(CountT, TYPEOF(lanes[1], Count));
        CONFIG(Size1, VALUEOF(lanes[1], Size));
        REQUIRE(bitwidth(CountT) == 6 && Size1 == 2, "coordinate specialization");
        USE_CHILD_QUERY(lanes[1], count, sample, CountT);
        USE_CHILD_SERVICE(enabled, flush, flush_lane);
        SERVICE(reset_lane) { flush_lane(); }
        QUERY(result, Int<6>) { return sample(); }
        WHEN(false) { CHILD_INSTANCE(Unavailable, absent, TYPE(T)=NeverDefined); }
    """
    main = """
        REQUEST(reset_lane);
        QUERY(result, Int<6>);
        SIMULATION() {
            reset_lane(); sim_nextcycle();
            if (result()!=2) std::exit(1);
            std::puts("exports PASS");
        }
    """
    report = ctx.tmp / "report.json"
    for route in ctx.backends:
        _project(ctx, top, main, route, report=report)
        assert "exports PASS" in ctx.run("bash", ctx.tmp / route / "run.sh")
    nodes = json.loads(report.read_text())["instances"]
    for lane in (n for n in nodes if n["component"] == "Lane"):
        assert ("flush" in [s["name"] for s in lane["spec"]["services"]]) == lane["parameters"]["ENABLE_FLUSH"]
    _project(ctx, top.replace("ENABLE_FLUSH)=true", "ENABLE_FLUSH)=false"), main, error="E_INTERFACE")
    _project(ctx, top.replace("enabled, PARAM", "enabled, TYPE(T)=uint32_t, PARAM"), main, error="E_ARG")
    _project(ctx, top.replace("VALUEOF(lanes[1]", "VALUEOF(lanes[*]"), main, error="E_BIND")
    _project(ctx, top.replace("PARAM(LANE_ID)=COORD(0)", "PARAM(LANE_ID)=Size1"), main, error="E_CYCLE")


def A26(ctx):
    draft = inspect(ctx, "ASYNCDEQ(rx);")
    assert not draft["complete"] and set(draft["spec"]["incomplete"]) == {"rx.type", "rx.width"}
    source = ctx.tmp / "example"
    source.mkdir()
    (source / "Lane.vul").write_text("INTERFACE(){ ASYNCDEQ(rx); }\nTICK_IMPL() {}\n")
    top = """
        CHILD_INSTANCE(Lane, lanes, dims=[2], clock_div=2);
        ASYNCQUEUE(first, uint16_t, 5, enq=send0);
        ASYNCQUEUE(second, Int<37>, 5, enq=send1, deq_width=2);
        CONNECT_ASYNCQUEUE(lanes[0].rx, first.deq);
        CONNECT_ASYNCQUEUE(lanes[1].rx, second.deq);
    """
    for backend in ("sim", "rtl"):
        report = ctx.tmp / f"{backend}.json"
        _project(ctx, top, "SIMULATION() { sim_nextcycle(); }", backend, report=report)
        lanes = [n for n in json.loads(report.read_text())["instances"] if n["component"] == "Lane"]
        assert len({node["definition_id"] for node in lanes}) == 2
        ports = [n["spec"]["async_ports"][0] for n in lanes]
        assert {(p["element_width"], p["width"]) for p in ports} == {(16, 1), (37, 2)}
    _project(ctx, "CHILD_INSTANCE(Lane, lonely);", "SIMULATION() {}", error="E_BIND")
