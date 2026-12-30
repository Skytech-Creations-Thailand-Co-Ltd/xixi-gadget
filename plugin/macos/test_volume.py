#!/usr/bin/env python3
"""Unit tests for the built-in gadget speaker volume command parser.

Contract under test (xixi_volume.volume_request):
  * "大聲啲" / "音量大一点" / "大聲一點" / "louder"        -> 101
  * "細聲啲" / "小声一点" / "quieter"                     -> 102
  * "音量八十" / "音量調到80%" / "volume 75"               -> 80 / 80 / 75
  * questions, negations, requests aimed at an iMac/phone,
    unrelated speech, and values above 100               -> None
  * strict whole-phrase matching only.

Run:  python3 -m unittest test_volume
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from xixi_volume import volume_request  # noqa: E402


LOUD = 101
QUIET = 102


class VolumeRequestTest(unittest.TestCase):
    def test_loud_phrases(self):
        for phrase in ("大聲啲", "音量大一点", "大聲一點", "請大聲啲", "louder"):
            with self.subTest(phrase=phrase):
                self.assertEqual(volume_request(phrase), LOUD)

    def test_quiet_phrases(self):
        for phrase in ("細聲啲", "小声一点", "quieter"):
            with self.subTest(phrase=phrase):
                self.assertEqual(volume_request(phrase), QUIET)

    def test_numeric_volume(self):
        cases = (
            ("音量八十", 80),
            ("音量調到80%", 80),
            ("volume 75", 75),
            ("volume 100", 100),
        )
        for phrase, expected in cases:
            with self.subTest(phrase=phrase):
                result = volume_request(phrase)
                self.assertIsInstance(result, int)
                self.assertEqual(result, expected)

    def test_questions_rejected(self):
        for phrase in ("大聲啲?", "大聲啲嗎", "可以大聲啲嗎", "音量調到80%?", "volume 75?"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))

    def test_negations_rejected(self):
        for phrase in ("唔好大聲啲", "不要大聲啲", "不要細聲啲", "not louder"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))

    def test_other_device_requests_rejected(self):
        for phrase in ("iMac 大聲啲", "手機大聲啲", "iphone volume 75", "電腦大聲啲"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))

    def test_unrelated_speech_rejected(self):
        for phrase in ("", "hello", "今日天氣點", "幫我查天氣"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))

    def test_out_of_range_rejected(self):
        for phrase in ("volume 150", "音量調到120%", "音量一百二十"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))

    def test_whole_phrase_matching_only(self):
        for phrase in ("如果大聲啲", "大聲啲一點", "louder please", "set volume 75"):
            with self.subTest(phrase=phrase):
                self.assertIsNone(volume_request(phrase))


if __name__ == "__main__":
    unittest.main()
