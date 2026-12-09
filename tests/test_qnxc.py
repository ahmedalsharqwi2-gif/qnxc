#!/usr/bin/env python3
"""End-to-end tests for qnxc: each case runs real processes and checks the verdict."""
import json
import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QNXC = os.path.join(ROOT, "cli", "qnxc")


def run(example, config="qnxc.json", extra=None):
    cmd = [sys.executable, QNXC, "run", os.path.join(ROOT, "examples", example),
           "--config", config, "--json", "--no-color"]
    if extra:
        cmd += extra
    p = subprocess.run(cmd, capture_output=True, text=True)
    try:
        report = json.loads(p.stdout)
    except ValueError:
        raise AssertionError("not JSON: %r / %r" % (p.stdout, p.stderr))
    return p.returncode, report


class Verdicts(unittest.TestCase):
    def test_clean_pump(self):
        rc, r = run("pump")
        self.assertEqual(rc, 0)
        self.assertEqual(r["verdict"], "clean")
        self.assertGreaterEqual(r["sends"], 6)
        self.assertEqual(r["hangs"], [])

    def test_clean_chain(self):
        rc, r = run("chain")
        self.assertEqual(rc, 0)
        self.assertEqual(r["verdict"], "clean")

    def test_reply_leak_pump(self):
        rc, r = run("pump", "leak.json")
        self.assertEqual(rc, 1)
        self.assertEqual(r["verdict"], "hang")
        h = r["hangs"]
        self.assertEqual(len(h), 1)
        self.assertEqual(h[0]["kind"], "reply-leak")
        self.assertEqual(h[0]["receive_at"], "pumpd.c:54")
        self.assertEqual(h[0]["peer"], "pumpd")
        self.assertGreater(h[0]["same_site_replies"], 0)

    def test_reply_leak_two_hops(self):
        rc, r = run("chain", "leak.json")
        self.assertEqual(rc, 1)
        kinds = sorted(x["kind"] for x in r["hangs"])
        self.assertEqual(kinds, ["peer-blocked-upstream", "reply-leak"])
        leak = [x for x in r["hangs"] if x["kind"] == "reply-leak"][0]
        self.assertEqual(leak["receive_at"], "act.c:32")
        upstream = [x for x in r["hangs"] if x["kind"] == "peer-blocked-upstream"][0]
        self.assertEqual(upstream["peer"], "ctrl")
        self.assertEqual(upstream["peer_at"], "ctrl.c:45")

    def test_timeout_is_not_a_hang(self):
        rc, r = run("pump", "timeout.json")
        self.assertEqual(rc, 1)
        self.assertEqual(r["verdict"], "timeout")
        self.assertEqual(r["hangs"], [])
        self.assertEqual(len(r["timeouts"]), 1)
        self.assertEqual(r["timeouts"][0]["err"], "ETIMEDOUT")

    def test_failed_send_is_not_a_hang(self):
        rc, r = run("pump", "peergone.json")
        self.assertEqual(rc, 1)
        self.assertEqual(r["verdict"], "failed")
        self.assertEqual(r["hangs"], [])
        self.assertTrue(r["failures"])
        self.assertEqual(r["failures"][0]["err"], "ESRCH")

    def test_report_rerenders_finished_run(self):
        rc, r = run("pump", "leak.json")
        out = subprocess.run([sys.executable, QNXC, "report", r["run_dir"], "--json"],
                             capture_output=True, text=True)
        again = json.loads(out.stdout)
        self.assertEqual(again["verdict"], "hang")
        self.assertEqual(again["hangs"][0]["receive_at"], "pumpd.c:54")


if __name__ == "__main__":
    unittest.main(verbosity=2)
