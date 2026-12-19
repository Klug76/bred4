#!/usr/bin/env python3
"""Check a Win7 acceptance run directory against the print checklist."""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from xps_inspect import inspect  # noqa: E402

A4 = (793.76, 1122.56)
LETTER = (816.0, 1056.0)
FOOT = lambda n, m: "%d / %d" % (n, m)


def near(size, want, tol=1.5):
    return bool(size) and abs(size[0] - want[0]) <= tol and abs(size[1] - want[1]) <= tol


class RunCheck:
    def __init__(self):
        self.items = []

    def add(self, name, ok, detail=""):
        self.items.append({"name": name, "ok": bool(ok), "detail": str(detail)})

    def eq(self, name, got, want, detail=""):
        self.add(name, got == want, detail or "got=%r want=%r" % (got, want))

    def contains(self, name, hay, needle):
        self.add(name, needle in hay, needle)

    def footers(self, name, info, expected):
        got = [f[1] for f in info.get("footers", [])]
        self.eq(name, got, expected, "footers=%r" % (got,))


def load_json(path):
    with open(path, encoding="utf-8-sig") as f:
        return json.load(f)


def verify_cli(run_dir, rc):
    cli = os.path.join(run_dir, "cli")
    if not os.path.isdir(cli):
        return
    res = load_json(os.path.join(cli, "cli_result.json"))
    cases = {c["name"]: c for c in res["cases"]}
    for name, c in cases.items():
        rc.add("cli.exit.%s" % name, c["exit"] == 0 and c["exists"] and c["bytes"] > 1000,
               "exit=%r exists=%r bytes=%r" % (c.get("exit"), c.get("exists"), c.get("bytes")))

    def x(name):
        return inspect(os.path.join(cli, name + ".xps"))

    a4 = x("a4")
    rc.eq("cli.a4.pages", a4["page_count"], 3)
    rc.add("cli.a4.a4", any(near(s, A4) for s in a4["page_sizes"]), a4["page_sizes"])
    rc.add("cli.a4.portrait", not a4["landscape"])
    rc.footers("cli.a4.footers", a4, [FOOT(1, 3), FOOT(2, 3), FOOT(3, 3)])
    rc.eq("cli.a4.devmode_paper", a4["devmode"]["paper"], 9)
    rc.eq("cli.a4.devmode_orientation", a4["devmode"]["orientation"], 1)
    rc.eq("cli.a4.devmode_copies", a4["devmode"]["copies"], 1)
    rc.eq("cli.a4.devmode_color", a4["devmode"]["color"], 2)

    rng = x("a4_range23")
    rc.eq("cli.range.pages", rng["page_count"], 2)
    rc.footers("cli.range.footers", rng, [FOOT(2, 3), FOOT(3, 3)])

    nn = x("a4_nonumbers")
    rc.eq("cli.nonumbers.pages", nn["page_count"], 3)
    rc.footers("cli.nonumbers.footers", nn, [])

    m0 = x("a4_margins0")
    rc.eq("cli.margins0.pages", m0["page_count"], 3)

    sc = x("syntax_color")
    rc.eq("cli.syntax_color.pages", sc["page_count"], 1)
    rc.add("cli.syntax_color.has_color", sc["non_gray_fills"] > 0, sc["non_gray_fills"])
    sm = x("syntax_mono")
    rc.eq("cli.syntax_mono.pages", sm["page_count"], 1)
    rc.eq("cli.syntax_mono.no_color", sm["non_gray_fills"], 0)

    smc = x("syntax_color_on_mono_default")
    rc.eq("cli.mono_default.devmode_color", smc["devmode"]["color"], 1)
    rc.add("cli.mono_default.color_kept_when_checkbox_off",
           smc["non_gray_fills"] > 0, smc["non_gray_fills"])

    em = x("emoji")
    rc.eq("cli.emoji.pages", em["page_count"], 1)
    rc.eq("cli.emoji.nonbmp", em["non_bmp_chars"], 0)
    rc.add("cli.emoji.boxes", em["mark_counts"].get("25A1", 0) >= 11,
           em["mark_counts"])
    rc.add("cli.emoji.warning_bmp", em["mark_counts"].get("26A0", 0) >= 1,
           em["mark_counts"])
    rc.add("cli.emoji.odttf", em["odttf_count"] >= 1, em["odttf_count"])

    dia = x("diacritics")
    rc.eq("cli.diacritics.pages", dia["page_count"], 1)
    rc.eq("cli.diacritics.nonbmp", dia["non_bmp_chars"], 0)
    mc = dia["mark_counts"]
    rc.add("cli.diacritics.acute", mc.get("00E9", 0) >= 4, mc)
    rc.add("cli.diacritics.warning", mc.get("26A0", 0) >= 2, mc)
    rc.add("cli.diacritics.vs16_dropped", mc.get("FE0F", 0) == 0, mc)

    lt = x("letter")
    rc.eq("cli.letter.pages", lt["page_count"], 4)
    rc.add("cli.letter.size", any(near(s, LETTER) for s in lt["page_sizes"]),
           lt["page_sizes"])
    rc.eq("cli.letter.devmode_paper", lt["devmode"]["paper"], 1)

    ls = x("landscape")
    rc.eq("cli.landscape.pages", ls["page_count"], 5)
    rc.add("cli.landscape.size", any(near(s, (A4[1], A4[0])) for s in ls["page_sizes"]),
           ls["page_sizes"])
    rc.add("cli.landscape.flag", ls["landscape"])
    rc.eq("cli.landscape.devmode_orientation", ls["devmode"]["orientation"], 2)

    cp = x("copies2")
    rc.eq("cli.copies2.devmode_copies", cp["devmode"]["copies"], 2)
    rc.eq("cli.copies2.pages", cp["page_count"], 3)

    tm = x("a4_toner_mono")
    rc.eq("cli.toner_mono.devmode_color", tm["devmode"]["color"], 1)
    rc.eq("cli.toner_mono.pages", tm["page_count"], 3)

    log_path = os.path.join(cli, "bred4_dbg.log")
    log = open(log_path, encoding="utf-8", errors="replace").read() if os.path.exists(log_path) else ""
    rc.add("cli.log.present", len(log) > 0, log_path)
    rc.contains("cli.log.backend_gdi", log, "print: backend gdi")
    rc.contains("cli.log.font", log, "print: gdi: font Consolas")
    rc.contains("cli.log.margins", log,
                "margins x=20 y=15 mm, dpi 600x600, hw l=0.0 t=0.0 r=0.0 b=0.0 mm, "
                "insets 472x354 px, text area 4017x6308")
    rc.contains("cli.log.margins0", log,
                "margins x=0 y=0 mm, dpi 600x600, hw l=0.0 t=0.0 r=0.0 b=0.0 mm, "
                "insets 0x0 px, text area 4961x7016")
    rc.contains("cli.log.boxes11", log, "boxes=11 font=Consolas")
    rc.contains("cli.log.printer", log,
                "print: gdi direct Microsoft XPS Document Writer -> ")
    rc.add("cli.log.jobs_done", log.count("result=done") == len(cases),
           "%d of %d" % (log.count("result=done"), len(cases)))
    rc.add("cli.log.jobs_failed", log.count("result=failed") == 0 and log.count("result=canceled") == 0)
    rc.add("cli.log.flo_exit", log.count("flo exit: 0 live blocks, 0 bytes") == len(cases),
           "%d of %d" % (log.count("flo exit: 0 live blocks, 0 bytes"), len(cases)))
    rc.add("cli.log.no_crash", "=== CRASH" not in log)


