#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/sd_replace.c: the SD upload replace and its recovery.

tools/sd_replace_check.c runs one commit or recover on a directory; rename
refuses an existing destination as FatFs does, and CRASH_AT=k ends the
process before its k-th rename/remove/fclose, as a power cut between two
FatFs operations would. SDR_LIE_AT, SDR_FAIL_AT and SDR_HALF_AT=n make the n-th
rename report failure after taking full effect, no effect, or half effect (both
names on one file, a hard link here). usage: make host-test
"""
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OLD = b"old contents\n" * 100
NEW = b"new contents\n" * 150
NAME = "clip.slr"
TMP, BAK, JNL = "~upload.tmp", "~upload.old", "~upload.jnl"
JR, JN = b"R" + NAME.encode() + b"\n", b"N" + NAME.encode() + b"\n"
FAULTS = {"lie": "SDR_LIE_AT", "fail": "SDR_FAIL_AT", "half": "SDR_HALF_AT"}


class SdReplaceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="sdr")
        cls.exe = os.path.join(cls.dir, "sd_replace_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-D_POSIX_C_SOURCE=200809L",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-Wl,--wrap=rename,--wrap=remove,--wrap=fclose",
               "-I", "main", "main/sd_replace.c", "tools/sd_replace_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)
        cls.count = 0

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    # ---- helpers ----

    def card(self, files):
        """A fresh directory. files: name -> bytes, or name -> dict (a folder with those files)."""
        SdReplaceTest.count += 1
        d = os.path.join(self.dir, "c%d" % SdReplaceTest.count)
        os.mkdir(d)
        for name, data in files.items():
            p = os.path.join(d, name)
            if isinstance(data, dict):
                os.mkdir(p)
                for sub, sdata in data.items():
                    with open(os.path.join(p, sub), "wb") as f:
                        f.write(sdata)
            else:
                with open(p, "wb") as f:
                    f.write(data)
        return d

    def run_h(self, *args, crash=None, lie=None, fail=None, half=None):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        env.pop("CRASH_AT", None)
        for var in FAULTS.values():
            env.pop(var, None)
        if crash is not None:
            env["CRASH_AT"] = str(crash)
        for kind, n in (("lie", lie), ("fail", fail), ("half", half)):
            if n is not None:
                env[FAULTS[kind]] = str(n)
        r = subprocess.run([self.exe, *args], cwd=ROOT, capture_output=True, text=True, env=env)
        out = r.stdout.split()
        self.last_out = out
        return r.returncode, (out[0] if out else ""), r.stderr

    def read(self, d, name):
        with open(os.path.join(d, name), "rb") as f:
            return f.read()

    def snapshot(self, d):
        s = {}
        for name in sorted(os.listdir(d)):
            p = os.path.join(d, name)
            if os.path.isdir(p):
                s[name] = ("DIR:" + ",".join(sorted(os.listdir(p))), os.lstat(p).st_nlink)
            else:
                s[name] = (self.read(d, name), os.lstat(p).st_nlink)
        return s

    def assert_clean(self, d, allowed):
        """Only NAME may be left, holding one of `allowed` (None: absent). Returns its contents."""
        names = sorted(os.listdir(d))
        self.assertEqual([n for n in names if n != NAME], [], "left over: %r" % names)
        got = self.read(d, NAME) if NAME in names else None
        self.assertIn(got, allowed)
        return got

    def recover_from(self, d, allowed):
        """Recovery from the state in d, itself cut at every point and run again, ends clean."""
        j = 1
        while True:
            d2 = "%s.r%d" % (d, j)
            shutil.copytree(d, d2)
            rc, res, err = self.run_h("recover", d2, crash=j)
            if rc == 0:
                self.assertIn(res, ("OK", "RECOVERED"), err)
                self.assert_clean(d2, allowed)
                return
            self.assertEqual(rc, 3, err)
            rc, res, err = self.run_h("recover", d2)
            self.assertEqual(rc, 0, err)
            self.assertIn(res, ("OK", "RECOVERED"), err)
            self.assert_clean(d2, allowed)
            j += 1

    def crash_every_point(self, files, allowed, mode):
        """Cut the commit before each of its operations, then recover. Returns the number of cuts."""
        k = 1
        while True:
            d = self.card(files)
            rc, res, err = self.run_h("commit", d, NAME, crash=k)
            if rc == 0:
                self.assertEqual(res, "OK", err)
                self.assertEqual(self.assert_clean(d, (NEW,)), NEW)
                return k - 1
            self.assertEqual(rc, 3, err)
            with self.subTest(crash_at=k):
                jnl = os.path.join(d, JNL)
                if os.path.isfile(jnl) and os.path.getsize(jnl) > 0:
                    self.assertEqual(self.read(d, JNL)[:1], mode)
                self.recover_from(d, allowed)
            k += 1

    # ---- tests ----

    def test_replace_existing(self):
        d = self.card({NAME: OLD, TMP: NEW})
        rc, res, err = self.run_h("commit", d, NAME)
        self.assertEqual((rc, res), (0, "OK"), err)
        self.assertEqual(self.assert_clean(d, (NEW,)), NEW)

    def test_new_file(self):
        d = self.card({TMP: NEW})
        rc, res, err = self.run_h("commit", d, NAME)
        self.assertEqual((rc, res), (0, "OK"), err)
        self.assertEqual(self.assert_clean(d, (NEW,)), NEW)

    def test_directory_target_refused(self):
        d = self.card({NAME: {"a.txt": b"a"}, "other.slr": OLD, TMP: NEW})
        rc, res, err = self.run_h("commit", d, NAME)
        self.assertEqual((rc, res), (0, "NOT_FILE"), err)
        self.assertEqual(sorted(os.listdir(d)), [NAME, "other.slr"])
        self.assertEqual(os.listdir(os.path.join(d, NAME)), ["a.txt"])
        with open(os.path.join(d, TMP), "wb") as f:
            f.write(NEW)
        rc, res, err = self.run_h("commit", d, "other.slr")
        self.assertEqual((rc, res), (0, "OK"), err)
        self.assertEqual(sorted(os.listdir(d)), [NAME, "other.slr"])
        self.assertEqual(self.read(d, "other.slr"), NEW)

    def test_crash_replace_every_point(self):
        self.assertGreaterEqual(self.crash_every_point({NAME: OLD, TMP: NEW}, (OLD, NEW), b"R"), 6)

    def test_crash_new_file_every_point(self):
        self.assertGreaterEqual(self.crash_every_point({TMP: NEW}, (None, NEW), b"N"), 5)

    def test_torn_rename_left_alone(self):
        cases = {
            "R, name and ~upload.old one file": ({NAME: OLD, TMP: NEW}, NAME, BAK, b"R"),
            "R, name and ~upload.tmp one file": ({NAME: NEW, BAK: OLD}, NAME, TMP, b"R"),
            "N, name and ~upload.tmp one file": ({NAME: NEW}, NAME, TMP, b"N"),
        }
        for label, (files, src, dst, mode) in cases.items():
            with self.subTest(label):
                d = self.card(dict(files, **{JNL: mode + NAME.encode() + b"\n"}))
                os.link(os.path.join(d, src), os.path.join(d, dst))
                before = self.snapshot(d)
                rc, res, err = self.run_h("recover", d)
                self.assertEqual((rc, res), (0, "STUCK"), err)
                self.assertEqual(self.snapshot(d), before)

    def test_empty_journal(self):
        d = self.card({NAME: OLD, TMP: NEW, JNL: b""})
        rc, res, err = self.run_h("recover", d)
        self.assertEqual((rc, res), (0, "RECOVERED"), err)
        self.assertEqual(self.assert_clean(d, (OLD,)), OLD)

    def test_bad_journal(self):
        outside = os.path.join(self.dir, "x")
        for jnl in (b"R../x\n", b"Rclip.slr", b"Xclip.slr\n", b"R" + b"a" * 65 + b"\n", b"R.clip\n"):
            with self.subTest(journal=jnl):
                d = self.card({BAK: OLD, TMP: NEW, JNL: jnl})
                rc, res, err = self.run_h("recover", d)
                self.assertEqual((rc, res), (0, "RECOVERED"), err)
                self.assertEqual(os.listdir(d), [])
                self.assertFalse(os.path.exists(outside))

    def test_orphans_without_journal(self):
        d = self.card({NAME: OLD, BAK: b"stray", TMP: b"stray"})
        rc, res, err = self.run_h("recover", d)
        self.assertEqual((rc, res), (0, "OK"), err)
        self.assertEqual(self.assert_clean(d, (OLD,)), OLD)

    def test_stale_old_dir_blocks_replace(self):
        files = {NAME: OLD, BAK: {"a.txt": b"a"}, TMP: NEW}
        d = self.card(files)
        rc, res, err = self.run_h("commit", d, NAME)
        self.assertEqual((rc, res), (0, "FAILED"), err)
        self.assertEqual(sorted(os.listdir(d)), [NAME, BAK])
        self.assertEqual(self.read(d, NAME), OLD)
        k = 1
        while True:
            d = self.card(files)
            rc, res, err = self.run_h("commit", d, NAME, crash=k)
            if rc == 0:
                break
            rc, res, err = self.run_h("recover", d)
            with self.subTest(crash_at=k):
                self.assertEqual(rc, 0, err)
                self.assertIn(res, ("OK", "RECOVERED"))
                self.assertEqual(self.read(d, NAME), OLD)
                self.assertEqual(os.listdir(os.path.join(d, BAK)), ["a.txt"])
            k += 1
        d = self.card({BAK: {"a.txt": b"a"}, TMP: NEW})
        rc, res, err = self.run_h("commit", d, "u.slr")
        self.assertEqual((rc, res), (0, "OK"), err)
        self.assertEqual(self.read(d, "u.slr"), NEW)


    def test_failed_rename_that_took_effect(self):
        """rename() may report failure after FatFs applied it (error at its sync): nothing may be destroyed."""
        for label, files, allowed in (("replace", {NAME: OLD, TMP: NEW}, (OLD, NEW)),
                                      ("new file", {TMP: NEW}, (None, NEW))):
            n = 1
            while True:
                d = self.card(files)
                rc, res, err = self.run_h("commit", d, NAME, lie=n)
                self.assertEqual(rc, 0, err)
                if self.last_out[-1] == "faulted=0":
                    break
                with self.subTest(label, lie_at=n):
                    self.assertNotEqual(res, "OK")
                    self.recover_from(d, allowed)
                n += 1
            self.assertGreaterEqual(n, 2)

    def test_failed_rename_without_effect(self):
        """rename() fails and changes nothing: commit removes nothing and leaves the journal; recover puts the old state back."""
        cases = (
            ("replace", {NAME: OLD, TMP: NEW}, (OLD,),
             [{NAME: (OLD, 1), TMP: (NEW, 1), JNL: (JR, 1)},
              {BAK: (OLD, 1), TMP: (NEW, 1), JNL: (JR, 1)}]),
            ("new file", {TMP: NEW}, (None,),
             [{TMP: (NEW, 1), JNL: (JN, 1)}]),
        )
        for label, files, allowed, after in cases:
            for n in range(1, len(after) + 2):  # every rename, then one past the last
                with self.subTest(label, fail_at=n):
                    d = self.card(files)
                    rc, res, err = self.run_h("commit", d, NAME, fail=n)
                    self.assertEqual(rc, 0, err)
                    if n > len(after):
                        self.assertEqual((res, self.last_out[-1]), ("OK", "faulted=0"))
                        continue
                    self.assertEqual((res, self.last_out[-1]), ("STUCK", "faulted=1"))
                    self.assertEqual(self.snapshot(d), after[n - 1])
                    self.recover_from(d, allowed)

    def test_half_applied_rename(self):
        """rename() fails having added the new name and kept the old one: nothing is removed, by commit or recover."""
        cases = (
            ("replace", {NAME: OLD, TMP: NEW},
             [{NAME: (OLD, 2), BAK: (OLD, 2), TMP: (NEW, 1), JNL: (JR, 1)},
              {BAK: (OLD, 1), NAME: (NEW, 2), TMP: (NEW, 2), JNL: (JR, 1)}]),
            ("new file", {TMP: NEW},
             [{NAME: (NEW, 2), TMP: (NEW, 2), JNL: (JN, 1)}]),
        )
        for label, files, after in cases:
            for n in range(1, len(after) + 2):  # every rename, then one past the last
                with self.subTest(label, half_at=n):
                    d = self.card(files)
                    rc, res, err = self.run_h("commit", d, NAME, half=n)
                    self.assertEqual(rc, 0, err)
                    if n > len(after):
                        self.assertEqual((res, self.last_out[-1]), ("OK", "faulted=0"))
                        continue
                    self.assertEqual((res, self.last_out[-1]), ("STUCK", "faulted=1"))
                    self.assertEqual(self.snapshot(d), after[n - 1])
                    rc, res, err = self.run_h("recover", d)
                    self.assertEqual((rc, res), (0, "STUCK"), err)
                    self.assertEqual(self.snapshot(d), after[n - 1])

    def test_recover_rename_fault(self):
        """Recovery's own rename of ~upload.old back to the name fails. A half rename must find ~upload.tmp
        still there (it is removed after the rename), so the next recover sees three names and stops."""
        start = {BAK: OLD, TMP: NEW, JNL: JR}
        cases = (
            ("fail", {BAK: (OLD, 1), TMP: (NEW, 1), JNL: (JR, 1)}, "RECOVERED"),
            ("lie", {NAME: (OLD, 1), TMP: (NEW, 1), JNL: (JR, 1)}, "RECOVERED"),
            ("half", {NAME: (OLD, 2), BAK: (OLD, 2), TMP: (NEW, 1), JNL: (JR, 1)}, "STUCK"),
        )
        for kind, after, second in cases:
            with self.subTest(kind):
                d = self.card(start)
                rc, res, err = self.run_h("recover", d, **{kind: 1})
                self.assertEqual((rc, res, self.last_out[-1]), (0, "STUCK", "faulted=1"), err)
                self.assertEqual(self.snapshot(d), after)
                rc, res, err = self.run_h("recover", d)
                self.assertEqual((rc, res), (0, second), err)
                if second == "STUCK":
                    self.assertEqual(self.snapshot(d), after)
                else:
                    self.assert_clean(d, (OLD,))

    def test_pending_until_settled(self):
        """sd_replace_pending is true exactly while the journal stays: after every STUCK commit (a rename
        that reported failure, done or not) until recovery settles it. A file created under the name
        meanwhile (what a recording would do) would leave recovery STUCK for good."""
        self.assertEqual(self.run_h("pending", self.card({NAME: OLD}))[1], "SETTLED")
        taken = []
        for label, files in (("replace", {NAME: OLD, TMP: NEW}), ("new file", {TMP: NEW})):
            d = self.card(files)
            self.assertEqual(self.run_h("commit", d, NAME)[1], "OK")
            self.assertEqual(self.run_h("pending", d)[1], "SETTLED")
            for kind in ("lie", "fail"):
                n = 1
                while True:
                    d = self.card(files)
                    rc, res, err = self.run_h("commit", d, NAME, **{kind: n})
                    if self.last_out[-1] == "faulted=0":
                        break
                    with self.subTest(label, **{kind + "_at": n}):
                        self.assertEqual((rc, res), (0, "STUCK"), err)
                        self.assertEqual(self.run_h("pending", d)[1], "PENDING")
                        if NAME not in os.listdir(d):
                            d2 = d + ".taken"
                            shutil.copytree(d, d2)
                            with open(os.path.join(d2, NAME), "wb") as f:
                                f.write(b"recording")
                            self.assertEqual(self.run_h("recover", d2)[1], "STUCK")
                            taken.append((label, kind, n))
                        self.assertEqual(self.run_h("recover", d)[1], "RECOVERED")
                        self.assertEqual(self.run_h("pending", d)[1], "SETTLED")
                    n += 1
                self.assertGreaterEqual(n, 2)
        # the name is free after: the replace's first rename took effect, its second failed with no
        # effect, and the new file's only rename failed with no effect
        self.assertEqual(taken, [("replace", "lie", 1), ("replace", "fail", 2), ("new file", "fail", 1)])

    def test_crash_new_file_with_old_folder_every_point(self):
        files = {TMP: NEW, BAK: {"a.txt": b"a"}}
        k = 1
        while True:
            d = self.card(files)
            rc, res, err = self.run_h("commit", d, NAME, crash=k)
            if rc == 0:
                break
            self.assertEqual(rc, 3, err)
            with self.subTest(crash_at=k):
                rc, res, err = self.run_h("recover", d)
                self.assertEqual((rc, res in ("OK", "RECOVERED")), (0, True), err + res)
                self.assertEqual(sorted(n for n in os.listdir(d) if n != NAME), [BAK])
                self.assertEqual(os.listdir(os.path.join(d, BAK)), ["a.txt"])
                if NAME in os.listdir(d):
                    self.assertEqual(self.read(d, NAME), NEW)
            k += 1
        self.assertGreaterEqual(k, 4)


if __name__ == "__main__":
    unittest.main()
