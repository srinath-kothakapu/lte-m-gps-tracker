# Hardware (planned)

Not built yet. This is the hardware the firmware is written for; the next step
is a breadboard setup with a NUCLEO-L432KC and module breakout boards, then
current measurements, then a PCB.

```text
              +-----------------------+
 Li-ion 1S -->| LDO 3.3 V (low Iq)    |---- 3.3 V: MCU, GNSS, accelerometer
     |        +-----------------------+
     |
     +------> SIM7080G VBAT (bulk capacitors close to the module for the TX current peaks)

 +---------------+  USART1 115200  +-------------+
 | STM32L432KC   |<--------------->| SIM7080G    |---- LTE antenna
 |               |  PB1 -> NPN --->| PWRKEY      |---- nano-SIM / eSIM
 |               |                 +-------------+
 |               |  LPUART1 9600   +-------------+
 |               |<--------------->| GNSS module |---- GNSS antenna
 |               |  PB0 ---------->| load switch |  V_BCKP stays on: hot start
 |               |                 +-------------+
 |               |  PA0 <-- INT1 --| LIS2DH12 accelerometer (wake-up mode)
 |               |  PA4 <-- divider (switched by PB3) <-- battery
 +---------------+
```

## Parts and why

| Part | Choice | Why |
|---|---|---|
| MCU | STM32L432KC | Stop 2 mode with LPTIM wake-up, LPUART, small package, a Nucleo board exists for the first tests |
| Modem | SIMCom SIM7080G | LTE Cat-M1 and NB-IoT in one module, MQTT client in the AT command set (`AT+SMCONF`, `AT+SMCONN`, `AT+SMPUB`), so the MCU needs no TCP/IP stack |
| GNSS | separate receiver with UART (NMEA), e.g. u-blox MAX-M10S or Quectel L76-L | own load switch, backup supply for hot starts, any receiver that sends RMC and GGA works with the parser. The GNSS inside the SIM7080G is an alternative I want to compare later |
| Motion | ST LIS2DH12 | wake-up interrupt in low-power mode, so the MCU can sleep until the bike moves |

## Pins

| Pin | Function |
|---|---|
| PA9 / PA10 | USART1 TX / RX to the modem (AF7) |
| PA2 / PA3 | LPUART1 TX / RX to the GNSS module (AF8) |
| PB0 | GNSS load switch, high = on |
| PB1 | modem PWRKEY through an NPN transistor, high = key pressed |
| PA0 | accelerometer INT1, EXTI0 rising edge |
| PA4 | battery voltage, 1:2 divider, ADC1 channel 9 |
| PB3 | divider enable, so it draws nothing in sleep |

## Things to check on the real board

- PWRKEY timing for on and off against the SIM7080 hardware design manual
  (the firmware uses 1.1 s on, 1.5 s fallback off; both are settings).
- Current in Stop 2 with everything connected; the power budget in the README
  uses assumed values.
- UART levels: SIM7080G I/O is 1.8 V, so a level shifter is needed between
  module and MCU.
- Modem current peaks during transmission and the voltage drop on VBAT.
- Antenna placement inside a bike frame, GNSS time to first fix there.
