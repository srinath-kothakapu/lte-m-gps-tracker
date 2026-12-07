/* Scripted hardware for the unit tests: virtual clock, UART buffers and a
 * small rule-based modem that answers AT commands. */
#ifndef FAKE_HAL_H
#define FAKE_HAL_H

#include <stdbool.h>
#include <stdint.h>

void fake_reset(void);
void fake_advance(uint32_t ms);
uint32_t fake_now(void);

void fake_rx(int port, const char *s);        /* bytes the MCU will read */
const char *fake_tx(int port);                /* everything the MCU wrote */
void fake_tx_clear(int port);

/* Modem rules: when a command starting with prefix arrives, reply.
 * The newest matching rule wins; count > 0 limits how often a rule fires. */
void fake_modem_rule(const char *prefix, const char *reply, int count);
void fake_modem_enable(bool on);   /* answer automatically */
int fake_modem_count(const char *prefix);   /* how often a command was received */
const char *fake_modem_payloads(void);       /* SMPUB data, separated by '\n' */

/* GNSS: sentences sent while the GNSS is powered */
void fake_gnss_script(const char *const *sentences, int n);
bool fake_gnss_on(void);
bool fake_pwrkey(void);
int fake_pwrkey_presses(void);

void fake_motion(void);            /* latch a motion event */
uint32_t fake_sleep_total(void);

#endif
