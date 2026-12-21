"""CLI 验收；期望来自简报手算，所有子用例都必须执行。"""
import copy
import importlib.util
import json
import io
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
KEYS = ('mislocation', 'false_drop', 'missed_peak', 'reversal', 'unconfirmed', 'coverage')


def base(kind='old_hotspot', ref='worse', answer='better', fl='L', al='X'):
    q = {'schema': 'pm-score-questions/1', 'questions': [
        dict(qid='q', version='v', case='c', kind=kind)]}
    r = {'schema': 'pm-score-report/1', 'answers': [] if answer is None else [
        dict(qid='q', stage='first', verdict=answer, location=al)]}
    f = {'schema': 'pm-score-reference/1', 'answers': [] if ref is None else [
        dict(qid='q', verdict=ref, location=fl)]}
    return [q, r, f]


class ScoreAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)

    def invoke(self, docs, raw=None, missing=None):
        paths = []
        for i, name in enumerate(('questions', 'report', 'reference')):
            path = self.directory / (name + '.json')
            path.write_bytes(raw[1] if raw and raw[0] == i else
                             json.dumps(docs[i], ensure_ascii=False).encode('utf-8'))
            paths.append(path)
        if missing is not None:
            paths[missing].unlink()
        out = self.directory / 'output.json'
        out.unlink(missing_ok=True)
        # 缺少 CLI 是功能缺失的断言失败，不能令任何拒绝输入用例假通过。
        self.assertTrue((ROOT / 'score.py').is_file(), '缺少评分 CLI score.py：尚未实现功能')
        proc = subprocess.run([sys.executable, '-B', str(ROOT / 'score.py'),
                               '--questions', str(paths[0]), '--report', str(paths[1]),
                               '--reference', str(paths[2]), '--out', str(out)],
                              capture_output=True, text=True, timeout=15)
        return proc, out, paths

    def success(self, docs):
        proc, out, _ = self.invoke(docs)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        def unique(pairs):
            result = {}
            for key, value in pairs:
                self.assertNotIn(key, result, '输出存在重复键')
                result[key] = value
            return result
        def invalid(value):
            self.fail('输出存在非有限数字: ' + value)
        result = json.loads(out.read_text(encoding='utf-8'), object_pairs_hook=unique,
                            parse_constant=invalid)
        self.assertEqual(set(result), {'schema', 'stages', 'out_of_list', 'thresholds',
                                      'wall_s', 'peak_rss_bytes', 'n_questions'})
        self.assertEqual(result['schema'], 'pm-score-result/1')
        self.assertEqual(result['thresholds'], 'UNVERIFIED')
        n = len(docs[0]['questions'])
        self.assertEqual(result['n_questions'], n)
        self.assertIs(type(result['wall_s']), float)
        self.assertTrue(math.isfinite(result['wall_s']) and result['wall_s'] >= 0)
        self.assertIs(type(result['peak_rss_bytes']), int)
        self.assertGreater(result['peak_rss_bytes'], 0)
        self.assertEqual(set(result['stages']), {'first', 'review'})
        for stage in result['stages'].values():
            self.assertEqual(set(stage), set(KEYS))
            for metric in stage.values():
                self.assertEqual(set(metric), {'num', 'den', 'ratio'})
                self.assertIs(type(metric['num']), int)
                self.assertIs(type(metric['den']), int)
                self.assertTrue(0 <= metric['num'] <= n)
                self.assertEqual(metric['den'], n)
                self.assertEqual(metric['ratio'], f"{metric['num']}/{n}")
        return result

    def reject(self, docs, index, field, raw=None, missing=None):
        proc, out, paths = self.invoke(docs, raw, missing)
        self.assertNotEqual(proc.returncode, 0)
        self.assertFalse(out.exists(), '无效输入留下结果文件')
        self.assertIn(paths[index].name, proc.stderr)
        self.assertIn(field, proc.stderr)
        self.assertNotIn('Traceback', proc.stderr)

    def fixtures(self):
        return [json.loads((ROOT / 'fixtures' / (n + '.json')).read_text())
                for n in ('questions', 'report', 'reference')]

    def test_hand_counted_three_versions(self):
        result = self.success(self.fixtures())
        expected = json.loads((ROOT / 'fixtures/expected.json').read_text())
        for key, value in expected.items():
            self.assertEqual(result[key], value)
        self.assertEqual(result['out_of_list'], [])

    def test_review_cannot_rewrite_first(self):
        docs = self.fixtures()
        first = self.success(docs)['stages']['first']
        docs[1]['answers'] = [r for r in docs[1]['answers'] if r['stage'] == 'first']
        self.assertEqual(self.success(docs)['stages']['first'], first)
        docs[1]['answers'] += [dict(qid=q['qid'], stage='review', verdict='drop', location='Z')
                               for q in docs[0]['questions']]
        self.assertEqual(self.success(docs)['stages']['first'], first)

    def test_rule_vectors(self):
        # kind, reference, report, reference位置, report位置, 六项手算分子
        vectors = [
            ('old_hotspot','worse','better','L','X',[1,0,0,1,0,1]),
            ('old_hotspot','better','worse','L','X',[1,0,0,1,0,1]),
            ('neighbor','keep','drop',None,None,[0,1,0,0,0,1]),
            ('new_peak','worse',None,None,None,[0,0,1,0,0,0]),
            ('new_peak','worse','same',None,None,[0,0,1,0,0,1]),
            ('new_peak','worse','better',None,None,[0,0,1,1,0,1]),
            ('old_hotspot',None,'better','L','X',[0,0,0,0,1,1]),
            ('new_peak','undecidable','drop','L','X',[0,0,0,0,1,1]),
            ('new_peak','worse','unknown','L','X',[0,0,0,0,1,0]),
            ('neighbor','keep',None,None,None,[0,0,0,0,1,0]),
            ('new_peak','keep',None,None,None,[0,0,0,0,0,0]),
            ('old_hotspot','same','same',None,'X',[0,0,0,0,0,1]),
            ('old_hotspot','same','same','L',None,[0,0,0,0,0,1]),
            ('old_hotspot','same','same','','X',[1,0,0,0,0,1]),
            ('old_hotspot','same','same','','',[0,0,0,0,0,1]),
        ]
        for kind, ref, answer, fl, al, nums in vectors:
            with self.subTest(kind=kind, reference=ref, answer=answer, fl=fl, al=al):
                result = self.success(base(kind, ref, answer, fl, al))
                self.assertEqual([result['stages']['first'][k]['num'] for k in KEYS], nums)

    def test_out_of_list_and_exact_identity(self):
        docs = base()
        original = self.success(docs)['stages']
        for qid in ('é', 'e\u0301', 'Q', 'q ', '外'):
            for stage in ('first', 'review'):
                docs[1]['answers'].append(dict(qid=qid, stage=stage, verdict='drop', location='X'))
        result = self.success(docs)
        self.assertEqual(result['stages'], original)
        self.assertEqual(result['out_of_list'], ['Q', 'e\u0301', 'q ', 'é', '外'])
        for qid in ('Q', 'é', 'e\u0301'):
            docs[0]['questions'].append(dict(qid=qid, version='v', case='c', kind='neighbor'))
            docs[2]['answers'].append(dict(qid=qid, verdict='keep', location=None))
        result = self.success(docs)
        self.assertEqual(result['n_questions'], 4)
        self.assertEqual(result['stages']['first']['false_drop']['num'], 3)
        self.assertEqual(result['out_of_list'], ['q ', '外'])

    def test_structure_validation(self):
        for index, rows in enumerate(('questions', 'answers', 'answers')):
            # 各层缺键、多键、类型不符；每个合法字段均逐个检查。
            for level in ('root', 'row'):
                template = base()[index] if level == 'root' else base()[index][rows][0]
                for key in template:
                    for mutation in ('missing', 'type'):
                        with self.subTest(index=index, level=level, key=key, mutation=mutation):
                            docs = base()
                            target = docs[index] if level == 'root' else docs[index][rows][0]
                            if mutation == 'missing':
                                del target[key]
                            else:
                                target[key] = 42
                            self.reject(docs, index, key)
                with self.subTest(index=index, level=level, extra=True):
                    docs = base()
                    target = docs[index] if level == 'root' else docs[index][rows][0]
                    target['extra'] = True
                    self.reject(docs, index, 'extra')
            for wrong in (None, [], 'text', True):
                with self.subTest(index=index, root_type=wrong):
                    docs = base(); docs[index] = wrong
                    self.reject(docs, index, '$')
                with self.subTest(index=index, row_type=wrong):
                    docs = base(); docs[index][rows][0] = wrong
                    self.reject(docs, index, rows)
            for wrong in (None, {}, 'text', True):
                with self.subTest(index=index, array_type=wrong):
                    docs = base(); docs[index][rows] = wrong
                    self.reject(docs, index, rows)
            with self.subTest(index=index, schema=True):
                docs = base(); docs[index]['schema'] = 'pm-score-wrong/1'
                self.reject(docs, index, 'schema')
            with self.subTest(index=index, duplicate_identity=True):
                docs = base(); docs[index][rows].append(copy.deepcopy(docs[index][rows][0]))
                self.reject(docs, index, 'qid')
        for index, field, invalids in (
            (0,'kind',('OLD_HOTSPOT', '', 'other')),
            (1,'stage',('First', '', 'other')),
            (1,'verdict',('undecidable', '', 'other')),
            (2,'verdict',('WORSE', '', 'other')),
        ):
            for invalid in invalids:
                with self.subTest(index=index, field=field, value=invalid):
                    docs = base(); key = 'questions' if index == 0 else 'answers'
                    docs[index][key][0][field] = invalid
                    self.reject(docs, index, field)
        docs = base(); docs[0]['questions'] = []
        self.reject(docs, 0, 'questions')

    def test_encoding_json_and_read_errors(self):
        for index in range(3):
            for payload in (b'\xff', b'{', b'{"schema":NaN}', b'{"schema":Infinity}',
                            b'{"schema":-Infinity}', b'{"schema":"a","schema":"b"}'):
                with self.subTest(index=index, payload=payload):
                    self.reject(base(), index, '', raw=(index, payload))
            with self.subTest(index=index, missing=True):
                self.reject(base(), index, '', missing=index)

    def test_unicode_validation(self):
        for index, rows in enumerate(('questions', 'answers', 'answers')):
            for field in base()[index][rows][0]:
                for surrogate in ('\ud800', '\udfff'):
                    with self.subTest(index=index, field=field, surrogate=repr(surrogate)):
                        docs = base()
                        docs[index][rows][0][field] = surrogate
                        payload = json.dumps(docs[index], ensure_ascii=True).encode('ascii')
                        self.reject(base(), index, f'$.{rows}[0].{field}',
                                    raw=(index, payload))
        docs = base()
        docs[0]['questions'][0]['case'] = '中文😀'
        self.success(docs)

    def test_platform_precondition(self):
        spec = importlib.util.spec_from_file_location('score_cli', ROOT / 'score.py')
        cli = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cli)
        argv = ['score', '--questions', 'Q', '--report', 'R', '--reference', 'F',
                '--out', str(self.directory / 'output.json')]
        for platform, resource_module in (('win32', None), ('linux', None)):
            with self.subTest(platform=platform):
                with mock.patch.object(sys, 'argv', argv), \
                        mock.patch.object(sys, 'platform', platform), \
                        mock.patch.dict(sys.modules, {'resource': resource_module}), \
                        mock.patch.object(cli, 'load_validate') as load, \
                        mock.patch.object(cli, 'score') as scoring, \
                        mock.patch('sys.stderr', new_callable=io.StringIO) as stderr:
                    self.assertEqual(cli.main(), 1)
                    load.assert_not_called()
                    scoring.assert_not_called()
                    self.assertIn('unsupported peak RSS platform', stderr.getvalue())
                    self.assertNotIn('Traceback', stderr.getvalue())
                self.assertFalse((self.directory / 'output.json').exists())

    def test_ten_thousand_resources(self):
        spec = importlib.util.spec_from_file_location('fixture_generator', ROOT / 'fixtures/generate.py')
        generator = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(generator)
        generator.generate(self.directory / 'large')
        docs = [json.loads((self.directory / 'large' / (n + '.json')).read_text())
                for n in ('questions', 'report', 'reference')]
        result = self.success(docs)
        self.assertEqual(result['n_questions'], 10000)
        for stage in result['stages'].values():
            self.assertEqual([stage[k]['num'] for k in KEYS], [10000,0,0,10000,0,10000])
        print(f"万题单次计数 wall_s={result['wall_s']} peak_rss_bytes={result['peak_rss_bytes']}", flush=True)
