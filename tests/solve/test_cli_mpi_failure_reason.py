"""Real CLI failure stress and separately instrumented MPI/PETSc lifecycle checks."""

import json
import math
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

SOURCE = Path(os.environ['CHIPCAE_SOURCE_DIR'])
sys.path.insert(0, str(SOURCE / 'tests/integration/fvm_case_e2e'))
import fvm_case_util as u


# Only this temporary TU wraps lifecycle calls. The real CLI stress below uses
# the unmodified executable, and mechanics always uses the real library.
LIFECYCLE_PROBE = r'''
#include "chipcae/solve/case_loader.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <mpi.h>
#include <petscsys.h>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>

namespace probe {
using Json = jsoncons::json;
std::filesystem::path output;
std::string mode, text, synced;
bool delayed = false;
int rank() {
    int initialized = 0, value = 0;
    PMPI_Initialized(&initialized);
    if (initialized)
        PMPI_Comm_rank(MPI_COMM_WORLD, &value);
    return value;
}
void record(const std::string& event) {
    Json row;
    row["event"] = event;
    row["stderr"] = synced;
    row["nanoseconds"] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    std::ofstream log(output / ("rank-" + std::to_string(rank()) + ".jsonl"), std::ios::app);
    log << row << '\n';
    log.flush();
}
int finalize() {
    const int value = rank();
    int ranks = 1;
    PMPI_Comm_size(MPI_COMM_WORLD, &ranks);
    if (value == 0 && std::filesystem::exists(output / "events.bin"))
        std::filesystem::copy_file(output / "events.bin",
                                   output / "events-before-finalize.bin",
                                   std::filesystem::copy_options::overwrite_existing);
    record("MPI_Finalize.enter");
    const int result = PMPI_Finalize();
    Json row;
    row["event"] = "MPI_Finalize.exit";
    row["code"] = result;
    row["nanoseconds"] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    std::ofstream log(output / ("rank-" + std::to_string(value) + ".jsonl"), std::ios::app);
    log << row << '\n';
    log.flush();
    // Open MPI can terminate peers as soon as one process returns nonzero,
    // even while their real MPI_Finalize is returning. Preserve every trace
    // before allowing that launcher policy to run. This test-only rendezvous
    // happens after the real finalize and its exit record, never before it.
    std::ofstream(output / ("rank-" + std::to_string(value) + ".finalized")).put('\n');
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (;;) {
        bool complete = true;
        for (int peer = 0; peer < ranks; ++peer)
            complete = complete && std::filesystem::exists(
                                       output / ("rank-" + std::to_string(peer) + ".finalized"));
        if (complete || std::chrono::steady_clock::now() >= deadline)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return result;
}
int abort(MPI_Comm comm, int code) {
    record("MPI_Abort");
    return PMPI_Abort(comm, code);
}
PetscErrorCode petsc_finalize() {
    record("PetscFinalize.enter");
    const auto result = PetscFinalize();
    record("PetscFinalize.exit");
    return result;
}
class Stderr : public std::streambuf {
    std::streambuf* destination;
    void delay(std::string_view incoming) {
        // Ignore earlier partition warnings; delay the actual CLI diagnostic.
        if (mode == "delay" && rank() == 0 && !delayed &&
            (text + std::string(incoming)).find("chipcae-solve: ") != std::string::npos) {
            delayed = true;
            record("stderr.delay");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            record("stderr.delay.done");
        }
    }
    std::streamsize xsputn(const char* data, std::streamsize size) override {
        delay(std::string_view(data, static_cast<std::size_t>(size)));
        text.append(data, static_cast<std::size_t>(size));
        return destination->sputn(data, size);
    }
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof()))
            return traits_type::not_eof(ch);
        const char value = traits_type::to_char_type(ch);
        delay(std::string_view(&value, 1));
        text.push_back(value);
        return destination->sputc(value);
    }
    int sync() override {
        const int result = destination->pubsync();
        if (result == 0) {
            synced = text;
            record("stderr.flush");
        }
        return result;
    }

public:
    explicit Stderr(std::streambuf* target) : destination(target) {}
};
chipcae::solve::RunInputs load_test_inputs(const std::filesystem::path& case_path,
                                           const std::filesystem::path& profile,
                                           int ranks) {
    auto inputs = chipcae::solve::load_inputs(case_path, profile, ranks);
    if (mode == "local" && rank() == 1) {
        record("local.exception");
        throw chipcae::solve::InputError(1, "test rank-local input failure");
    }
    return inputs;
}
} // namespace probe

#define MPI_Finalize probe::finalize
#define MPI_Abort probe::abort
#define PetscFinalize probe::petsc_finalize
#include CHIPCAE_FVM_ADAPTER_SOURCE
#define load_inputs probe_load_inputs
namespace chipcae::solve {
RunInputs probe_load_inputs(const std::filesystem::path& case_path,
                            const std::filesystem::path& profile,
                            int ranks) {
    return probe::load_test_inputs(case_path, profile, ranks);
}
} // namespace chipcae::solve
#define main cli_main
#include CHIPCAE_CLI_MAIN_SOURCE
#undef main
#undef load_inputs
#undef PetscFinalize
#undef MPI_Abort
#undef MPI_Finalize

int main(int argc, char** argv) {
    if (argc != 9)
        return 2;
    probe::output = argv[6];
    probe::mode = argv[8];
    argv[argc - 2] = nullptr;
    auto* original = std::cerr.rdbuf();
    probe::Stderr capture(original);
    std::cerr.rdbuf(&capture);
    const int code = cli_main(argc - 2, argv);
    std::cerr.rdbuf(original);
    return code;
}
'''


