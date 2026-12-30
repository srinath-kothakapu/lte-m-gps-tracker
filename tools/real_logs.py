#!/usr/bin/env python3
"""Checks the firmware's NMEA parser with logs of real GNSS receivers.

    tools/get_real_logs.sh real_logs
    python3 tools/real_logs.py real_logs

1. Every RMC and GGA sentence is also decoded here with floating point, straight from the
   text, and compared field by field.
2. Bytes are removed at random, as when a UART buffer overflows. The 8 bit checksum lets
   some of these through. The tracker finds them by comparing RMC with GGA.
"""
import argparse
import calendar
import pathlib
import random
import re
import subprocess
from collections import Counter
from functools import reduce

SENTENCE = re.compile(rb"\$([^$\r\n*]*)\*([0-9A-Fa-f]{2})[\r\n]")


def sentences(data):
    """Fields of every RMC and GGA with a correct checksum."""
    for m in SENTENCE.finditer(data):
        body = m[1]
        if body[2:6] in (b"RMC,", b"GGA,") and reduce(lambda a, b: a ^ b, body, 0) == int(m[2], 16):
            yield body.decode("latin1").split(",")


def parse(binary, data):
    out = subprocess.run([binary], input=data, capture_output=True, check=True).stdout.decode()
    return [x.split(",") for x in out.split()]


def angle(v, hemisphere):
    deg = int(float(v) / 100)
    x = deg + (float(v) - deg * 100) / 60
    return -x if hemisphere in "SW" else x


def unix(hms, dmy):
    if not (re.match(r"\d{6}", hms) and re.fullmatch(r"\d{6}", dmy)):
        return 0
    y = int(dmy[4:])
    return calendar.timegm((y + (1900 if y >= 80 else 2000), int(dmy[2:4]), int(dmy[:2]),
                            int(hms[:2]), int(hms[2:4]), int(hms[4:6])))


def differences(e, g):
    kind, valid, lat, lon, speed, t, quality, sats, hdop, alt = g[0], *map(int, g[1:])
    bad = []

    def near(name, want, got, tol):
        if abs(want - got) > tol:
            bad.append(name)

    if (e[0][2:] == "RMC") != (kind == "R"):
        return ["type"]
    if kind == "R":
        ok = e[2] == "A" and e[3] != "" and e[5] != ""
        near("valid", ok, valid, 0)
        if ok:
            near("position", angle(e[3], e[4]) * 1e6, lat, 1.01)
            near("position", angle(e[5], e[6]) * 1e6, lon, 1.01)
            near("speed", float(e[7] or 0) * 18.52, speed, 0.6) if e[7] else None
            near("time", unix(e[1], e[9]), t, 0)
    else:
        near("quality", int(e[6] or 0), quality, 0)
        near("satellites", int(e[7] or 0), sats, 0)
        near("hdop", float(e[8]) * 10, hdop, 1) if e[8] else None
        near("altitude", float(e[9]) * 10, alt, 1) if e[9] else None
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", type=pathlib.Path)
    ap.add_argument("--binary", default="build/nmea_dump")
    a = ap.parse_args()
    files = sorted((a.logs / "gpsd/test/daemon").glob("*.log")) + sorted((a.logs / "gps-nmea-log-files").glob("[AT]*.txt"))
    n_files = n = wrong = damaged = accepted = far = 0
    kinds = Counter()
    rng = random.Random(1)
    for f in files:
        data = f.read_bytes()
        want = list(sentences(data))
        if not want:
            continue
        n_files += 1
        got = parse(a.binary, data)
        if len(want) != len(got):
            print(f"{f.name}: {len(want)} sentences, the parser found {len(got)}")
            wrong += abs(len(want) - len(got))
        for e, g in zip(want, got):
            n += 1
            for d in differences(e, g):
                kinds[d] += 1
                wrong += 1
                print(f"{f.name}: {d}: {','.join(e)}")
        # remove 1 to 40 bytes at one place in every valid position sentence
        for m in SENTENCE.finditer(data):
            if m[1][2:6] == b"RMC," and b",A," in m[1] and next(sentences(m[0]), None):
                s = m[0]
                k = rng.randrange(1, len(s) - 2)
                cut = s[:k] + s[k + rng.randint(1, 40):]
                damaged += 1
                for x in parse(a.binary, cut + b"\n"):
                    if x[1] == "1":
                        accepted += 1
                        e = next(sentences(s))
                        far += (abs(angle(e[3], e[4]) * 1e6 - int(x[2])) >= 2000
                                or abs(angle(e[5], e[6]) * 1e6 - int(x[3])) >= 2000)
    print(f"{n_files} logs, {n} sentences, {wrong} wrong")
    print(f"{damaged} damaged RMC sentences, {accepted} with a correct checksum by chance, "
          f"{far} of them with a position more than 0.002 degrees off")
    return wrong != 0


if __name__ == "__main__":
    raise SystemExit(main())
