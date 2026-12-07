#!/usr/bin/env python3
"""Simulated hardware for the tracker: SIM7080G modem, GNSS module and
accelerometer, driven by a scenario (a ride through Karlsruhe with a
coverage gap and a stop in a garage).

The simulator opens three pseudo terminals for tracker_posix:
  modem  AT commands like the SIM7080G (subset the tracker uses).
         MQTT commands are forwarded to a real broker with paho-mqtt.
  gnss   NMEA RMC and GGA once per second while the GNSS is switched on.
  ctrl   GPIO lines: GNSS switch and PWRKEY from the tracker, motion to it.

Everything the hardware "sees" goes to an event log (JSON lines, simulated
time): power on/off, every AT command, every published message and the true
position. tools/check_run.py evaluates the run from that log.

Time runs `scale` times faster than real time; tracker_posix uses the same
factor. This is a test bench for the firmware logic, not a radio model: the
delays and coverage are set in the scenario below.
"""
import argparse
import json
import math
import os
import random
import re
import select
import sys
import time
import tty

import paho.mqtt.client as mqtt

# ---------------------------------------------------------------- scenario

T0_UNIX = 1796637600            # 2026-12-07 10:00:00 UTC, GNSS clock at t=0
HOME = (49.01530, 8.39300)
ROUTE = [                       # made-up ride from Karlsruhe west to Durlach
    HOME, (49.01200, 8.39950), (49.00930, 8.40370), (49.00860, 8.41200),
    (49.00800, 8.41800), (49.00550, 8.43800), (49.00200, 8.45400),
    (48.99900, 8.46600), (48.99870, 8.47250),
]
SCENARIO = {
    "ride_start": 600,          # s: someone takes the bike
    "ride_speed_kmh": 20.0,
    "no_coverage": [(900, 1140)],   # s: no LTE-M / NB-IoT network
    "indoor_after_ride": 120,   # s after arrival: bike pushed into a garage, no GNSS
    "end": 3950,
}


def haversine_m(a, b):
    r = 6371000.0
    p1, p2 = math.radians(a[0]), math.radians(b[0])
    dp, dl = p2 - p1, math.radians(b[1] - a[1])
    h = math.sin(dp / 2) ** 2 + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) ** 2
    return 2 * r * math.asin(math.sqrt(h))


class World:
    """True state of the bike at simulated time t."""

    def __init__(self, sc):
        self.sc = sc
        self.seg = [haversine_m(ROUTE[i], ROUTE[i + 1]) for i in range(len(ROUTE) - 1)]
        self.length = sum(self.seg)
        self.ride_s = self.length / (sc["ride_speed_kmh"] / 3.6)
        self.ride_end = sc["ride_start"] + self.ride_s

    def moving(self, t):
        return self.sc["ride_start"] <= t < self.ride_end

    def position(self, t):
        if t < self.sc["ride_start"]:
            return HOME, 0.0, 0.0
        d = min(t - self.sc["ride_start"], self.ride_s) * self.sc["ride_speed_kmh"] / 3.6
        for i, L in enumerate(self.seg):
            if d <= L or i == len(self.seg) - 1:
                f = min(d / L, 1.0)
                a, b = ROUTE[i], ROUTE[i + 1]
                pos = (a[0] + f * (b[0] - a[0]), a[1] + f * (b[1] - a[1]))
                course = math.degrees(math.atan2((b[1] - a[1]) * math.cos(math.radians(a[0])), b[0] - a[0])) % 360
                return pos, (self.sc["ride_speed_kmh"] if self.moving(t) else 0.0), course
            d -= L
        return ROUTE[-1], 0.0, 0.0

    def sky_visible(self, t):
        return not (t >= self.ride_end + self.sc["indoor_after_ride"])

    def coverage(self, t):
        return not any(a <= t < b for a, b in self.sc["no_coverage"])


# ---------------------------------------------------------------- helpers

def nmea(body):
    cs = 0
    for c in body:
        cs ^= ord(c)
    return f"${body}*{cs:02X}\r\n"


