#!/usr/bin/env python3
"""Read-only, archive-based N14 audit. Raw artifacts never belong in the repository."""
import argparse
import contextlib
import io
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import time

LOCKED = 'b079ce13b2260ced653a47e01f996f6150592297'
REVISIONS = ['3feb77766c259d8066040560ff9c14668262d697',
             'a70dd6fdf1021d86828d85f33d2589d23cf7913a',
             'e3034da1d5efda193f5a9a4afe787e916b07e6f1', LOCKED]
FIXTURE = 'tests/solve/test_region_piece_union.py'
ELASTIC = 'solvers/fvm/elastic/src/elastic.cpp'
CONFIG = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCHIPCAE_BUILD_TESTS=OFF',
          '-DCHIPCAE_ENABLE_MPI=ON', '-DCHIPCAE_ENABLE_HDF5=ON',
          '-DCHIPCAE_ENABLE_MFEM=ON', '-DCHIPCAE_ENABLE_JSONCONS=ON']
THREADS = dict(OMP_NUM_THREADS='2', OPENBLAS_NUM_THREADS='1', OMP_PROC_BIND='false')
DIAGNOSTIC = '-info -fvm_elastic_ksp_monitor_true_residual -fvm_elastic_ksp_converged_reason -fvm_elastic_ksp_view'
EPS = sys.float_info.epsilon


class AuditError(Exception):
    pass


def require(ok, message):
    if not ok:
        raise AuditError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()


def save(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True, allow_nan=False) + '\n')


def quick(command, **kwargs):
    p = subprocess.run(command, capture_output=True, text=True, **kwargs)
    require(p.returncode == 0, f'{command[0]} failed ({p.returncode}): {p.stderr[-1500:]}')
    return p.stdout.strip()


def resource_sample(root=None):
    mem = dict(re.findall(r'^(\w+):\s+(\d+)', Path('/proc/meminfo').read_text(), re.M))
    rss = 0
    if root:
        processes = {}
        for p in Path('/proc').glob('[0-9]*/status'):
            try:
                v = p.read_text()
                processes[int(p.parent.name)] = (
                    int(re.search(r'^PPid:\s+(\d+)', v, re.M)[1]),
                    int((re.search(r'^VmRSS:\s+(\d+)', v, re.M) or [None, 0])[1]))
            except (OSError, ValueError):
                continue
        ids = {root}
        while True:
            more = {pid for pid, (parent, _) in processes.items() if parent in ids}
            if more <= ids:
                break
            ids |= more
        rss = sum(processes.get(pid, (0, 0))[1] for pid in ids)
    return dict(load_1m=os.getloadavg()[0], mem_available_kib=int(mem['MemAvailable']),
                tree_rss_kib=rss)


def within(sample):
    return (sample['load_1m'] <= 6 and sample['mem_available_kib'] >= 4194304
            and sample['tree_rss_kib'] <= 4194304)


