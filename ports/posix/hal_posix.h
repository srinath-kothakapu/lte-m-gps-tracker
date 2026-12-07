#ifndef HAL_POSIX_H
#define HAL_POSIX_H

#include <signal.h>

/* set by the signal handler or when the simulator closes the ptys */
extern volatile sig_atomic_t posix_stop;

int posix_hal_open(const char *modem, const char *gnss, const char *ctrl, double time_scale);

#endif
