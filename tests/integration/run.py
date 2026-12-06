#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Integration tests: IPP front end -> native stream, against a mock 9100 printer.

Starts nothing by itself except a mock printer; the app is started with
start-app.sh.  Run:  tests/integration/run.py  (after `make all tools app`).
"""
import glob, os, re, shutil, signal, socket, subprocess, sys, tempfile, threading, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
INSPECT = os.path.join(ROOT, "build", "ufr2lt-inspect")
MKPWG = os.path.join(ROOT, "build", "ufr2lt-mkpwg")
APP = os.path.join(ROOT, "build", "ufr2lt-ipp")
IPPDIR = "/usr/share/cups/ipptool"
D = tempfile.mkdtemp(prefix="ufr2lt-it-")
OUT = os.path.join(D, "out")
os.makedirs(OUT)
APP_PORT, MOCK_PORT = 18631, 19100
URI = "http://localhost:%d/ipp/print" % APP_PORT

fails = 0
def check(cond, msg):
    global fails
    print(("ok   " if cond else "FAIL ") + msg, flush=True)
    if not cond:
        fails += 1

# ---------------------------------------------------------------- mock printer
class Mock:
    def __init__(self):
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", MOCK_PORT)); self.srv.listen(8)
        self.n = 0; self.stop = False
        threading.Thread(target=self.loop, daemon=True).start()
    def loop(self):
        while not self.stop:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            self.n += 1
            threading.Thread(target=self.handle, args=(c, self.n), daemon=True).start()
    def handle(self, c, idx):
        data = bytearray()
        while True:
            b = c.recv(65536)
            if not b: break
            data += b
        c.close()
        with open(os.path.join(OUT, "job-%d.bin" % idx), "wb") as f:
            f.write(data)
    def close(self):
        self.stop = True
        try:
            self.srv.shutdown(socket.SHUT_RDWR)   # wakes the blocked accept()
        except OSError:
            pass
        self.srv.close()

def jobs_received():
    return sorted(glob.glob(os.path.join(OUT, "job-*.bin")), key=lambda p: int(re.findall(r"\d+", p)[-1]))

def inspect(path):
    r = subprocess.run([INSPECT, path], capture_output=True, text=True)
    info = {"ok": "stream OK" in r.stdout, "raw": r.stdout}
    m = re.search(r"pages:\s+(\d+) \(declared (\d+)\), (\d+) transfers, (\d+)x(\d+)", r.stdout)
    if m:
        info.update(pages=int(m.group(1)), declared=int(m.group(2)), W=int(m.group(4)), H=int(m.group(5)))
    m = re.search(r"title/user:\s+'([^']*)' / '([^']*)'", r.stdout)
    if m: info.update(title=m.group(1), user=m.group(2))
    m = re.search(r"color mode:\s+(\w+)", r.stdout)
    if m: info["color"] = m.group(1)
    m = re.search(r"media:\s+type (\w+), size code (\w+), paper code (\d+)", r.stdout)
    if m: info.update(mtype=m.group(1), msize=m.group(2), pcode=int(m.group(3)))
    return info

# ------------------------------------------------------------------ ipptool
def ipptool(testtext, fileargs=(), defs=(), verbose=False):
    p = os.path.join(D, "t.test")
    with open(p, "w") as f:
        f.write(testtext)
    cmd = ["ipptool", "-tv" if verbose else "-t"]
    for k, v in defs:
        cmd += ["-d", "%s=%s" % (k, v)]
    for fa in fileargs:
        cmd += ["-f", fa]
    cmd += [URI, p]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    return r.stdout + r.stderr

HEAD = """{
  NAME "%s"
  OPERATION %s
  GROUP operation-attributes-tag
  ATTR charset attributes-charset utf-8
  ATTR language attributes-natural-language en
  ATTR uri printer-uri $uri
%s
"""

def print_job(name, fmt, jobattrs="", user="tester", op="Print-Job", status="successful-ok", extra_op=""):
    t = HEAD % (name, op, "  ATTR name requesting-user-name \"%s\"\n  ATTR name job-name \"%s\"\n  ATTR mimeMediaType document-format %s\n%s" % (user, name, fmt, extra_op))
    if jobattrs:
        t += "  GROUP job-attributes-tag\n" + jobattrs
    t += "  FILE $filename\n  STATUS %s\n  EXPECT job-id\n}\n" % status
    return t

def job_id(out):
    m = re.search(r"job-id \(integer\) = (\d+)", out)
    return int(m.group(1)) if m else None

def job_state(jid):
    out = ipptool(HEAD % ("Get-Job-Attributes", "Get-Job-Attributes",
                  "  ATTR integer job-id %d\n  ATTR keyword requested-attributes job-state,job-state-reasons,job-state-message,job-impressions-completed\n  STATUS successful-ok\n}\n" % jid), verbose=True)
    m = re.search(r"job-state \(enum\) = (\w+)", out)
    msg = re.search(r"job-state-message \(textWithoutLanguage\) = (.*)", out)
    return (m.group(1) if m else "?"), (msg.group(1) if msg else "")

def wait_job(jid, timeout=180):
    t0 = time.time()
    while time.time() - t0 < timeout:
        st, msg = job_state(jid)
        if st in ("completed", "aborted", "canceled"):
            return st, msg
        time.sleep(1)
    return "timeout", ""

def submit(name, path, fmt, jobattrs="", **kw):
    before = len(jobs_received())
    out = ipptool(print_job(name, fmt, jobattrs, **kw), fileargs=[path], defs=[("filename", path)], verbose=True)
    jid = job_id(out)
    return jid, out, before

def find_output(title, timeout=15):
    """The native job whose title equals the IPP job name (jobs can overlap)."""
    t0 = time.time()
    while time.time() - t0 < timeout:
        for p in reversed(jobs_received()):
            info = inspect(p)
            if info.get("title") == title:
                return p, info
        time.sleep(0.5)
    return None, None

def run_print(name, path, fmt, jobattrs="", expect_pages=None, **kw):
    jid, out, before = submit(name, path, fmt, jobattrs, **kw)
    check(jid is not None and "[PASS]" in out, "%s: accepted (job %s)" % (name, jid))
    if jid is None:
        return None
    st, msg = wait_job(jid)
    check(st == "completed", "%s: job %s (%s)" % (name, st, msg))
    info = None
    if st == "completed":
        path, info = find_output(name)
        if info is None:
            check(False, "%s: nothing arrived at the printer" % name)
        else:
            check(info["ok"], "%s: native stream valid" % name)
            if expect_pages is not None:
                check(info.get("pages") == expect_pages, "%s: %s pages (want %d)" % (name, info.get("pages"), expect_pages))
    return info

# ------------------------------------------------------------------- main
def main():
    # start the app
    for f in ("state",):
        pass
    env = dict(os.environ)
    app = subprocess.Popen([APP, "server", "-o", "ipp.port=%d" % APP_PORT, "-o", "printer.host=127.0.0.1",
                            "-o", "printer.port=%d" % MOCK_PORT, "-o", "status.enabled=false",
                            "-o", "registration.mode=off", "-o", "logging.level=debug",
                            "-o", "logging.file=" + os.path.join(D, "app.log"),
                            "-o", "paths.state_file=" + os.path.join(D, "state"),
                            "-o", "paths.spool_dir=" + D + "/spool",
                            "-o", "printer.connect_retries=1", "-o", "printer.connect_timeout_s=2"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
    os.makedirs(D + "/spool", exist_ok=True)
    mock = Mock()
    try:
        for _ in range(50):
            try:
                socket.create_connection(("127.0.0.1", APP_PORT), 0.2).close(); break
            except OSError:
                time.sleep(0.2)

        letter = os.path.join(IPPDIR, "document-letter.pdf")
        a4 = os.path.join(IPPDIR, "document-a4.pdf")
        jpg = os.path.join(IPPDIR, "color.jpg")

        time.sleep(2)            # printer-up-time must be > 0 for the conformance file
        # --- conformance (A1/A2): IPP Everywhere.  Known, accepted limitation:
        # overrides-supported (per-document/per-page overrides) is not implemented.
        out = subprocess.run(["ipptool", "-tv", "-f", letter, "-d", "filetype=application/pdf",
                              URI.replace("http://", "ipp://"),
                              os.path.join(IPPDIR, "ipp-everywhere.test")], capture_output=True, text=True).stdout
        steps = re.findall(r"^    (.*?)\s+\[(PASS|FAIL|SKIP)\]", out, re.M)
        failed = [n for n, r in steps if r == "FAIL"]
        expected = re.findall(r"EXPECTED: ([\w-]+)", out)
        extra = [e for e in expected if e != "overrides-supported"]
        check(not extra and len(failed) <= 1,
              "A1/A2 ipp-everywhere.test (%d steps; only overrides-supported missing%s)"
              % (len(steps), "" if not extra else "; also: " + ",".join(sorted(set(extra)))))
        time.sleep(25)           # let the printing the conformance run triggered finish

        # --- A3/A4/A5 validate-job ---
        v = HEAD % ("Validate-Job ok", "Validate-Job", "  ATTR mimeMediaType document-format application/pdf\n  GROUP job-attributes-tag\n  ATTR integer copies 2\n  ATTR keyword print-color-mode monochrome\n  STATUS successful-ok\n}\n")
        check("[PASS]" in ipptool(v), "A3 Validate-Job with supported attributes")
        v = HEAD % ("Validate-Job bad format", "Validate-Job", "  ATTR mimeMediaType document-format application/x-nonsense\n  STATUS client-error-document-format-not-supported\n}\n")
        check("[PASS]" in ipptool(v), "A4 unsupported document format")
        v = HEAD % ("Validate-Job bad resolution", "Validate-Job", "  ATTR mimeMediaType document-format application/pdf\n  GROUP job-attributes-tag\n  ATTR resolution printer-resolution 300dpi\n  STATUS client-error-attributes-or-values-not-supported\n}\n")
        check("[PASS]" in ipptool(v), "A5 unsupported resolution")
        v = HEAD % ("Validate-Job duplex", "Validate-Job", "  ATTR mimeMediaType document-format application/pdf\n  GROUP job-attributes-tag\n  ATTR keyword sides two-sided-long-edge\n  STATUS client-error-attributes-or-values-not-supported\n}\n")
        check("[PASS]" in ipptool(v), "sides=two-sided rejected (no duplex unit)")

        # --- printing ---
        info = run_print("pdf letter color", letter, "application/pdf", expect_pages=4)
        if info:
            check(info.get("pcode") == 100 and info.get("W") == 5100 and info.get("H") == 6600, "pdf letter: Letter geometry")
            check(info.get("color") == "color", "pdf letter: color envelope")
            check(info.get("user") == "tester", "pdf letter: user name carried (%s)" % info.get("user"))
        info = run_print("a4 mono draft x3", a4, "application/pdf",
                         "  ATTR integer copies 3\n  ATTR keyword print-color-mode monochrome\n  ATTR enum print-quality 3\n  ATTR keyword media iso_a4_210x297mm\n",
                         expect_pages=12)
        if info:
            check(info.get("color") == "monochrome", "a4 mono: mono envelope")
            check(info.get("pcode") == 0 and info.get("W") == 4961 and info.get("H") == 7016, "a4: A4 geometry")
        info = run_print("jpeg photo", jpg, "image/jpeg", expect_pages=1)
        pwg = os.path.join(D, "t600.pwg")
        subprocess.run([MKPWG, pwg, "Letter", "600"], check=True)
        info = run_print("pwg raster", pwg, "image/pwg-raster", expect_pages=1)
        info = run_print("heavy paper", letter, "application/pdf",
                         "  ATTR collection media-col {\n    MEMBER collection media-size {\n      MEMBER integer x-dimension 21590\n      MEMBER integer y-dimension 27940\n    }\n    MEMBER keyword media-type stationery-heavyweight\n    MEMBER keyword media-source auto\n  }\n", expect_pages=4)
        if info:
            check(info.get("mtype") == "08", "media type heavyweight -> code 08 (%s)" % info.get("mtype"))
        info = run_print("legal size", letter, "application/pdf", "  ATTR keyword media na_legal_8.5x14in\n", expect_pages=4)
        if info:
            check(info.get("pcode") == 102 and info.get("H") == 8400, "legal geometry")
        info = run_print("landscape", a4, "application/pdf", "  ATTR enum orientation-requested 4\n", expect_pages=4)

        # --- A7 multi-document ---
        t = HEAD % ("Create-Job", "Create-Job", "  ATTR name requesting-user-name \"tester\"\n  ATTR name job-name \"two docs\"\n  STATUS successful-ok\n}\n")
        out = ipptool(t, verbose=True)
        jid = job_id(out)
        check(jid is not None, "A7 Create-Job -> job %s" % jid)
        for last in ("false", "true"):
            t = HEAD % ("Send-Document", "Send-Document", "  ATTR integer job-id %d\n  ATTR name requesting-user-name \"tester\"\n  ATTR mimeMediaType document-format application/pdf\n  ATTR boolean last-document %s\n  FILE $filename\n  STATUS successful-ok\n}\n" % (jid, last))
            out = ipptool(t, fileargs=[letter], defs=[("filename", letter)])
            check("[PASS]" in out, "A7 Send-Document last-document=%s" % last)
        st, msg = wait_job(jid)
        check(st == "completed", "A7 job %s" % st)
        path, info = find_output("two docs")
        check(info is not None and info["ok"] and info.get("pages") == 8,
              "A7 both documents in one native job (%s pages)" % (info or {}).get("pages"))

        # --- B10 malformed PDF ---
        bad = os.path.join(D, "bad.pdf")
        open(bad, "w").write("%PDF-1.4\nthis is not really a pdf\n")
        jid, out, before = submit("bad pdf", bad, "application/pdf")
        st, msg = wait_job(jid) if jid else ("?", "")
        check(st == "aborted", "B10 malformed PDF -> job aborted (%s: %s)" % (st, msg))
        check(len(jobs_received()) == before, "B10 nothing sent to the printer")
        check(app.poll() is None, "B10 app still running")

        # --- A8 cancel ---
        gs = subprocess.run(["gs", "-q", "-sDEVICE=pdfwrite", "-o", os.path.join(D, "t50.pdf"), "-c",
                             "/Helvetica findfont 24 scalefont setfont 1 1 50 {pop 72 700 moveto (page) show showpage} for"])
        before = len(jobs_received())
        jid, out, _ = submit("to cancel", os.path.join(D, "t50.pdf"), "application/pdf")
        time.sleep(4)
        t = HEAD % ("Cancel-Job", "Cancel-Job", "  ATTR integer job-id %d\n  ATTR name requesting-user-name \"tester\"\n  STATUS successful-ok\n}\n" % jid)
        check("[PASS]" in ipptool(t), "A8 Cancel-Job accepted")
        st, msg = wait_job(jid, 30)
        time.sleep(2)
        check(st == "canceled", "A8 job canceled (%s)" % st)
        check(len(jobs_received()) == before, "A8 no output for the canceled job")

        # --- A10 Get-Jobs ---
        t = HEAD % ("Get-Jobs completed", "Get-Jobs", "  ATTR keyword which-jobs completed\n  ATTR keyword requested-attributes job-id,job-state\n  STATUS successful-ok\n  EXPECT job-id\n}\n")
        out = ipptool(t, verbose=True)
        check("[PASS]" in out and "job-state (enum) = completed" in out, "A10 Get-Jobs which-jobs=completed")
        t = HEAD % ("Get-Jobs not-completed", "Get-Jobs", "  ATTR keyword which-jobs not-completed\n  ATTR keyword requested-attributes job-id,job-state\n  STATUS successful-ok\n}\n")
        check("[PASS]" in ipptool(t), "A10 Get-Jobs which-jobs=not-completed")

        # --- D2 printer offline ---
        mock.close()
        time.sleep(0.5)
        jid, out, before = submit("offline", jpg, "image/jpeg")
        st, msg = wait_job(jid, 90) if jid else ("?", "")
        check(st == "aborted", "D2 printer offline -> job aborted (%s: %s)" % (st, msg))
        t = HEAD % ("printer state", "Get-Printer-Attributes", "  ATTR keyword requested-attributes printer-state,printer-state-reasons\n  STATUS successful-ok\n}\n")
        out = ipptool(t, verbose=True)
        check("offline-report" in out, "D2 printer-state-reasons has offline-report")
        check(app.poll() is None, "D2 app still running")
    finally:
        mock.close()
        app.send_signal(signal.SIGTERM)
        try:
            app.wait(10)
        except subprocess.TimeoutExpired:
            app.kill()
    print("integration: %s" % ("all OK" if not fails else "%d failure(s)" % fails))
    print("(artifacts in %s)" % D)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