def build_lifecycle_probe(root):
    """Reuse the adapter's exact compiler/link settings without changing it."""
    (root / 'lifecycle.cpp').write_text(LIFECYCLE_PROBE, encoding='utf-8')
    with (root / 'CMakeLists.txt').open('a', encoding='utf-8') as cmake:
        cmake.write('''
add_executable(cli_lifecycle lifecycle.cpp)
foreach(property IN ITEMS COMPILE_OPTIONS LINK_LIBRARIES LINK_OPTIONS)
    get_target_property(value adapter_probe ${property})
    set_property(TARGET cli_lifecycle PROPERTY ${property} "${value}")
endforeach()
get_target_property(value adapter_probe COMPILE_DEFINITIONS)
target_compile_definitions(cli_lifecycle PRIVATE ${value}
    CHIPCAE_SOLVE_INPUTS=1 CHIPCAE_SOLVE_MFEM=1 CHIPCAE_SOLVE_BACKEND=1
    CHIPCAE_CLI_MAIN_SOURCE="''' + str(SOURCE / 'apps/chipcae-solve/src/main.cpp') + '''")
''')
    for args in (['cmake', '-S', str(root), '-B', str(root / 'build')],
                 ['cmake', '--build', str(root / 'build'), '-j2', '--target', 'cli_lifecycle']):
        result = subprocess.run(args, capture_output=True, text=True, check=False)
        assert result.returncode == 0, f'{args}\n{result.stdout}\n{result.stderr}'
    return root / 'build/cli_lifecycle'


