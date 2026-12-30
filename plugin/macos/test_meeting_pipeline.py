"""Exercise the real adapter entry points with synthetic PCM and fake tools."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import wave
from pathlib import Path


@unittest.skipUnless(sys.platform == "darwin", "macOS adapter")
class AdapterMeetingTest(unittest.TestCase):
    def test_local_handoff(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            home = root / "bin"
            home.mkdir()
            agent = root / ".local/bin/hermes"
            agent.parent.mkdir(parents=True)
            for name in ("sky-voice.py", "xixi_meeting.py", "imac_status.py",
                         "xixi_volume.py", "meeting-notes.py"):
                shutil.copy(Path(__file__).with_name(name), home)
            (home / "xixi-asr").write_text("""#!/bin/sh
case "$1" in
 input.wav) echo '現在開會' ;;
 */segment-0001.wav) echo 'decision to test the prototype' ;;
 */segment-0002.wav) echo 'deadline Friday' ;;
 *) exit 1 ;;
esac
""")
            agent.write_text("""#!/bin/sh
set -eu
test "$4" = '--query-file'
grep -q 'decision to test' "$5"
grep -q 'deadline Friday' "$5"
grep -q 'owners first' "$5"
if grep -q '現在開會' "$5"; then exit 2; fi
echo 'Prototype test due Friday'
""")
            for path in [agent, home / "xixi-asr", home / "meeting-notes.py"]:
                path.chmod(0o700)
            env = dict(HOME=str(root), PATH="/usr/bin:/bin", XIXI_MEETINGS="1",
                       XIXI_MEETING_ALLOWED="1", XIXI_MEETING_WORKSPACE=str(root),
                       XIXI_MEETING_HANDLER=str(home / "meeting-notes.py"),
                       XIXI_NOTES_STYLE="owners first", PYTHONUTF8="1")
            cmd = [sys.executable, "-B", str(home / "sky-voice.py")]
            first = subprocess.run(cmd, input=bytes(6400), env=env, capture_output=True, timeout=10)
            self.assertEqual((first.returncode, first.stdout), (49, b"XIM1"))
            self.assertFalse(list(root.glob("**/notes.md")))
            folder = root / "meeting-test"
            folder.mkdir()
            for i in (1, 2):
                with wave.open(str(folder / f"segment-{i:04d}.wav"), "wb") as audio:
                    audio.setparams((1, 2, 16000, 0, "NONE", "NONE"))
                    audio.writeframes(bytes(6400))
            (folder / "COMPLETE").touch()
            env["XIXI_COMPLETED_MEETING"] = str(folder)
            result = subprocess.run(cmd, input=b"", env=env, capture_output=True, timeout=15)
            self.assertEqual(result.returncode, 0)
            self.assertEqual((folder / "notes.md").read_text(), "Prototype test due Friday\n")
