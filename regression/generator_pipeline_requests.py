#!/usr/bin/env python3
"""Stage anchors, conditional suspension, latency inference and illegal port use."""
import os
from pathlib import Path
import resource
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LITE = os.environ.get('VUL_REGRESSION_LEVEL') == 'lite'
CIRCT = os.environ.get('VUL_REGRESSION_CIRCT', '1') != '0'
SIM = ROOT / 'build/vulsimgen'
RTL = ROOT / 'build/vulrtlgen'
BACKENDS = [(SIM, []), (RTL, [])] + ([(RTL, ['--circt'])] if CIRCT else [])


def run(*args, error=None):
    result = subprocess.run(args, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    if (result.returncode == 0) != (error is None) or (error and error not in result.stdout):
        raise AssertionError(f'{args} expected {error or "success"}\n{result.stdout[-3000:]}')
    return result.stdout


with tempfile.TemporaryDirectory(prefix='vul-pipeline-requests-') as tmp:
    work = Path(tmp)
    case = work / 'case'
    out = work / 'out'
    shutil.copytree(ROOT / 'example/pipeline_requests', case)

    def generate(tool, *flags, error=None):
        run(tool, '-m', case / 'Main.utb', '-o', out, '-f', *flags, error=error)

    for stages in ([(2, 4, 5)] if LITE else [(2, 4, 5), (1, 1, 1), (1, 7, 7)]):
        (case / 'header.uh').write_text('#pragma once\nCONFIG(PRICE_STAGE, %d);\n'
            'CONFIG(POST_STAGE, %d);\nCONFIG(TOTAL_LATENCY, %d);\n' % stages)
        for tool, flags in BACKENDS:
            generate(tool, *flags)
            if not LITE or not flags:
                assert 'Checkout pipeline PASS' in run(out / 'run.sh')
    release = work / 'release'
    run(RTL, '-m', case / 'Main.utb', '-o', release, '--release')
    files = [p for p in release.rglob('*') if p.is_file()]
    assert files and all(p.suffix in ('.sv', '.v') for p in files), files

    top = case / 'Checkout.vul'
    # Both lanes run at one stage. The second call must consume the new
    # response even though TestMain normally visits array indices in order.
    top.write_text("""
REQUEST(chain, dims=[2], ARG(uint32_t) arg, RESP(uint32_t) resp);
REQUEST(mark, dims=[2]);
PIPELINE(p, REQUEST(mark, stage=4), REQUEST(chain, stage=3)) {
    uint32_t a = 0;
    uint32_t b = 0;
    chain<1>(23U, a);
    chain<0>(a + 1U, b);
    mark();
}
""")
    (case / 'Main.utb').write_text("""
#include <run.hpp>
#include <cstdlib>
TOP("Checkout.vul");
PROJECT(".");
GLOBAL() { uint32_t cycle = 0; uint32_t mask = 0; }
SERVICE(mark, dims=[2]) { mask |= 4U << IDX; }
SERVICE(chain, dims=[2], ARG(uint32_t) arg, RESP(uint32_t) resp) {
    if (arg != (IDX == 1 ? 23U : cycle + 24U)) std::abort();
    mask |= 1U << IDX;
    resp = arg + cycle;
}
SIMULATION() {
    sim_reset();
    for (cycle = 0; cycle < 12; ++cycle) {
        mask = 0;
        sim_execute();
        if (mask != (cycle < 2 ? 0U : cycle == 2 ? 3U : 15U)) std::abort();
        sim_commit();
    }
}
""")
    for tool, flags in BACKENDS:
        generate(tool, *flags)
        if not LITE:
            run(out / 'run.sh')

    interface = 'REQUEST(a, RESP(uint32_t) x); REQUEST(b, ARG(uint32_t) y);\n'
    (case / 'Main.utb').write_text('''
#include <run.hpp>
TOP("Checkout.vul");
PROJECT(".");
SERVICE(a, RESP(uint32_t) x) { x = 5; }
SERVICE(b, ARG(uint32_t) y) {}
SIMULATION() { sim_reset(); sim_nextcycle(); sim_nextcycle(); }
''')
    errors = [
        ('REQUEST(a, stage=0)', 'stage must be a positive int'),
        ('latency=2, REQUEST(a, stage=3)', 'stage exceeds latency'),
        ('REQUEST(a, 1), OREG(o, uint32_t)', "requires parameter 'latency'"),
        ('REQUEST(a, 1), REQUEST(a, 2)', 'Duplicate PIPELINE REQUEST'),
        ('REQUEST(c, 1)', 'Unknown PIPELINE REQUEST'),
        ('REQUEST(a)', "requires parameter 'stage'"),
    ]
    for tool in [SIM, RTL]:
        for ports, message in errors:
            top.write_text(interface + f'PIPELINE(p, {ports}) {{ }}\n')
            generate(tool, error=message)
        top.write_text(interface + 'PIPELINE(p, REQUEST(a, 1)) { b(3); }')
        generate(tool, error='Undeclared PIPELINE REQUEST')
        top.write_text(interface + 'PIPELINE(p, REQUEST(b, 1)) { auto f = [&]() { b(3); }; f(); }')
        generate(tool, error='outside a nested lambda')
        top.write_text(interface + 'PIPELINE(p, REQUEST(b, 1)) { b(1); } TICK_IMPL() { b(2); }')
        generate(tool, error='reserved by PIPELINE')
        top.write_text(interface + 'PIPELINE(p, REQUEST(a, 1)) {} PIPELINE(q, REQUEST(a, 1)) {}')
        generate(tool, error='belongs to multiple pipelines')

    # -t skips TestMain and must enforce exactly the same per-slot rules.
    for sig, calls in [
        ('REQUEST(b, ARG(uint32_t) y);', 'b(11U); b(22U);'),
        ('REQUEST(b, dims=[2], ARG(uint32_t) y);', 'b<1>(11U); b<1>(22U);'),
        ('REQUEST(b, dims=[2]);', 'b(); b<0>();'),
    ]:
        top.write_text(sig + '\nPIPELINE(p, REQUEST(b, 1)) { ' + calls + ' }')
        for tool, flags in BACKENDS:
            generate(tool, *flags, error='Repeated call')
            if tool == RTL:
                run(tool, '-t', top, '-o', out, '-f', '--release', *flags, error='Repeated call')

    # The loop itself and a one-shot initializer are legal. The unused
    # constexpr branches must not consume either array port.
    top.write_text('''
REQUEST(b, dims=[2], ARG(uint32_t) y);
PIPELINE(p, REQUEST(b, 1)) {
    constexpr bool first = false;
    uint32_t value = 0;
    for (b<0>(11U); value < 2; ++value) {}
    if constexpr (false) b<0>(22U);
    if constexpr (first) b<1>(33U); else b<1>(value);
}
''')
    for tool, flags in BACKENDS:
        if tool == RTL:
            run(tool, '-t', top, '-o', out, '-f', '--release', *flags)

    top.write_text(interface + '''
PIPELINE(p, REQUEST(a, stage=2), REQUEST(b, stage=1)) {
    uint32_t value = 0;
    a(value);
    b(value);
}
''')
    generate(SIM)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    run(out / 'run.sh', error='PIPELINE stage order violation at p.b: 2 -> 1')
    generate(RTL, error='backwards dependency')
    # A backwards call without any data dependency still violates ordering.
    # The non-release RTL checks calls for the same activation only.
    top.write_text(top.read_text().replace('b(value);', 'b(1U);'))
    for flags in [[]] + ([['--circt']] if CIRCT and not LITE else []):
        generate(RTL, *flags)
        if not LITE:
            run(out / 'run.sh', error='PIPELINE stage order violation in p')

    # A long declared latency and a discarded late request need no scheduler.
    top.write_text(interface + '''
PIPELINE(direct, latency=9, REQUEST(a, 1), REQUEST(b, 6)) {
    uint32_t value = 0;
    a(value);
    if constexpr (false) b(value);
}
''')
    generate(SIM)
    assert 'vulpipeline::' not in (out / 'sim/top.decl.hpp').read_text()
    assert 'vulpipeline::' not in (out / 'sim.decl.hpp').read_text()
    run(out / 'run.sh')

    # Even when all calls are immediate, both kinds of output require a
    # delayed writeback. The single valid pulse must survive the bubbles.
    top.write_text(interface + '''
SERVICE(push, ARG(bool) v);
QUERY(result, uint32_t);
QUERY(done, bool);
PIPELINE(data, latency=3, REQUEST(a, 1), OREG(word, uint32_t)) { a(word); }
PIPELINE(flag, latency=4, REQUEST(b, 1), IVALID(issue), OVALID(ready)) { b(42U); }
SERVICE(push, ARG(bool) v) { issue.setnext(v); }
QUERY(result, uint32_t) { return word; }
QUERY(done, bool) { return ready; }
''')
    (case / 'Main.utb').write_text('''
#include <run.hpp>
#include <cstdlib>
TOP("Checkout.vul");
PROJECT(".");
REQUEST(push, ARG(bool) v);
QUERY(result, uint32_t);
QUERY(done, bool);
SERVICE(a, RESP(uint32_t) x) { x = 5; }
SERVICE(b, ARG(uint32_t) y) {}
SIMULATION() {
    sim_reset();
    for (int i = 0; i < 8; ++i) {
        push(i == 0);
        sim_nextcycle();
        if (result() != (i >= 2 ? 5U : 0U) || done() != (i == 4)) std::abort();
    }
}
''')
    generate(SIM)
    run(out / 'run.sh')

    # In one module the inferred single-stage heartbeat must run directly
    # while the other pipeline still suspends until its final request.
    case = ROOT / 'regression/pipeline_requests'
    generate(SIM)
    worker = (out / 'sim/top/worker.decl.hpp').read_text()
    assert worker.count('vulpipeline::Task compute(') == 1
    assert 'void compute()' in worker

    # Exercise early return, handshake rejection, invalid inputs and reset
    # with immediate writeback and no scheduler anywhere in the clock domain.
    case = work / 'bubbles'
    shutil.copytree(ROOT / 'regression/pipeline_bubbles', case)
    variants = [(1, 1, 1, 1, 1)]
    if not LITE:
        variants.append((2, 7, 7, 9, 12))
    for stages in variants:
        (case / 'header.uh').write_text(
            '#pragma once\nCONFIG(DECODE_STAGE, %d);\nCONFIG(ROUTE_STAGE, %d);\n'
            'CONFIG(CHECK_STAGE, %d);\nCONFIG(PUBLISH_STAGE, %d);\nCONFIG(DEPTH, %d);\n' % stages)
        for tool, flags in ([(SIM, [])] if LITE else BACKENDS):
            generate(tool, *flags)
            if tool == SIM and stages[-1] == 1:
                assert 'vulpipeline::' not in (out / 'sim/top.decl.hpp').read_text()
                assert 'vulpipeline::' not in (out / 'sim.decl.hpp').read_text()
            log = run(out / 'run.sh')
            assert f'PIPELINE BUBBLES PASS depth={stages[-1]} ' in log, log
        print(f'PASS PIPELINE BUBBLES stages={stages}')
    print('PASS PIPELINE REQUEST generators and stage diagnostics')
