#ifndef TINYWINE_COMPAT_H
#define TINYWINE_COMPAT_H

#include <time.h>

#define CLOCK_MONOTONIC 1

int clock_gettime(int clock, struct timespec *ts);
int usleep(unsigned int usec);

#endif
