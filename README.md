# LTE-M GPS tracker

[![ci](https://github.com/srinath-kothakapu/lte-m-gps-tracker/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/srinath-kothakapu/lte-m-gps-tracker/actions/workflows/ci.yml)

Firmware for a battery-powered GPS tracker for a bike: an STM32L432, a SIMCom
SIM7080G modem for LTE-M / NB-IoT and a GNSS module. The tracker sleeps most of
the time. While the bike is ridden it reports its position every 2 minutes,
while it is parked once an hour, and when a parked bike starts to move it sends
an alarm at once. Reports go over MQTT to a backend.

I wanted to understand how devices like e-bike trackers work, where the
circuit board, the firmware and the cloud all have to fit together, and where
the battery goes.

**Status:** I don't have the hardware yet. The firmware builds for the STM32L432
in CI (15.5 KB flash, 8 KB RAM). The logic above the hardware layer is the same
C code on the PC, and it is tested there:

- 157 unit test checks with a scripted fake hardware layer, built with address
  and undefined-behaviour sanitizers
- an end-to-end run: the firmware runs on Linux and talks over serial ports
  (pseudo terminals) to a simulated SIM7080G, GNSS module and accelerometer.
  The simulator passes the MQTT messages on to a real Mosquitto broker, and a
  small backend receives them. One run covers 66 minutes: parked, stolen, a
  ride through Karlsruhe with a 4-minute gap in mobile coverage, and a garage
  without GNSS reception.

The GNSS part is also checked with **logs of real receivers**, see below. The
network and GNSS delays in the simulator are settings of mine, not
measurements, and so are the currents in the power budget below. The planned
hardware is in [docs/hardware.md](docs/hardware.md).

```text
 STM32L432 (lib/ + firmware/)                             backend
 +--------------------------------+                    +-----------------+
 | tracker.c   when to wake, what |   AT commands      |  Mosquitto      |
 |             to send, queue     |   over UART        |  host/server.py |
 | modem.c     SIM7080G session --+--> LTE-M/NB-IoT ---+-> MQTT          |
 | nmea.c      RMC + GGA parser <-+--- GNSS module     +-----------------+
 | at.c        AT client          |
 | report.c    JSON payload       |<-- accelerometer interrupt (motion)
 +--------------------------------+
```

## Tested with real GNSS receivers

`tools/real_logs.py` feeds 124 logs into the firmware's parser: the receiver
logs collected by the [gpsd](https://gpsd.io) project (u-blox, Quectel, Telit,
SiRF, MediaTek and many more) and [two longer recordings](https://github.com/esutton/gps-nmea-log-files).
Every field is compared with a second, independent decoder in Python.

| | Result |
|---|---|
| RMC and GGA sentences | 9409 |
| wrong with the first version | 1 |
| wrong now | **0** |
| real RMC/GGA pairs that agree within 0.002 degrees | 4041 of 4042 |

**A real modem with a wrong date.** The one wrong sentence came from a Telit
HE910, a cellular modem with GNSS, after the GPS week rollover of 6 April 2019. It
sent the date `2208-1`, with a correct checksum, and later the year 99. The
position was good, but the tracker would have used the wrong time for its reports. Now
impossible dates are ignored, and so is every date before this firmware existed.

**The checksum is not enough.** I removed bytes at random from 4172 real
sentences, as when a UART buffer overflows. 15 still had a correct checksum,
because it has only 8 bits, and 7 of these gave a position more than 0.002
degrees (about 200 m) off. The tracker now only takes a fix when RMC and GGA
give the same position.

```sh
tools/get_real_logs.sh real_logs
python3 tools/real_logs.py real_logs
```

## Results of the end-to-end run

From `tools/run_e2e.sh`, the requirements are in [docs/requirements.md](docs/requirements.md).
The test uses shorter intervals than the device (every 60 s while riding, every 30 min parked).

| | Requirement | Result |
|---|---|---|
| R1 | every report reaches the backend | 28 of 28, none missing |
| R2 | theft alarm within 60 s | at the backend 17 s after the bike first moved |
| R3 | a position at least every 90 s while riding | longest gap 68 s, also through the coverage gap |
| R4 | position within 25 m | median 3.2 m, max 7.3 m from the true route |
| R5 | positions without network are kept | 4 measured in the gap, all sent afterwards |
| R6 | no GNSS: last known position, `fix=0` | 3 reports from the garage, 3 m from the bike |
| R7 | parked: then only every 30 min | next report 1801 s after the "parked" report |
| R8 | modem off after every session | 25 sessions, all ended with `AT+CPOWD`, longest 65 s |
| R9 | modem on at most 50 % of a coverage gap | 41 % |

![Run: reported positions and on-times](docs/run.png)

Top: every report the backend received. The orange ones were measured while
there was no network and sent when it came back. Bottom: when the GNSS and the
modem were switched on, and when reports arrived.

## What I changed after the first run

**The modem searched for a network almost the whole gap.** In the first version
every report started a modem session, and without coverage each session
searched for 60 s before giving up. With a report every minute the modem was
on 95 % of the coverage gap, which is exactly where a tracker would empty its
battery: in a cellar or a rural area. I added R9 and changed two things:

- after a session that found no network, the next sessions are skipped for 1,
  2, 4 ... minutes (up to 5 min in the test, 10 min on the device). Positions are
  still measured and queued.
- a retry after a failed search gives up after 30 s instead of 60 s (45 s instead of 120 s on the device).

The theft alarm ignores the backoff and always tries at once. CI runs both
versions and compares them:

| | without backoff | with backoff |
|---|---|---|
| modem on during the 4 min coverage gap | 95 % | 41 % |
| modem on in total | 560 s | 409 s |
| first report after the network is back | 9 s | 86 s |
| reports at the backend | 28 | 28 |

The price is that the queued reports arrive later after the network comes back.
For a tracker that is a good trade; the alarm is not affected.

**Backoff only for "no network".** In one run the modem did not switch on and the
backoff then held back the theft alarm for 2 minutes. Two causes: the PWRKEY was
held for exactly the minimum 1.0 s, so a few milliseconds of timing jitter were
enough to miss it (it now presses 1.1 s), and the backoff also applied to a
modem that did not answer at all. Now only a failed network search starts the
backoff; any other error is retried with the next report.

**A bug the sanitizer found.** The NMEA checksum check read two bytes past the end
of a sentence that was cut off right after the `*`. That can happen when a UART
buffer overflows. The test for cut-off sentences caught it on the first run.

## Power budget

`tools/power_budget.py` takes the on-times per report from the run and multiplies
them by currents. **The currents are assumptions** (typical datasheet-style
values, listed in the script), not measurements:

```text
GNSS on per report (hot start): 2.1 s, first (cold) start 32.1 s
modem on per report session:    13.4 s
charge per report:              0.244 mAh, 94 % of it the modem
day (1 h riding, 23 h parked):  53 reports, 13.31 mAh
battery 1600 mAh usable:         about 120 days  (assumed currents, see source)
```

What I take from it, even with assumed currents: the modem decides the battery
life, not the GNSS, and most of a modem session is boot and network attach
(about 10 of 13 s). Keeping the modem registered in LTE-M power saving mode
(PSM) instead of switching it off would remove that part; that is the next
thing I want to try, once I can measure the PSM sleep current.

## How it works

**Tracker** (`lib/tracker.c`): a state machine `sleep -> GNSS -> modem -> sleep`.
A fix is accepted when RMC is valid, GGA has at least 4 satellites and the HDOP
is 2.5 or better, otherwise after 60 s (90 s on the device) the report goes out
with the last known position and `fix=0`. Reports go into a queue of 32 and are
removed only after the modem confirmed each publish, so nothing is lost when a
session breaks off. While parked the accelerometer interrupt is armed and wakes
the MCU from Stop 2.

**Modem session** (`lib/modem.c`), non-blocking, one step per call:

```text
PWRKEY 1.1 s, "AT" every 500 ms until it answers
ATE0, AT+CPIN?                      SIM ready
AT+CNMP=38, AT+CMNB=3               LTE only, LTE-M and NB-IoT
AT+CNCFG=0,1,"<apn>"
AT+CEREG? every 2 s                 until 1 (home) or 5 (roaming), or timeout
AT+CSQ                              signal, goes into the report
AT+CNACT=0,1                        wait for +APP PDP: 0,ACTIVE
AT+SMCONF="URL" / "CLIENTID" / "KEEPTIME", AT+SMCONN
AT+SMPUB="trackers/trk-01/pos",<len>,1,0   wait for '>', send JSON, wait for OK  (per report)
AT+SMDISC, AT+CNACT=0,0, AT+CPOWD=1 wait for NORMAL POWER DOWN
```

Every step has a timeout. On an error the session closes what is open (MQTT,
data connection) and switches the modem off anyway; if `AT+CPOWD` fails, PWRKEY
switches it off.

**Payload** (built without floating point, angles are stored in micro-degrees):

```json
{"id":"trk-01","seq":1,"t":1796637632,"fix":1,"lat":49.015329,"lon":8.39305,"spd":0.0,
 "sat":7,"hdop":0.9,"bat":3950,"rssi":-73,"evt":"boot"}
```

**STM32 port** (`firmware/hal_stm32l4.c`, register level): USART1 for the modem and
LPUART1 for the GNSS with interrupt-driven ring buffers, Stop 2 with LPTIM1 as
wake-up timer (the slept time is added to the millisecond counter, because
SysTick stops), EXTI for the accelerometer, ADC with a switched divider for the
battery voltage. Not run on a board yet.

## Repository

```text
lib/            tracker logic, modem driver, AT client, NMEA parser, reports (plain C99)
firmware/       STM32L432 HAL, main, linker script, Makefile
ports/posix/    the same firmware on Linux, for the end-to-end run
tests/          unit tests and the scripted fake hardware
sim/            simulated SIM7080G, GNSS and accelerometer (Python)
host/           MQTT backend that stores the reports
tools/          end-to-end run, requirement check, plot, power budget
docs/           requirements, planned hardware, plot
```

## Running it

```sh
# unit tests
cmake -S . -B build -DSANITIZE=ON && cmake --build build && ./build/tests

# end-to-end run (needs mosquitto, about 2.5 minutes)
sudo apt install mosquitto && pip install -r requirements.txt
cmake -S . -B build && cmake --build build
tools/run_e2e.sh e2e_out
python3 tools/power_budget.py e2e_out
python3 tools/plot_run.py e2e_out e2e_out/run.png

# firmware
cd firmware && ./get_cmsis.sh && make
```

## Next steps

- Build it on a NUCLEO-L432KC with SIM7080G and GNSS breakout boards and measure
  the currents, then replace the assumed values in the power budget.
- LTE-M PSM and eDRX instead of switching the modem off.
- MQTT over TLS (`AT+SMSSL`), the broker in the test has no encryption.
- Compare the GNSS inside the SIM7080G with the separate module.
- A PCB in KiCad.
