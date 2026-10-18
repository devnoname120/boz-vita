/*
 * Copyright (C) 2021      Andy Nguyen
 * Copyright (C) 2021      fgsfds
 * Copyright (C) 2022-2023 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See THIRD-PARTY-NOTICES.md for details.
 */

/**
 * @file  dialog.h
 * @brief Common dialog for error messages.
 */

#ifndef BOZ_DIALOG_H
#define BOZ_DIALOG_H

#ifdef __cplusplus
extern "C" {
#endif

int init_msg_dialog(const char *msg);

int get_msg_dialog_result(void);

void fatal_error(const char *fmt, ...) __attribute__((noreturn));

#ifdef __cplusplus
};
#endif

#endif // BOZ_DIALOG_H