def verify_gui(run_dir, rc):
    gui = os.path.join(run_dir, "gui")
    if not os.path.isdir(gui):
        return
    res = load_json(os.path.join(gui, "result.json"))
    rc.eq("gui.failed", res.get("failed"), 0)
    chk = {c["name"]: c["ok"] for c in res.get("checks", [])}
    for key in ("main_window", "main_emoji_window", "main_emoji_title",
                "emoji_app_exit", "editor_target_d2d", "editor_mono_font",
                "print_window_found", "pw_total_3",
                "pw_syntax_click_on", "pw_nums_click_off", "ini_syntax_off_persisted",
                "printdlg_cancel_returns", "range_job_done",
                "copies_driver_limit_reported", "copies_reset_to_1",
                "long_total_1000", "long_job_done", "cancel_job_stopped",
                "cancel_logged", "appA_exit", "appB_exit"):
        rc.add("gui.check.%s" % key, chk.get(key) is True, chk.get(key))

    r23 = inspect(os.path.join(gui, "range23.xps"))
    rc.eq("gui.range.pages", r23["page_count"], 2)
    rc.footers("gui.range.footers", r23, [FOOT(2, 3), FOOT(3, 3)])
    rc.eq("gui.range.devmode_paper", r23["devmode"]["paper"], 9)

    l1000 = inspect(os.path.join(gui, "long1000.xps"))
    rc.eq("gui.long.pages", l1000["page_count"], 1000)
    foot = [f[1] for f in l1000["footers"]]
    rc.add("gui.long.footers", FOOT(1, 1000) in foot and FOOT(1000, 1000) in foot,
           (foot[:1], foot[-1:] if foot else []))

    long_info = res.get("long") or {}
    samples = long_info.get("samples") or []
    rc.add("gui.long.samples", len(samples) >= 2, len(samples))
    if samples:
        # Stability is judged while the job sits in the spooler: the
        # dialog-open and post-close samples carry their own transient
        # GDI/USER objects (202/147 against 166/99 in print on 19.12)
        # and are released once the print window closes.
        steady = [s for s in samples if s.get("spool", 0) > 0]
        if len(steady) < 2:
            steady = samples
        ws = [s["ws_mb"] for s in steady]
        priv = [s["priv_mb"] for s in steady]
        hnd = [s["handles"] for s in steady]
        gdi = [s["gdi"] for s in steady]
        usr = [s["user"] for s in steady]
        rc.add("gui.long.ws_stable", max(ws) - min(ws) <= 64,
               "ws %.1f..%.1f MB (%d printing samples)" % (
                   min(ws), max(ws), len(steady)))
        rc.add("gui.long.priv_stable", max(priv) - min(priv) <= 64,
               "priv %.1f..%.1f MB" % (min(priv), max(priv)))
        rc.add("gui.long.handles_stable", max(hnd) - min(hnd) <= 100,
               "handles %d..%d" % (min(hnd), max(hnd)))
        rc.add("gui.long.gdi_stable", max(gdi) - min(gdi) <= 32,
               "gdi %d..%d" % (min(gdi), max(gdi)))
        rc.add("gui.long.user_stable", max(usr) - min(usr) <= 32,
               "user %d..%d" % (min(usr), max(usr)))
        rc.add("gui.long.spool_drained", samples[-1]["spool"] == 0,
               "last spool=%d max=%d" % (samples[-1]["spool"],
                                         max(s["spool"] for s in samples)))
        rc.add("gui.long.elapsed", long_info.get("elapsed_ms", 0) < 300000,
               long_info.get("elapsed_ms"))

    log_path = os.path.join(gui, "bred4_dbg.log")
    log = open(log_path, encoding="utf-8", errors="replace").read() if os.path.exists(log_path) else ""
    rc.add("gui.log.present", len(log) > 0, log_path)
    rc.contains("gui.log.printer", log,
                "print: gdi: default printer Microsoft XPS Document Writer")
    rc.contains("gui.log.session", log,
                "print: gdi: session of 3 pages, cell 55x117, area 4961x7016")
    rc.contains("gui.log.range", log, "job pages 2-3 printed=2 result=done")
    rc.contains("gui.log.long", log, "job pages 1-1000 printed=1000 result=done")
    rc.add("gui.log.canceled", "result=canceled" in log)
    rc.add("gui.log.backend_gdi", "print: backend gdi" in log)
    rc.add("gui.log.flo_exit", log.count("flo exit: 0 live blocks, 0 bytes") >= 2,
           log.count("flo exit: 0 live blocks, 0 bytes"))
    rc.add("gui.log.no_crash", "=== CRASH" not in log)


