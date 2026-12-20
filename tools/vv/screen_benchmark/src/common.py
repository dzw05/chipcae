# SPDX-License-Identifier: Apache-2.0
"""Private benchmark serialization, identity and measured cost utilities."""
import hashlib
import json
import math
import resource
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MISSING = ['signed_method_checker', 'original_tolerances', 'accepted_backend_revision',
           'engineering_tolerances', 'reference_stability']
STAGES = ('mapping', 'interface', 'operator', 'pc_setup', 'solve', 'recovery', 'output')


def encoded(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(',', ':'),
                      allow_nan=False).encode('utf-8')


def identity(value):
    return hashlib.sha256(encoded(value)).hexdigest()


def strict_load(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('duplicate_key')
            result[key] = value
        return result
    def invalid(value):
        raise ValueError('nonfinite')
    return json.loads(raw, object_pairs_hook=pairs, parse_constant=invalid)


def fixture(name):
    return strict_load((ROOT / 'fixtures' / name).read_text(encoding='utf-8'))


def publish(output, name, data):
    path = Path(output) / name
    if Path(name).is_absolute() or '..' in Path(name).parts or path.is_symlink():
        raise ValueError('unsafe_path')
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with path.open('xb') as stream:
            stream.write(data)
    except FileExistsError:
        if path.read_bytes() != data:
            raise ValueError('file_conflict')
    return path


def cost(start, payload, stages=None, exchange=0, failed=False):
    elapsed = time.perf_counter()-start
    rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return dict(wall_s=elapsed, input_bytes=len(encoded(payload)),
                exchange_bytes=exchange, lifetime_peak_rss_bytes=int(rss * (1 if sys.platform == 'darwin' else 1024)),
                rss_scope='complete_process_lifetime', failure_s=elapsed if failed else 0., recovery_s=0.,
                stages_s={s: (stages or {}).get(s, 0.) for s in STAGES})


def rejected(reason):
    return dict(status='REJECTED', allocated_bytes=0, diagnostics=[str(reason)])


def finite(value):
    if isinstance(value, float) and not math.isfinite(value):
        raise ValueError('nonfinite')
    if isinstance(value, dict):
        for item in value.values():
            finite(item)
    if isinstance(value, list):
        for item in value:
            finite(item)


def dimensions(shape, limit=1000000):
    if not shape or any(type(n) is not int or n <= 0 for n in shape) or math.prod(shape) > limit:
        raise ValueError('dimensions')
    return math.prod(shape)
