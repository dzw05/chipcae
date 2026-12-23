import unittest
import xml.etree.ElementTree as ET
from decimal import Decimal
from padstack_geometry_audit import circle


class CircleAuditTests(unittest.TestCase):
    def test_missing_and_unknown_rejected(self):
        ref = ET.fromstring('<StandardPrimitiveRef id="x"/>')
        with self.assertRaises(ValueError):
            circle(ref, {})
        with self.assertRaises(ValueError):
            circle(ref, {('EntryStandard', 'x'): [ET.fromstring('<EntryStandard><Triangle/></EntryStandard>')]})

    def test_hollow_is_not_equal_to_explicit_disk(self):
        definition = ET.fromstring('<EntryUser><UserSpecial><Circle diameter="0.1"><LineDesc lineWidth="0.1"/><FillDesc fillProperty="HOLLOW"/></Circle></UserSpecial></EntryUser>')
        actual = circle(ET.fromstring('<UserPrimitiveRef id="u"/>'), {('EntryUser', 'u'): [definition]})
        self.assertEqual(actual, (Decimal('0.1'), Decimal(0)))
        self.assertNotEqual(actual, (Decimal('0.05'), Decimal(0)))


if __name__ == '__main__':
    unittest.main()
