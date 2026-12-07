#!/usr/bin/env python3
"""Checks an end-to-end run against the requirements in docs/requirements.md.

    python3 tools/check_run.py e2e_out [--json results.json]

Inputs: sim_log.jsonl (what the simulated hardware saw, simulated time) and
reports.jsonl (what arrived at the backend). The true position comes from
the same scenario code the simulator uses.
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "sim"))
from modem_sim import SCENARIO, T0_UNIX, World, haversine_m  # noqa: E402

MOVING_INTERVAL = 60      # tracker_posix settings
PARKED_INTERVAL = 1800
PARKED_AFTER = 180


def load(path):
    with open(path) as f:
        return [json.loads(l) for l in f if l.strip()]


def on_intervals(log, on_ev, off_ev, end):
    """[(start, stop)] from on/off events"""
    out, start = [], None
    for e in log:
        if e["ev"] == on_ev and start is None:
            start = e["t"]
        elif e["ev"] == off_ev and start is not None:
            out.append((start, e["t"], e.get("how")))
            start = None
    if start is not None:
        out.append((start, end, "still on"))
    return out


def overlap(intervals, a, b):
    return sum(max(0.0, min(s2, b) - max(s1, a)) for s1, s2, *_ in intervals)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--json")
    a = ap.parse_args()
    log = load(os.path.join(a.dir, "sim_log.jsonl"))
    reps = load(os.path.join(a.dir, "reports.jsonl"))
    world = World(SCENARIO)
    end = log[-1]["t"]
    pubs = [e for e in log if e["ev"] == "publish"]
    ride_start, ride_end = SCENARIO["ride_start"], world.ride_end
    gap_a, gap_b = SCENARIO["no_coverage"][0]
    results, metrics = [], {}

    def req(rid, text, ok, detail):
        results.append({"id": rid, "text": text, "pass": bool(ok), "detail": detail})

    # R1 every report arrives once, nothing missing
    seqs = sorted(r["seq"] for r in reps)
    missing = sorted(set(range(1, max(seqs) + 1)) - set(seqs)) if seqs else []
    sent_twice = len(pubs) - len({json.loads(p["payload"])["seq"] for p in pubs})
    req("R1", "every report reaches the backend, none missing", seqs and not missing,
        f"{len(seqs)} reports, missing {missing or 'none'}, published twice: {sent_twice}")

    # R2 motion alarm
    m0 = next((e["t"] for e in log if e["ev"] == "motion_start"), None)
    alarm = next((p["t"] for p in pubs if json.loads(p["payload"])["evt"] == "motion"), None)
    delay = (alarm - m0) if (m0 is not None and alarm is not None) else None
    metrics["alarm_delay_s"] = delay
    req("R2", "theft alarm: 'motion' report at the backend within 60 s of the first movement",
        delay is not None and delay <= 60, f"{delay:.1f} s" if delay is not None else "no alarm")

    # R3 positions measured at least every 90 s while riding (including the gap)
    ride = sorted(r["t"] - T0_UNIX for r in reps if r["fix"] and ride_start <= r["t"] - T0_UNIX <= ride_end)
    gaps = [b - a2 for a2, b in zip(ride, ride[1:])]
    req("R3", f"while riding, a position at least every {MOVING_INTERVAL + 30} s",
        ride and max(gaps, default=0) <= MOVING_INTERVAL + 30,
        f"{len(ride)} positions during the ride, longest gap {max(gaps, default=0):.0f} s")

    # R4 accuracy
    errs = []
    for r in reps:
        if r["fix"]:
            (lat, lon), _, _ = world.position(r["t"] - T0_UNIX)
            errs.append(haversine_m((r["lat"], r["lon"]), (lat, lon)))
    errs.sort()
    metrics["pos_err_median_m"] = errs[len(errs) // 2] if errs else None
    metrics["pos_err_max_m"] = errs[-1] if errs else None
    req("R4", "reported position within 25 m of the true position",
        errs and errs[-1] <= 25, f"median {errs[len(errs) // 2]:.1f} m, max {errs[-1]:.1f} m" if errs else "no fixes")

    # R5 coverage gap: positions measured in the gap arrive afterwards
    in_gap = [r for r in reps if gap_a <= r["t"] - T0_UNIX < gap_b]
    pub_t = {json.loads(p["payload"])["seq"]: p["t"] for p in pubs}
    late = [r for r in in_gap if pub_t.get(r["seq"], 0) >= gap_b]
    req("R5", "positions measured without network are kept and sent once it is back",
        len(in_gap) >= 3 and len(late) == len(in_gap),
        f"{len(in_gap)} positions measured in the {gap_b - gap_a:.0f} s gap, all sent after it: {len(late) == len(in_gap)}")

    # R6 no GNSS indoors: last known position, marked fix=0
    indoor = [r for r in reps if not r["fix"] and r["t"] - T0_UNIX > ride_end]
    dist = [haversine_m((r["lat"], r["lon"]), world.position(end)[0]) for r in indoor]
    req("R6", "without GNSS reception the report carries the last known position with fix=0",
        indoor and max(dist) <= 30, f"{len(indoor)} reports without fix, max {max(dist, default=0):.0f} m from the bike")

    # R7 parked: one 'parked' report, then only every PARKED_INTERVAL
    parked = [r for r in reps if r["evt"] == "parked" and r["t"] - T0_UNIX > ride_end]
    after = [r for r in reps if parked and r["seq"] > parked[0]["seq"]]
    ok7 = bool(parked) and parked[0]["t"] - T0_UNIX - ride_end <= PARKED_AFTER + 180
    if ok7 and after:
        ok7 = after[0]["t"] - parked[0]["t"] >= PARKED_INTERVAL - 5
    req("R7", f"parked: 'parked' report, then only every {PARKED_INTERVAL // 60} min",
        ok7 and len(after) >= 1,
        f"parked report {parked[0]['t'] - T0_UNIX - ride_end:.0f} s after the stop, next after "
        f"{(after[0]['t'] - parked[0]['t']) if after else 0:.0f} s" if parked else "no parked report")

    # R8 modem and GNSS switched off between sessions
    modem = on_intervals(log, "modem_on", "modem_off", end)
    gnss = on_intervals(log, "gnss_on", "gnss_off", end)
    not_off = [m for m in modem[:-1] if m[2] not in ("cpowd",)]
    longest = max((b - a2 for a2, b, *_ in modem), default=0)
    req("R8", "modem switched off with AT+CPOWD after every session, never on longer than 100 s",
        not not_off and longest <= 100, f"{len(modem)} sessions, longest {longest:.0f} s, not switched off: {len(not_off)}")

    # R9 energy during the coverage gap
    gap_on = overlap(modem, gap_a, gap_b) / (gap_b - gap_a)
    metrics["modem_on_in_gap_pct"] = round(100 * gap_on, 1)
    after_gap = [p["t"] for p in pubs if p["t"] >= gap_b]
    metrics["first_report_after_gap_s"] = round(after_gap[0] - gap_b, 1) if after_gap else None
    req("R9", "during a coverage gap the modem is on at most 50 % of the time", gap_on <= 0.5,
        f"{100 * gap_on:.0f} % of the gap")

    metrics.update({
        "duration_s": round(end, 1),
        "reports": len(reps),
        "modem_sessions": len(modem),
        "modem_on_s": round(sum(b - a2 for a2, b, *_ in modem), 1),
        "gnss_on_s": round(sum(b - a2 for a2, b, *_ in gnss), 1),
        "gnss_sessions": len(gnss),
    })
    for r in results:
        print(f"{'PASS' if r['pass'] else 'FAIL'} {r['id']}: {r['text']} -- {r['detail']}")
    print("metrics:", json.dumps(metrics))
    if a.json:
        with open(a.json, "w") as f:
            json.dump({"requirements": results, "metrics": metrics}, f, indent=1)
    return 0 if all(r["pass"] for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