def ddmm(value, lat):
    hemi = ("N" if value >= 0 else "S") if lat else ("E" if value >= 0 else "W")
    v = abs(value)
    deg = int(v)
    minutes = (v - deg) * 60
    return (f"{deg:02d}{minutes:08.5f}" if lat else f"{deg:03d}{minutes:08.5f}"), hemi


class Sim:
    def __init__(self, args):
        self.scale = args.scale
        self.rng = random.Random(args.seed)
        self.world = World(SCENARIO)
        self.log_f = open(args.log, "w")
        self.t_start = time.monotonic()
        self.broker = (args.broker, args.port)

        self.pty = {}
        for name in ("modem", "gnss", "ctrl"):
            master, slave = os.openpty()
            tty.setraw(slave)
            os.set_blocking(master, False)
            self.pty[name] = (master, slave, os.ttyname(slave))
        with open(args.ports, "w") as f:
            json.dump({k: v[2] for k, v in self.pty.items()}, f)

        # modem state
        self.modem_on = False
        self.pwrkey_down_at = None
        self.boot_ready_at = None
        self.echo = True
        self.rx = b""
        self.reg_since = None     # time the modem started searching
        self.attach_delay = 0.0
        self.pdp = False
        self.mqtt = None
        self.mqtt_conf = {}
        self.pub_wait = None      # (topic, length, qos) while waiting for data
        self.out = []             # (due time, port, bytes)
        # gnss state
        self.gnss_on = False
        self.gnss_on_at = 0.0
        self.gnss_off_at = None
        self.last_fix_at = None
        self.next_nmea = 0.0
        self.ctrl_rx = b""
        self.next_motion = 0.0

    # ------------------------------------------------------------ time and log
    def now(self):
        return (time.monotonic() - self.t_start) * self.scale

    def log(self, ev, **kw):
        kw.update(t=round(self.now(), 3), ev=ev)
        self.log_f.write(json.dumps(kw) + "\n")
        self.log_f.flush()

    def send(self, port, data, delay=0.0):
        if isinstance(data, str):
            data = data.encode()
        self.out.append((self.now() + delay, port, data))

    def reply(self, text, delay=0.05):
        self.send("modem", text, delay)

    # ------------------------------------------------------------ ctrl line
    def handle_ctrl(self, line):
        t = self.now()
        if line == "G1" and not self.gnss_on:
            self.gnss_on, self.gnss_on_at, self.next_nmea = True, t, t + 1.0
            self.log("gnss_on")
        elif line == "G0" and self.gnss_on:
            self.gnss_on, self.gnss_off_at = False, t
            self.log("gnss_off")
        elif line == "K1":
            self.pwrkey_down_at = t
        elif line == "K0" and self.pwrkey_down_at is not None:
            held = t - self.pwrkey_down_at
            self.pwrkey_down_at = None
            if not self.modem_on and held >= 1.0:       # power on: PWRKEY low >= 1 s
                self.modem_on, self.echo = True, True
                self.boot_ready_at = t + self.rng.uniform(2.0, 4.0)
                self.log("modem_on", pwrkey_s=round(held, 2))
            elif self.modem_on and held >= 1.2:          # power off by PWRKEY
                self.power_off("pwrkey")

    def power_off(self, how):
        self.modem_on = False
        self.reg_since = None
        self.pdp = False
        self.pub_wait = None
        if self.mqtt:
            self.mqtt.disconnect()
            self.mqtt.loop_stop()
            self.mqtt = None
        self.log("modem_off", how=how)

    # ------------------------------------------------------------ AT commands
    def registered(self):
        t = self.now()
        if self.reg_since is None or not self.world.coverage(t):
            if not self.world.coverage(t):
                self.reg_since = None
            return False
        return t - self.reg_since >= self.attach_delay

    def handle_at(self, cmd):
        t = self.now()
        self.log("at", cmd=cmd)
        if self.boot_ready_at is not None and t < self.boot_ready_at:
            return                                       # still booting, no answer
        if self.echo:
            self.send("modem", cmd + "\r")
        ok = "\r\nOK\r\n"
        if cmd == "AT":
            self.reply(ok)
        elif cmd == "ATE0":
            self.echo = False
            self.reply(ok)
        elif cmd == "AT+CPIN?":
            self.reply("\r\n+CPIN: READY\r\n" + ok)
        elif cmd == "AT+CNMP=38" or re.fullmatch(r"AT\+CMNB=[123]", cmd) or cmd.startswith("AT+CNCFG="):
            if cmd.startswith("AT+CMNB="):
                rat = int(cmd[-1])
                # NB-IoT attaches slower than LTE-M; values are scenario settings
                self.attach_delay = self.rng.uniform(3, 8) if rat != 2 else self.rng.uniform(8, 20)
                self.reg_since = t
            self.reply(ok)
        elif cmd == "AT+CEREG?":
            if self.registered():
                stat = 1
            else:
                if self.world.coverage(t) and self.reg_since is None:
                    self.reg_since = t                   # coverage is back, start attaching
                stat = 2
            self.reply(f"\r\n+CEREG: 0,{stat}\r\n" + ok)
        elif cmd == "AT+CSQ":
            q = self.rng.randint(10, 20) if self.registered() else 99
            self.reply(f"\r\n+CSQ: {q},99\r\n" + ok)
        elif cmd == "AT+CNACT=0,1":
            if self.registered():
                self.pdp = True
                self.reply(ok)
                self.reply("\r\n+APP PDP: 0,ACTIVE\r\n", 0.8)
            else:
                self.reply("\r\nERROR\r\n")
        elif cmd == "AT+CNACT=0,0":
            self.pdp = False
            self.reply(ok + "\r\n+APP PDP: 0,DEACTIVE\r\n")
        elif cmd.startswith("AT+SMCONF="):
            m = re.fullmatch(r'AT\+SMCONF="(\w+)",(.*)', cmd)
            if m:
                self.mqtt_conf[m.group(1)] = m.group(2)
                self.reply(ok)
            else:
                self.reply("\r\nERROR\r\n")
        elif cmd == "AT+SMCONN":
            if not (self.pdp and self.registered()):
                self.reply("\r\nERROR\r\n", 1.0)
                return
            cid = self.mqtt_conf.get("CLIENTID", '"x"').strip('"')
            c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid)
            try:
                c.connect(*self.broker, keepalive=60)
                c.loop_start()
                self.mqtt = c
                self.reply(ok, 0.6)
                self.log("mqtt_connect", client=cid)
            except OSError as e:
                self.log("mqtt_error", err=str(e))
                self.reply("\r\nERROR\r\n", 1.0)
        elif cmd.startswith("AT+SMPUB="):
            m = re.fullmatch(r'AT\+SMPUB="([^"]+)",(\d+),([012]),([01])', cmd)
            if not m or not self.mqtt or not self.world.coverage(t):
                self.reply("\r\nERROR\r\n")
                return
            self.pub_wait = (m.group(1), int(m.group(2)), int(m.group(3)))
            self.reply("\r\n>", 0.05)
        elif cmd == "AT+SMDISC":
            if self.mqtt:
                self.mqtt.disconnect()
                self.mqtt.loop_stop()
                self.mqtt = None
            self.reply(ok)
        elif cmd == "AT+CPOWD=1":
            self.reply("\r\nNORMAL POWER DOWN\r\n", 0.3)
            self.out.append((t + 0.35, "_power_off", b""))
        else:
            self.reply("\r\nERROR\r\n")

    def modem_bytes(self, data):
        if not self.modem_on:
            return                                       # off: the UART is dead
        self.rx += data
        while True:
            if self.pub_wait:
                topic, n, qos = self.pub_wait
                if len(self.rx) < n:
                    return
                payload, self.rx = self.rx[:n], self.rx[n:]
                self.pub_wait = None
                if self.world.coverage(self.now()) and self.mqtt:
                    self.mqtt.publish(topic, payload, qos=qos).wait_for_publish(2)
                    self.log("publish", topic=topic, payload=payload.decode())
                    self.reply("\r\nOK\r\n", 0.3)
                else:
                    self.reply("\r\nERROR\r\n", 2.0)
                continue
            i = self.rx.find(b"\r")
            if i < 0:
                return
            line, self.rx = self.rx[:i].decode(errors="replace").strip(), self.rx[i + 1:]
            if line:
                self.handle_at(line)

    # ------------------------------------------------------------ GNSS
    def ttff(self):
        """Time to first fix: hot start if the receiver had a fix within 2 h
        (ephemeris kept by its backup supply), otherwise cold start."""
        if self.last_fix_at is not None and self.gnss_on_at - self.last_fix_at < 7200:
            return 2.0
        return 32.0

    def gnss_tick(self):
        t = self.now()
        while self.gnss_on and t >= self.next_nmea:
            ts = self.next_nmea
            self.next_nmea += 1.0
            utc = time.gmtime(T0_UNIX + int(ts))
            hms = time.strftime("%H%M%S", utc) + ".00"
            dmy = time.strftime("%d%m%y", utc)
            if self.world.sky_visible(ts) and ts - self.gnss_on_at >= self.ttff():
                (lat, lon), kmh, course = self.world.position(ts)
                # a few metres of noise, like a real receiver under open sky
                lat += self.rng.gauss(0, 2.5) / 111320.0
                lon += self.rng.gauss(0, 2.5) / (111320.0 * math.cos(math.radians(lat)))
                la, ns = ddmm(lat, True)
                lo, ew = ddmm(lon, False)
                sats, hdop = self.rng.randint(7, 11), self.rng.uniform(0.7, 1.4)
                self.send("gnss", nmea(f"GNRMC,{hms},A,{la},{ns},{lo},{ew},{kmh / 1.852:.3f},{course:.1f},{dmy},,,A"))
                self.send("gnss", nmea(f"GNGGA,{hms},{la},{ns},{lo},{ew},1,{sats:02d},{hdop:.1f},118.0,M,47.9,M,,"))
                self.last_fix_at = ts
            else:
                self.send("gnss", nmea(f"GNRMC,{hms},V,,,,,,,{dmy},,,N"))
                self.send("gnss", nmea(f"GNGGA,{hms},,,,,0,00,99.9,,,,,,"))

    # ------------------------------------------------------------ main loop
    def run(self, end):
        last_truth = -10.0
        while self.now() < end:
            t = self.now()
            # accelerometer: an interrupt every 5 s while the bike moves
            if self.world.moving(t) and t >= self.next_motion:
                self.send("ctrl", "M\n")
                self.next_motion = t + 5.0
                if t - SCENARIO["ride_start"] < 5.0:
                    self.log("motion_start")
            if t - last_truth >= 10.0:
                (lat, lon), kmh, _ = self.world.position(t)
                self.log("truth", lat=lat, lon=lon, kmh=kmh, coverage=self.world.coverage(t),
                         sky=self.world.sky_visible(t))
                last_truth = t
            self.gnss_tick()
            # due output
            due = [o for o in self.out if o[0] <= t]
            self.out = [o for o in self.out if o[0] > t]
            for _, port, data in due:
                if port == "_power_off":
                    self.power_off("cpowd")
                elif port != "modem" or self.modem_on:
                    os.write(self.pty[port][0], data)
            # input
            fds = [self.pty["modem"][0], self.pty["ctrl"][0]]
            r, _, _ = select.select(fds, [], [], 0.002)
            for fd in r:
                try:
                    data = os.read(fd, 4096)
                except OSError:
                    continue
                if fd == self.pty["modem"][0]:
                    self.modem_bytes(data)
                else:
                    self.ctrl_rx += data
                    while b"\n" in self.ctrl_rx:
                        line, self.ctrl_rx = self.ctrl_rx.split(b"\n", 1)
                        self.handle_ctrl(line.decode().strip())
        self.log("end")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scale", type=float, default=30.0)
    ap.add_argument("--ports", default="ports.json", help="file to write the pty paths to")
    ap.add_argument("--log", default="sim_log.jsonl")
    ap.add_argument("--broker", default="localhost")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--end", type=float, default=SCENARIO["end"])
    a = ap.parse_args()
    Sim(a).run(a.end)


if __name__ == "__main__":
    sys.exit(main())