def verify_viewer(run_dir, rc):
    vd = os.path.join(run_dir, "viewer")
    if not os.path.isdir(vd):
        return
    res = load_json(os.path.join(vd, "viewer_result.json"))
    by = {e["name"]: e for e in res}
    for n in ("a4", "letter", "landscape", "range23", "syntax_color",
              "syntax_mono", "emoji", "diacritics", "long1000"):
        e = by.get(n)
        png = os.path.join(vd, n + ".png")
        ok = bool(e) and e.get("found") and os.path.exists(png) and os.path.getsize(png) > 30000
        rc.add("viewer.%s" % n, ok, e.get("title") if e else "missing")
        if e:
            rc.add("viewer.%s.title" % n, "XPS Viewer" in (e.get("title") or ""),
                   e.get("title"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run_dir")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    rc = RunCheck()
    meta_path = os.path.join(args.run_dir, "run-meta.json")
    if os.path.exists(meta_path):
        meta = load_json(meta_path)
        gb, ga = meta.get("goldenBefore"), meta.get("goldenAfter")
        ro = lambda d: bool((d or {}).get("readonly", (d or {}).get("readOnly")))
        rc.add("meta.golden_readonly", bool(gb and ro(gb)), gb)
        if ga:
            rc.add("meta.golden_unchanged",
                   ro(ga) and ga.get("size") == (gb or {}).get("size")
                   and ga.get("mtime") == (gb or {}).get("mtime"),
                   (gb, ga))
        if meta.get("ready"):
            rc.add("meta.autologon_ready",
                   meta["ready"].get("consoleReadySec", 999) < 240, meta["ready"])
    else:
        rc.add("meta.present", False, meta_path)
    verify_cli(args.run_dir, rc)
    verify_gui(args.run_dir, rc)
    verify_viewer(args.run_dir, rc)
    failed = [c for c in rc.items if not c["ok"]]
    out = {
        "run_dir": os.path.abspath(args.run_dir),
        "passed": len(rc.items) - len(failed),
        "failed": len(failed),
        "checks": rc.items,
    }
    out_path = args.out or os.path.join(args.run_dir, "checks.json")
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=2)
    for c in failed:
        print("FAIL %s: %s" % (c["name"], c["detail"]))
    print("VERIFY passed=%d failed=%d" % (out["passed"], out["failed"]))
    sys.exit(0 if not failed else 1)


if __name__ == "__main__":
    main()
