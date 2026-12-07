#!/usr/bin/env python3
"""Side-by-side table of two check_run.py results (e.g. without and with backoff)."""
import json
import sys

a, b = (json.load(open(p)) for p in sys.argv[1:3])
names = sys.argv[3:5] if len(sys.argv) > 4 else ["A", "B"]
rows = [
    ("modem on during the 4 min coverage gap", "modem_on_in_gap_pct", "%"),
    ("modem on in total", "modem_on_s", "s"),
    ("modem sessions", "modem_sessions", ""),
    ("first report after the network is back", "first_report_after_gap_s", "s"),
    ("theft alarm at the backend after first movement", "alarm_delay_s", "s"),
    ("reports at the backend", "reports", ""),
]
print(f"| | {names[0]} | {names[1]} |\n|---|---|---|")
for label, k, unit in rows:
    fa, fb = a["metrics"].get(k), b["metrics"].get(k)
    f = (lambda v: "-" if v is None else (f"{v:.0f} {unit}" if isinstance(v, float) else f"{v} {unit}").strip())
    print(f"| {label} | {f(fa)} | {f(fb)} |")
fail_a = [r["id"] for r in a["requirements"] if not r["pass"]]
fail_b = [r["id"] for r in b["requirements"] if not r["pass"]]
print(f"| requirements failed | {', '.join(fail_a) or 'none'} | {', '.join(fail_b) or 'none'} |")
