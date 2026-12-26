"""Additional regression probes; does not replace the frozen aggregate inventory."""
import argparse
import json
import subprocess
import tempfile
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "fixtures"))
import generate as fixtures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--subject", required=True)
    parser.add_argument("--primitives", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    subprocess.run([args.primitives, str(args.output / "primitives")], check=True)
    with tempfile.TemporaryDirectory(dir=args.output) as temporary:
        process = subprocess.Popen([args.subject], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        trace = []
        def rpc(action, **payload):
            process.stdin.write(json.dumps(dict(action=action, **payload)) + "\n")
            process.stdin.flush()
            result = json.loads(process.stdout.readline())
            assert "adapter_error" not in result, result
            trace.append(dict(action=action, input=payload, output=result))
            return result
        def command(value):
            return rpc("handle", raw=json.dumps(value))
        try:
            rpc("open", root=temporary, test_executor=True, signed_fixture="independent-test-double")
            capability = dict(schema="screen/1", project_id="P", request_id="cap-no-generation",
                              op="capabilities", method="cc_struct_tpfa/1")
            assert command(capability)["status"] == "completed"
            assert command(dict(capability, generation=3))["code"] == "INPUT_INVALID"
            print("capabilities: generation omitted -> completed; numeric generation -> INPUT_INVALID")
            command(fixtures.command())
            rpc("poll", evidence="valid-start-and-confirmation")
            published = rpc("poll", evidence="verified-receipt-normal-exit-clean-tree-unlocked")
            result_id = published["result_id"]
            evaluation = dict(schema="screen/1", project_id="P", request_id="assessment-1", op="evaluate",
                              result_id=result_id, die_id="D1", limit_C=60, baseline_result_id=None, rule_version="1")
            first = command(evaluation)
            assert first["new_heat_solves"] == 0 and first["eligible"] is False
            assert first["margin_K"] is None and any(x["field"] == "peak_C" for x in first["missing"])
            assert command(evaluation) == first
            evaluation["limit_C"] = 61
            assert command(evaluation)["code"] == "REQUEST_CONFLICT"
            evaluation.update(request_id="assessment-2", limit_C=None)
            second = command(evaluation)
            assert second["assessment_id"] != first["assessment_id"]
            assert any(x["field"] == "limit_C" for x in second["missing"])
            reading = dict(schema="screen/1", project_id="foreign", request_id="foreign-read", op="read", result_id=result_id)
            assert command(reading)["code"] == "RESULT_UNAVAILABLE"
            reading.update(project_id="P", request_id="valid-read")
            assert command(reading)["result_id"] == result_id
            rejected_command = dict(evaluation, request_id="assessment-rejected", die_id="absent")
            rejected = command(rejected_command)
            assert rejected["code"] == "POINT_MISSING"
            for receipt in Path(temporary).rglob("*-receipt.json"):
                receipt.chmod(0o600)
                receipt.write_text("corrupt")
            evaluation.update(request_id="assessment-1", limit_C=60)
            assert command(evaluation) == first
            assert command(rejected_command) == rejected
            assert command(reading)["code"] == "RESULT_UNAVAILABLE"
            assert command(dict(evaluation, request_id="fresh-assessment"))["code"] == "RESULT_UNAVAILABLE"
            rpc("close")
            rpc("open", root=temporary, test_executor=True, signed_fixture="independent-test-double")
            assert command(evaluation) == first
            assert command(rejected_command) == rejected
            observed = rpc("observe")
            assert (observed["dispatches"], observed["real_entries"], observed["spent_total"]) == (1, 1, 1)
            assert observed["created_assessment_ids"] == 2
            rpc("close")
        finally:
            process.stdin.close()
            try:
                assert process.wait(timeout=5) == 0
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
            (args.output / "assessment-trace.json").write_text(json.dumps(trace, indent=2) + "\n")
    print("supplemental assessments passed: replay, conflict, null provenance, project isolation, zero new solves")


if __name__ == "__main__":
    main()
