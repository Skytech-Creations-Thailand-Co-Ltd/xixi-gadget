import os
import runpy
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

import xixi_meeting

summarize = runpy.run_path(str(Path(__file__).with_name("meeting-notes.py")))["summarize"]


class MeetingTests(unittest.TestCase):
    def test_exact_request(self):
        for text in ("準備開會", "准备开会", "而家開會。", "依家開會", "现在开会", "進入會議功能", "Start the meeting!"):
            self.assertTrue(xixi_meeting.requested(text))
        for text in ("唔好開會", "準備魚", "唔好準備開會", "準備開會嗎？", "不要进入会议功能", "现在开会吗？", "When do we start meeting?"):
            self.assertFalse(xixi_meeting.requested(text))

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