class FailureReasonAcceptance(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Retain full per-run artifacts in the build tree for failure forensics.
        cls.root = Path(tempfile.mkdtemp(prefix='cli-mpi-failure-',
                                       dir=Path(os.environ['CHIPCAE_BINARY_DIR']) / 'tests/solve'))
        print(f'ARTIFACTS {cls.root}', flush=True)
        u.fixture(cls.root)
        cls.case = u.prescribed_temperature_strip(cls.root)
        cls.case['solver']['linear'].update(max_iter=1, rtol=1e-14)
        probes = cls.root / 'probes'
        probes.mkdir()
        cls.adapter, _, cls.replay = u.build_adapter_probe(probes, SOURCE)
        cls.lifecycle = build_lifecycle_probe(probes)
        cls.direct = {ranks: u.direct_elastic(cls.root, cls.case, f'oracle{ranks}',
                                             cls.adapter, cls.replay, ranks)
                      for ranks in (1, 2)}
        print('DIRECT ' + json.dumps(cls.direct, sort_keys=True), flush=True)

    def checks(self, out, process, ranks):
        direct = self.direct[ranks]
        original = direct['path'] + ': ' + direct['reason']
        checks = {
            'direct-library-failed': lambda: self.assertIs(direct['ok'], False),
            'exit-code': lambda: self.assertEqual(process.returncode, 1),
            'complete-stderr': lambda: self.assertIn(original, process.stderr),
            # Open MPI reports MPI_ABORT; MPICH also uses MPI_Abort.
            'no-abort-stderr': lambda: self.assertNotIn('mpi_abort', process.stderr.casefold()),
            'no-abort-stdout': lambda: self.assertNotIn('mpi_abort', process.stdout.casefold()),
            'existing-acceptance': lambda: u.inspect_elastic_failure(out, process, direct),
        }
        for name, check in checks.items():
            with self.subTest(out=out.name, gate=name):
                check()
        with self.subTest(out=out.name, gate='strict-events-and-thermal-success'):
            events = u.decode_events((out / 'events.bin').read_bytes())
            print('EVENTS ' + json.dumps(events, sort_keys=True), flush=True)
            self.assertEqual((events[-1]['kind'], events[-1].get('exit_code')), (19, 1))
            self.assertTrue(any(e['kind'] == 20 and e['level'] == 3 and e['text'] == original
                                for e in events), original)
            u.energy(events)
            thermal = [p for e in events if e['kind'] == 18 for p in e['points']
                       if (p['solver'], p['field']) == ('fvm.conduction', 'T')]
            self.assertTrue(thermal)
            self.assertTrue(all(math.isfinite(p['norm']) for p in thermal))
            u.no_mechanical_publication(out, events)

    def report(self, category, ranks, iteration, out, process, elapsed):
        original = self.direct[ranks]['path'] + ': ' + self.direct[ranks]['reason']
        (out / 'stdout.txt').write_text(process.stdout, encoding='utf-8')
        (out / 'stderr.txt').write_text(process.stderr, encoding='utf-8')
        print(json.dumps(dict(category=category, ranks=ranks, iteration=iteration,
                              exit=process.returncode, diagnostic=original in process.stderr,
                              abort='mpi_abort' in (process.stdout + process.stderr).casefold(),
                              seconds=elapsed, stdout=process.stdout, stderr=process.stderr)),
              flush=True)

    def test_real_cli_np1_np2_ten_consecutive_failures(self):
        start = time.monotonic()
        for ranks in (1, 2):
            for iteration in range(1, 11):
                tick = time.monotonic()
                out, process = u.solve(self.root, self.case, f'real-np{ranks}-{iteration}',
                                       ranks, expected=None)
                self.report('real-cli', ranks, iteration, out, process, time.monotonic() - tick)
                self.checks(out, process, ranks)
        print(f'REAL_CLI_TOTAL_SECONDS {time.monotonic() - start:.6f}', flush=True)

    def test_lifecycle_and_delayed_rank_zero_diagnostic(self):
        for ranks, mode in ((1, 'normal'), (2, 'normal'), (2, 'delay')):
            name = f'lifecycle-np{ranks}-{mode}'
            tick = time.monotonic()
            with patch.dict(os.environ, CHIPCAE_SOLVE_EXE=str(self.lifecycle)):
                out, process = u.solve(self.root, self.case, name, ranks,
                                       extra=('--probe-mode', mode), expected=None)
            self.report('instrumented-lifecycle', ranks, mode, out, process,
                        time.monotonic() - tick)
            self.checks(out, process, ranks)
            for rank in range(ranks):
                with self.subTest(scenario=name, rank=rank):
                    rows = [json.loads(line) for line in
                            (out / f'rank-{rank}.jsonl').read_text().splitlines()]
                    print(f'TRACE {name} rank={rank} {json.dumps(rows)}', flush=True)
                    calls = [row['event'] for row in rows]
                    self.assertNotIn('MPI_Abort', calls)
                    for event in ('MPI_Finalize.enter', 'MPI_Finalize.exit',
                                  'PetscFinalize.enter', 'PetscFinalize.exit'):
                        self.assertEqual(calls.count(event), 1, calls)
                    self.assertLess(calls.index('PetscFinalize.enter'),
                                    calls.index('PetscFinalize.exit'))
                    self.assertLess(calls.index('PetscFinalize.exit'),
                                    calls.index('MPI_Finalize.enter'))
                    self.assertLess(calls.index('MPI_Finalize.enter'),
                                    calls.index('MPI_Finalize.exit'))
                    self.assertEqual(rows[calls.index('MPI_Finalize.exit')]['code'], 0)
                    if rank == 0:
                        original = self.direct[ranks]['path'] + ': ' + self.direct[ranks]['reason']
                        self.assertIn(original + '\n',
                                      rows[calls.index('MPI_Finalize.enter')]['stderr'])
                        events = u.decode_events((out / 'events-before-finalize.bin').read_bytes())
                        self.assertEqual((events[-1]['kind'], events[-1]['exit_code']), (19, 1))
                        self.assertTrue(any(e['kind'] == 20 and e['level'] == 3
                                            and e['text'] == original for e in events))
                        if mode == 'delay':
                            self.assertEqual(calls.count('stderr.delay'), 1)
                            self.assertEqual(calls.count('stderr.delay.done'), 1)
                            self.assertLess(calls.index('stderr.delay.done'),
                                            calls.index('MPI_Finalize.enter'))

    def test_rank_local_exception_terminates_without_deadlock(self):
        out = self.root / 'local-exception'
        out.mkdir()
        u.write_json(self.root / 'case.json', self.case)
        args = u.mpi_command([str(self.lifecycle), '--case', str(self.root / 'case.json'),
                              '--profile', str(self.root / 'profile2.json'), '--out', str(out),
                              '--probe-mode', 'local'], 2)
        tick = time.monotonic()
        with subprocess.Popen(args, cwd=self.root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True, start_new_session=True) as child:
            try:
                stdout, stderr = child.communicate(timeout=30)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGKILL)
                stdout, stderr = child.communicate()
                self.fail(f'rank-local exception deadlocked after 30s\n{stdout}\n{stderr}')
            process = subprocess.CompletedProcess(args, child.returncode, stdout, stderr)
        self.report('instrumented-rank-local', 2, 1, out, process, time.monotonic() - tick)
        self.assertNotEqual(process.returncode, 0)
        rows = [json.loads(line) for line in (out / 'rank-1.jsonl').read_text().splitlines()]
        self.assertIn('local.exception', [row['event'] for row in rows])


