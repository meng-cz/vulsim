"""Checks shared by the fixture owner and standalone pipeline sweeps."""
import os
import re


def scheduled_backends():
    """Only the immediate scheduler can delegate checks to sibling tasks."""
    if os.getenv("VUL_SCHEDULED_PARENT") != str(os.getppid()):
        return set()
    return set(filter(None, os.getenv("VUL_SCHEDULED_BACKENDS", "").split(",")))


def check_staged_pass(case_name, log):
    marker = f"STAGED {case_name} PASS"
    for line in log.splitlines():
        if line == marker or line.startswith(marker + " "):
            return line.replace(marker, "simulated", 1)
    raise AssertionError(f"Missing {marker}\n{log[-3000:]}")


def check_pipeline(out, backend, latency, generation_log, run_log):
    if run_log is not None:
        marker = f"PIPELINE PASS latency={latency}"
        if not re.search(rf"^{re.escape(marker)}(?:\s|$)", run_log, re.MULTILINE):
            raise AssertionError(f"Missing {marker}\n{run_log[-3000:]}")
    if backend != 'sim':
        sv = (out/'sim/top.sv').read_text()
        assert 'begin : __vul_pipeline_transform' in sv
        assert 'begin : __vul_pipeline_copy' in sv
        assert 'resetvalue_output' not in sv and 'resetvalue_ovalid' not in sv
        assert '__vul_pipeline_reset_' not in sv
        assert '__vul_pipeline_q_output <= 80\'h' in sv
        assert 'oreg_reset output vector<uint64_t>=' in (out/'sim/top.sv.dbg').read_text()
        assert "__vul_pipeline_q_ovalid = 1'b0" in sv
        assert 'wen_output' not in sv
        pipeline_sources = list((out/'sim').glob('*.pipeline_transform.cpp'))
        assert len(pipeline_sources) == 1, pipeline_sources
        pipeline_source = pipeline_sources[0].read_text()
        assert 'bool __vul_port_ovalid;' in pipeline_source
        assert '__vul_value_ovalid' not in pipeline_source
        assert not re.search(r'__vul_port_ovalid\s*=', pipeline_source)
        if backend == 'rtl':
            assert len(re.findall(r'logic rtlzz_valid_s\d+;', sv)) == latency-1
        else:
            assert ', CIRCT' in generation_log
        if latency > 1:
            assert 'always_ff' in sv
            assert 'internal_stages=' in (out/'sim/top.sv.dbg').read_text()
