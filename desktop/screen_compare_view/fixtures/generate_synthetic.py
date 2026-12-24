"""Deterministic small display inputs; expected files are authored separately."""
import json
from pathlib import Path

root = Path(__file__).resolve().parent
base = dict(schema='screen_compare_view/1', left=dict(result_id='r-left', version='7', purpose='baseline', source='synthetic'), right=dict(result_id='r-right', version='8', purpose='candidate', source='synthetic'), dies=[dict(die_id='DieA', block_id=1, layer='L1', material='Si', volume=1.0, power=0.0, sources=[])], layers=['L1'], materials=['Si'], eligible=False)
moving = dict(base, oldPoint='80.0 °C → 70.0 °C (−10.0 °C)', newPeak='80.0 °C → 90.0 °C (+10.0 °C)', neighbor='DieB', qualified=False)
missing = dict(base, readings='70.0 °C', cases=[dict(meshChanged=True, missingSameSide=False, insufficientEvidence=False), dict(meshChanged=False, missingSameSide=True, insufficientEvidence=False), dict(meshChanged=False, missingSameSide=False, insufficientEvidence=True), dict(meshChanged=True, missingSameSide=True, insufficientEvidence=True)], temperatureLimit=None)
shared = dict(base, probe=dict(object_id='DieA', material_side='Si', read_method='cell', coordinate=[1.25,-0.0,3.5], left=dict(result_id='r-left', cell=3), right=dict(result_id='r-right', cell=9)), scale=dict(unit='°C', minimum=20.0, maximum=100.0, source='fixed-user-scale'), baseline='r-left', switchTo='r-other', baselines=['r-left','r-other'], selection=dict(die_id='DieA', probe_id='p1'))
for name, model in [('moving-source',moving),('missing-evidence',missing),('shared-location',shared)]:
    (root / f'compare-{name}.json').write_text(json.dumps(model, ensure_ascii=False, indent=2)+'\n')
