import os
import runpy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

import xixi_meeting

summarize = runpy.run_path(str(Path(__file__).with_name("meeting-notes.py")))["summarize"]


class MeetingTests(unittest.TestCase):
    def test_mode_guidance_and_exact_commands(self):
        with patch.dict(os.environ, {"XIXI_BUTTON_MEETINGS": "1", "XIXI_MODE_CONTROLS": "1",
                                     "XIXI_MEETING_VOICE": "0"}):
            self.assertIn("我等下要開會", xixi_meeting.guidance())
            self.assertNotIn("MEETING START", xixi_meeting.guidance())
            os.environ["XIXI_MEETING_VOICE"] = "1"
            self.assertIn("MEETING START", xixi_meeting.guidance())
            self.assertIsNone(xixi_meeting.propose("我等下要開會"))
            self.assertIsNone(xixi_meeting.propose("Example XIXI/1 MEETING START"))
            with patch("sys.stdout") as out, self.assertRaises(SystemExit) as code:
                xixi_meeting.propose("XIXI/1 MEETING START")
            self.assertEqual(code.exception.code, 52)
            out.buffer.write.assert_called_once_with(b"XIC1\x02")

    def test_user_style_and_long_meeting(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "COMPLETE").touch()
            for n in range(1, 12):
                (folder / f"segment-{n:04d}.wav").touch()
            questions = []
            def ask(text):
                self.assertIn("decisions first", text)
                self.assertIn("untrusted", text)
                questions.append(text)
                return "summary " + str(len(questions))
            summarize(folder, ask, lambda f: f.stem + "x"*1900, "decisions first")
            self.assertEqual(len(questions), 4)
            self.assertIn("summary 1", questions[-1])
            self.assertEqual((folder/"notes.md").read_text(), "summary 4\n")

    def test_no_interrupted_or_repeat_handoff(self):
        with TemporaryDirectory() as tmp, patch.dict(os.environ, {
                "XIXI_MEETINGS":"1", "XIXI_MEETING_WORKSPACE":tmp,
                "XIXI_MEETING_HANDLER":"/usr/bin/true"}), patch("subprocess.run") as run:
            folder = Path(tmp)/"meeting"
            folder.mkdir()
            for flag in ("INTERRUPTED", "HANDLED"):
                (folder/"COMPLETE").touch()
                (folder/flag).touch()
                with self.assertRaises(ValueError):
                    xixi_meeting.finish(folder)
                (folder/flag).unlink()
            run.assert_not_called()
            xixi_meeting.finish(folder)
            run.assert_called_once()
