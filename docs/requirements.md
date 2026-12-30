# Requirements and how they are tested

The tracker is tested in two ways on the PC:

- **Unit tests** (`tests/tests.c`, 157 checks) with a scripted fake HAL: virtual
  clock, UART buffers and a rule-based modem that answers AT commands.
- **End-to-end run** (`tools/run_e2e.sh`): the tracker firmware runs on Linux
  (`ports/posix`), talks over pseudo terminals to a simulated SIM7080G, GNSS
  module and accelerometer (`sim/modem_sim.py`), the simulator forwards the
  MQTT messages to a real Mosquitto broker and `host/server.py` receives them.
  `tools/check_run.py` checks the requirements below from the logs.

- **Real receiver logs** (`tools/real_logs.py`): 124 logs, 9409 sentences, compared with
  an independent decoder. Also with bytes removed.

Not tested yet: anything on real hardware (see [hardware.md](hardware.md)).

## End-to-end requirements

The test settings are shorter than on the device: a report every 60 s while
riding, "parked" after 180 s without movement, then every 30 min.

| ID | Requirement | How it is checked |
|---|---|---|
| R1 | Every report reaches the backend, none missing | sequence numbers 1..N all at the backend |
| R2 | Theft alarm: when the parked bike moves, a `motion` report is at the backend within 60 s | first movement (simulator) to the publish of the `motion` report |
| R3 | While riding, a position at least every 90 s | gaps between the measurement times of the positions |
| R4 | Reported position within 25 m of the true position | distance to the scenario route at the measurement time |
| R5 | Positions measured without network are kept and sent once it is back | reports measured in the 4 min coverage gap, published after it |
| R6 | Without GNSS reception the report carries the last known position, `fix=0` | reports after the bike is pushed into a garage |
| R7 | Parked: one `parked` report, then only every 30 min | times of the reports after the ride |
| R8 | Modem switched off with `AT+CPOWD` after every session, never on longer than 100 s | modem on/off events in the simulator |
| R9 | During a coverage gap the modem is on at most 50 % of the time | modem on-time inside the gap |

R9 was added after the first run: without network the modem searched for
65 s in every 66 s (95 % on-time), see the README.

## Unit tests

| Area | What is tested |
|---|---|
| NMEA | checksum (also cut-off sentences), RMC and GGA fields, south/west, no-fix sentences, wrong dates from a real modem, noise, over-long lines, unix time from date and time |
| Report | JSON format without floating point (also negative values like -0.5°), buffer too small, queue order and overflow |
| AT client | OK, ERROR, `+CME ERROR`, timeout, URCs between commands, final URC after OK, `>` prompt and data, bytes after OK kept for the next read |
| Modem session | full AT sequence and order, no network (gives up after the timeout, asks every 2 s, still powers down), publish error (closes MQTT), `AT+CPOWD` fails (PWRKEY fallback), modem silent (no second PWRKEY press), shorter search on retries |
| Tracker | first report, moving to parked to hourly, motion alarm within 30 s, no fix (last position, `fix=0`), wrong date, RMC and GGA that disagree, coverage gap (queue, backoff, every seq once and in order), motion alarm ignores the backoff |
