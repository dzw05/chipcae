#include "../../../kernel/src/import_ecad_defects.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace ecad = chipcae::geometry::ecad;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Temporary {
    fs::path root;
    Temporary() {
        std::random_device random;
        do {
            root = fs::temp_directory_path() / ("slot-cavity-" + std::to_string(random()));
        } while (!fs::create_directory(root));
    }
    ~Temporary() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void write(const fs::path& path, const std::string& contents) {
    std::ofstream file(path);
    file << contents;
    file.close();
    check(file.good(), "cannot write " + path.string());
}

// Keep the test buildable with the pre-slot API, but require the public shape fields
// as soon as the reader returns a Via for this input.
template <class Via>
void check_shape(const Via& via, double dbu, bool round) {
    if constexpr (requires {
                      via.slot_length_dbu;
                      via.slot_angle_rad;
                  }) {
        check(std::abs(via.slot_length_dbu * dbu - (round ? 0 : .001)) < 1e-14 &&
                  std::abs(via.slot_angle_rad - (round ? 0 : std::numbers::pi / 6)) < 1e-12,
              "wrong straight length or angle on " + via.id);
    } else {
        throw std::runtime_error("Via lacks slot length and angle");
    }
}

void model_case(const fs::path& dir) {
    const std::string header = R"XML(<IPC-2581><Ecad><CadHeader units="MILLIMETER"/><CadData>
<Layer name="F.Cu" layerFunction="CONDUCTOR"/>
<Layer name="DIELECTRIC_1" layerFunction="DIELPREG"/>
<Layer name="B.Cu" layerFunction="CONDUCTOR"/>
<Layer name="route" layerFunction="ROUT"><Span fromLayer="B.Cu" toLayer="F.Cu"/></Layer>
<Spec name="round"><General type="MATERIAL">
<Property name="PLATING_THICKNESS" value="20" unit="MICRON"/></General></Spec>
<Spec name="wall"><General type="MATERIAL">
<Property name="PLATING_THICKNESS" value="25" unit="MICRON"/></General></Spec>
<Stackup><StackupGroup name="S">
<StackupLayer layerOrGroupRef="F.Cu" thickness="0.035"/>
<StackupLayer layerOrGroupRef="DIELECTRIC_1" thickness="0.2"/>
<StackupLayer layerOrGroupRef="B.Cu" thickness="0.035"/>
</StackupGroup></Stackup>
<Step name="board"><Profile><Polygon><PolyBegin x="0" y="0"/>
<PolyStepSegment x="20" y="0"/><PolyStepSegment x="20" y="20"/>
<PolyStepSegment x="0" y="20"/></Polygon></Profile>
<LayerFeature layerRef="route"><Set>)XML";
    const auto read = [&](const std::string& features) {
        write(dir / "board.xml",
              header + features + "</Set></LayerFeature></Step></CadData></Ecad></IPC-2581>");
        auto result = ecad::read_ipc2581(dir / "board.xml");
        check(bool(result), result.error);
        return std::move(result.model);
    };
    const double slot_area = std::numbers::pi * (.5 * .5 - .475 * .475) + 2 * .025;
    auto check_cell = [](const ecad::ViaFraction& cell, std::size_t count, double area_mm2) {
        const double box_mm2 =
            (cell.upper[0] - cell.lower[0]) * (cell.upper[1] - cell.lower[1]) * 1e-6;
        check(cell.via_count == count &&
                  std::abs(cell.fraction * box_mm2 - area_mm2) <= 1e-4 * area_mm2,
              "automatic fraction must include slot straight sides and union coincident walls");
    };
    for (bool round : {false, true}) {
        const std::string width = round ? "1" : "2";
        const auto file =
            read(R"(<SlotCavity name="S1" platingStatus="PLATED"><Location x="10" y="10"/>
<Xform rotation="30"/><SpecRef id="wall"/><Oval width=")" +
                 width + R"(" height="1"/></SlotCavity>)");
        check(file.vias.size() == 1 && file.vias_missing_plating.empty() &&
                  file.report.unsupported.empty(),
              "expected one file-plated slot and no diagnostics");
        check_shape(file.vias.front(), file.dbu_m, round);
        if (!round) {
            check(file.via_fractions.size() == 1, "file-plated slot needs one fraction cell");
            check_cell(file.via_fractions.front(), 1, slot_area);
        }
    }
    // Coincident slots surround a file-plated Hole in source order.
    auto model = read(R"XML(<SlotCavity name="S1" platingStatus="PLATED"><Location x="10" y="10"/>
<Xform rotation="30"/><Oval width="2" height="1"/></SlotCavity>
<Hole name="H1" diameter="1" platingStatus="PLATED" x="4" y="10"><SpecRef id="round"/></Hole>
<SlotCavity platingStatus="PLATED"><Location x="10" y="10"/>
<Xform rotation="30"/><Oval width="2" height="1"/></SlotCavity>)XML");
    check(model.vias.size() == 1 && model.vias_missing_plating.size() == 2,
          "expected one file-plated hole and two pending slots");
    const auto& pending = model.vias_missing_plating;
    check(pending[0].id == "S1" && pending[0].parse_index == 0 && pending[1].id == "#2" &&
              pending[1].parse_index == 2,
          "pending slot IDs and parse indices");
    const auto defects = chipcae::importer::ecad_defects::board_defects(model.report, false);
    check(defects.size() == 1 && defects[0].tier == chipcae::geometry::Tier::B &&
              defects[0].defect_id == "board/via_plating_missing/B.Cu-F.Cu" &&
              std::abs(defects[0].size - 2) < 1e-12,
          "missing slots must share the directed B summary");

    write(dir / "map.json", R"JSON({"copper":"copper","FR4":"fr4_eq","layer:F.Cu":"copper",
"layer:B.Cu":"copper","layer:DIELECTRIC_1":"fr4_eq",
"via_plating_thickness_m@B.Cu|F.Cu":0.000025,"via_plating_thickness_source":"slot fixture"})JSON");
    std::string error;
    check(ecad::apply_material_map(model, dir / "map.json", &error), error);
    check(model.vias.size() == 3 && pending.empty() && model.report.unsupported.empty(),
          "mapping should restore both slots and clear the summary");
    const auto& vias = model.vias;
    check(vias[0].id == "S1" && vias[1].id == "H1" && vias[2].id == "#2",
          "restored slots and hole must retain source order");
    for (std::size_t i = 0; i < vias.size(); ++i) {
        const auto& v = vias[i];
        check_shape(v, model.dbu_m, i == 1);
        check(v.parse_index == i && v.start_layer == "B.Cu" && v.end_layer == "F.Cu" &&
                  v.dielectric_layers == std::vector<std::size_t>{1},
              "directed span lost");
        check(v.plating_reference == (i == 1 ? "file:round" : "map:slot fixture") &&
                  std::abs(v.plating_thickness_m - (i == 1 ? 20e-6 : 25e-6)) < 1e-14,
              "file wall must win over the matching pair");
        check(std::abs(v.outer_radius_dbu * model.dbu_m - .0005) < 1e-14,
              "slot radius must be half its width");
    }
    check(model.via_fractions.size() == 1, "expected one crossed dielectric");
    const auto& cell = model.via_fractions.front();
    const double half_x = .0005 * (1 + std::cos(std::numbers::pi / 6));
    check(std::abs(cell.lower[0] * model.dbu_m - .0035) < 1e-12 &&
              std::abs(cell.upper[0] * model.dbu_m - (.010 + half_x)) < 1e-12 &&
              std::abs(cell.lower[1] * model.dbu_m - .00925) < 1e-12 &&
              std::abs(cell.upper[1] * model.dbu_m - .01075) < 1e-12,
          "restored slots must expand the dielectric cell along both axes");
    check_cell(cell, 3, slot_area + std::numbers::pi * (.5 * .5 - .48 * .48));
    check(ecad::to_stack(model, dir / "stack.json", dir / "stack.polyset", &error), error);
    check(fs::file_size(dir / "stack.polyset") > 20, "missing via polyset");
}

