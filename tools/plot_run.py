#!/usr/bin/env python3
"""Plots an end-to-end run: the route with the reported positions, and a
timeline of what was switched on.

    python3 tools/plot_run.py e2e_out docs/run.png
"""
import json
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "sim"))
sys.path.insert(0, os.path.dirname(__file__))
from check_run import load, on_intervals  # noqa: E402
from modem_sim import ROUTE, SCENARIO, T0_UNIX, World  # noqa: E402


def main():
    d, out = sys.argv[1], sys.argv[2]
    log = load(os.path.join(d, "sim_log.jsonl"))
    reps = load(os.path.join(d, "reports.jsonl"))
    pubs = {json.loads(e["payload"])["seq"]: e["t"] for e in log if e["ev"] == "publish"}
    end = log[-1]["t"]
    w = World(SCENARIO)
    gap = SCENARIO["no_coverage"][0]

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(9, 7.2), gridspec_kw={"height_ratios": [1.9, 1]})

    ax1.plot([p[1] for p in ROUTE], [p[0] for p in ROUTE], color="#bbbbbb", lw=6, zorder=1, label="true route")
    groups = [
        ("sent at once", lambda r: r["fix"] and not (gap[0] <= r["t"] - T0_UNIX < gap[1]), "#1f77b4", "o"),
        ("measured without network, sent later",
         lambda r: r["fix"] and gap[0] <= r["t"] - T0_UNIX < gap[1], "#ff7f0e", "s"),
        ("no GNSS (garage): last known position", lambda r: not r["fix"], "#d62728", "x"),
    ]
    for label, f, col, m in groups:
        sel = [r for r in reps if f(r)]
        if sel:
            ax1.scatter([r["lon"] for r in sel], [r["lat"] for r in sel], c=col, marker=m, s=36,
                        zorder=3, label=f"{label} ({len(sel)})")
    alarm = next((r for r in reps if r["evt"] == "motion"), None)
    if alarm:
        ax1.annotate("theft alarm ('motion')", (alarm["lon"], alarm["lat"]), xytext=(30, -28),
                     textcoords="offset points", arrowprops={"arrowstyle": "->"}, fontsize=9)
    ax1.set_xlabel("longitude")
    ax1.set_ylabel("latitude")
    ax1.set_title("Reports received by the backend (simulated ride through Karlsruhe)")
    ax1.legend(fontsize=8, loc="lower left")
    ax1.set_aspect(1 / 0.656, adjustable="datalim")   # cos(49 deg): metres look alike in x and y
    ax1.grid(alpha=0.3)

    m = lambda x: x / 60.0  # noqa: E731
    ax2.axvspan(m(SCENARIO["ride_start"]), m(w.ride_end), color="#ddeeff", label="riding")
    ax2.axvspan(m(gap[0]), m(gap[1]), color="#ffbbbb", label="no network", zorder=1.5)
    for row, (on, off, col) in enumerate([("gnss_on", "gnss_off", "#2ca02c"), ("modem_on", "modem_off", "#9467bd")]):
        for a, b, *_ in on_intervals(log, on, off, end):
            ax2.broken_barh([(m(a), max(m(b - a), 0.15))], (row + 0.6, 0.8), color=col, zorder=2)
    ax2.scatter([m(t) for t in pubs.values()], [3] * len(pubs), marker="|", s=120, color="k")
    ax2.set_yticks([1, 2, 3])
    ax2.set_yticklabels(["GNSS on", "modem on", "report\nat backend"])
    ax2.set_ylim(0.3, 3.6)
    ax2.set_xlim(0, m(end))
    ax2.set_xlabel("time [min]")
    ax2.legend(fontsize=8, loc="upper right")
    ax2.grid(axis="x", alpha=0.3)
    fig.tight_layout()
    fig.savefig(out, dpi=110)
    print("wrote", out)


if __name__ == "__main__":
    main()
