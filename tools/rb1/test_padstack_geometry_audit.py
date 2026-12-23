import unittest
import xml.etree.ElementTree as ET
from decimal import Decimal
from padstack_geometry_audit import circle, instance_transform, location


class CircleAuditTests(unittest.TestCase):
    def test_missing_and_unknown_rejected(self):
        ref = ET.fromstring('<StandardPrimitiveRef id="x"/>')
        with self.assertRaises(ValueError):
            circle(ref, {})
        with self.assertRaises(ValueError):
            circle(ref, {('EntryStandard', 'x'): [ET.fromstring('<EntryStandard><Triangle/></EntryStandard>')]})

    def test_nonidentity_scale_and_unknown_transform_rejected(self):
        for xml in ('<Pad><Xform scaleFactor="2"/></Pad>',
                    '<Pad><Xform unrecognized="1"/></Pad>',
                    '<Pad><Xform rotation="NaN"/></Pad>',
                    '<Pad><Xform/><Xform/></Pad>'):
            with self.subTest(xml=xml), self.assertRaises(ValueError):
                instance_transform(ET.fromstring(xml))
        instance_transform(ET.fromstring('<Pad><Xform rotation="90" mirror="true" scaleFactor="1"/></Pad>'))

    def test_nonfinite_location_rejected(self):
        for x in ('NaN', 'Infinity', '-Infinity'):
            with self.subTest(x=x), self.assertRaises(ValueError):
                location(ET.fromstring('<Pad><Location x="' + x + '" y="0"/></Pad>'))

    def test_hollow_is_not_equal_to_explicit_disk(self):
        definition = ET.fromstring('<EntryUser><UserSpecial><Circle diameter="0.1"><LineDesc lineWidth="0.1"/><FillDesc fillProperty="HOLLOW"/></Circle></UserSpecial></EntryUser>')
        actual = circle(ET.fromstring('<UserPrimitiveRef id="u"/>'), {('EntryUser', 'u'): [definition]})
        self.assertEqual(actual, (Decimal('0.1'), Decimal(0)))
        self.assertNotEqual(actual, (Decimal('0.05'), Decimal(0)))


if __name__ == '__main__':
    unittest.main()
