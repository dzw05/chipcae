"""Verify legacy source-map success from original records, without running a job.

Command version is the canonical argv digest, never an invented historical label.
This certifies only source-map reuse, never geometric coverage.
"""
import hashlib
import json
from pathlib import Path


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def command_version(argv):
    return 'argv-sha256:' + hashlib.sha256(
        json.dumps(argv, ensure_ascii=False, separators=(',', ':')).encode()).hexdigest()


def verify(run, inventory_run, expected):
    run, inventory_run = Path(run), Path(inventory_run)
    proofs = []

    def load_job(directory):
        candidates = [directory / 'job.json', directory / 'results/job.json']
        jobs = [json.loads(p.read_text()) for p in candidates if p.is_file()]
        if not jobs or any(job != jobs[0] for job in jobs):
            raise ValueError('missing or conflicting job records')
        return jobs[0]

    def checked(directory, name):
        result = directory / 'results'
        entries = {}
        for line in (result / 'SHA256SUMS').read_text().splitlines():
            sha, relative = line.split(None, 1)
            relative = relative.strip().removeprefix('./')
            if relative in entries:
                raise ValueError('duplicate manifest entry')
            entries[relative] = sha
        path = result / name
        actual = digest(path)
        if entries.get(name) != actual:
            raise ValueError('artifact checksum mismatch: ' + name)
        proofs.append(dict(path=str(path), sha256=actual))
        return path

    job, parent = load_job(run), load_job(inventory_run)
    for key in ('card', 'commit'):
        if job.get(key) != expected[key] or parent.get(key) != expected[key]:
            raise ValueError('job identity mismatch: ' + key)
    if job.get('action') != 'cmd' or job.get('args') != expected['command']:
        raise ValueError('command mismatch')
    if command_version(job['args']) != expected['command_version']:
        raise ValueError('command version mismatch')
    stages = json.loads(checked(run, 'stages.json').read_text())
    summary = json.loads(checked(run, 'summary.json').read_text())
    if summary.get('rc') != 0 or any(summary.get(k) != v for k, v in job.items()):
        raise ValueError('unsuccessful or mismatched dispatch summary')
    cmd = stages['cmd']
    if type(cmd.get('rc')) is not int or cmd['rc'] != 0 or cmd.get('argv') != job['args']:
        raise ValueError('command execution unproven')
    source = json.loads(checked(run, 'source-map-summary.json').read_text())
    if source.get('commit') != expected['commit'] or source.get('source_sha256') != expected['layout_sha256']:
        raise ValueError('source identity mismatch')
    checks = json.loads(checked(inventory_run, 'input-sha.json').read_text())
    if len(checks) != 2 or any(c['sha256'] != c['expected'] for c in checks):
        raise ValueError('input validation failed')
    if {c['sha256'] for c in checks} != {expected['layout_sha256'], expected['mapping_sha256']}:
        raise ValueError('input identity mismatch')
    # Bind the referenced inventory to its original sealed result directory.
    inventory_path = Path(source['inventory'])
    if inventory_path.parent.parent.name != inventory_run.name:
        raise ValueError('inventory provenance mismatch')
    inventory_entries = dict((line.split(None, 1)[1].strip().removeprefix('./'), line.split()[0])
                             for line in (inventory_run / 'results/SHA256SUMS').read_text().splitlines())
    if inventory_entries.get('copper-inventory.tsv') != source['inventory_sha256']:
        raise ValueError('inventory checksum mismatch')
    checked(run, 'spr-source-map.jsonl')
    if source.get('matched') != 17781 or source.get('ambiguous') != []:
        raise ValueError('incomplete source map')
    return dict(status='success', action='skip', compile=False, reparse=False,
                step='source-map', identity=expected, coverage_verified=source['coverage_verified'],
                evidence=proofs, note='Legacy records verified; no historical metadata rewritten.')


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument('run', type=Path)
    parser.add_argument('inventory_run', type=Path)
    parser.add_argument('expected', type=Path)
    parser.add_argument('-o', required=True, type=Path)
    args = parser.parse_args()
    result = verify(args.run, args.inventory_run, json.loads(args.expected.read_text()))
    args.o.write_text(json.dumps(result, indent=2) + '\n')