// The CLI cases run the real importer in isolated directories. Keep the XML and
// independent report/geometry checks here alongside the API case.
constexpr auto driver = R"PY(
from pathlib import Path
import hashlib
import json
import math
import subprocess
import sys
import unittest

DIE = 'DIELECTRIC_1'
PAIR = 'via_plating_thickness_m@F.Cu|B.Cu'
GLOBAL = 'via_plating_thickness_m'
SOURCE = {'via_plating_thickness_source': 'slot fixture'}
BASE = {'copper': 'copper', 'FR4': 'fr4_eq', 'layer:F.Cu': 'copper',
        'layer:B.Cu': 'copper', 'layer:DIELECTRIC_1': 'fr4_eq'}
SPAN = '<Span fromLayer="F.Cu" toLayer="B.Cu"/>'
OVAL = '<Oval width="2" height="1"/>'
LOC = '<Location x="10" y="10"/>'
ROT = '<Xform rotation="90"/>'
MISSING = 'board/via_plating_missing/F.Cu-B.Cu'


def slot(loc=LOC, transform=ROT, oval=OVAL, plating='PLATED', extra='', name='S1'):
    return f'''<SlotCavity name="{name}" platingStatus="{plating}">
{loc}
{transform}
{oval}
{extra}
</SlotCavity>'''


