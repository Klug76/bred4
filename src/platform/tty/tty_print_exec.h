#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_print_exec.h — the lp/lpstat exec seam of the print frontend.
 *
 * The production backend forks and execs a fixed absolute helper with a
 * minimal environment: fixed argv, one argument per element, no shell —
 * the temp path, printer name and job title never pass through
 * command-line parsing. stdout and stderr are captured together; tests
 * plug a capture stub through the setter.
 */

/* Runs argv (NULL-terminated) and collects the output prefix. False
 * when the child could not be spawned (wait/pipe failure); *exit_code
 * receives the child's exit status (127 when exec itself failed). */
bool tty_print_exec_run(const char *const argv[], char *out, size_t out_cap,
                        int *exit_code);

/* NULL restores the fork/exec implementation. */
void tty_print_exec_set_backend(bool (*run)(const char *const argv[],
                                            char *out, size_t out_cap,
                                            int *exit_code));
