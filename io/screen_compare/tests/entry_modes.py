"""Configure the actual leaf through both entry modes without changing root CMake.
Run this separately from CTest (it invokes cmake and builds only the tiny adapter).
"""
import argparse
import json
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--repo', required=True, type=Path)
p.add_argument('--output', required=True, type=Path)
a = p.parse_args()
a.output.mkdir(parents=True, exist_ok=True)
repo = a.repo.resolve()
parent = a.output/'parent'
parent.mkdir(exist_ok=True)
(parent/'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.28)\n'
    'project(screen_compare_parent LANGUAGES CXX)\nenable_testing()\n'
    'add_subdirectory("'+str(repo/'io/screen_compare')+'" leaf)\n')
for mode, source in [('standalone', repo/'io/screen_compare'), ('embedded', parent)]:
    build = a.output/mode
    commands = [
        ['cmake', '-S', str(source), '-B', str(build), '-DCMAKE_BUILD_TYPE=Release',
         '-DCHIPCAE_BUILD_TESTS=ON', '-DCHIPCAE_WARNINGS_AS_ERRORS=ON',
         '-DSCREEN_REPO_ROOT='+str(repo)],
        ['cmake', '--build', str(build), '-j2'],
        ['ctest', '--test-dir', str(build), '--show-only=json-v1']]
    for stage, cmd in zip(('configure', 'build', 'discovery'), commands):
        with (a.output/(mode+'-'+stage+'.log')).open('w') as log:
            result = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=False)
        if result.returncode:
            raise SystemExit(f'{mode} {stage} failed: {result.returncode}')
    data = json.loads((a.output/(mode+'-discovery.log')).read_text())
    tests = data['tests']
    if len(tests) != 1 or tests[0]['name'] != 'screen_coupling_compare':
        raise SystemExit(f'{mode}: expected exactly one registered test')
    props = {v['name']:v['value'] for v in tests[0]['properties']}
    if set(props['LABELS']) != {'screen', 'M5', 'numerical'} or props['TIMEOUT'] < 900:
        raise SystemExit(f'{mode}: missing labels or shortened lock window')
    print(f'{mode}: configured and built, one test; TIMEOUT={props["TIMEOUT"]}')
