/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#ifndef MD5_H
#define MD5_H
#include <stddef.h>
void md5_hex(const void *data, size_t len, char *out);
#endif