def hole(x=10, name='H1'):
    return f'<Hole name="{name}" diameter="1" platingStatus="PLATED" x="{x}" y="10"/>'


def board(features, wall=None, function='ROUT', span=SPAN, inch=False, local=False):
    unit = 'INCH' if inch else 'MILLIMETER'
    scale = 25.4 if inch else 1
    ref = '<SpecRef id="wall"/>' if wall is not None and not local else ''
    spec = '' if wall is None else f'''<Spec name="wall"><General type="MATERIAL">
<Property name="PLATING_THICKNESS" value="{wall}" unit="MILLIMETER"/></General></Spec>'''
    return f'''<IPC-2581><Ecad><CadHeader units="{unit}"/><CadData>
<Layer name="F.Cu" layerFunction="CONDUCTOR"/>
<Layer name="{DIE}" layerFunction="DIELPREG"/>
<Layer name="B.Cu" layerFunction="CONDUCTOR"/>
<Stackup><StackupGroup name="S">
<StackupLayer layerOrGroupRef="F.Cu" thickness="{.035/scale}"/>
<StackupLayer layerOrGroupRef="{DIE}" thickness="{.2/scale}"/>
<StackupLayer layerOrGroupRef="B.Cu" thickness="{.035/scale}"/>
</StackupGroup></Stackup>
<Layer name="route" layerFunction="{function}">{span}{ref}</Layer>{spec}
<Step name="board"><Profile><Polygon><PolyBegin x="0" y="0"/>
<PolyStepSegment x="{20/scale}" y="0"/><PolyStepSegment x="{20/scale}" y="{20/scale}"/>
<PolyStepSegment x="0" y="{20/scale}"/></Polygon></Profile>
<LayerFeature layerRef="route"><Set>
{features}
</Set></LayerFeature></Step></CadData></Ecad></IPC-2581>'''


def unsupported_boards():
    return {
        'nonplated': board(slot(plating='NONPLATED')),
        'no_location': board(slot(loc='')),
        'two_ovals': board(slot(extra=OVAL)),
        'rectangle': board(slot(oval='<RectCenter width="2" height="1"/>')),
        'mirror': board(slot(transform='<Xform mirror="true"/>')),
        'scale': board(slot(transform='<Xform scaleFactor="2"/>')),
        'zero_width': board(slot(oval='<Oval width="0" height="1"/>')),
        'no_span': board(slot(), span=''),
        'non_copper': board(slot(), span=SPAN.replace('B.Cu', DIE)),
        'two_locations': board(slot(extra=LOC)),
        'two_xforms': board(slot(extra=ROT)),
        'no_oval': board(slot(oval='')),
        'missing_width': board(slot(oval='<Oval height="1"/>')),
        'missing_height': board(slot(oval='<Oval width="1"/>')),
        'negative_height': board(slot(oval='<Oval width="2" height="-1"/>')),
        'infinite_width': board(slot(oval='<Oval width="inf" height="1"/>')),
        'nan_height': board(slot(oval='<Oval width="2" height="NaN"/>')),
        'nan_rotation': board(slot(transform='<Xform rotation="NaN"/>')),
        'empty_rotation': board(slot(transform='<Xform rotation=""/>')),
        'nonfinite_location': board(slot(loc='<Location x="inf" y="10"/>')),
        'extra_geometry': board(slot(extra='<Circle diameter="1"/>')),
        'empty': board('<SlotCavity name="S1" platingStatus="PLATED"/>'),
    }

