#!/usr/bin/env python3
"""Backend side: subscribes to the tracker topic on the MQTT broker and stores
every report. Duplicates (same tracker and seq, possible with QoS 1) are
counted and stored only once.

    python3 host/server.py --out reports.jsonl
"""
import argparse
import json
import signal
import sys

import paho.mqtt.client as mqtt

REQUIRED = {"id", "seq", "t", "fix", "lat", "lon", "spd", "sat", "hdop", "bat", "evt"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--broker", default="localhost")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--topic", default="trackers/+/pos")
    ap.add_argument("--out", default="reports.jsonl")
    a = ap.parse_args()

    seen = set()
    stats = {"received": 0, "duplicates": 0, "invalid": 0}
    out = open(a.out, "w")

    def on_message(client, userdata, msg):
        stats["received"] += 1
        try:
            r = json.loads(msg.payload)
            if not REQUIRED <= r.keys():
                raise ValueError("missing fields: %s" % (REQUIRED - r.keys()))
        except ValueError as e:
            stats["invalid"] += 1
            print(f"invalid message on {msg.topic}: {e}", file=sys.stderr)
            return
        key = (r["id"], r["seq"])
        if key in seen:
            stats["duplicates"] += 1
            return
        seen.add(key)
        out.write(json.dumps(r) + "\n")
        out.flush()
        print(f"{r['id']} #{r['seq']:<3} {r['evt']:<8} fix={r['fix']} {r['lat']:.6f},{r['lon']:.6f} "
              f"{r['spd']} km/h rssi={r.get('rssi', '-')}", flush=True)

    def on_connect(client, userdata, flags, rc, props=None):
        client.subscribe(a.topic, qos=1)

    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="tracker-backend")
    c.on_connect = on_connect
    c.on_message = on_message
    c.connect(a.broker, a.port)

    def stop(*_):
        c.disconnect()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    c.loop_forever()
    print("SERVER " + json.dumps(stats), flush=True)


if __name__ == "__main__":
    main()
