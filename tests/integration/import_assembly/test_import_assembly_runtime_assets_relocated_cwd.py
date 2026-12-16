"""A packaged importer finds runtime assets independently of its working directory."""
from pathlib import Path
import shutil
import subprocess
import tempfile
from assembly_test_support import Assembly, BUILD, check, require

require('JSONCONS')
require('ECAD')
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp).resolve()
    package = root / 'package'
    case = root / 'case'
    elsewhere = root / 'elsewhere'
    case.mkdir()
    elsewhere.mkdir()
    a = Assembly(case)
    binary = package / 'bin/chipcae-import'
    binary.parent.mkdir(parents=True)
    shutil.copy2(BUILD / 'kernel/chipcae-import', binary)
    shutil.copytree(BUILD / 'import-assets', package / 'share/chipcae')

    # A cwd-based lookup must not accidentally find assets outside the package.
    for directory in (elsewhere, *elsewhere.parents):
        for candidate in (directory / 'import-assets',
                          directory / 'share/chipcae/protocol/errors.yaml',
                          directory / '../share/chipcae/protocol/errors.yaml'):
            assert not candidate.exists(), f'cwd lookup could find runtime assets: {candidate}'

    def run():
        return subprocess.run([str(binary), '--assembly', str(case / 'assembly.json'),
                               '-o', str(a.output), '--report', str(a.report)],
                              cwd=elsewhere, text=True, capture_output=True, timeout=25)

    result = run()
    check(result, 0)
    assert a.output.is_file()
    assert 'runtime assets' not in result.stderr, result.stderr

    a.document['schema'] = 'chipcae.assembly/9'
    a.save()
    result = run()
    check(result, 14)
    assert a.defects()['code'] == 'INPUT_INVALID'
    assert 'json_path' in result.stderr, result.stderr
    assert 'runtime assets' not in result.stderr, result.stderr
