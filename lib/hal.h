/* Hardware interface used by the tracker code.
 *
 * Everything in lib/ is plain C99 and only talks to the hardware through
 * these functions. There are two implementations:
 *   firmware/hal_stm32l4.c  STM32L432 (register level)
 *   ports/posix/hal_posix.c Linux, talks to sim/modem_sim.py over pseudo terminals
 * and a scripted one for the unit tests (tests/fake_hal.c).
 */
#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

enum { PORT_MODEM = 0, PORT_GNSS = 1 };

uint32_t hal_ms(void);                              /* ms since start, keeps counting in sleep */
int  hal_uart_read(int port, uint8_t *buf, int max); /* non-blocking, returns bytes read */
void hal_uart_write(int port, const uint8_t *buf, int len);

void hal_gnss_power(bool on);        /* load switch for the GNSS module */
void hal_modem_pwrkey(bool pressed); /* SIM7080G PWRKEY (active low on the module) */
uint16_t hal_battery_mv(void);

/* true if the accelerometer reported movement since the last call */
bool hal_motion(void);

/* Deep sleep for up to ms. With wake_on_motion the accelerometer interrupt
 * is armed and ends the sleep early (used while the bike is parked). */
void hal_sleep_ms(uint32_t ms, bool wake_on_motion);

void hal_log(const char *msg);

#endif
