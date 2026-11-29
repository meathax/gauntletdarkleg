"""Focused regression checks for resumable texture processing without GPU work."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

from PIL import Image
import texture_worker as worker


class WorkerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.models = self.root / 'models'
        self.models.mkdir()
        self.hashes = {}
        for name in ['general', 'terrain']:
            data = name.encode()
            (self.models / (name + '.onnx')).write_bytes(data)
            self.hashes[name] = hashlib.sha256(data).hexdigest()
        recipe = hashlib.sha256((worker.VERSION + json.dumps(self.hashes, sort_keys=True)).encode()).hexdigest()[:16]
        self.pack = self.root / (worker.VERSION + '-' + recipe)
        self.pack.mkdir()
        self.rows = [dict(key=str(i), width=2, height=2, rgba=bytes([i, 0, 0, 255]) * 4,
                          kind=kind) for i, kind in enumerate(['terrain', 'items', 'player'])]

    def cached(self, row):
        Image.new('RGBA', (8, 8), (20, 30, 40, 255)).save(self.pack / (row['key'] + '.png'))

    def run_worker(self):
        with patch.object(sys, 'argv', ['worker', '--disk', 'unused', '--out', str(self.root), '--models', str(self.models)]), \
             patch.object(worker.gdl_disk, 'FsysDisk'), \
             patch.object(worker, 'catalogue', return_value=(self.rows, [])):
            worker.main()

    def test_complete_resume_does_not_load_models_or_rewrite_images(self):
        for row in self.rows:
            self.cached(row)
        before = {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in self.pack.glob('*.png')}
        with patch.object(worker.ort, 'InferenceSession', side_effect=AssertionError('Unnecessary GPU initialization')):
            self.run_worker()
        after = {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in self.pack.glob('*.png')}
        self.assertEqual(before, after)
        self.assertTrue((self.root / 'CURRENT').exists())

    def test_only_missing_model_is_loaded_once(self):
        self.cached(self.rows[0])
        def upscale(row, sessions):
            sessions['general']
            return Image.new('RGBA', (8, 8))
        with patch.object(worker.ort, 'InferenceSession', return_value=object()) as session, \
             patch.object(worker, 'upscale', side_effect=upscale):
            self.run_worker()
        self.assertEqual(session.call_count, 1)
        self.assertTrue(session.call_args.args[0].endswith('general.onnx'))

    def test_progress_writes_are_throttled(self):
        self.cached(self.rows[0])
        self.rows = [self.rows[0]] * 100
        with patch.object(worker, 'atomic', wraps=worker.atomic) as atomic, \
             patch.object(worker.time, 'monotonic', return_value=1.0):
            self.run_worker()
        writes = [c for c in atomic.call_args_list if c.args[0].name == 'progress.txt']
        self.assertLessEqual(len(writes), 3)

    def test_cancel_before_scan(self):
        (self.root / 'cancel').touch()
        with patch.object(sys, 'argv', ['worker', '--disk', 'unused', '--out', str(self.root)]), \
             patch.object(worker.gdl_disk, 'FsysDisk') as disk, \
             patch.object(worker, 'catalogue') as scan:
            with self.assertRaises(InterruptedError):
                worker.main()
            disk.assert_not_called()
            scan.assert_not_called()
        self.assertFalse((self.root / 'CURRENT').exists())


if __name__ == '__main__':
    unittest.main()