case, exe, source = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
root = Path(__file__).parent
sys.path.insert(0, str(source / 'tests/unit/test_import_oval_pad'))
from test_oval_pad_cli import polyset  # Independent CCPOLY01 decoder.

ARTIFACTS = ('stack.json', 'stack.polyset', 'import_layers.json', 'import_report.json')
DBU = 1e-7


def read(out, name):
    return json.loads((out / name).read_bytes())


def run(name, xml=None, mapping=None, expected=0):
    out = root / name
    out.mkdir()
    if xml is None:
        board_path = source / 'tests/integration/ecad/data/odbpp/kicad4l.ipc2581.xml'
        map_path = source / 'tests/integration/import_cli/material_map.json'
    else:
        board_path = out / 'board.xml'
        board_path.write_text(xml, encoding='utf-8')
        map_path = out / 'map.json'
        map_path.write_text(json.dumps({**BASE, **(mapping or {})}), encoding='utf-8')
    p = subprocess.run([exe, board_path, '-o', 'stack.json', '--polyset', 'stack.polyset',
                        '--material-map', map_path, '--report', 'defects.json'],
                       cwd=out, capture_output=True, text=True, timeout=15)
    assert p.returncode == expected, f'{name}: expected exit {expected}, got {p.returncode}: {p.stderr}'
    code = {0: 'OK', 6: 'IMPORT_CONFIRMATION_REQUIRED', 7: 'IMPORT_REJECTED'}[expected]
    assert read(out, 'defects.json')['code'] == code
    if expected:
        for artifact in ARTIFACTS[:3]:
            assert not (out / artifact).exists(), (name, artifact)
    else:
        counts = read(out, 'import_report.json')['tier_counts']
        assert counts['B'] == counts['C'] == 0, counts
    return out


def same_files(a, b):
    for filename in ARTIFACTS:
        assert (a / filename).read_bytes() == (b / filename).read_bytes(), filename


def close(value, target, rel=1e-12, absolute=1e-15):
    assert math.isclose(value, target, rel_tol=rel, abs_tol=absolute), (value, target)


def twice_area(ring):
    # Arbitrary precision integer products and sum, including the closing edge.
    return sum(x*v - y*u for (x, y), (u, v) in zip(ring, ring[1:] + ring[:1]))


def area_gate(twice, target):
    actual = twice * DBU**2 / 2
    assert abs(actual - target) <= 1e-4 * abs(target), (actual, target)


def layer(out, count=1):
    layers = read(out, 'stack.json')['layers']
    assert [l['name'] for l in layers] == ['F.Cu', DIE, 'B.Cu']
    dielectric = layers[1]
    assert dielectric['kind'] == 'Patterned' and dielectric['material'] == 'fr4_eq'
    assert dielectric['copper'] == {'metal': 'copper', 'orientation': 'vertical',
                                    'polygons': {'file': 'stack.polyset', 'layer': DIE}}
    dbu, polys = polyset(out / 'stack.polyset')
    close(dbu, DBU, absolute=1e-21)
    row, = [l for l in read(out, 'import_layers.json')['layers'] if l['name'] == DIE]
    assert row['via_annulus_count'] == count, row
    return row, polys[DIE]


def template(radius, straight):
    n = min(64, max(8, 4 * math.ceil(math.pi * math.sqrt(2 * radius / (3 * DBU)) / 4)))
    a = n / 2 * math.sin(2 * math.pi / n)
    target = math.pi * radius**2 + 2 * radius * straight
    rho = (math.sqrt(straight**2 + a * target) - straight) / a
    return n, rho