# Keep the real solver's collective work and PETSc cleanup. Only replace one
# rank's returned result; the CLI, error coordination and finalizers stay real.
MIXED_SOLVE = r'''
#include "chipcae/solvers/fvm/elastic.hpp"

#include <stdexcept>

namespace chipcae::solvers::fvm {
Expected<ElasticResult>
mixed_solve_elastic(const ElasticMesh& mesh, const ElasticProblem& problem, MPI_Comm comm) {
    auto solved = solve_elastic(mesh, problem, comm);
    if (!solved)
        throw std::runtime_error("mixed-result test requires a successful real solve");
    const int failed_rank = probe::mode == "mixed0" ? 0 : 1;
    if (probe::rank() == failed_rank) {
        probe::record("mechanics.failed");
        return chipcae::mesh::Error{"fvm.elastic", "rank-local mechanical failure"};
    }
    probe::record("mechanics.succeeded");
    return solved;
}
} // namespace chipcae::solvers::fvm

#define solve_elastic mixed_solve_elastic
#include CHIPCAE_FVM_ADAPTER_SOURCE
#undef solve_elastic
'''


class MixedFailureRegression(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = Path(tempfile.mkdtemp(
            prefix='cli-mpi-mixed-',
            dir=Path(os.environ['CHIPCAE_BINARY_DIR']) / 'tests/solve'))
        print(f'MIXED_ARTIFACTS {cls.root}', flush=True)
        u.fixture(cls.root)
        cls.case = u.prescribed_temperature_strip(cls.root)
        probes = cls.root / 'probes'
        probes.mkdir()
        u.build_adapter_probe(probes, SOURCE)
        source = LIFECYCLE_PROBE.replace(
            '#include CHIPCAE_FVM_ADAPTER_SOURCE', MIXED_SOLVE)
        with patch(__name__ + '.LIFECYCLE_PROBE', source):
            cls.lifecycle = build_lifecycle_probe(probes)

    def test_either_rank_failure_stops_all_ranks_before_publication(self):
        original = 'fvm.elastic: rank-local mechanical failure'
        for failed_rank in (0, 1):
            with self.subTest(failed_rank=failed_rank):
                with patch.dict(os.environ, CHIPCAE_SOLVE_EXE=str(self.lifecycle)):
                    out, process = u.solve(
                        self.root, self.case, f'mixed{failed_rank}', 2,
                        extra=('--probe-mode', f'mixed{failed_rank}'), expected=None)
                (out / 'stdout.txt').write_text(process.stdout, encoding='utf-8')
                (out / 'stderr.txt').write_text(process.stderr, encoding='utf-8')
                self.assertEqual(process.returncode, 1, process.stdout + process.stderr)
                self.assertIn(original, process.stderr)
                self.assertNotIn('mpi_abort', (process.stdout + process.stderr).casefold())
                events = u.decode_events((out / 'events.bin').read_bytes())
                self.assertEqual((events[-1]['kind'], events[-1]['exit_code']), (19, 1))
                self.assertTrue(any(e['kind'] == 20 and e['level'] == 3
                                    and e['text'] == original for e in events))
                u.no_mechanical_publication(out, events)
                for rank in range(2):
                    rows = [json.loads(line) for line in
                            (out / f'rank-{rank}.jsonl').read_text().splitlines()]
                    calls = [row['event'] for row in rows]
                    outcome = 'mechanics.failed' if rank == failed_rank else 'mechanics.succeeded'
                    self.assertEqual(calls.count(outcome), 1, calls)
                    self.assertNotIn('MPI_Abort', calls)
                    for event in ('PetscFinalize.enter', 'PetscFinalize.exit',
                                  'MPI_Finalize.enter', 'MPI_Finalize.exit'):
                        self.assertEqual(calls.count(event), 1, calls)
                    self.assertLess(calls.index('PetscFinalize.enter'),
                                    calls.index('PetscFinalize.exit'))
                    self.assertLess(calls.index('PetscFinalize.exit'),
                                    calls.index('MPI_Finalize.enter'))
                    self.assertLess(calls.index('MPI_Finalize.enter'),
                                    calls.index('MPI_Finalize.exit'))
                    self.assertEqual(rows[calls.index('MPI_Finalize.exit')]['code'], 0)


if __name__ == '__main__':
    print('PLATFORM ' + sys.platform, flush=True)
    version = subprocess.run([os.environ['CHIPCAE_MPIEXEC'], '--version'], capture_output=True,
                             text=True, check=False)
    print('MPI_LAUNCHER ' + version.stdout + version.stderr, flush=True)
    unittest.main(verbosity=2)
