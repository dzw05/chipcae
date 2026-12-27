import copy
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from connections import validate_contacts


class ConnectionContact(unittest.TestCase):
    def fixture(self):
        section = dict(center_um=[0, 0], diameter_um=1000, wall_um=100)
        data = dict(connections=[dict(connection_id='V', first='A', last='B', section=section)],
                    inventory=[dict(connection_id='V', net='N', padstack='P')])
        ends = [dict(net='N', padstack='P', layer=layer, hole_byte=1,
                     identity_status='PASS_IDENTITY_ONLY', errors=[],
                     primitives=[dict(disk=[0, 0, 1], hole_owner=True)] * 2)
                for layer in ('A', 'B')]
        return data, ends

    def test_bridge_and_union(self):
        data, ends = self.fixture()
        rows = validate_contacts(data, ends)
        self.assertEqual(len(rows), 1)
        self.assertEqual(len(rows[0]['endpoints']), 2)
        self.assertAlmostEqual(rows[0]['endpoints'][0]['physical']['contact_area'],
                               3.141592653589793 * (.5**2 - .4**2))

    def test_invalid_extra_primitive_rejected(self):
        for primitive in ({'hole_owner': False},
                          {'disk': [float('nan'), 0, 1], 'hole_owner': False},
                          {'disk': [0, 0, -1], 'hole_owner': False}):
            with self.subTest(primitive=primitive):
                data, ends = self.fixture()
                ends[0]['primitives'].append(primitive)
                with self.assertRaises(ValueError):
                    validate_contacts(data, ends)

    def test_endpoints_must_belong_to_same_hole(self):
        data, ends = self.fixture()
        ends[1]['hole_byte'] = 2
        with self.assertRaises(ValueError):
            validate_contacts(data, ends)

    def test_original_hole_cannot_own_two_disjoint_connections(self):
        data, ends = self.fixture()
        data['connections'].append(dict(data['connections'][0], connection_id='W',
                                        first='C', last='D'))
        data['inventory'].append(dict(data['inventory'][0], connection_id='W', padstack='Q'))
        extra = copy.deepcopy(ends)
        for endpoint, layer in zip(extra, ('C', 'D')):
            endpoint['layer'] = layer
            endpoint['padstack'] = 'Q'
        with self.assertRaisesRegex(ValueError, 'original hole reused'):
            validate_contacts(data, ends + extra)

    def test_rejections(self):
        for change in ('missing', 'duplicate', 'wrong_net', 'owner_disconnected', 'shared_hole'):
            with self.subTest(change=change):
                data, ends = self.fixture()
                if change == 'missing': ends.pop()
                if change == 'duplicate': ends.append(copy.deepcopy(ends[0]))
                if change == 'wrong_net': ends[0]['net'] = 'OTHER'
                if change == 'owner_disconnected':
                    ends[0]['primitives'] = [dict(disk=[0, 0, .1], hole_owner=True),
                                             dict(disk=[0, 0, 1], hole_owner=False)]
                if change == 'shared_hole':
                    data['connections'].append(dict(data['connections'][0], connection_id='W'))
                    data['inventory'].append(dict(data['inventory'][0], connection_id='W'))
                with self.assertRaises(ValueError): validate_contacts(data, ends)


if __name__ == '__main__': unittest.main()