def slot_geometry(out, angle, width=.002, height=.001, wall=25e-6, origin='file'):
    row, rings = layer(out)
    assert row['via_plating_source'] == origin
    close(row['via_plating_thickness_m'], wall)
    if origin == 'file':
        assert row['via_plating_reference'] == ['file:wall'] and 'via_plating_note' not in row
    else:
        assert row['via_plating_reference'] == ['map:slot fixture']
        assert row['via_plating_note'] == '壁厚来自映射、近似'

    length, w = max(width, height), min(width, height)
    r, straight = w / 2, length - w
    solid = wall >= r
    assert len(rings) == (1 if solid else 2), len(rings)
    areas = [twice_area(ring) for ring in rings]
    assert areas[0] > 0 and (solid or areas[1] < 0), areas
    outer = math.pi * r**2 + 2 * r * straight
    area_gate(areas[0], outer)
    if not solid:
        inner = math.pi * (r - wall)**2 + 2 * (r - wall) * straight
        area_gate(-areas[1], inner)
    net = outer if solid else 2 * math.pi * r * wall - math.pi * wall**2 + 2 * wall * straight
    area_gate(sum(areas), net)

    deviations = row['via_ring_vertex_deviation_m']
    assert len(deviations) == len(rings)
    for i, (ring, record) in enumerate(zip(rings, reversed(deviations))):
        radius = r - i * wall
        n, rho = template(radius, straight)
        assert len(ring) == n + 2, len(ring)
        assert set(record) == {'radius_m', 'n', 'max_deviation_m'} and record['n'] == n
        close(record['radius_m'], radius)
        close(record['max_deviation_m'], rho - radius)

    theta = math.radians(angle) + (math.pi / 2 if height > width else 0)
    u, v = math.cos(theta), math.sin(theta)
    for coords in zip(*rings[0]):
        center = (min(coords) + max(coords)) / 2
        assert abs(center - .010 / DBU) <= 2, center
    _, rho = template(r, straight)
    for dx, dy, extent in ((u, v, length), (-v, u, w)):
        proj = [dx*x + dy*y for x, y in rings[0]]
        error = abs(max(proj) - min(proj) - extent / DBU)
        limit = (rho - r) / DBU + 2
        assert error <= limit, (angle, extent, error, limit)


# Full baseline objects and CSV columns from 75a30e767545, with the line numbers
# of the synthetic XML above. Location is consumed even on unsupported inputs.
def frozen_defects(name):
    rows = [('SlotCavity/15', 'B'), ('Xform/17', 'B'), ('Oval/18', 'C')]
    if name == 'rectangle':
        rows[2] = ('RectCenter/18', 'C')
    elif name == 'two_ovals':
        rows.append(('Oval/19', 'C'))
    elif name == 'two_xforms':
        rows.append(('Xform/19', 'B'))
    elif name == 'extra_geometry':
        rows.append(('Circle/19', 'C'))
    elif name == 'no_oval':
        rows = rows[:2]
    elif name == 'empty':
        rows = rows[:1]
    result = []
    for suffix, tier in rows:
        suggestion, reason = (
            ('confirm omitted metadata, components or text',
             'tier B defect requires explicit confirmation') if tier == 'B' else
            ('unsupported geometry must be modeled before import', 'tier C defect is rejected'))
        result.append(dict(defect_id='board/' + suffix, tier=tier, kind='IMPORT_UNSUPPORTED_ELEMENT',
                           reason=0, dimension='element', size=1, size_unit='1', suggestion=suggestion,
                           action='', rejection_reason=reason, material_ambiguous=False))
    return result


def ordered(rows):
    return sorted(rows, key=lambda row: row['defect_id'])


