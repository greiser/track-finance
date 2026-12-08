#!/usr/bin/env python3
"""Build the reference fixture and capture every view as a 1440x900 PNG.

Usage:
  python tools/shoot_all.py <out_dir> [--exe build/track-finance.exe] [--size 1440x900] [--views a,b,...]

Writes <out_dir>/fixture.tfdb and <out_dir>/<view>.png for each view. Exit code != 0 if any
capture failed. The fixture is rebuilt each run from data/sample.qif + data/budget_2026.csv,
and shots load it into memory, so results are reproducible.
"""
import argparse
import os
import subprocess
import sys
import time

VIEWS = ["accounts", "register", "register_entry", "register_calendar", "budget", "reports_spending",
         "reports_income", "reports_networth", "import", "reconcile",
         "account_new", "account_new_property", "account_edit", "account_close",
         "categories", "category_new", "category_delete", "tax_summary",
         "holdings", "holding_buy", "holding_buy_calendar", "holding_sell",
         "find", "find_results", "find_saved", "csv_map", "csv_review",
         "schedules", "schedule_edit", "schedule_due", "register_scheduled",
         "budget_list", "budget_new", "budget_compare",
         "reports_home", "report_pnl", "report_custom",
         "export", "print_preview", "check_print",
         "attach", "register_attach", "attachments",
         "quotes_update", "price_history", "quote_settings",
         "lots", "lots_reassign", "journal", "register_journal", "register_autosplit",
         "import_cancel", "import_brokerage", "import_brokerage_csv", "import_brokerage_csv_review", "account_edit_credit", "credit_header",
         "transfer", "pay_card", "about"]

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out_dir")
    ap.add_argument("--exe", default=os.path.join(ROOT, os.environ.get("TF_BUILD_DIR", "build"), "track-finance.exe"))
    ap.add_argument("--size", default="1440x900")
    ap.add_argument("--views", default=",".join(VIEWS))
    a = ap.parse_args()
    out = os.path.abspath(a.out_dir)
    os.makedirs(out, exist_ok=True)
    if not os.path.exists(a.exe):
        sys.exit(f"missing {a.exe}; build first (tools\build.bat)")
    db = os.path.join(out, "fixture.tfdb")
    data = os.path.join(ROOT, "data")
    r = subprocess.run([a.exe, "--fixture", db, "--data-dir", data], capture_output=True, text=True)
    print(r.stdout.strip() or r.stderr.strip())
    if r.returncode != 0:
        sys.exit("fixture failed")
    failed = []
    for v in a.views.split(","):
        png = os.path.join(out, f"{v}.png")
        t0 = time.time()
        r = subprocess.run([a.exe, "--db", db, "--shot", v, "--out", png, "--size", a.size, "--data-dir", data],
                           capture_output=True, text=True, timeout=60)
        ok = r.returncode == 0 and os.path.exists(png)
        print(f"{'ok  ' if ok else 'FAIL'} {v:18s} {time.time() - t0:5.1f}s {png}" + ("" if ok else f"  {r.stderr.strip()}"))
        if not ok:
            failed.append(v)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
