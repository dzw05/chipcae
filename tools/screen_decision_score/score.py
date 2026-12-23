"""Private, standard-library-only decision scoring CLI."""
import argparse
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import time

METRICS = ('mislocation', 'false_drop', 'missed_peak', 'reversal', 'unconfirmed', 'coverage')
VERDICTS = {'better', 'worse', 'same', 'keep', 'drop', 'unknown'}


def load_validate(path, category):
    """Read once and validate before constructing the identity index."""
    def fail(field, message):
        raise ValueError(f'{path}: {field}: {message}')

    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                fail('$.' + key, 'duplicate object key')
            result[key] = value
        return result

    def constant(value):
        fail('$', 'non-finite number ' + value)

    def keys(obj, expected, field):
        if not isinstance(obj, dict):
            fail(field, 'expected object')
        missing = expected - obj.keys()
        extra = obj.keys() - expected
        if missing or extra:
            fail(field, f'missing keys {sorted(missing)}; extra keys {sorted(extra)}')

    def string(value, field):
        if not isinstance(value, str):
            fail(field, 'expected string')
        try:
            value.encode('utf-8')
        except UnicodeError:
            fail(field, 'invalid Unicode string')

    try:
        doc = json.loads(Path(path).read_bytes().decode('utf-8'),
                         object_pairs_hook=pairs, parse_constant=constant)
    except (OSError, UnicodeError, json.JSONDecodeError, RecursionError) as error:
        fail('$', str(error))
    rows_key = 'questions' if category == 'questions' else 'answers'
    keys(doc, {'schema', rows_key}, '$')
    if doc['schema'] != f'pm-score-{category}/1':
        fail('$.schema', 'unexpected schema')
    rows = doc[rows_key]
    if not isinstance(rows, list):
        fail('$.' + rows_key, 'expected array')
    if category == 'questions' and not rows:
        fail('$.questions', 'empty question list')
    expected = ({'qid', 'version', 'case', 'kind'} if category == 'questions' else
                {'qid', 'stage', 'verdict', 'location'} if category == 'report' else
                {'qid', 'verdict', 'location'})
    index = {}
    for i, row in enumerate(rows):
        field = f'$.{rows_key}[{i}]'
        keys(row, expected, field)
        for key, value in row.items():
            if key == 'location' and value is None:
                continue
            string(value, field + '.' + key)
        enums = ({'kind': {'old_hotspot', 'new_peak', 'neighbor'}} if category == 'questions'
                 else {'verdict': VERDICTS | ({'undecidable'} if category == 'reference' else set())})
        if category == 'report':
            enums['stage'] = {'first', 'review'}
        for key, allowed in enums.items():
            if row[key] not in allowed:
                fail(field + '.' + key, 'invalid enum value')
        identity = (row['qid'], row['stage']) if category == 'report' else row['qid']
        if identity in index:
            fail(field + '.qid', 'duplicate identity')
        index[identity] = row
    return index


def score_stage(questions, report, reference, stage):
    counts = dict.fromkeys(METRICS, 0)
    for qid, question in questions.items():
        answer = report.get((qid, stage))
        ref = reference.get(qid)
        verdict = answer['verdict'] if answer else None
        counts['coverage'] += answer is not None and verdict != 'unknown'
        if (ref is None or ref['verdict'] == 'undecidable' or verdict == 'unknown'
                or (answer is None and question['kind'] != 'new_peak')):
            counts['unconfirmed'] += 1
            continue
        counts['missed_peak'] += (question['kind'] == 'new_peak' and ref['verdict'] == 'worse'
                                  and verdict in (None, 'same', 'better'))
        if answer is None:
            continue
        counts['mislocation'] += (ref['location'] is not None and answer['location'] is not None
                                   and ref['location'] != answer['location'])
        counts['false_drop'] += ref['verdict'] == 'keep' and verdict == 'drop'
        counts['reversal'] += (ref['verdict'], verdict) in (('better', 'worse'), ('worse', 'better'))
    n = len(questions)
    return {key: {'num': num, 'den': n, 'ratio': f'{num}/{n}'} for key, num in counts.items()}


def score(questions, report, reference):
    return {'schema': 'pm-score-result/1', 'n_questions': len(questions),
            'stages': {stage: score_stage(questions, report, reference, stage)
                       for stage in ('first', 'review')},
            'out_of_list': sorted({qid for qid, _ in report if qid not in questions},
                                  key=lambda qid: qid.encode('utf-8')),
            'thresholds': 'UNVERIFIED'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('questions', 'report', 'reference', 'out'):
        parser.add_argument('--' + name, required=True)
    args = parser.parse_args()
    start = time.monotonic()
    temporary = None
    try:
        if not (sys.platform.startswith('linux') or sys.platform == 'darwin'):
            raise ValueError('unsupported peak RSS platform: ' + sys.platform)
        try:
            import resource
        except ImportError as error:
            raise ValueError('unsupported peak RSS platform: ' + sys.platform
                             + ' (resource unavailable)') from error
        result = score(*(load_validate(getattr(args, name), name)
                         for name in ('questions', 'report', 'reference')))
        rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        if sys.platform.startswith('linux'):
            rss *= 1024
        result['peak_rss_bytes'] = int(rss)
        result['wall_s'] = time.monotonic() - start
        if rss <= 0 or not math.isfinite(result['wall_s']):
            raise ValueError('invalid resource measurement')
        payload = json.dumps(result, ensure_ascii=False, allow_nan=False, indent=2) + '\n'
        with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8',
                                         dir=Path(args.out).parent, delete=False) as stream:
            temporary = stream.name
            stream.write(payload)
        os.replace(temporary, args.out)
    except (ValueError, OSError, ImportError) as error:
        print(f'score: {error}', file=sys.stderr)
        return 1
    finally:
        if temporary is not None:
            Path(temporary).unlink(missing_ok=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