class Slots(unittest.TestCase):
    def file_thickness(self):
        for angle in (0, 90, 30):
            with self.subTest(rotation=angle):
                feature = slot(transform=f'<Xform rotation="{angle}"/>')
                slot_geometry(run(str(angle), board(feature, .025)), angle)
        # A slot-local SpecRef can supply the file thickness without a layer SpecRef.
        feature = slot(transform='', extra='<SpecRef id="wall"/>')
        slot_geometry(run('local', board(feature, .025, local=True),
                          {**SOURCE, PAIR: 10e-6}), 0)

    def solid(self):
        slot_geometry(run('solid', board(slot(), .6)), 90, wall=.0006)

    def map_pair_key(self):
        for name, mapping in [('pair', {PAIR: 25e-6}), ('priority', {PAIR: 25e-6, GLOBAL: 15e-6}),
                              ('diameter', {PAIR: 25e-6, PAIR + '#0.001': 10e-6}),
                              ('global', {GLOBAL: 25e-6})]:
            with self.subTest(mapping=name):
                slot_geometry(run(name, board(slot()), {**SOURCE, **mapping}), 90, origin='map')

    def map_too_thick(self):
        # Model DBU = 1 um. Test the specified 40 nm clearance and both sides of 0.5 um.
        for wall in (499.96e-6, 499.51e-6, 499.5e-6, 499.49e-6):
            with self.subTest(wall=wall):
                reject = wall >= 499.5e-6
                out = run(str(wall), board(slot()), {**SOURCE, PAIR: wall}, 7 if reject else 0)
                if reject:
                    message = read(out, 'defects.json')['message']
                    prefix = 'invalid material map: via plating thickness >= hole radius: via '
                    self.assertTrue(message.startswith(prefix + 'S1'), message)
                else:
                    row, rings = layer(out)
                    close(row['via_plating_thickness_m'], wall)
                    self.assertEqual(len(rings), 2)
                    self.assertLess(twice_area(rings[1]), 0)

    def missing_plating(self):
        for count in (1, 2):
            with self.subTest(count=count):
                features = slot() + (hole(4) if count == 2 else '')
                out = run(str(count), board(features), expected=6)
                report = read(out, 'import_report.json')
                self.assertEqual(report['tier_counts'], {'Weld': 0, 'A': 0, 'B': 1, 'C': 0})
                defect, = report['defects']
                self.assertEqual((defect['defect_id'], defect['tier'], defect['size']),
                                 (MISSING, 'B', count))

    def round_equivalence(self):
        round_slot = slot(oval='<Oval width="1" height="1"/>', transform='<Xform rotation="30"/>')
        with self.subTest(plating='file'):
            control = run('hole', board(hole(name='S1'), .025))
            _, rings = layer(control)
            self.assertEqual(len(rings), 2)
            area_gate(sum(map(twice_area, rings)), math.pi * (.0005**2 - .000475**2))
            same_files(control, run('round', board(round_slot, .025)))
        with self.subTest(plating='missing'):
            control = run('control', board(hole(name='S1')), expected=6)
            missing = run('pending', board(round_slot), expected=6)
            self.assertEqual(read(missing, 'import_report.json'), read(control, 'import_report.json'))

    def rotation_wrap(self):
        wrapped = run('450', board(slot(transform='<Xform rotation="450"/>'), .025))
        same_files(wrapped, run('90', board(slot(), .025)))

    def unsupported(self):
        for name, xml in unsupported_boards().items():
            with self.subTest(variant=name):
                expected = frozen_defects(name)
                counts = {t: sum(d['tier'] == t for d in expected) for t in ('Weld', 'A', 'B', 'C')}
                out = run(name, xml, expected=7 if counts['C'] else 6)
                report = read(out, 'import_report.json')
                self.assertEqual(ordered(report['defects']), ordered(expected))
                self.assertEqual(report['tier_counts'], counts)
                # These ASCII rows use the same quoting as JSON scalars, including false.
                csv = [','.join(expected[0])]
                csv.extend(','.join(map(json.dumps, d.values())) for d in expected)
                self.assertEqual((out / 'import_report.csv').read_bytes(),
                                 ('\n'.join(csv) + '\n').encode())

    def kicad4l(self):
        out = run('kicad4l', expected=6)
        report = read(out, 'import_report.json')
        rows = ordered(report['defects'])
        ids = {d['defect_id'] for d in rows}
        self.assertFalse(ids & {'board/SlotCavity/1376', 'board/Xform/1378', 'board/Oval/1379'})
        self.assertIn(MISSING, ids)
        self.assertEqual(report['tier_counts'], {'Weld': 0, 'A': 101, 'B': 13, 'C': 0})
        # 75a30e767545, same public fixture and map, no acceptance flags. Delete only
        # the three rows above before hashing all sorted objects and the remaining CSV.
        encoded = json.dumps(rows, sort_keys=True, separators=(',', ':')).encode()
        self.assertEqual(hashlib.sha256(encoded).hexdigest(),
                         '07f115360cf1fe3473c2443f7a2ff704d952778292216afb7553f3eb1345a7b8')
        self.assertEqual(hashlib.sha256((out / 'import_report.csv').read_bytes()).hexdigest(),
                         '565af6b1efaca7ae4641a032ea925f8830934b8e7c142512c396bcf3e1077a7c')

    def inch_drill(self):
        feature = slot(loc=f'<Location x="{10/25.4}" y="{10/25.4}"/>',
                       transform='<Xform rotation="-45" mirror="false" scaleFactor="1"/>',
                       oval=f'<Oval width="{1/25.4}" height="{2/25.4}"/>')
        out = run('inch', board(feature, .025, function='DRILL', inch=True))
        slot_geometry(out, -45, width=.001, height=.002)

    def mixed(self):
        # Equal radius and n share a single worst-case deviation, independent of source order.
        short = slot()
        long = slot(loc='<Location x="4" y="10"/>', transform='',
                    oval='<Oval width="3" height="1"/>', name='S2')
        for name, features in [('short_first', short + long), ('long_first', long + short)]:
            with self.subTest(order=name):
                row, _ = layer(run(name, board(features, .025)), 2)
                records = row['via_ring_vertex_deviation_m']
                self.assertEqual(len(records), 2)
                for record, r in zip(records, (.000475, .0005)):
                    close(record['radius_m'], r)
                    close(record['max_deviation_m'], max(template(r, s)[1] - r for s in (.001, .002)))

        with self.subTest(features='coincident slots'):
            _, repeated = layer(run('coincident', board(slot() + slot(name='S2'), .025)), 2)
            self.assertEqual(len(repeated), 4)
            self.assertEqual(repeated[:2], repeated[2:])

        # Same effective width, different diameter-key applicability. The four rings
        # share one dielectric, so their signed sum must include both conductors.
        mapping = {**SOURCE, PAIR: 25e-6, PAIR + '#0.001': 10e-6}
        out = run('mixed', board(slot() + hole(4)), mapping)
        row, rings = layer(out, 2)
        self.assertEqual(len(rings), 4)
        self.assertNotIn('via_plating_thickness_m', row)
        r, straight = .0005, .001
        areas = list(map(twice_area, rings))
        for i, (radius, s) in enumerate([(r, straight), (r-25e-6, straight), (r, 0), (r-10e-6, 0)]):
            area_gate(areas[i] * (-1)**i, math.pi * radius**2 + 2 * s * radius)
        area_gate(sum(areas), math.pi*(2*r*25e-6 - (25e-6)**2) + 2*straight*25e-6
                  + math.pi*(2*r*10e-6 - (10e-6)**2))


result = unittest.TextTestRunner(verbosity=2).run(Slots(case))
sys.exit(0 if result.wasSuccessful() else 1)
)PY";

std::string quote(const std::string& value) {
    std::string result = "'";
    for (const char c : value)
        result += c == '\'' ? "'\\''" : std::string(1, c);
    return result + "'";
}
} // namespace

int main(int argc, char** argv) {
    try {
        Temporary tmp;
        if (argc == 1) {
            model_case(tmp.root);
        } else {
            check(argc == 4, "expected case, Python interpreter and importer");
            const auto script = tmp.root / "slot_cases.py";
            write(script, driver);
            const auto command = quote(argv[2]) + " -E -B " + quote(script.string()) + " " +
                                 quote(argv[1]) + " " + quote(argv[3]) + " " +
                                 quote(CHIPCAE_SOURCE_DIR);
            check(std::system(command.c_str()) == 0, "slot CLI acceptance failed");
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
