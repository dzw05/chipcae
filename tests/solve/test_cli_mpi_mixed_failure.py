"""A rank-local failed return must stop successful peers before publication."""

import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import test_cli_mpi_failure_reason as acceptance

u = acceptance.u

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
        u.build_adapter_probe(probes, acceptance.SOURCE)
        source = acceptance.LIFECYCLE_PROBE.replace(
            '#include CHIPCAE_FVM_ADAPTER_SOURCE', MIXED_SOLVE)
        with patch.object(acceptance, 'LIFECYCLE_PROBE', source):
            cls.lifecycle = acceptance.build_lifecycle_probe(probes)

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
    unittest.main(verbosity=2)
