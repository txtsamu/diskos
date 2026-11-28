/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef DISKOS_SPLASH_H
#define DISKOS_SPLASH_H

#include <stdint.h>

#define DISKOS_SPLASH_MIN_MS 1000

void splash_start(void);
void splash_ready(void);
int  splash_active(void);

static inline int splash_should_fade(uint32_t elapsed_ms, int ready, int boot_starting){
    return ready && !boot_starting && elapsed_ms >= DISKOS_SPLASH_MIN_MS;
}

#endif
