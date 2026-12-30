"""The last UI connect is remembered (data_dir/interface.json) for the next start; a UI disconnect forgets it.

    python3 -m unittest discover tools
"""
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from canopy import paths  # noqa: E402


class IfaceRemember(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="canopy-test-")
        paths.configure(self.tmp)
        from canopy.model import Canopy
        from canopy.api import Api
        self.c = Canopy(period=15.0, record=False)
        self.api = Api(self.c)

    def tearDown(self):
        self.c.set_source(None, {"type": "none", "connected": False})
        time.sleep(0.3)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def saved(self):
        return paths.read_json(paths.IFACE_FILE)

    def test_ui_connect_kept_and_resumed(self):
        self.assertEqual(self.api.connect({"adapter": "sim", "sim_nodes": 4, "port": ""})[0], 200)
        self.assertEqual(self.saved(), {"adapter": "sim", "sim_nodes": 4})
        self.assertEqual(self.api.remembered_iface(), {"adapter": "sim", "sim_nodes": 4})

    def test_start_connect_not_kept(self):
        # the config's / command line's connect at start (main.py) does not overwrite the UI's choice
        self.api.remember_iface({"adapter": "at_spi", "port": "/dev/spidev0.0"})
        self.assertEqual(self.api.connect({"adapter": "sim", "sim_nodes": 3}, remember=False)[0], 200)
        self.assertEqual(self.saved()["adapter"], "at_spi")

    def test_failed_connect_not_kept(self):
        self.api.remember_iface({"adapter": "sim"})
        self.assertEqual(self.api.connect({"adapter": "cli", "port": ""})[0], 400)
        self.assertEqual(self.saved(), {"adapter": "sim"})

    def test_ui_disconnect_forgets(self):
        self.assertEqual(self.api.connect({"adapter": "sim", "sim_nodes": 3})[0], 200)
        self.assertTrue(os.path.isfile(paths.IFACE_FILE))
        self.assertEqual(self.api.disconnect()[0], 200)
        self.assertFalse(os.path.exists(paths.IFACE_FILE))
        self.assertIsNone(self.api.remembered_iface())
        self.assertEqual(self.api.disconnect()[0], 200)      # nothing to forget: still fine

    def test_device_fields_only(self):
        # at_spi's program / FIFO / log come from the config only, never from a body: not kept either
        self.api.remember_iface({"adapter": "at_spi", "port": "/dev/spidev0.0", "console": "/tmp/x",
                                 "fifo": "/tmp/f", "tree_poll_s": 60})
        self.assertEqual(self.saved(), {"adapter": "at_spi", "port": "/dev/spidev0.0", "tree_poll_s": 60})

    def test_replay_and_garbage_not_resumed(self):
        self.api.remember_iface({"adapter": "replay", "file": "x.jsonl"})
        self.assertIsNone(self.saved())
        paths.write_json(paths.IFACE_FILE, {"adapter": "bogus"})
        self.assertIsNone(self.api.remembered_iface())
        with open(paths.IFACE_FILE, "w") as f:
            f.write("{not json")
        self.assertIsNone(self.api.remembered_iface())       # set aside, not a crash


if __name__ == "__main__":
    unittest.main()
