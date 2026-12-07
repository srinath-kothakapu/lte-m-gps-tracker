#!/usr/bin/env python3
"""Battery life estimate from an end-to-end run.

The on-times (how long GNSS and modem are switched on per report) come from
the simulator log. The currents are ASSUMPTIONS, typical values of the kind
found in module datasheets, listed in CURRENTS below. They are not
measured; replace them with values measured on the board (e.g. with a
power analyser) before trusting the result. The on-times are also only as
good as the simulator's network delays.

    python3 tools/power_budget.py e2e_out
"""
import json
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(__file__))
from check_run import load, on_intervals  # noqa: E402

CURRENTS = {               # mA, assumed
    "sleep_total": 0.015,  # MCU Stop 2 + accelerometer wake-up mode + GNSS backup supply + modem off
    "mcu_active": 1.5,     # STM32L432 at 4 MHz while GNSS or modem is on
    "gnss": 25.0,          # GNSS module acquiring / tracking
    "modem": 60.0,         # SIM7080G average over a session (boot, attach, MQTT); peaks are much higher
}
BATTERY_MAH = 2000 * 0.8   # 2000 mAh cell, 80 % usable
PROFILE = {                # one day
    "riding_h": 1.0, "moving_interval_s": 120,      # firmware settings, not the faster test settings
    "parked_h": 23.0, "parked_interval_s": 3600,
}


def main():
    d = sys.argv[1] if len(sys.argv) > 1 else "e2e_out"
    log = load(os.path.join(d, "sim_log.jsonl"))
    end = log[-1]["t"]
    gnss = on_intervals(log, "gnss_on", "gnss_off", end)
    modem = on_intervals(log, "modem_on", "modem_off", end)
    t_gnss = statistics.median(b - a for a, b, *_ in gnss[1:])      # hot starts (first one is cold)
    t_cold = gnss[0][1] - gnss[0][0]
    # sessions that sent something: the ones that ended normally and did not search for 60 s
    ok = [b - a for a, b, *_ in modem if b - a < 50]
    t_modem = statistics.median(ok)
    c = CURRENTS
    mah_per_report = (c["gnss"] * t_gnss + c["modem"] * t_modem + c["mcu_active"] * (t_gnss + t_modem)) / 3600
    reports = PROFILE["riding_h"] * 3600 / PROFILE["moving_interval_s"] + PROFILE["parked_h"] * 3600 / PROFILE["parked_interval_s"]
    awake_h = reports * (t_gnss + t_modem) / 3600
    mah_day = reports * mah_per_report + c["sleep_total"] * (24 - awake_h)
    share_modem = c["modem"] * t_modem / (c["gnss"] * t_gnss + c["modem"] * t_modem)
    days = BATTERY_MAH / mah_day

    # what if the modem stayed registered in PSM instead of switching off: no boot, no attach
    boot_attach = [e for e in log if e["ev"] == "at" and e["cmd"] == "AT+CSQ"]
    t_psm = None
    if boot_attach:
        # time from power-on to the first CSQ (registered) per session
        starts = [a for a, *_ in modem]
        pre = []
        for s in starts:
            first = next((e["t"] for e in boot_attach if e["t"] >= s), None)
            if first is not None and first - s < 50:
                pre.append(first - s)
        t_psm = max(t_modem - statistics.median(pre), 1.0)

    out = {
        "gnss_hot_s": round(t_gnss, 1), "gnss_cold_s": round(t_cold, 1), "modem_session_s": round(t_modem, 1),
        "mah_per_report": round(mah_per_report, 3), "reports_per_day": round(reports),
        "mah_per_day": round(mah_day, 2), "modem_share_pct": round(100 * share_modem),
        "battery_days": round(days), "modem_session_psm_s": round(t_psm, 1) if t_psm else None,
    }
    print(f"GNSS on per report (hot start): {t_gnss:.1f} s, first (cold) start {t_cold:.1f} s")
    print(f"modem on per report session:    {t_modem:.1f} s")
    print(f"charge per report:              {mah_per_report:.3f} mAh, {100 * share_modem:.0f} % of it the modem")
    print(f"day (1 h riding, 23 h parked):  {reports:.0f} reports, {mah_day:.2f} mAh")
    print(f"battery {BATTERY_MAH:.0f} mAh usable:         about {days:.0f} days  (assumed currents, see source)")
    if t_psm:
        mah_psm = (c["gnss"] * t_gnss + c["modem"] * t_psm + c["mcu_active"] * (t_gnss + t_psm)) / 3600
        print(f"with PSM (no boot + attach):    session {t_psm:.1f} s, {mah_psm:.3f} mAh per report "
              f"(PSM sleep current not included)")
    print("POWER " + json.dumps(out))


if __name__ == "__main__":
    main()
