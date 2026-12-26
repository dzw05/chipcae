import pathlib
import subprocess
import sys
import tempfile

solver, fixtures = sys.argv[1], pathlib.Path(sys.argv[2])
prefix = ('chipcae.native-input/2 1 1 1 0 1 0 1 0 1 scalar 1 1 1 1 0 0 0 '
          'explicit6 xmin adiabatic xmax adiabatic ymin adiabatic ymax adiabatic '
          'zmin fixed 300 zmax convective 300 2 1 S D 0 0 0 1 1 1 30 '
          '0 1 D 0 0 0 1 1 1 0 ')
tail = 'srcgeom/1 report_points 1 D .2 .2 .2 synthetic-receipt end '
with tempfile.TemporaryDirectory() as directory:
    root = pathlib.Path(directory)
    def run(text, compat, ok, reason=''):
        source, output = root/'input', root/'field'
        source.write_text(text)
        args = [solver, 'solve', str(source), str(output)]
        if compat:
            args.append('--native-compat=srcgeom/1')
        result = subprocess.run(args, capture_output=True, text=True)
        assert (result.returncode == 0) == ok, result.stderr
        assert reason in result.stderr, result.stderr
        return output.read_text() if ok else ''
    run(prefix+tail, False, False, 'trailing data')
    run(prefix+tail, True, True, 'native_compat=srcgeom/1')
    run(prefix, True, True)
    for broken in [tail+tail, tail.replace('end', ''), tail+'extra',
                   tail.replace('srcgeom/1', 'srcgeom/2')]:
        run(prefix+broken, True, False)
    legacy = prefix[:prefix.index('explicit6')]+'legacy 300 300 2 1 S D 0 0 0 1 1 1 30 0 1 D 0 0 0 1 1 1 0'
    run(legacy, True, False, 'requires v2 explicit6')
    run((fixtures/'native-three-cell.input.native').read_text(), True, False,
        'requires v2 explicit6')
