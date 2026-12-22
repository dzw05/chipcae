"""Self-generated public inputs; no private fixtures or production-derived goldens."""
def case():
    return {
        "schema": "chipcae.screen-case/1", "footprint_um": [320, 240],
        "materials": [{"material_id": "M", "k_W_mK": 12}],
        "layers": [{"layer_id": "L1", "thickness_um": 40, "material_id": "M"},
                   {"layer_id": "L2", "thickness_um": 40, "material_id": "M"}],
        "dies": [
            {"die_id": "D1", "display_name": "synthetic", "layer_id": "L2",
             "material_id": "M", "rect_um": [0, 0, 160, 160], "power_W": .08,
             "spots": [{"spot_id": "S1", "rect_um": [21, 33, 61, 73], "power_W": .03}]},
            {"die_id": "D2", "display_name": "zero", "layer_id": "L2",
             "material_id": "M", "rect_um": [160, 0, 320, 160], "power_W": 0, "spots": []}],
        "boundary": {"ambient_C": 35, "bottom_C": 35, "top_W_m2K": 5000,
                     "stress_free_C": 25, "sides": "adiabatic", "contact": "none"},
        "metrics": ["die_peak", "hotspot"]}
