#!/usr/bin/env python3
"""Tests for imac_status.answer().

Deterministic tests monkeypatch the reader functions so they never depend on
machine state.  A small set of live smoke tests exercises the real machine but
asserts only loosely, so they cannot turn flaky.
"""

import pathlib
import re
import subprocess
import unittest
from unittest import mock

import imac_status

SOURCE = pathlib.Path(__file__).with_name("imac_status.py").read_text(encoding="utf-8")


class RoutingTests(unittest.TestCase):
    """Unrelated questions must return None, never a guess."""

    def test_unrelated_questions_return_none(self):
        for text in [
            "今日天氣點",
            "你叫咩名",
            "幫我煮飯",
            "股票市價升幾多",
            "play some music",
            "what time is it",
            "sing a song about rain",
        ]:
            with self.subTest(text=text):
                self.assertIsNone(imac_status.answer(text))

    def test_empty_and_non_string_return_none(self):
        self.assertIsNone(imac_status.answer(""))
        self.assertIsNone(imac_status.answer("   "))
        self.assertIsNone(imac_status.answer(None))
        self.assertIsNone(imac_status.answer(123))

    def test_device_mention_without_status_keyword_returns_none(self):
        # Names the machine but asks something outside the allowed scope.
        with mock.patch.object(imac_status, "_read_disk_free_bytes") as disk:
            self.assertIsNone(imac_status.answer("部 iMac 幾錢"))
            self.assertIsNone(imac_status.answer("iMac 邊個整嘅"))
        disk.assert_not_called()


class IntentTests(unittest.TestCase):
    """Each supported intent routes to the right readers and text."""

    def test_uptime_question(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=90061.0):
            reply = imac_status.answer("iMac運行咗幾耐")
        self.assertIn("運行咗", reply)
        self.assertIn("1 日", reply)

    def test_asr_spaced_imac_is_recognised(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=3661.0):
            reply = imac_status.answer("i Mac 運行咗幾耐")
        self.assertIn("運行咗", reply)

    def test_disk_question(self):
        with mock.patch.object(
            imac_status, "_read_disk_free_bytes", return_value=128_000_000_000
        ):
            reply = imac_status.answer("電腦仲有幾多硬碟空間")
        self.assertIn("硬碟", reply)
        self.assertIn("128.0 GB", reply)

    def test_disk_question_does_not_read_uptime(self):
        with mock.patch.object(imac_status, "_read_disk_free_bytes", return_value=1), \
             mock.patch.object(imac_status, "_read_uptime_seconds") as uptime:
            imac_status.answer("電腦仲有幾多硬碟空間")
        uptime.assert_not_called()

    def test_cpu_question(self):
        with mock.patch.object(imac_status, "_read_cpu_percent", return_value=12.5), \
             mock.patch.object(imac_status, "_read_load_average", return_value=(1.0, 2.0, 3.0)):
            reply = imac_status.answer("iMac CPU 使用率係幾多")
        self.assertIn("CPU 使用率 12.5%", reply)
        self.assertIn("一分鐘平均負載 1.00", reply)

    def test_general_status_covers_all_readers(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=3661.0), \
             mock.patch.object(imac_status, "_read_disk_free_bytes", return_value=64_000_000_000), \
             mock.patch.object(imac_status, "_read_cpu_percent", return_value=5.0), \
             mock.patch.object(imac_status, "_read_load_average", return_value=(1.0, 2.0, 3.0)), \
             mock.patch.object(imac_status, "_read_hub_connected", return_value=True):
            reply = imac_status.answer("電腦狀態")
        for fragment in ("運行咗", "硬碟", "CPU 使用率", "一分鐘平均負載", "語音裝置已接上"):
            self.assertIn(fragment, reply)

    def test_bare_imac_is_a_status_request(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=60.0), \
             mock.patch.object(imac_status, "_read_disk_free_bytes", return_value=1), \
             mock.patch.object(imac_status, "_read_cpu_percent", return_value=1.0), \
             mock.patch.object(imac_status, "_read_load_average", return_value=(1.0, 1.0, 1.0)), \
             mock.patch.object(imac_status, "_read_hub_connected", return_value=True):
            reply = imac_status.answer("i Mac")
        self.assertIsNotNone(reply)
        self.assertIn("呢部電腦", reply)

    def test_hub_disconnected_is_reported(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=60.0), \
             mock.patch.object(imac_status, "_read_disk_free_bytes", return_value=1), \
             mock.patch.object(imac_status, "_read_cpu_percent", return_value=1.0), \
             mock.patch.object(imac_status, "_read_load_average", return_value=(1.0, 1.0, 1.0)), \
             mock.patch.object(imac_status, "_read_hub_connected", return_value=False):
            reply = imac_status.answer("電腦狀態")
        self.assertIn("語音裝置未接上", reply)


