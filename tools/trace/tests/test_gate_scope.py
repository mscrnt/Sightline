"""ROM-free checks for the release trace ledger policy."""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate


class GateScopeTest(unittest.TestCase):
    def test_release_scope_keeps_unknown_recordings_required(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            traces = root / "traces"
            inputs = root / "inputs"
            traces.mkdir()
            inputs.mkdir()
            for name in ("dam", "dam-sweep-agent", "facility-gas", "facility-new"):
                (traces / f"{name}.sltrace").write_bytes(name.encode())
                (inputs / f"{name}.input").write_bytes(b"input")
            ledger = root / "gate-results.json"
            with patch.object(gate, "TRACES", traces), patch.object(gate, "INPUTS", inputs), \
                 patch.object(gate, "LEDGER", ledger):
                records = {
                    name: {"fingerprint": gate.fingerprint(name), "runs": runs}
                    for name, runs in (("dam", 10), ("dam-sweep-agent", 3))
                }
                ledger.write_text(json.dumps(records))
                with patch.object(sys, "argv", ["gate.py", "--status", "--strict-release"]), \
                     contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(gate.main(), 1)  # unknown Facility trace
                (traces / "facility-new.sltrace").unlink()
                with patch.object(sys, "argv", ["gate.py", "--status", "--strict-release"]), \
                     contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(gate.main(), 0)  # listed diagnostic only
                with patch.object(sys, "argv", ["gate.py", "--status", "--strict"]), \
                     contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(gate.main(), 1)  # full audit sees it
                records["dam"]["runs"] = 1
                ledger.write_text(json.dumps(records))
                with patch.object(sys, "argv", ["gate.py", "--status", "--strict-release"]), \
                     contextlib.redirect_stdout(io.StringIO()), \
                     contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(gate.main(), 1)  # one pass is insufficient


if __name__ == "__main__":
    unittest.main()
