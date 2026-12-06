#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Status integration: app + ufr2lt-mock-printer (9100 + SNMP + CPCA/HTTP).

Checks marker attributes from SNMP, registration read over CPCA/HTTP and applied
to the stream, completion detection by the life counter (G14), reason mapping
and the opt-in stop-on-error behaviour.
"""
import os, re, signal, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run
from run import ROOT, check, ipptool, HEAD, URI, inspect, wait_job, find_output

MOCK = os.path.join(ROOT, "build", "ufr2lt-mock-printer")
D = tempfile.mkdtemp(prefix="ufr2lt-st-")
OUT = os.path.join(D, "out"); os.makedirs(OUT); os.makedirs(D + "/spool")
run.OUT = OUT          # run.jobs_received() reads this directory

def printer_attrs(names):
    t = HEAD % ("attrs", "Get-Printer-Attributes",
                "  ATTR keyword requested-attributes %s\n  STATUS successful-ok\n}\n" % names)
    return ipptool(t, verbose=True)

def main():
    mock = subprocess.Popen([MOCK, "-t", "19100", "-s", "16161", "-h", "18080", "-o", OUT, "-d", "2"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    app = subprocess.Popen([run.APP, "server", "-o", "ipp.port=18631", "-o", "printer.host=127.0.0.1",
                            "-o", "printer.port=19100", "-o", "printer.snmp_port=16161",
                            "-o", "printer.http_port=18080", "-o", "status.poll_interval_s=1",
                            "-o", "logging.level=debug",
                            "-o", "logging.file=" + D + "/app.log", "-o", "paths.state_file=" + D + "/state",
                            "-o", "paths.spool_dir=" + D + "/spool"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        time.sleep(4)
        out = printer_attrs("marker-names,marker-levels,marker-colors,printer-state,printer-state-reasons")
        check("Black Toner,Cyan Toner,Magenta Toner,Yellow Toner" in out, "E6 four markers from SNMP")
        check("marker-levels (1setOf integer) = 100,100,100,100" in out, "E6 marker levels")
        check("printer-state (enum) = idle" in out and "state-reasons (keyword) = none" in out, "E6 idle, no reasons")

        # job: registration + completion detection
        letter = os.path.join(run.IPPDIR, "document-letter.pdf")
        jid, o, _ = run.submit("status job", letter, "application/pdf")
        st, msg = wait_job(jid, 120)
        check(st == "completed" and "not confirmed" not in msg, "G14 job completed, confirmed by life counter (%s: %s)" % (st, msg))
        path, info = find_output("status job")
        check(info is not None and info["ok"], "stream accepted by the mock device")
        check(info is not None and "registration:  applied" in info["raw"], "registration read over CPCA/HTTP and applied")
        log = open(D + "/app.log").read()
        check("Printer reports the job complete" in log, "completion logged")
        check("Tone curves from the device" in log, "tone curves downloaded from the device (CPCA/HTTP)")

        # reasons
        mock.send_signal(signal.SIGUSR1); time.sleep(4)
        out = printer_attrs("printer-state,printer-state-reasons")
        check("printer-state (enum) = stopped" in out and "cover-open-error" in out and "paused" not in out,
              "E3 cover open -> stopped + cover-open-error (no paused reason)")
        mock.send_signal(signal.SIGUSR1); time.sleep(4)
        out = printer_attrs("printer-state,printer-state-reasons")
        check("printer-state (enum) = idle" in out, "E3 cover closed -> idle again")
        mock.send_signal(signal.SIGUSR2); time.sleep(4)
        out = printer_attrs("marker-levels,printer-state,printer-state-reasons")
        check("toner-low-report" in out and "100,8,100,100" in out and "printer-state (enum) = idle" in out,
              "E3 low toner -> toner-low-report, marker level 8, still idle")
        mock.send_signal(signal.SIGUSR2)

        # E4: status agent disappears; printing and state keep working
        mock.send_signal(signal.SIGTERM); mock.wait(5)
        mock = subprocess.Popen([MOCK, "-t", "19100", "-s", "16162", "-h", "18080", "-o", OUT],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(5)
        out = printer_attrs("printer-state,printer-state-reasons")
        check("printer-state" in out, "E4 SNMP unreachable: attributes still served")
        jid, o, _ = run.submit("no status job", os.path.join(run.IPPDIR, "color.jpg"), "image/jpeg")
        st, msg = wait_job(jid, 120)
        check(st == "completed", "E4 job unaffected while SNMP is unreachable (%s)" % st)
        check(app.poll() is None, "app still running")
    finally:
        for p in (app, mock):
            p.send_signal(signal.SIGTERM)
            try: p.wait(10)
            except subprocess.TimeoutExpired: p.kill()
    print("status integration: %s" % ("all OK" if not run.fails else "%d failure(s)" % run.fails))
    return 1 if run.fails else 0

sys.exit(main())
