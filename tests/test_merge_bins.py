import runpy
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


class MergeBinsTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.build = self.root / "build"
        self.build.mkdir()
        for name in ("firmware.bin", "bootloader.bin", "partitions.bin"):
            (self.build / name).write_bytes(b"first build")
        values = {
            "$BUILD_DIR": str(self.build),
            "$PROJECT_DIR": str(self.root),
            "${__get_board_flash_mode(__env__)}": "dio",
            "${__get_board_f_image(__env__)}": "80m",
        }
        self.env = SimpleNamespace(
            subst=values.__getitem__,
            PioPlatform=lambda: SimpleNamespace(get_package_dir=lambda name: str(self.root)),
            AddPostAction=lambda target, action: None,
        )
        script = Path(__file__).resolve().parents[1] / "scripts" / "merge_bins.py"
        self.publish = runpy.run_path(
            str(script), init_globals={"Import": lambda name: None, "env": self.env}
        )["publish"]

    @patch("subprocess.check_call")
    def test_merge_uses_platformio_bootloader_settings(self, check_call):
        self.publish(None, None, self.env)
        command = check_call.call_args.args[0]
        self.assertEqual(command[command.index("--flash_mode") + 1], "dio")
        self.assertEqual(command[command.index("--flash_freq") + 1], "80m")

    @patch("subprocess.check_call")
    def test_incremental_publish_replaces_previous_app_and_merged_image(self, check_call):
        self.publish(None, None, self.env)
        merged = self.root / "dist" / "TDeckPersonalDashboard-full-flash.bin"
        merged.write_bytes(b"stale merged image")
        (self.build / "firmware.bin").write_bytes(b"second build")
        self.publish(None, None, self.env)
        exported = self.root / "dist" / "TDeckPersonalDashboard-app.bin"
        self.assertEqual(exported.read_bytes(), b"second build")
        self.assertFalse(merged.exists())
        self.assertEqual(check_call.call_count, 2)

    @patch("subprocess.check_call")
    def test_build_with_cortana_keys_stays_out_of_dist(self, check_call):
        secrets = self.root / "src" / "cortana" / "cortana_secrets.h"
        secrets.parent.mkdir(parents=True)
        secrets.write_text("#pragma once")
        self.publish(None, None, self.env)
        self.assertFalse((self.root / "dist").exists())
        self.assertTrue((self.root / "dist-private" / "TDeckPersonalDashboard-app.bin").exists())
        merged = Path(check_call.call_args.args[0][check_call.call_args.args[0].index("-o") + 1])
        self.assertEqual(merged.parent.name, "dist-private")


if __name__ == "__main__":
    unittest.main()