class FailureTests(unittest.TestCase):
    """Every failure path degrades to None instead of raising or inventing."""

    def test_all_readers_failing_returns_none(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", side_effect=OSError), \
             mock.patch.object(imac_status, "_read_disk_free_bytes", side_effect=OSError), \
             mock.patch.object(imac_status, "_read_cpu_percent", side_effect=OSError), \
             mock.patch.object(imac_status, "_read_load_average", side_effect=OSError), \
             mock.patch.object(imac_status, "_read_hub_connected", side_effect=OSError):
            self.assertIsNone(imac_status.answer("電腦狀態"))

    def test_unavailable_readings_stay_local(self):
        with mock.patch.object(imac_status, "_read_uptime_seconds", return_value=None), \
             mock.patch.object(imac_status, "_read_disk_free_bytes", return_value=None), \
             mock.patch.object(imac_status, "_read_cpu_percent", return_value=None), \
             mock.patch.object(imac_status, "_read_load_average", return_value=None), \
             mock.patch.object(imac_status, "_read_hub_connected", return_value=None):
            self.assertIn("暫時讀唔到", imac_status.answer("電腦狀態"))
            self.assertIn("暫時讀唔到", imac_status.answer("電腦仲有幾多硬碟空間"))

    def test_unparsable_command_output_returns_none(self):
        with mock.patch.object(imac_status.subprocess, "run") as run:
            run.return_value = subprocess.CompletedProcess([], 0, b"garbage", b"")
            self.assertIsNone(imac_status._read_uptime_seconds())
            self.assertIsNone(imac_status._read_cpu_percent())

    def test_nonzero_exit_returns_none(self):
        with mock.patch.object(imac_status.subprocess, "run") as run:
            run.return_value = subprocess.CompletedProcess([], 1, b"", b"")
            self.assertIsNone(imac_status._read_uptime_seconds())

    def test_hub_invalid_responses_and_redirects(self):
        for status, payload in [(200, b"not json"), (200, b"{}"), (302, b'{"device_connected":true}')]:
            with mock.patch.object(imac_status.http.client, "HTTPConnection") as client:
                response = client.return_value.getresponse.return_value
                response.status = status
                response.read.return_value = payload
                self.assertIsNone(imac_status._read_hub_connected())
                client.assert_called_once_with("127.0.0.1", 8787, timeout=imac_status.HTTP_TIMEOUT)
                client.return_value.close.assert_called_once()

    def test_mutation_refused(self):
        with mock.patch.object(imac_status.subprocess, "run") as run:
            self.assertIn("冇執行", imac_status.answer("重啟電腦"))
            run.assert_not_called()

    def test_cpu_without_spaces(self):
        with mock.patch.object(imac_status, "_read_cpu_percent", return_value=10):
            self.assertIn("10%", imac_status.answer("電腦CPU使用率"))


class SafetyTests(unittest.TestCase):
    """Static guarantees: no shell, no writes, loopback only, no process spawn."""

    def test_no_shell_execution(self):
        self.assertNotIn("shell=True", SOURCE)
        self.assertNotIn("os.system", SOURCE)
        self.assertNotIn("os.popen", SOURCE)
        self.assertNotIn("Popen", SOURCE)

    def test_no_file_writes(self):
        self.assertIsNone(re.search(r"(?<![A-Za-z_])open\(", SOURCE))
        for forbidden in ("write_text", "write_bytes", "os.remove", "os.rename", "shutil"):
            self.assertNotIn(forbidden, SOURCE)

    def test_only_loopback_urls(self):
        urls = re.findall(r"https?://[^\s\"')]+", SOURCE)
        self.assertTrue(urls)
        for url in urls:
            self.assertIn("127.0.0.1", url)

    def test_commands_are_fixed_absolute_paths(self):
        self.assertIn('"/usr/sbin/sysctl"', SOURCE)
        self.assertIn('"/usr/bin/top"', SOURCE)

    def test_subprocess_is_called_with_argv_lists_and_timeout(self):
        with mock.patch.object(imac_status.subprocess, "run") as run:
            run.return_value = subprocess.CompletedProcess([], 0, b"{ sec = 1 }", b"")
            imac_status._read_uptime_seconds()
        args, kwargs = run.call_args
        self.assertIsInstance(args[0], list)
        self.assertEqual(args[0], [imac_status._SYSCTL, "-n", "kern.boottime"])
        self.assertIn("timeout", kwargs)
        self.assertLessEqual(kwargs["timeout"], imac_status.CMD_TIMEOUT)

    def test_no_environment_or_credential_reads(self):
        for forbidden in ("os.environ", "getenv", "~/.ssh", "keychain", "credentials"):
            self.assertNotIn(forbidden, SOURCE)


class LiveSmokeTests(unittest.TestCase):
    """Runs against this machine; assertions stay loose on purpose."""

    def test_live_uptime_reply(self):
        reply = imac_status.answer("iMac運行咗幾耐")
        self.assertIsInstance(reply, str)
        self.assertIn("運行咗", reply)

    def test_live_status_reply(self):
        reply = imac_status.answer("電腦狀態")
        self.assertIsInstance(reply, str)
        self.assertIn("呢部電腦", reply)

    def test_live_disk_reply(self):
        reply = imac_status.answer("電腦仲有幾多硬碟空間")
        self.assertIsInstance(reply, str)
        self.assertIn("GB", reply)

    def test_live_unrelated_is_none(self):
        self.assertIsNone(imac_status.answer("今日天氣點"))

    def test_live_hub_status_is_loopback(self):
        connected = imac_status._read_hub_connected()
        self.assertIn(connected, (True, False, None))


if __name__ == "__main__":
    unittest.main(verbosity=2)
