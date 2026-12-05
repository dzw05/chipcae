"""ControlReader supplemental acceptance, independent of machine samples."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import warnings

spec = importlib.util.spec_from_file_location('mock_solver', Path(__file__).parents[1] / 'tools/mock_solver.py')
mock = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mock)
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / 'control.jsonl'
    reader = mock.ControlReader(path)
    assert reader.poll() == []
    def command(seq):
        return json.dumps(dict(cmd_seq=str(seq), client_request_id='test', action='STOP')).encode()
    path.write_bytes(b'{bad}\n' + command(1) + b'\n' + command(1) + b'\n' + command(2))
    with warnings.catch_warnings(record=True) as seen:
        warnings.simplefilter('always')
        assert [c['cmd_seq'] for c in reader.poll()] == [1]
        assert len(seen) == 1
    with path.open('ab') as stream:
        stream.write(b'\n')
    assert [c['cmd_seq'] for c in reader.poll()] == [2]
    with path.open('ab') as stream:
        stream.write(b'{"cmd_seq":"999","action":"BAD"}\n' + command(3) + b'\n')
    with warnings.catch_warnings(record=True) as seen:
        assert [c['cmd_seq'] for c in reader.poll()] == [3]
        assert len(seen) == 1
    assert reader.seq == 3
print('illegal/partial/duplicate control reader checks passed')


class TimestampControlReaderTest(unittest.TestCase):
    def test_valid_timestamp_stop_preserves_command(self):
        timestamps = (
            '2026-12-05T04:06:00.123Z',
            '2026-12-05t04:06:00.123Z',
            '2026-12-05T04:06:00.123z',
            '2026-12-05t04:06:00.123z',
            '2026-12-05T04:06:00Z',
            '2026-12-05T04:06:00.123456789Z',
            '2026-12-05T12:06:00.123+08:00',
            '2026-12-05t12:06:00.123+08:00',
            '2026-12-04T23:06:00.123-05:00',
            '2026-12-04t23:06:00.123-05:00',
            '2024-02-29T04:06:00Z',
            '0001-01-01T00:00:00Z',
            '9999-12-31T23:59:59.999999999Z',
            '0001-01-01T01:00:00+01:00',
            '9999-12-31T22:59:59.999999999-01:00',
        )
        for field in ('issuedAt', 'issued_at'):
            for timestamp in timestamps:
                with self.subTest(field=field, timestamp=timestamp):
                    with tempfile.TemporaryDirectory() as directory:
                        path = Path(directory) / 'control.jsonl'
                        path.write_text(json.dumps({
                            'cmd_seq': '1',
                            'client_request_id': 'timestamp-stop',
                            'action': 'STOP',
                            field: timestamp,
                        }) + '\n', encoding='utf-8')
                        reader = mock.ControlReader(path)
                        with warnings.catch_warnings(record=True) as seen:
                            warnings.simplefilter('always')
                            self.assertEqual(reader.poll(), [{
                                'cmd_seq': 1,
                                'client_request_id': 'timestamp-stop',
                                'action': 'STOP',
                            }])
                        self.assertEqual(seen, [])

    def test_timestamp_stop_without_protobuf(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'control.jsonl'
            path.write_text(json.dumps({
                'cmd_seq': '1',
                'client_request_id': 'timestamp-stop',
                'action': 'STOP',
                'issuedAt': '2026-12-05T04:06:00.123Z',
            }) + '\n', encoding='utf-8')
            reader = mock.ControlReader(path)
            with patch.dict(sys.modules, {
                'google': None,
                'google.protobuf': None,
                'google.protobuf.timestamp_pb2': None,
            }):
                with self.assertRaises(ModuleNotFoundError):
                    importlib.import_module('google.protobuf')
                with warnings.catch_warnings(record=True) as seen:
                    warnings.simplefilter('always')
                    self.assertEqual(reader.poll(), [{
                        'cmd_seq': 1,
                        'client_request_id': 'timestamp-stop',
                        'action': 'STOP',
                    }])
                self.assertEqual(seen, [])

    def test_invalid_timestamp_does_not_advance_sequence(self):
        timestamps = (
            '2026-12-05T04:06:00.123',  # Missing timezone.
            '2026-12-05t04:06:00.123',  # Missing timezone with lowercase separator.
            123,
            None,
            'not-a-timestamp',
            '2026-02-29T04:06:00Z',
            '2026-12-05T24:06:00Z',
            '2026-12-05T04:60:00Z',
            '2026-12-05T04:06:60Z',
            '2026-12-05T04:06:00+24:00',
            '2026-12-05T04:06:00-24:00',
            '2026-12-05T04:06:00+00:60',
            '2026-12-05T04:06:00-00:60',
            '2026-12-05T04:06:00+0800',
            '2026-12-05 04:06:00Z',
            '2026-12-05T04:06:00.Z',
            '2026-12-05T04:06:00.1234567890Z',
            '2026-12-05T04:06:00Z\n',
            '0000-01-01T00:00:00Z',
            '0001-01-01T00:00:00+00:01',  # UTC underflows year 1.
            '9999-12-31T23:59:59-00:01',  # UTC overflows year 9999.
        )
        for field in ('issuedAt', 'issued_at'):
            for timestamp in timestamps:
                with self.subTest(field=field, timestamp=timestamp):
                    with tempfile.TemporaryDirectory() as directory:
                        path = Path(directory) / 'control.jsonl'
                        invalid = {
                            'cmd_seq': '99',
                            'client_request_id': 'invalid-timestamp',
                            'action': 'STOP',
                            field: timestamp,
                        }
                        valid = {
                            'cmd_seq': '1',
                            'client_request_id': 'timestamp-free-stop',
                            'action': 'STOP',
                        }
                        path.write_text(json.dumps(invalid) + '\n' +
                                        json.dumps(valid) + '\n', encoding='utf-8')
                        reader = mock.ControlReader(path)
                        with warnings.catch_warnings(record=True) as seen:
                            warnings.simplefilter('always')
                            self.assertEqual(reader.poll(), [{
                                'cmd_seq': 1,
                                'client_request_id': 'timestamp-free-stop',
                                'action': 'STOP',
                            }])
                        self.assertEqual(len(seen), 1)
                        self.assertIs(seen[0].category, RuntimeWarning)
                        self.assertTrue(str(seen[0].message).startswith('invalid control line:'))
                        self.assertEqual(reader.seq, 1)
                        with path.open('a', encoding='utf-8') as stream:
                            stream.write(json.dumps(valid) + '\n')
                            stream.write(json.dumps({
                                'cmd_seq': '2',
                                'client_request_id': 'next-stop',
                                'action': 'STOP',
                            }) + '\n')
                        with warnings.catch_warnings(record=True) as seen:
                            warnings.simplefilter('always')
                            self.assertEqual(reader.poll(), [{
                                'cmd_seq': 2,
                                'client_request_id': 'next-stop',
                                'action': 'STOP',
                            }])
                        self.assertEqual(seen, [])
                        self.assertEqual(reader.seq, 2)


if __name__ == '__main__':
    unittest.main()
