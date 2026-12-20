"""Independent rational synthetic oracle; writes only deterministic public data."""
from fractions import Fraction as F
import json
from pathlib import Path

def vector(lo, hi, q, cell_center):
    v = F(1)
    for a, b in zip(lo, hi):
        v *= b-a
    p = q*v
    return dict(volume=str(v), power=str(p),
                geometric_moment=[str(p*(a+b)/2) for a,b in zip(lo,hi)],
                load_moment=[str(p*x) for x in cell_center])

result = {
    "union": {"domain_volume": "8", "selected_volume": "6", "cells": 26},
    "eccentric": vector([F(0)]*3, [F(1),F(1),F(2)], F(2), [F(1)]*3),
    "face": {"areas": ["1/4"]*4, "temperature": "6", "powers": ["16","-16"]},
    "non_square": [[i,j,k,(j*2+i)*4+k] for j in range(3) for i in range(2) for k in range(4)],
    "reject": ["NaN", "Inf", "descending_block_id", "duplicate_block_id", "overflow"],
}
Path(__file__).with_name("rational-vectors.json").write_text(json.dumps(result, indent=2)+"\n")
