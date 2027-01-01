/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/* Test helper: a program that must never be run. If it is, it leaves
   "<its own path>.ran" behind as evidence. */
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static int self(char *p, int cap) { return (int)GetModuleFileNameA(NULL, p, (DWORD)cap); }
#else
#include <unistd.h>
static int self(char *p, int cap) { return (int)readlink("/proc/self/exe", p, (size_t)cap); }
#endif
int main(void)
{
    char path[4096 + 8];
    int n = self(path, 4096);
    if (n > 0) {
        strcpy(path + n, ".ran");
        FILE *f = fopen(path, "w");
        if (f) { fputs("executed\n", f); fclose(f); }
    }
    return 0;
}
