#!/usr/bin/env python3
"""End-to-end tests for qnxc: each case runs real processes and checks the verdict."""
import json
import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QNXC = os.path.join(ROOT, "cli", "qnxc")


def line_of(relpath, needle):
    """The 1-based line in a source file holding needle, so the tests check the
    reported call site against the source instead of a frozen line number."""
    with open(os.path.join(ROOT, relpath)) as fh:
        for i, line in enumerate(fh, 1):
            if needle in line:
                return i
    raise AssertionError("%s not found in %s" % (needle, relpath))


def site(relpath, needle):
    return "%s:%d" % (os.path.basename(relpath), line_of(relpath, needle))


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
    def setUp(self):
        for exe in ("examples/pump/pumpd", "examples/pump/probe",
                    "examples/chain/act", "examples/chain/ctrl", "examples/chain/run"):
            if not os.path.exists(os.path.join(ROOT, exe)):
                raise AssertionError("%s missing: run make first" % exe)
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
        self.assertEqual(h[0]["receive_at"],
                         site("examples/pump/pumpd.c", "MsgReceive("))
        self.assertEqual(h[0]["peer"], "pumpd")
        self.assertGreater(h[0]["same_site_replies"], 0)

    def test_reply_leak_two_hops(self):
        rc, r = run("chain", "leak.json")
        self.assertEqual(rc, 1)
        kinds = sorted(x["kind"] for x in r["hangs"])
        self.assertEqual(kinds, ["peer-blocked-upstream", "reply-leak"])
        leak = [x for x in r["hangs"] if x["kind"] == "reply-leak"][0]
        self.assertEqual(leak["receive_at"],
                         site("examples/chain/act.c", "MsgReceive("))
        upstream = [x for x in r["hangs"] if x["kind"] == "peer-blocked-upstream"][0]
        self.assertEqual(upstream["peer"], "ctrl")
        self.assertEqual(upstream["peer_at"],
                         site("examples/chain/ctrl.c", "MsgSend("))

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

    def test_failing_program_is_not_clean(self):
        rc, r = run("pump", "noserver.json")
        self.assertEqual(rc, 1)
        self.assertEqual(r["verdict"], "failed")
        self.assertEqual(r["hangs"], [])
        self.assertEqual(r["bad_exits"][0]["name"], "probe")
        self.assertIn("cannot open", r["bad_exits"][0]["log"])

    def test_every_reply_is_counted(self):
        # rcvid is reused by a serial server, so a counter keyed on it alone
        # reported 1 reply for a clean 6-send run while the verdict said clean.
        rc, r = run("chain")
        self.assertEqual(rc, 0)
        self.assertEqual(r["sends"], 6)
        self.assertEqual(r["replies"], 6)

    def test_leak_counts_the_answered_messages_at_the_site(self):
        rc, r = run("chain", "leak.json")
        act = [h for h in r["hangs"]
               if h["receive_at"] == site("examples/chain/act.c", "MsgReceive(")]
        self.assertEqual(len(act), 1)
        self.assertEqual(act[0]["same_site_replies"], 2)

    def test_dropped_message_leaves_the_server_idle(self):
        rc, r = run("chain", "leak.json")
        act = [p for p in r["procs"] if p["name"] == "act"][0]
        self.assertEqual(act["state"], "RECEIVE-waiting")

    def test_report_rerenders_finished_run(self):
        rc, r = run("pump", "leak.json")
        out = subprocess.run([sys.executable, QNXC, "report", r["run_dir"], "--json"],
                             capture_output=True, text=True)
        again = json.loads(out.stdout)
        self.assertEqual(again["verdict"], "hang")
        self.assertEqual(again["hangs"][0]["receive_at"],
                         site("examples/pump/pumpd.c", "MsgReceive("))


class Init(unittest.TestCase):
    def setUp(self):
        import tempfile
        self.dir = tempfile.mkdtemp()
        for name, body in (("serv.c", 'name_attach(NULL, "x", 0);\n'),
                           ("mid.c", 'name_attach(NULL, "y", 0); MsgSend(0, 0, 0, 0, 0);\n'),
                           ("cli.c", 'name_open("x", 0); MsgSend(0, 0, 0, 0, 0);\n')):
            with open(os.path.join(self.dir, name), "w") as fh:
                fh.write(body)

    def tearDown(self):
        import shutil
        shutil.rmtree(self.dir)

    def test_init_orders_servers_before_clients(self):
        p = subprocess.run([sys.executable, QNXC, "init", self.dir],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        with open(os.path.join(self.dir, "qnxc.json")) as fh:
            cfg = json.load(fh)
        self.assertEqual([x["name"] for x in cfg["procs"]], ["serv", "mid", "cli"])
        self.assertNotIn("delay_ms", cfg["procs"][0])
        self.assertEqual(cfg["procs"][-1]["delay_ms"], 200)

    def test_init_refuses_to_overwrite(self):
        subprocess.run([sys.executable, QNXC, "init", self.dir], capture_output=True)
        again = subprocess.run([sys.executable, QNXC, "init", self.dir],
                               capture_output=True, text=True)
        self.assertEqual(again.returncode, 1)
        self.assertIn("already exists", again.stderr)
        forced = subprocess.run([sys.executable, QNXC, "init", self.dir, "--force"],
                                capture_output=True, text=True)
        self.assertEqual(forced.returncode, 0, forced.stderr)


class Export(unittest.TestCase):
    def setUp(self):
        import tempfile
        self.dir = tempfile.mkdtemp()
        self.rc, self.run = run("chain", "leak.json")

    def tearDown(self):
        import shutil
        shutil.rmtree(self.dir)

    def export(self, name):
        out = os.path.join(self.dir, name)
        p = subprocess.run([sys.executable, QNXC, "export", self.run["run_dir"], out],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        with open(out) as fh:
            return fh.read()

    def test_svg_is_standalone_and_names_the_cause(self):
        body = self.export("graph.svg")
        self.assertTrue(body.startswith("<svg"))
        self.assertIn("never replied", body)
        self.assertNotIn("<script", body)
        self.assertNotIn("http://", body.split("<svg", 1)[1].replace(
            "http://www.w3.org/2000/svg", ""))

    def test_html_wraps_the_same_graph(self):
        body = self.export("graph.html")
        self.assertIn("<svg", body)
        self.assertIn("never replied", body)
        self.assertNotIn("<script", body)


if __name__ == "__main__":
    unittest.main(verbosity=2)
