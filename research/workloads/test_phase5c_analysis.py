"""Regression tests for the single-archive Phase 5C statistical gate."""
import csv
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

import phase5c_analysis as analysis

ARCHIVE = Path(__file__).resolve().parents[1]/'results/phase5b/idr-phase5b-holdout-prefix.zip'


class Phase5C(unittest.TestCase):
    def test_frozen_design(self):
        cells=analysis.expected_manifest(12345)
        self.assertEqual(len(cells),280)
        self.assertEqual(len({analysis.cell_name(c) for c in cells}),280)
        for seed in analysis.SEEDS:
            group=[c for c in cells if c['seed']==seed]
            self.assertEqual(len(group),14)
            self.assertTrue(all(c['jobs']==group[0]['jobs'] for c in group))
            self.assertEqual(len(group[0]['jobs']),60)
            for kind,size,repeats in analysis.CASES:
                self.assertEqual(sum((j['kind'],j['size'],j['repeats'])==(kind,size,repeats)
                                     for j in group[0]['jobs']),20)
            for c in group:
                self.assertEqual(c['offsets_ns'],[i*12345 if c['regime']=='paced' else 0
                                                 for i in range(60)])

    def test_reproducible_bootstrap(self):
        self.assertEqual(analysis.bootstrap_mean([-4]*20,seed=9,draws=200),[-4,-4])
        first=analysis.bootstrap_mean([-5,-1,2,10],seed=42,draws=200)
        self.assertEqual(first,analysis.bootstrap_mean([-5,-1,2,10],seed=42,draws=200))
        self.assertTrue(first[0]<1.5<first[1])
        self.assertEqual(analysis.percentile([0,10],.25),2.5)
        with self.assertRaisesRegex(RuntimeError,'independent trace'):
            analysis.bootstrap_mean([1],seed=42)

    def test_pair_by_seed_and_regime(self):
        cells=[]
        for seed in analysis.SEEDS:
            for regime in analysis.REGIMES:
                for policy in analysis.POLICIES:
                    value=22 if policy=='first-fit' else 12 if regime=='burst' else 32
                    cells.append(dict(seed=seed,regime=regime,policy=policy,state='passed',
                                      **{k:value for k in analysis.METRICS}))
        pairs,primary=analysis.comparisons(list(reversed(cells)),True)
        self.assertEqual(len(pairs),240)
        self.assertEqual(primary['burst']['interval_95_us'],[-10,-10])
        self.assertEqual(primary['paced']['interval_95_us'],[10,10])
        self.assertEqual(primary['burst']['negative'],20)
        self.assertEqual(primary['paced']['positive'],20)
        cells=[c for c in cells if not (c['seed']==15101 and c['policy']=='static-eft')]
        _,primary=analysis.comparisons(cells,False)
        self.assertEqual(primary['burst']['n'],19)
        self.assertIsNone(primary['burst']['interval_95_us'])
        with self.assertRaisesRegex(RuntimeError,'missing primary pairs'):
            analysis.comparisons(cells,True)

    def test_archive_default_gate_and_prefix_audit(self):
        with tempfile.TemporaryDirectory() as tmp:
            target=Path(tmp)/'result'
            with self.assertRaisesRegex(RuntimeError,'incomplete holdout'):
                analysis.analyze(ARCHIVE,target)
            self.assertFalse(target.exists())
            result=analysis.analyze(ARCHIVE,target,True)
            self.assertEqual(result['state'],'descriptive_only')
            self.assertEqual(result['audit']['completed'],14)
            self.assertEqual(result['audit']['evaluation']['tasks'],840)
            self.assertEqual(result['audit']['evaluation']['repeats'],10080)
            self.assertEqual(result['audit']['evaluation']['scans'],87467)
            self.assertAlmostEqual(result['primary']['burst']['mean_delta_us'],-852038.7833333334)
            self.assertAlmostEqual(result['primary']['paced']['mean_delta_us'],-627061.85)
            self.assertIsNone(result['primary']['burst']['interval_95_us'])
            self.assertIsNone(result['primary']['paced']['interval_95_us'])
            with (target/'cells.csv').open() as f:
                cells=list(csv.DictReader(f))
            with (target/'pairs.csv').open() as f:
                pairs=list(csv.DictReader(f))
            self.assertEqual(len(cells),280)
            self.assertEqual(sum(c['state']=='unattempted' for c in cells),266)
            self.assertEqual(len(pairs),12)
            self.assertEqual(result,json.loads((target/'analysis.json').read_text()))

    def test_tampered_manifest_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            with zipfile.ZipFile(ARCHIVE) as z:
                for name in ('holdout/status.json','holdout/manifest.json'):
                    z.extract(name,root)
            manifest=root/'holdout/manifest.json'
            cells=json.loads(manifest.read_text())
            cells[0]['jobs'][0]['repeats']=1
            manifest.write_text(json.dumps(cells))
            with self.assertRaisesRegex(RuntimeError,'frozen 20-seed grid'):
                analysis.validate_design(root/'holdout')

    def test_zip_path_escape(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)/'extract'
            root.mkdir()
            archive=root.parent/'bad.zip'
            with zipfile.ZipFile(archive,'w') as z:
                z.writestr('../outside','bad')
            with self.assertRaisesRegex(RuntimeError,'unsafe archive path'):
                analysis.extract_archive(archive,root)
            self.assertFalse((root.parent/'outside').exists())


if __name__=='__main__':
    unittest.main()
