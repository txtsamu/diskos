/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "splash.h"
#include <assert.h>
#include <stdio.h>

static void holds_the_minimum(void){
    assert(!splash_should_fade(0, 1, 0));
    assert(!splash_should_fade(DISKOS_SPLASH_MIN_MS - 1, 1, 0));
    assert(splash_should_fade(DISKOS_SPLASH_MIN_MS, 1, 0));
    assert(splash_should_fade(DISKOS_SPLASH_MIN_MS + 250, 1, 0));
}

static void waits_for_main_ready(void){
    assert(!splash_should_fade(DISKOS_SPLASH_MIN_MS, 0, 0));
    assert(!splash_should_fade(DISKOS_SPLASH_MIN_MS + 5000, 0, 0));
}

static void waits_for_bootstate(void){
    assert(!splash_should_fade(DISKOS_SPLASH_MIN_MS, 1, 1));
    assert(!splash_should_fade(DISKOS_SPLASH_MIN_MS + 5000, 1, 1));
}

static void releases_when_all_ready(void){
    assert(splash_should_fade(DISKOS_SPLASH_MIN_MS, 1, 0));
    assert(splash_should_fade(UINT32_MAX, 1, 0));
}

int main(void){
    holds_the_minimum();
    waits_for_main_ready();
    waits_for_bootstate();
    releases_when_all_ready();
    puts("splash_test: ok");
    return 0;
}