class Collector:
    def __init__(self, tip, out):
        self.repo = Path(quick(['git', 'rev-parse', '--show-toplevel'])).resolve()
        self.out = out.resolve()
        require(not self.out.is_relative_to(self.repo), 'output must be outside repository')
        self.out.mkdir(parents=True, exist_ok=True)
        require(not (self.out / 'evidence.json').exists(), 'output already contains evidence')
        self.env = dict(os.environ, **THREADS)
        require(not self.env.get('PYTHONOPTIMIZE'), 'PYTHONOPTIMIZE disables original assertions')
        require(not self.env.get('PETSC_OPTIONS'), 'unmonitored run requires absent PETSC_OPTIONS')
        self.tip = self.git('rev-parse', tip + '^{commit}')
        require(self.tip == LOCKED, 'tip differs from locked main')
        self.e = dict(schema_version=1, locked_tip=LOCKED, targets=[], builds=[], commands=[],
                      artifacts={}, gaps=[], completeness='incomplete',
                      tolerance=dict(relative=5e-12, absolute=1e-25),
                      threads=THREADS, configuration=CONFIG,
                      claim='box replay; no historical Mac root-cause or repair claim')
        self.aliases = {str(self.out): '$artifacts', str(self.repo): '$repo'}
        self.blocked = False

    def git(self, *args):
        return quick(['git', '-C', str(self.repo), *args])

    def artifact(self, path, ident):
        self.e['artifacts'][ident] = dict(sha256=digest(path.read_bytes()), bytes=path.stat().st_size)
        return ident

    def run(self, ident, command, env=None, timeout=None):
        require(not self.blocked, 'resource blockage: further dispatch prohibited')
        before = resource_sample()
        require(within(before), f'resource preflight blocked {ident}: {before}')
        stdout = self.out / (ident + '.stdout')
        stderr = self.out / (ident + '.stderr')
        start = time.monotonic()
        timed_out = False
        samples = [dict(seconds=0.0, **before)]
        with stdout.open('w') as so, stderr.open('w') as se:
            process = subprocess.Popen(command, stdout=so, stderr=se, env=env or self.env)
            while True:
                s = dict(seconds=time.monotonic() - start, **resource_sample(process.pid))
                samples.append(s)
                if not within(s):
                    self.blocked = True
                if process.poll() is not None:
                    break
                if timeout is not None and s['seconds'] > timeout:
                    # Only diagnostic replays use this timer. Original-driver timers are untouched.
                    process.kill()
                    timed_out = True
                time.sleep(.25)
            code = process.wait()
        record = dict(id=ident, command=list(map(str, command)), exit_code=code,
                      timeout=timed_out, wall_seconds=time.monotonic() - start,
                      stdout=self.artifact(stdout, ident + '.stdout'),
                      stderr=self.artifact(stderr, ident + '.stderr'),
                      resources=dict(preflight=before, samples=len(samples),
                                     peak_tree_rss_kib=max(s['tree_rss_kib'] for s in samples),
                                     maximum_load=max(s['load_1m'] for s in samples),
                                     minimum_mem_available_kib=min(s['mem_available_kib'] for s in samples),
                                     breached=any(not within(s) for s in samples)))
        raw = self.out / (ident + '.resources.json')
        save(raw, samples)
        record['resources']['artifact'] = self.artifact(raw, ident + '.resources')
        self.e['commands'].append(record)
        print(f'{ident}: exit={code} wall={record["wall_seconds"]:.2f}s', flush=True)
        return record, stdout.read_text(), stderr.read_text()

    def discover(self):
        # Use environment overrides, installed package metadata and the surrounding dependency store.
        roots = [self.repo.parent, Path(sys.prefix), Path('/usr/local')]
        mfem = os.environ.get('MFEM_DIR')
        if not mfem:
            candidates = [p for root in roots for p in root.glob('deps*/**/MFEMConfig.cmake')]
            candidates = [p for p in candidates if re.search(r'set\(MFEM_USE_PETSC ON\)', p.read_text())]
            require(candidates, 'PETSc-enabled MFEM package not found; set MFEM_DIR')
            mfem = str(sorted(candidates, key=lambda p: ('lib/cmake/mfem' not in str(p), len(str(p))))[0].parent)
        mf = Path(mfem) / 'MFEMConfig.cmake'
        require('set(MFEM_USE_PETSC ON)' in mf.read_text(), 'MFEM lacks PETSc')
        mpi = Path(re.search(r'set\(MFEM_CXX_COMPILER "([^"]+)"\)', mf.read_text())[1]).parent.parent
        hdf = os.environ.get('HDF5_ROOT')
        if not hdf:
            choices = [p for root in roots for p in root.glob('deps/*hdf5*/**/hdf5-config.cmake')]
            require(choices, 'HDF5 metadata absent; set HDF5_ROOT')
            hdf = str(sorted(choices, key=lambda p: len(str(p)))[0].parent.parent)
        prefixes = os.environ.get('CMAKE_PREFIX_PATH', '').split(os.pathsep)
        jsonc = [p for root in roots for p in root.glob('deps/*/share/cmake/jsoncons/jsonconsConfig.cmake')]
        require(jsonc, 'jsoncons package metadata absent')
        jsonroot = jsonc[0].parents[3]
        self.env.update(MFEM_DIR=mfem, MPI_HOME=str(mpi), HDF5_ROOT=hdf,
                        CMAKE_PREFIX_PATH=os.pathsep.join(filter(None, [*prefixes, str(jsonroot), hdf, str(mpi)])))
        self.mpi = str(mpi / 'bin/mpiexec')
        self.petsc = Path(re.search(r'(/[^;"\s]+/petsc)/include', mf.read_text())[1]) if re.search(r'(/[^;"\s]+/petsc)/include', mf.read_text()) else Path(mfem).parents[3] / 'petsc'
        require((self.petsc / 'include/petscconf.h').is_file(), 'PETSc metadata missing')
        mfem_prefix = re.search(r'get_filename_component\(PACKAGE_PREFIX_DIR \"([^\"]+)\" ABSOLUTE\)', mf.read_text())[1]
        mfem_prefix = Path(mfem_prefix.replace('${CMAKE_CURRENT_LIST_DIR}', str(mf.parent))).resolve()
        for label, path in [('mfem', mfem_prefix), ('mpi', mpi),
                            ('hdf5', Path(hdf)), ('jsoncons', jsonroot), ('petsc', self.petsc)]:
            require(path != Path('/'), 'dependency prefix cannot be filesystem root')
            self.aliases[str(path)] = '$dependency.' + label
        import h5py
        import numpy as np
        self.e['environment'] = dict(platform=sys.platform, machine=os.uname().machine,
            kernel=os.uname().release,
            mfem_version=re.search(r'set\(PACKAGE_VERSION \"([^\"]+)\"\)', (mf.parent / 'MFEMConfigVersion.cmake').read_text())[1],
            petsc_version=re.search(r'^Version: (.*)$', (self.petsc / 'lib/pkgconfig/petsc.pc').read_text(), re.M)[1],
            hdf5_python_runtime=h5py.version.hdf5_version,
            hdf5_solver_version=re.search(r'^Version: (.*)$', (Path(hdf) / 'lib/pkgconfig/hdf5.pc').read_text(), re.M)[1],
            jsoncons_version_file=self.artifact(jsonc[0].with_name('jsonconsConfigVersion.cmake'), 'dependency.jsoncons.version'),
            python=sys.version.split()[0], h5py=h5py.__version__, numpy=np.__version__,
            mfem_config=self.artifact(mf, 'dependency.mfem.config'),
            petsc_config=self.artifact(self.petsc / 'include/petscconf.h', 'dependency.petsc.config'),
            mpi_version=quick([self.mpi, '--version']).splitlines()[0],
            wrapper_resolution=quick(['bash', '-c', 'type cmake ninja ctest; printf "%s\\n" "$PATH"']),
            dependency_prefixes={k: v for k, v in self.env.items() if k in ('MFEM_DIR', 'MPI_HOME', 'HDF5_ROOT', 'CMAKE_PREFIX_PATH')})
        save(self.out / 'local-environment.json', self.env)

    def build(self, revision, ident):
        src, build = self.out / (ident + '.source'), self.out / (ident + '.build')
        src.mkdir()
        archive = self.out / (ident + '.tar')
        quick(['git', '-C', str(self.repo), 'archive', '--format=tar', '--output=' + str(archive), revision])
        with tarfile.open(archive) as t:
            t.extractall(src, filter='data')
        record = dict(id=ident, revision=revision, archive=self.artifact(archive, ident + '.archive'),
                      fixture_hash=digest((src / FIXTURE).read_bytes()),
                      elastic_hash=digest((src / ELASTIC).read_bytes()))
        self.e['builds'].append(record)
        for phase, command in [('configure', ['cmake', '-S', str(src), '-B', str(build), *CONFIG]),
                               ('build', ['cmake', '--build', str(build), '--target', 'chipcae-solve', '-j2'])]:
            # Bash loads the inherited BASH_ENV queue functions; never rewrite PATH.
            r, _, _ = self.run(ident + '.' + phase, ['bash', '-c', shlex.join(command)])
            require(r['exit_code'] == 0, f'{ident} {phase} failed; raw logs preserved')
        exe = build / 'apps/chipcae-solve/chipcae-solve'
        record['executable_hash'] = digest(exe.read_bytes())
        record['cache'] = self.artifact(build / 'CMakeCache.txt', ident + '.cache')
        cache = (build / 'CMakeCache.txt').read_text()
        record['compiler'] = dict(re.findall(r'^(CMAKE_(?:CXX_COMPILER|CXX_FLAGS(?:_RELEASE)?)):.*?=(.*)$', cache, re.M))
        record['mpi_compiler'] = re.search(r'^MPI_CXX_COMPILER:.*?=(.*)$', cache, re.M)[1]
        compilation = json.loads((build / 'compile_commands.json').read_text())
        record['elastic_compile_command'] = next(row['command'] for row in compilation if row['file'].endswith('/'+ELASTIC))
        record['compile_commands'] = self.artifact(build / 'compile_commands.json', ident + '.compile-commands')
        record['compiler_version'] = quick([record['compiler']['CMAKE_CXX_COMPILER'], '--version']).splitlines()[0]
        linked = quick(['ldd', str(exe)])
        (self.out / (ident + '.ldd')).write_text(linked)
        record['linked_libraries'] = linked.splitlines()
        require('libpetsc' in linked and 'libmpi.' in linked and 'libhdf5' in linked, 'required runtime libraries missing')
        blas = set(re.findall(r'\b(lib(?:openblas|blas|mkl_rt|blis)[^\s]*)\s+=>', linked))
        require(len(blas) == 1, f'expected one BLAS implementation: {blas}')
        record['blas'] = sorted(blas)
        blas_path = re.search(r'libopenblas\S*\s+=>\s+(\S+)', linked)
        if blas_path:
            code = 'import ctypes,sys; lib=ctypes.CDLL(sys.argv[1]); f=lib.openblas_get_config; f.restype=ctypes.c_char_p; print(f().decode())'
            record['blas_version'] = quick(['python3', '-B', '-c', code, blas_path[1]])
        else:
            raise AuditError('BLAS version probe not available for this implementation; record a dependency gap')
        return src, exe, record

    def preflight(self):
        for a, b in [('a70dd6fd', 'e3034da1'), ('e3034da1', self.tip)]:
            self.git('merge-base', '--is-ancestor', a, b)
        require(self.git('rev-parse', 'a70dd6fd^1') == REVISIONS[0], '#495 parent mismatch')
        fixtures = []
        for revision in REVISIONS:
            require(self.git('rev-parse', revision + '^{commit}') == revision, 'revision missing')
            fixture = self.git('show', revision + ':' + FIXTURE)
            require("'outline-only', None, True, family='fvm'" in fixture, 'original baseline missing')
            for token in ['FVM_ELASTIC_EXIT', 'Ritz + Jacobi', 'KSPSolve']:
                require(token in self.git('show', revision + ':' + ELASTIC), f'required symbol missing: {token}')
            fixtures.append(digest((fixture + '\n').encode()))
        require(len(set(fixtures)) == 1, 'original fixtures differ')
        self.e['fixture_hash'] = fixtures[0]
        self.e['upstream'] = dict(ancestor_checks=True,
            pr495_changed_files=self.git('diff-tree', '--no-commit-id', '--name-only', '-r', 'a70dd6fd').splitlines(),
            later_numerical_diff=self.git('diff', 'a70dd6fd', self.tip, '--', ELASTIC),
            later_cli_diff=self.git('diff', '--stat', 'a70dd6fd', self.tip, '--',
                                   'apps/chipcae-solve/src/main.cpp', 'apps/chipcae-solve/src/fvm_pipeline.cpp'))

    def external_reference(self):
        executable = self.env.get('CHIPCAE_REGION_UNION_MAIN_EXECUTABLE')
        snapshot = self.env.get('CHIPCAE_REGION_UNION_CONVEX_REFERENCE')
        base = self.env.get('CHIPCAE_REGION_UNION_COMPARISON_BASE')
        if executable is None and snapshot is None:
            return None
        require(base and re.fullmatch('[0-9a-f]{40}', base), 'specified reference needs full comparison_base')
        require(self.git('rev-parse', base + '^{commit}') == base, 'unknown comparison_base')
        result = dict(comparison_base=base)
        if snapshot is not None:
            p = Path(snapshot)
            require(p.is_file(), 'specified snapshot missing; no fallback')
            data = json.loads(p.read_text())
            require(data['base'] == base, 'snapshot comparison_base mismatch; no fallback')
            require(all(k in data['cases'] for k in ('fvm-no-region', 'fvm-outline-only')), 'snapshot missing mandatory cases')
            result['snapshot'] = self.artifact(p, 'reference.snapshot')
        if executable is not None:
            p = Path(executable).resolve()
            require(p.is_file() and os.access(p, os.X_OK), 'specified executable unusable; no fallback')
            # A separately configured tree must attest the executable's commit.
            cache = next((parent / 'CMakeCache.txt' for parent in p.parents
                          if (parent / 'CMakeCache.txt').is_file()), None)
            require(cache, 'specified executable lacks separate build provenance')
            source = re.search(r'^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$', cache.read_text(), re.M)
            require(source, 'reference cache lacks source provenance')
            actual = quick(['git', '-C', source[1], 'rev-parse', 'HEAD'])
            require(actual == base, 'reference source HEAD differs from comparison_base')
            require(quick([str(p), '--help']) is not None, 'reference unusable')
            result.update(kind='configured independent executable', executable_hash=digest(p.read_bytes()),
                          provenance_validated=True, separate_build=True)
        else:
            result.update(kind='configured frozen snapshot', provenance_validated=True, separate_build=True)
        return result

    def stages(self, run, stdout, stderr, case, snapshot=False):
        records = []
        sections = {}
        for stage, label in [('first', 'baseline'), ('repeat', 'repeat'), ('third', 'third'), ('reference', 'main')]:
            name = case + '-' + label + '-fvm'
            command = next((line[8:] for line in stdout.splitlines()
                            if line.startswith('COMMAND ') and '/' + name + '/case.json' in line), None)
            match = re.search(re.escape(name) + r': exit=(-?\d+)\n', stdout)
            code = int(match[1]) if match else None
            if command:
                parts = shlex.split(command)
                fixture_root = Path(parts[parts.index('--case')+1]).parent.parent
                self.aliases[str(fixture_root)] = '$fixture.' + run.name
            start = stdout.find('COMMAND ' + command) if command else -1
            following = stdout.find('COMMAND ', start + 8) if start >= 0 else -1
            section = stdout[start:following if following >= 0 else len(stdout)] if start >= 0 else ''
            sections[stage] = section
            folder = run / 'region-piece-union-evidence' / name
            readback = '"family": "fvm"' in section
            # exact_convex prints two success lines only after its unchanged assertions.
            exact = 'fvm summary bits and mesh_sha256 unchanged' in section
            reached = stage != 'first' and readback
            failure = '\n'.join(line for line in section.splitlines()
                                if any(k in line for k in ('KSP failure', 'SOLVER_NOT_CONVERGED', 'FAIL ', 'AssertionError', 'TimeoutExpired')))
            record = dict(stage=stage, name=name, launched=command is not None, exited=code is not None,
                          solver_exit_code=code, read_back_reached=readback,
                          exact_convex_reached=reached, comparison_outcome=('pass' if exact else 'fail') if reached else 'not_reached',
                          compares_to='first' if stage in ('repeat', 'third') else 'independent reference',
                          command=shlex.split(command) if command else None,
                          originating_failure=failure or None)
            if folder.is_dir():
                inputs = {n: json.loads((folder / (n + '.json')).read_text())
                          for n in ('case', 'stack', 'materials', 'profile')}
                record['inputs'] = inputs
                record['input_hashes'] = {n: digest(canonical(v)) for n, v in inputs.items()}
                record['raw_input_hashes'] = {n: digest((folder / (n + '.json')).read_bytes()) for n in inputs}
                record['solver_stdout'] = self.artifact(folder / 'stdout.txt', name + '.' + run.name + '.stdout')
                record['solver_stderr'] = self.artifact(folder / 'stderr.txt', name + '.' + run.name + '.stderr')
                record['solver_failure_class'] = ('timeout' if 'TimeoutExpired' in section + stderr else
                    'numerical_nonconvergence' if 'KSP failure' in (folder / 'stderr.txt').read_text() else
                    'nonfinite' if re.search(r'\b(?:nan|inf)\b', (folder / 'stderr.txt').read_text(), re.I) else
                    'none' if code == 0 else 'other_failure')
                record['solver_excerpt'] = '\n'.join(line for line in (folder / 'stderr.txt').read_text().splitlines()
                                                    if 'KSP failure' in line or 'SOLVER_NOT_CONVERGED' in line)
            records.append(record)
        if snapshot and records[2]['comparison_outcome'] == 'pass':
            # The archived driver compares the snapshot after the third/first gate.
            reference = records[3]
            successes = sections['third'].count('fvm summary bits and mesh_sha256 unchanged')
            reference.update(comparison_source='frozen_snapshot', read_back_reached=True,
                exact_convex_reached=True, comparison_outcome='pass' if successes >= 2 else 'fail')
        # The first-v-reference comparison happens only after the reference run.
        records[0]['exact_convex_reached'] = records[3]['exact_convex_reached']
        records[0]['comparison_outcome'] = records[3]['comparison_outcome']
        origin = next((r['originating_failure'] for r in records if r['originating_failure']), None)
        for record in records:
            if not record['launched']:
                record['originating_failure'] = origin
        return records

    def sanitize(self, value):
        if isinstance(value, str):
            for raw, logical in sorted(self.aliases.items(), key=lambda item: -len(item[0])):
                value = value.replace(raw, logical)
            value = re.sub(r'/tmp/region-piece-union-[^/\s\'\"]+', '$fixture-temp', value)
            value = re.sub(r'0x[0-9a-f]+', '<address>', value)
            # PATH and linked-library locations are local inventory, represented by names publicly.
            value = re.sub(r'(?<![A-Za-z0-9_$.-])/(?:[A-Za-z0-9_.+@~-]+/)*[A-Za-z0-9_.+@~-]+',
                           lambda m: '$host/' + Path(m[0]).name, value)
            return value
        if isinstance(value, dict):
            return {k: self.sanitize(v) for k, v in value.items()}
        if isinstance(value, list):
            return [self.sanitize(v) for v in value]
        return value

    def collect(self):
        try:
            self.preflight()
            explicit = self.external_reference()
            self.discover()
            for index, revision in enumerate(REVISIONS):
                base = (explicit or {}).get('comparison_base')
                event = self.env.get('PR_BASE_SHA') or self.env.get('PUSH_BEFORE_SHA')
                if not base:
                    base = self.git('rev-parse', event + '^{commit}') if event and set(event) != {'0'} else self.git('rev-parse', revision + '^1')
                if explicit:
                    reference = dict(explicit)
                    refexe = Path(self.env['CHIPCAE_REGION_UNION_MAIN_EXECUTABLE']) if self.env.get('CHIPCAE_REGION_UNION_MAIN_EXECUTABLE') else None
                else:
                    _, refexe, refbuild = self.build(base, f'r{index}.reference')
                    reference = dict(kind='box event-base replay' if event and set(event) != {'0'} else 'box first-parent replay',
                                     comparison_base=base, build_id=refbuild['id'],
                                     provenance_validated=True, separate_build=True,
                                     executable_hash=refbuild['executable_hash'])
                src, exe, targetbuild = self.build(revision, f'r{index}.target')
                target = dict(revision=revision, first_parent=self.git('rev-parse', revision + '^1'),
                              reference=reference, build_id=targetbuild['id'], cases={})
                self.e['targets'].append(target)
                run = self.out / f'r{index}.original'
                run.mkdir()
                command = ['python3', '-B', str(src / FIXTURE), str(exe), self.mpi, str(src),
                           '--fvm-baselines-only', '--baseline-output', str(run / 'baselines.json'),
                           '--comparison-base', base]
                if refexe:
                    command += ['--main-executable', str(refexe)]
                if self.env.get('CHIPCAE_REGION_UNION_CONVEX_REFERENCE'):
                    command += ['--convex-reference', self.env['CHIPCAE_REGION_UNION_CONVEX_REFERENCE']]
                result, stdout, stderr = self.run(f'r{index}.original', command)
                target['driver_exit_code'] = result['exit_code']
                for case in ('no-region', 'outline-only'):
                    target['cases'][case] = self.stages(run, stdout, stderr, case, snapshot=refexe is None)
                baseline = run / 'baselines.json'
                target['original_baselines'] = json.loads(baseline.read_text()) if baseline.exists() else None
                target['diagnostic'] = self.diagnose(index, target, src, exe, run)
            self.e['completeness'] = 'complete' if not self.e['gaps'] else 'incomplete'
        except (AuditError, OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
            self.e['gaps'].append(str(error))
        finally:
            self.e['resource_blocked'] = self.blocked
            self.e['collector_sha256'] = digest(Path(__file__).read_bytes())
            save(self.out / 'evidence.local.json', self.e)
            save(self.out / 'evidence.json', self.sanitize(self.e))
        if self.e['completeness'] != 'complete':
            print('INCOMPLETE: ' + '; '.join(self.e['gaps']), file=sys.stderr)
            return 1
        verify(self.sanitize(self.e))
        return 0

# This program runs in the debugger, not in the inferior. It only reads memory;
# no inferior calls, assignments, injected libraries or changed solver options.
GDB_OBSERVER = r'''
import gdb, json, struct
out = __OUTPUT__
gdb.execute('add-symbol-file ' + __TYPES__ + ' 0', to_string=True)
state = dict(rounds=[], projections=[], copies=[], pc_calls=[], errors=[])
active = None
pc_stack = []

def pointer(value, typename):
    return gdb.Value(int(value)).cast(gdb.lookup_type(typename).pointer()).dereference()

def arg(index):
    return int(gdb.parse_and_eval(['$rdi', '$rsi', '$rdx', '$rcx'][index]))

def text_field(obj, name):
    p = obj['hdr'][name]
    return p.string() if int(p) else ''

def array(address, count, code):
    size = struct.calcsize(code)
    return list(struct.unpack('<' + str(count) + code,
        gdb.selected_inferior().read_memory(int(address), count * size).tobytes())) if count else []

def vec(address):
    v = pointer(address, '_p_Vec')
    n = int(v['map'].dereference()['n'])
    if text_field(v, 'type_name') not in ('seq', 'mpi'):
        raise RuntimeError('unsupported vector storage')
    data = pointer(v['data'], 'Vec_Seq')
    return array(data['array'], n, 'd')

def stack():
    f, names = gdb.newest_frame(), []
    while f and len(names) < 25:
        names.append(f.name() or '?')
        f = f.older()
    return names

class Return(gdb.FinishBreakpoint):
    def __init__(self, callback):
        super().__init__(gdb.newest_frame(), internal=True)
        self.callback = callback
    def stop(self):
        try:
            self.callback()
        except Exception as error:
            state['errors'].append(str(error))
        return False
    def out_of_scope(self):
        state['errors'].append('observed call did not return normally')

class Observe(gdb.Breakpoint):
    def __init__(self, name, callback):
        super().__init__('*' + name, internal=True)
        self.callback = callback
    def stop(self):
        try:
            self.callback()
        except Exception as error:
            state['errors'].append(str(error))
        return False

def copy():
    if active is None:
        state['copies'].append(dict(source=arg(0), destination=arg(1), values=vec(arg(0))))

def project():
    space, vector = arg(0), arg(1)
    if active is not None:
        return
    ns = pointer(space, '_p_MatNullSpace')
    modes = [vec(ns['vecs'][i]) for i in range(int(ns['n']))]
    entry = dict(vector=vector, before=vec(vector), modes=modes)
    def returned():
        entry['after'] = vec(vector)
        state['projections'].append(entry)
        if state['rounds'] and vector == state['rounds'][-1]['x_address']:
            state['rounds'][-1]['x_after_rigid_removal'] = entry['after']
    Return(returned)

def vector_values(v, code, width=1):
    start, finish = v['_M_impl']['_M_start'], v['_M_impl']['_M_finish']
    return array(start, (int(finish)-int(start))//struct.calcsize(code), code)

def coarse_data(pc):
    address = array(pc['data'], 1, 'Q')[0]  # PC_Shell begins with its context pointer.
    context = pointer(address, 'ObserverCorrection')
    space = context['space'].dereference()
    result = dict(terms=int(space['terms']), columns=int(space['columns']),
        group=vector_values(space['group'], 'i'), phi=vector_values(space['phi'], 'd', 27),
        inverse=vector_values(space['inverse'], 'd'), cells=vector_values(context['cells'], 'Q'),
        inner_pc_type=text_field(pointer(context['base'], '_p_PC'), 'type_name'))
    if any(f.name == 'deflated' for f in space.type.fields()):
        result.update(deflated=bool(space['deflated']), discarded=int(space['discarded']),
            basis=vector_values(space['basis'], 'd', 3), eigenvalues=vector_values(space['eigenvalues'], 'd'))
    else:
        result['deflated'] = False
    return result

def solve():
    global active
    ksp, rhs, solution = arg(0), arg(1), arg(2)
    k = pointer(ksp, '_p_KSP')
    if text_field(k, 'prefix') != 'fvm_elastic_':
        return
    pc = pointer(k['pc'], '_p_PC')
    mat = pointer(pc['mat'], '_p_Mat')
    if text_field(mat, 'type_name') != 'seqaij':
        raise RuntimeError('observer supports rank-one seqaij only')
    if 'coarse' not in state:
        state['coarse'] = coarse_data(pc)
    n = int(mat['rmap'].dereference()['n'])
    a = pointer(mat['data'], 'Mat_SeqAIJ')
    nnz = int(a['nz'])
    if 'matrix' not in state:
        state['matrix'] = dict(n=n, i=array(a['i'], n+1, 'i'),
                               j=array(a['j'], nnz, 'i'), a=array(a['a'], nnz, 'd'))
    physical = next((v['values'] for v in state['copies'] if v['source'] == rhs), None)
    modes = next((v['modes'] for v in reversed(state['projections']) if v['vector'] == rhs), None)
    before = next((v['before'] for v in state['projections'] if v['vector'] == rhs), None)
    if physical != before:
        raise RuntimeError('physical load copy does not match RHS before projection')
    if physical is None or modes is None:
        raise RuntimeError('physical load or rigid modes not observed')
    r = dict(round_id=len(state['rounds'])+1, ksp_address=ksp, x_address=solution,
             b_phys=physical, b_projected=vec(rhs), modes=modes, x_start=vec(solution),
             round_start_threshold=float(k['abstol']), budget_before=int(k['max_it']),
             rtol=float(k['rtol']), ksp_type=text_field(k,'type_name'),
             pc_type=text_field(pc,'type_name'), pc_side=int(k['pc_side']), trajectory=[])
    state['rounds'].append(r)
    active = r
    def returned():
        global active
        after = pointer(ksp, '_p_KSP')
        r.update(iterations=int(after['its']), reason=int(after['reason']),
                 krylov_residual_norm=float(after['rnorm']), x_end_before_rigid=vec(solution))
        active = None
    Return(returned)

def monitor():
    if active is not None and arg(0) == active['ksp_address']:
        k = pointer(arg(0), '_p_KSP')
        active['trajectory'].append(dict(local_iteration=arg(1),
                                         x=vec(k['vec_sol']),
                                         krylov_norm=float(gdb.parse_and_eval('$xmm0.v2_double[0]'))))

def pc_apply():
    if active is None:
        return
    pc, residual, correction = arg(0), arg(1), arg(2)
    obj = pointer(pc, '_p_PC')
    ident = len(state['pc_calls'])+1
    entry = dict(call_id=ident, pc_address=pc, pc_type=text_field(obj, 'type_name'),
                 parent_call=pc_stack[-1] if pc_stack else None,
                 round_id=active['round_id'], local_iteration=int(pointer(active['ksp_address'], '_p_KSP')['its']),
                 stack=stack(), r=vec(residual), returned=False)
    state['pc_calls'].append(entry)
    pc_stack.append(ident)
    def returned():
        if pc_stack.pop() != ident:
            raise RuntimeError('PCApply nesting mismatch')
        entry.update(z=vec(correction), returned=True)
    Return(returned)

Observe('VecCopy', copy)
Observe('MatNullSpaceRemove', project)
Observe('KSPSolve', solve)
Observe('KSPMonitor', monitor)
Observe('PCApply', pc_apply)
def finished(event):
    state['inferior_exit_code'] = getattr(event, 'exit_code', None)
    with open(out, 'w') as f:
        json.dump(state, f, allow_nan=False)
gdb.events.exited.connect(finished)
gdb.execute('continue')
'''


def diagnose(self, index, target, src, exe, original):
    import importlib.util
    source = original / 'region-piece-union-evidence/outline-only-baseline-fvm'
    require(source.is_dir(), 'original outline input was not saved')
    diag = self.out / f'r{index}.diagnostic'
    diag.mkdir()
    for name in ('case', 'stack', 'materials', 'profile'):
        shutil.copyfile(source / (name + '.json'), diag / (name + '.json'))
    spec = importlib.util.spec_from_file_location('original_fixture', src / FIXTURE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    timeout = module.region_union_run_timeout('outline-only-baseline-fvm')
    env = dict(self.env, PETSC_OPTIONS=DIAGNOSTIC,
               OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1')
    command = [str(exe), '--case', str(diag / 'case.json'), '--profile', str(diag / 'profile.json'),
               '--out', str(diag / 'out')]
    result, stdout, stderr = self.run(f'r{index}.monitor', command, env, timeout)
    lines = [line for line in (stdout + stderr).splitlines() if any(token in line for token in
             ('FVM_ELASTIC_COARSE', 'FVM_ELASTIC_EXIT', 'KSP failure', 'SOLVER_NOT_CONVERGED'))]
    diagnostic = dict(command_id=result['id'], excerpt=lines, rounds=[], pc_calls=[],
                      input_hashes={n: digest(canonical(json.loads((diag / (n + '.json')).read_text())))
                                    for n in ('case', 'stack', 'materials', 'profile')},
                      timeout_seconds=timeout, options=DIAGNOSTIC,
                      monitor_exit_code=result['exit_code'], observer=None)
    original_code = target['cases']['outline-only'][0]['solver_exit_code']
    original_error = (source / 'stderr.txt').read_text()
    failure = re.search(r'Krylov residual=(\S+) KSP failure reason=(-?\d+) iterations=(\d+) physical residual=(\S+)', original_error)
    diagnostic['unmonitored_failure'] = (dict(krylov_residual_rounded=failure[1], reason=int(failure[2]),
        iterations=int(failure[3]), physical_residual_rounded=failure[4]) if failure else None)
    diagnostic['alignment'] = dict(original_exit=original_code, monitor_exit=result['exit_code'],
                                   same_exit=original_code == result['exit_code'])
    diagnostic['configuration_observed'] = dict(cg='type: cg' in stdout,
        left='left preconditioning' in stdout.lower(), shell='Ritz + Jacobi' in stdout,
        inner_jacobi='pc=jacobi' in '\n'.join(lines))
    gdb = os.environ.get('GDB') or shutil.which('gdb')
    if not gdb:
        self.e['gaps'].append(f'{target["revision"]}: debugger unavailable: physical and PC vectors unobserved')
        return diagnostic
    # Load debug types from installed PETSc headers into the debugger only.
    types = self.out / f'observer-types-{index}.cpp'
    types.write_text('#include <petsc/private/kspimpl.h>\n#include <petsc/private/pcimpl.h>\n'
                     '#include <petsc/private/vecimpl.h>\n'
                     '#include <' + str(self.petsc.parent / 'src/src/vec/vec/impls/dvecimpl.h') + '>\n'
                     '#include <' + str(self.petsc.parent / 'src/src/mat/impls/aij/seq/aij.h') + '>\n'
                     '_p_KSP *observer_ksp; _p_PC *observer_pc; _p_Vec *observer_vec;\n'
                     'Vec_Seq *observer_seq; Mat_SeqAIJ *observer_aij; _p_MatNullSpace *observer_ns;\n')
    elastic_source = (src / ELASTIC).read_text()
    ritz_fields = elastic_source.split('struct RitzSpace {', 1)[1].split('std::vector<double> solve', 1)[0]
    correction_fields = elastic_source.split('struct CoarseCorrection {', 1)[1].split('std::vector<double> coefficients', 1)[0]
    with types.open('a') as f:
        f.write('#include <array>\n#include <vector>\nusing V=std::array<double,3>;\n'
                'struct ObserverVecHandle {Vec value;};\nstruct ObserverRitz {' + ritz_fields + '};\n'
                'struct ObserverCorrection {' + correction_fields.replace('RitzSpace', 'ObserverRitz').replace('VecHandle', 'ObserverVecHandle')
                + '};\nObserverCorrection *observer_correction;\n')
    obj = self.out / f'observer-types-{index}.o'
    if not obj.exists():
        self.run(f'r{index}.observer.types', [self.e['builds'][-1]['compiler']['CMAKE_CXX_COMPILER'],
            '-I' + str(Path(self.mpi).parents[1] / 'include'), '-g', '-O0',
            '-fno-eliminate-unused-debug-types', '-I' + str(self.petsc / 'include'),
            '-c', str(types), '-o', str(obj)])
        require(obj.is_file(), 'debugger type compilation failed')
    raw = diag / 'observer.json'
    script = diag / 'observer.py'
    script.write_text(GDB_OBSERVER.replace('__OUTPUT__', repr(str(raw))).replace('__TYPES__', repr(str(obj))))
    observed_command = [gdb, '-q', '-nx', '-batch', '-ex', 'set pagination off',
        '-ex', 'set debuginfod enabled off', '-ex', 'unset environment PYTHONHOME',
        '-ex', ('set environment LD_LIBRARY_PATH ' + os.environ['LD_LIBRARY_PATH'])
               if os.environ.get('LD_LIBRARY_PATH') else 'unset environment LD_LIBRARY_PATH',
        '-ex', 'start', '-ex', 'source ' + str(script), '--args', *command[:-1], str(diag / 'observed-out')]
    observed, obsout, obserr = self.run(f'r{index}.observer', observed_command, env, timeout)
    diagnostic['observer'] = dict(command_id=observed['id'], debugger_exit_code=observed['exit_code'],
                                 version=quick([gdb, '--version']).splitlines()[0])
    if not raw.is_file():
        self.e['gaps'].append(f'{target["revision"]}: debugger produced no observation; see raw debugger logs')
        return diagnostic
    data = json.loads(raw.read_text())
    diagnostic['observer']['artifact'] = self.artifact(raw, f'r{index}.observer.raw')
    diagnostic['observer']['errors'] = data['errors']
    if data['errors'] or not data['rounds']:
        self.e['gaps'].append(f'{target["revision"]}: incomplete debugger observation: {data["errors"][:3]}')
        return diagnostic
    analyze_observations(self, diagnostic, data, stdout + stderr, obsout + obserr, original, target)
    diagnostic['original_success_counters'] = dict(iterations=None, reason=None,
        reason_unavailable='The unchanged successful driver/manifest does not expose KSP counters; only failure counters and available output bits can be aligned.')
    diagnostic['output_bit_checks'] = []
    if original_code == 0:
        first = json.loads((original / 'baselines.json').read_text())['cases']['fvm-outline-only']
        output = io.StringIO()
        for label, folder, code in [('monitor', diag / 'out', result['exit_code']),
                                    ('observer', diag / 'observed-out', data['inferior_exit_code'])]:
            if code != 0:
                diagnostic['output_bit_checks'].append(dict(run=label, outcome='not_reached'))
                continue
            try:
                with contextlib.redirect_stdout(output):
                    snapshot = module.read_output(folder, 'fvm', require_cut=True, region_bodies=False,
                                                  mechanical=True)[3]
                    module.exact_convex(snapshot, first)
                fields = ('inputs', 'family', 'mechanical', 'summary_bits', 'mesh_sha256', 'cell_bits')
                diagnostic['output_bit_checks'].append(dict(run=label, outcome='pass',
                    exact_fields=list(fields), snapshot_sha256=digest(canonical({k: snapshot[k] for k in fields}))))
            except (AssertionError, OSError, KeyError, ValueError) as error:
                diagnostic['output_bit_checks'].append(dict(run=label, outcome='fail', message=str(error)))
                self.e['gaps'].append(f'{target["revision"]}: {label} output disagrees with original')
        bits_log = diag / 'bit-checks.txt'
        bits_log.write_text(output.getvalue())
        diagnostic['bit_check_log'] = self.artifact(bits_log, f'r{index}.diagnostic.bit-checks')
    return diagnostic


Collector.diagnose = diagnose


def close(a, b, rel=5e-12, absolute=1e-25):
    return math.isfinite(a) and math.isfinite(b) and math.isclose(a, b, rel_tol=rel, abs_tol=absolute)


def analyze_observations(self, diagnostic, data, monitor_log, observed_log, original, target):
    import numpy as np
    from scipy.sparse import csr_matrix
    m = data['matrix']
    a = csr_matrix((m['a'], m['j'], m['i']), shape=(m['n'], m['n']))
    norm = lambda v: float(np.linalg.norm(v))
    anorm = float(abs(a).sum(axis=1).max())
    frobenius = norm(a.data)
    bphys = np.array(data['rounds'][0]['b_phys'])
    bnorm = norm(bphys)
    modes = np.array(data['rounds'][0]['modes']).T
    diagnostic['matrix'] = dict(dimensions=list(a.shape), nonzeros=a.nnz,
        infinity_norm=anorm, frobenius_norm=frobenius,
        diagonal_min=float(a.diagonal().min()), diagonal_max=float(a.diagonal().max()),
        symmetry_defect_frobenius=norm((a-a.T).data), rigid_mode_count=modes.shape[1],
        right_nullspace_defects=[norm(a @ mode) for mode in modes.T],
        left_nullspace_defects=[norm(a.T @ mode) for mode in modes.T],
        load_compatibility=[float(mode @ bphys) for mode in modes.T],
        normalized_right_defects=[norm(a @ mode)/frobenius if frobenius else None for mode in modes.T],
        normalized_left_defects=[norm(a.T @ mode)/frobenius if frobenius else None for mode in modes.T],
        physical_load_norm=bnorm, projected_load_norm=norm(data['rounds'][0]['b_projected']),
        matrix_sha256=digest(canonical(m)), rigid_modes_sha256=digest(canonical(modes.tolist())),
        physical_load_sha256=digest(canonical(bphys.tolist())),
        positive_definiteness='not established by symmetry or individual PC products')
    coarse = data['coarse']
    columns = coarse['columns']
    cells = np.array(coarse['cells'], dtype=int)
    if coarse['deflated']:
        z = np.array(coarse['basis']).reshape((-1, columns, 3))[cells].transpose(0, 2, 1).reshape((-1, columns))
    else:
        phi = np.array(coarse['phi']).reshape((-1, 27))
        z = np.zeros((m['n'], columns))
        for local, cell in enumerate(cells):
            for component in range(3):
                first = 3*coarse['terms']*coarse['group'][cell] + component*coarse['terms']
                z[3*local+component, first:first+coarse['terms']] = phi[cell, :coarse['terms']]
    operator = z.T @ (a @ z)
    scale = np.sqrt(np.abs(operator.diagonal()))
    require(np.all(scale > 0), 'zero diagonal in observed coarse operator')
    normalized = operator / scale[:, None] / scale[None, :]
    singular = np.linalg.svd(normalized, compute_uv=False)
    retained = singular[singular > singular[0]*1e-13]
    removed = singular[singular <= singular[0]*1e-13]
    smallest = float(retained[-1]) if retained.size else None
    largest_removed = float(removed[0]) if removed.size else None
    diagnostic['coarse'] = dict(columns=columns, deflated=coarse['deflated'],
        inner_pc_type=coarse['inner_pc_type'], normalized_operator_singular_values=singular.tolist(),
        independently_measured_rank=int(retained.size), rank_relative_cutoff=1e-13,
        smallest_retained=smallest, largest_removed=largest_removed,
        spectral_gap=smallest/largest_removed if smallest and largest_removed else None,
        spectral_gap_status='defined' if smallest and largest_removed else 'no removed singular value; ratio undefined',
        retained_product_eigenvalues=coarse.get('eigenvalues'),
        product_discarded=coarse.get('discarded'),
        product_spectral_log=[line for line in diagnostic['excerpt'] if 'spectral ' in line],
        note='Independent SVD of the observed column-scaled coarse operator; historical product rank is not inferred from isolated products.')
    diagnostic['matrix']['load_compatibility_ratios'] = [abs(float(mode@bphys))/bnorm if bnorm else None for mode in modes.T]
    diagnostic['matrix']['normalized_symmetry_defect'] = norm((a-a.T).data)/frobenius if frobenius else None
    total = 0
    for r in data['rounds']:

        start, end = np.array(r['x_start']), np.array(r.get('x_after_rigid_removal', []))
        require(end.size == bphys.size, 'post-rigid-removal solution not observed')
        count = r['iterations']
        total += count
        physical = norm(a @ end - bphys)
        threshold = max(1e-30, 1e-12*bnorm, 8*EPS*anorm*norm(end))
        end_threshold = max(1e-30, 1e-12*bnorm, 4*EPS*anorm*norm(start))
        passed = r['reason'] > 0 and math.isfinite(physical) and math.isfinite(norm(end)) and physical <= threshold
        diagnostic['rounds'].append(dict(round_id=r['round_id'], iterations=count,
            cumulative_iterations=total, budget_before=r['budget_before'], reason=r['reason'],
            round_start_threshold=r['round_start_threshold'], recomputed_start_threshold=end_threshold,
            physical_threshold=threshold, physical_residual=physical, solution_norm=norm(end),
            start_solution_norm=norm(start), b_phys_norm=bnorm, matrix_infinity_norm=anorm,
            krylov_residual_norm=r['krylov_residual_norm'],
            projected_rhs_true_residual=norm(a@end-np.array(r['b_projected'])),
            physical_gate_pass=passed, ksp_type=r['ksp_type'], pc_side=r['pc_side'], pc_type=r['pc_type'],
            x_start_sha256=digest(canonical(r['x_start'])), x_end_sha256=digest(canonical(end.tolist())),
            trajectory=[dict(local_iteration=it['local_iteration'],
                cumulative_iteration=total-count+it['local_iteration'],
                physical_residual=norm(a@np.array(it['x'])-bphys), solution_norm=norm(it['x']),
                krylov_norm=it['krylov_norm'],
                projected_rhs_true_residual=norm(a@np.array(it['x'])-np.array(r['b_projected'])),
                solution_sha256=digest(canonical(it['x']))) for it in r['trajectory']]))
    diagnostic['expected_round_count'] = len(data['rounds'])
    if diagnostic['unmonitored_failure']:
        failure = diagnostic['unmonitored_failure']
        diagnostic['alignment']['unmonitored_reason_iterations_match'] = (failure['reason'] == diagnostic['rounds'][-1]['reason'] and failure['iterations'] == total)
        if not diagnostic['alignment']['unmonitored_reason_iterations_match']:
            self.e['gaps'].append(f'{target["revision"]}: unmonitored reason/iteration disagreement')
    ids = {}
    for call in data['pc_calls']:
        require(call['returned'], 'incomplete PCApply call pair')
        r, z = np.array(call['r']), np.array(call['z'])
        address = call['pc_address']
        ids.setdefault(address, 'pc' + str(len(ids)+1))
        diagnostic['pc_calls'].append(dict(call_id=call['call_id'], pc_id=ids[address],
            pc_type=call['pc_type'], parent_call=call['parent_call'], returned=True,
            cumulative_iteration=(0 if call['round_id'] == 1 else diagnostic['rounds'][call['round_id']-2]['cumulative_iterations'])+call['local_iteration'],
            stack=call['stack'], round_id=call['round_id'], local_iteration=call['local_iteration'],
            r_norm=norm(r), z_norm=norm(z), r_dot_z=float(r@z), corrected_residual_norm=norm(r-a@z),
            correction_ratio=norm(r-a@z)/norm(r) if norm(r) else None,
            r_sha256=digest(canonical(call['r'])), z_sha256=digest(canonical(call['z']))))
    diagnostic['pc_pair_count'] = len(diagnostic['pc_calls'])
    exits = re.findall(r'FVM_ELASTIC_EXIT rtol=(\S+) residual=(\S+) attainable=(\S+) refinements=(\d+) iterations=(\d+) pc=(\S+) verdict=(\S+)', monitor_log)
    observed_exits = re.findall(r'FVM_ELASTIC_EXIT rtol=(\S+) residual=(\S+) attainable=(\S+) refinements=(\d+) iterations=(\d+) pc=(\S+) verdict=(\S+)', observed_log)
    diagnostic['monitor_exit_record'] = list(exits[-1]) if exits else None
    diagnostic['observer_exit_record'] = list(observed_exits[-1]) if observed_exits else None
    if not exits or not observed_exits or exits[-1] != observed_exits[-1]:
        self.e['gaps'].append(f'{target["revision"]}: monitored/debugger exit disagreement or missing exit record')
    diagnostic['alignment']['observer_exit'] = data['inferior_exit_code']
    diagnostic['alignment']['same_observer_exit'] = data['inferior_exit_code'] == diagnostic['monitor_exit_code']
    last = diagnostic['rounds'][-1]
    if exits:
        exit_record = exits[-1]
        diagnostic['alignment']['independent_residual_matches'] = close(last['physical_residual'], float(exit_record[1]), rel=5e-6, absolute=1e-18)
        diagnostic['alignment']['independent_threshold_matches'] = close(last['physical_threshold'], float(exit_record[2]))
        diagnostic['alignment']['same_rounds_and_iterations'] = (int(exit_record[3]) == len(data['rounds']) and int(exit_record[4]) == total)
        if not all(diagnostic['alignment'].get(key) for key in ('same_exit', 'same_observer_exit', 'independent_residual_matches', 'independent_threshold_matches', 'same_rounds_and_iterations')):
            self.e['gaps'].append(f'{target["revision"]}: diagnostic alignment incomplete')


def verify(e):
    require(e['schema_version'] == 1, 'unsupported schema')
    require(e['locked_tip'] == LOCKED, 'locked revision changed')
    require(e['completeness'] == 'complete' and not e['gaps'], 'incomplete evidence cannot receive acceptance')
    require(not e['resource_blocked'], 'resource-blocked collection')
    require(e['configuration'] == CONFIG and e['threads'] == THREADS, 'configuration changed')
    require([t['revision'] for t in e['targets']] == REVISIONS, 'target revisions missing, reordered or duplicated')
    artifacts = e['artifacts']
    require(bool(artifacts), 'missing artifact inventory')
    for ident, artifact in artifacts.items():
        require(re.fullmatch('[0-9a-f]{64}', artifact['sha256']) and artifact['bytes'] >= 0,
                f'invalid artifact {ident}')
    commands = {r['id']: r for r in e['commands']}
    require(len(commands) == len(e['commands']), 'duplicate command ID')
    for command in commands.values():
        require(isinstance(command['exit_code'], int), 'missing raw exit code')
        resources = command['resources']
        require(within(resources['preflight']), 'failed resource preflight')
        require(resources['samples'] >= 2 and not resources['breached'] and
                resources['maximum_load'] <= 6 and resources['minimum_mem_available_kib'] >= 4194304
                and resources['peak_tree_rss_kib'] <= 4194304, 'resource evidence incomplete or breached')
        require(resources['artifact'] in artifacts, 'resource artifact missing')
        require(command['stdout'] in artifacts and command['stderr'] in artifacts, 'raw streams missing')
    builds = {b['id']: b for b in e['builds']}
    require(len(builds) == len(e['builds']), 'duplicate build ID')
    compilers = []
    for build in builds.values():
        require(build['fixture_hash'] == e['fixture_hash'], 'original fixture changed')
        require(re.fullmatch('[0-9a-f]{64}', build['executable_hash']), 'executable hash missing')
        require(len(build['blas']) == 1, 'BLAS implementation ambiguous')
        for phase in ('configure', 'build'):
            require(commands[build['id'] + '.' + phase]['exit_code'] == 0, 'build failed')
        compilers.append(build['compiler'])
    require(compilers and all(c == compilers[0] for c in compilers), 'toolchain or flags differ')
    original_inputs = {}
    for index, target in enumerate(e['targets']):
        ref = target['reference']
        require(re.fullmatch('[0-9a-f]{40}', ref['comparison_base']) and set(ref['comparison_base']) != {'0'},
                'invalid reference comparison_base')
        require(ref['provenance_validated'] and ref['separate_build'], 'invalid reference provenance')
        build = builds[target['build_id']]
        require(build['revision'] == target['revision'], 'target build revision mismatch')
        if ref['kind'] == 'box first-parent replay':
            require(ref['comparison_base'] == target['first_parent'], 'reference is not first parent')
        if ref['kind'].startswith('box '):
            reference_build = builds[ref['build_id']]
            require(reference_build['revision'] == ref['comparison_base'], 'reference build base mismatch')
            require(ref['build_id'] != target['build_id'], 'reference reused target build')
            require(ref['executable_hash'] == reference_build['executable_hash'], 'reference executable changed')
        else:
            require(ref['kind'] in ('configured independent executable', 'configured frozen snapshot'), 'unknown reference kind')
        driver = commands[f'r{index}.original']
        require(driver['exit_code'] == target['driver_exit_code'] and not driver['timeout'], 'driver result mismatch')
        for case in ('no-region', 'outline-only'):
            stages = target['cases'][case]
            require([r['stage'] for r in stages] == ['first', 'repeat', 'third', 'reference'], 'missing stages')
            for stage_index, stage in enumerate(stages):
                reached = stage['exact_convex_reached']
                outcome = stage['comparison_outcome']
                require(outcome in ('pass', 'fail', 'not_reached'), 'unknown comparison outcome')
                require((outcome != 'not_reached') == reached, 'comparison reached/outcome contradiction')
                require(not stage['exited'] or stage['launched'], 'exit before launch')
                require(not stage['read_back_reached'] or (stage['exited'] and stage['solver_exit_code'] == 0) or
                        (stage.get('comparison_source') == 'frozen_snapshot' and 'snapshot' in ref), 'readback before success')
                require(not reached or stage['read_back_reached'], 'comparison before readback')
                if stage_index > 0 and not stages[stage_index-1]['read_back_reached']:
                    require(not stage['launched'], 'continuation after failed stage')
                if stage['launched']:
                    require('inputs' in stage and 'input_hashes' in stage, 'launched stage lacks inputs')
                    for name, value in stage['inputs'].items():
                        require(digest(canonical(value)) == stage['input_hashes'][name], 'input hash mismatch')
                    require(stage['input_hashes'] == stages[0]['input_hashes'], 'stage input mismatch')
                    original_inputs.setdefault(case, stage['input_hashes'])
                    require(stage['input_hashes'] == original_inputs[case], 'cross-revision inputs differ')
                    linear = stage['inputs']['case']['solver']['linear']
                    require(linear['preconditioner'] == 'jacobi' and linear['rtol'] == 1e-12
                            and 'max_iter' not in linear, 'frozen solver settings changed')
                    require(stage['inputs']['profile'] == dict(schema='chipcae.run_profile/1.0', backend='cpu', ranks=1, gpus=0), 'profile changed')
                if not stage['launched'] and stage.get('comparison_source') != 'frozen_snapshot':
                    require(stage['originating_failure'], 'unreached stage lacks originating failure')
            if target['driver_exit_code'] == 0:
                require(all(s['comparison_outcome'] == 'pass' for s in stages), 'green driver with incomplete comparison')
        diagnostic = target['diagnostic']
        require(diagnostic['input_hashes'] == original_inputs['outline-only'], 'diagnostic input changed')
        require(diagnostic['options'] == DIAGNOSTIC, 'diagnostic options changed')
        require(diagnostic['observer'] and not diagnostic['observer']['errors'], 'debugger evidence missing')
        if target['cases']['outline-only'][0]['solver_exit_code'] == 0:
            require([r['outcome'] for r in diagnostic['output_bit_checks']] == ['pass', 'pass'], 'diagnostic output-bit alignment missing')
        require(all(diagnostic['alignment'][key] for key in ('same_exit', 'same_observer_exit',
                    'independent_residual_matches', 'independent_threshold_matches', 'same_rounds_and_iterations')),
                'undocumented diagnostic disagreement')
        matrix = diagnostic['matrix']
        require(matrix['dimensions'][0] == matrix['dimensions'][1] > 0 and matrix['nonzeros'] > 0, 'invalid matrix dimensions')
        require(matrix['rigid_mode_count'] == 6 and matrix['physical_load_norm'] > 0, 'physical load or rigid modes missing')
        require(diagnostic['coarse']['inner_pc_type'] == 'jacobi', 'inner preconditioner changed')
        require(all(diagnostic['configuration_observed'].values()), 'monitored KSP configuration incomplete')
        rounds = diagnostic['rounds']
        require(len(rounds) == diagnostic['expected_round_count'] and 1 <= len(rounds) <= 6, 'round missing or duplicated')
        require([r['round_id'] for r in rounds] == list(range(1, len(rounds)+1)), 'round IDs inconsistent')
        previous = 0
        for pos, r in enumerate(rounds):
            require(r['budget_before'] == 500-previous, 'round budget inconsistent')
            require(0 <= r['iterations'] <= r['budget_before'], 'round iterations exceed budget')
            previous += r['iterations']
            require(r['cumulative_iterations'] == previous <= 500, 'cumulative iterations inconsistent')
            threshold = max(1e-30, 1e-12*r['b_phys_norm'], 4*EPS*r['matrix_infinity_norm']*r['start_solution_norm'])
            physical = max(1e-30, 1e-12*r['b_phys_norm'], 8*EPS*r['matrix_infinity_norm']*r['solution_norm'])
            require(close(r['round_start_threshold'], threshold), 'round-start threshold inconsistent')
            require(close(r['physical_threshold'], physical), 'physical threshold inconsistent')
            passed = (r['reason'] > 0 and math.isfinite(r['physical_residual']) and math.isfinite(r['solution_norm'])
                      and r['physical_residual'] <= physical)
            require(r['physical_gate_pass'] == passed, 'physical gate verdict inconsistent')
            require(r['ksp_type'] == 'cg' and r['pc_type'] == 'shell' and r['pc_side'] == 0, 'KSP configuration changed')
            if pos+1 < len(rounds):
                require(r['reason'] > 0 and r['iterations'] > 0 and not passed, 'continuation after terminal round')
            trajectory = r['trajectory']
            require([it['local_iteration'] for it in trajectory] == list(range(r['iterations']+1)), 'iteration trajectory incomplete')
            require(all(it['cumulative_iteration'] == previous-r['iterations']+it['local_iteration'] for it in trajectory), 'trajectory cumulative count inconsistent')
        calls = diagnostic['pc_calls']
        require(calls and len(calls) == diagnostic['pc_pair_count'], 'PC pairs missing')
        require([c['call_id'] for c in calls] == list(range(1,len(calls)+1)), 'PC call IDs inconsistent')
        for c in calls:
            require(c['returned'] and c['pc_type'] in ('shell','jacobi'), 'incomplete/invalid PC pair')
            if c['pc_type'] == 'jacobi':
                require(c['parent_call'] and calls[c['parent_call']-1]['pc_type'] == 'shell', 'inner PC is unpaired')
            else:
                require(c['parent_call'] is None, 'shell misidentified as inner PC')
            require(c['round_id'] in range(1,len(rounds)+1), 'PC round missing')
            before = 0 if c['round_id'] == 1 else rounds[c['round_id']-2]['cumulative_iterations']
            require(c['cumulative_iteration'] == before+c['local_iteration'], 'PC iteration ID inconsistent')
            if c['r_norm'] == 0:
                require(c['correction_ratio'] is None, 'zero-denominator ratio must be undefined')
            else:
                require(close(c['correction_ratio'], c['corrected_residual_norm']/c['r_norm']), 'PC ratio inconsistent')
    print('verified: complete box collection; original gate exit codes retained')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    collect = sub.add_parser('collect')
    collect.add_argument('--tip', required=True)
    collect.add_argument('--out', type=Path, required=True)
    check = sub.add_parser('verify')
    check.add_argument('--input', type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.action == 'collect':
            os.environ.update(THREADS)
            return Collector(args.tip, args.out).collect()
        verify(json.loads(args.input.read_text()))
        return 0
    except (AuditError, OSError, ValueError, KeyError, TypeError, IndexError) as error:
        print('audit rejected: ' + str(error), file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
