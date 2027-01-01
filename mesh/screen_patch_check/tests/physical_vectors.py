"""Small independent SI vectors; expectations never use checker output."""
import copy
from fractions import Fraction


def vectors():
    base = dict(schema="patch-check/1", domain=[0, 0, 0, 2, 2, 2],
                length_scale_si=1, patches=[],
                blocks=[dict(block_id=0, box=[0, 0, 0, 2, 2, 2],
                             layer="L0", material="M0")],
                cells=[dict(cell_id=0, box=[0, 0, 0, 2, 2, 2], original=0,
                            block_id=0, layer="L0", material="M0", temperature=314)],
                K=[1, 2, 4], a=300, b=[2, 4, 8], faces=[],
                reference=dict(center_temperature=314, cell_balance=0))
    for axis, q in enumerate((-2, -8, -32)):
        for sign in (-1, 1):
            normal = [0, 0, 0]
            normal[axis] = sign
            base["faces"].append(dict(face_id=len(base["faces"]), axis=axis,
                                      plane=0 if sign < 0 else 2,
                                      rectangle=[0, 0, 2, 2], normal=normal,
                                      left=0, right=None, flux=q * sign * 4))
    for check in ("coverage", "linear_field", "face_conservation"):
        yield dict(case_id="physical-" + check, input=copy.deepcopy(base),
                   check_id=check, expected="PASS")
    for fault, check in (("missing_cell", "coverage"), ("overlap", "coverage"),
                         ("temperature", "linear_field"), ("flux", "linear_field"),
                         ("normal", "face_conservation"),
                         ("missing_face", "face_conservation")):
        data = copy.deepcopy(base)
        if fault == "missing_cell":
            data["cells"].clear()
        elif fault == "overlap":
            data["cells"].append(dict(data["cells"][0], cell_id=1))
        elif fault == "temperature":
            data["cells"][0]["temperature"] += 1
        elif fault == "flux":
            data["faces"][0]["flux"] += 1
        elif fault == "normal":
            data["faces"][0]["normal"][0] *= -1
        else:
            data["faces"].pop()
        yield dict(case_id="physical-" + fault, input=data, check_id=check, expected="FAIL")
    for ratio in (2, 4):
        children = []
        for i in range(ratio):
            for j in range(ratio):
                children.append(dict(face_id=len(children),
                                     rectangle=[float(Fraction(2*i, ratio)),
                                                float(Fraction(2*j, ratio)),
                                                float(Fraction(2*(i+1), ratio)),
                                                float(Fraction(2*(j+1), ratio))]))
        for fault in ("valid", "missing", "duplicate", "outside"):
            data = copy.deepcopy(base)
            data["coarse_face"] = dict(rectangle=[0, 0, 2, 2], area=4)
            data["fine_faces"] = copy.deepcopy(children)
            data["reference"]["child_area"] = float(Fraction(4, ratio*ratio))
            if fault == "missing":
                data["fine_faces"].pop()
            elif fault == "duplicate":
                data["fine_faces"].append(copy.deepcopy(children[0]))
            elif fault == "outside":
                data["fine_faces"][0]["rectangle"][0] = -1
            yield dict(case_id=f"physical-area-r{ratio}-{fault}", input=data,
                       check_id="transition_area", expected="PASS" if fault == "valid" else "FAIL")
    import json
    text = json.dumps(base)
    for name, raw in (("duplicate_key", text[:-1] + ',"a":301}'),
                      ("nan", text.replace('"a": 300', '"a": NaN')),
                      ("infinity", text.replace('"a": 300', '"a": Infinity'))):
        yield dict(case_id="physical-input-" + name, input=base, raw_input=raw,
                   check_id="input", expected="INPUT_INVALID")
