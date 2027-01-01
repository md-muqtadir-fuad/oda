/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - the part of the Windows API the shared code uses.
 *
 * The download code (engine, http, ftp, hls, torrent...) is written against Windows. On
 * Linux it is compiled unchanged against this header; win32.c and winhttp.c do the
 * work with POSIX calls. Only what the shared code needs is here, and only as far as it
 * needs it - this is not a general Windows emulation.
 */
#ifndef ODA_POSIX_WINDOWS_H
#define ODA_POSIX_WINDOWS_H

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wchar.h>

#define WINAPI
#define CALLBACK
#define __stdcall
#define TRUE  1
#define FALSE 0
#define INFINITE 0xFFFFFFFFu
#define MAX_PATH 4096

typedef int            BOOL;
typedef unsigned char  BYTE, BOOLEAN, *PUCHAR;
typedef uint16_t       WORD, INTERNET_PORT;
typedef uint32_t       DWORD, ULONG;
typedef int32_t        LONG, NTSTATUS;
typedef int64_t        LONG64;
typedef void          *PVOID, *HANDLE, *HINTERNET;
typedef unsigned long  u_long;

typedef union { struct { DWORD LowPart; LONG HighPart; } u; int64_t QuadPart; } LARGE_INTEGER;
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;
typedef struct { DWORD Offset, OffsetHigh; } OVERLAPPED;

#define ZeroMemory(p, n) memset((p), 0, (n))
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

/* ---- errors: errno values, and WinHTTP's numbers from 12000 on ---- */
#define ERROR_SUCCESS              0
#define ERROR_PATH_NOT_FOUND       ENOENT
#define ERROR_INVALID_HANDLE       EBADF
#define ERROR_INVALID_DATA         EPROTO
#define ERROR_NOT_SUPPORTED        EOPNOTSUPP
#define ERROR_OPERATION_ABORTED    ECANCELED
#define ERROR_FILENAME_EXCED_RANGE ENAMETOOLONG
#define ERROR_INSUFFICIENT_BUFFER  ENOBUFS
#define ERROR_SHARING_VIOLATION    EBUSY
#define ERROR_HANDLE_EOF           11038
extern __thread DWORD oda_last_error;
static inline DWORD GetLastError(void) { return oda_last_error; }
static inline void  SetLastError(DWORD e) { oda_last_error = e; }

/* ---- atomics ---- */
#define InterlockedIncrement(p)            ((LONG)__atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST))
#define InterlockedDecrement(p)            ((LONG)__atomic_sub_fetch((p), 1, __ATOMIC_SEQ_CST))
#define InterlockedExchange(p, v)          ((LONG)__atomic_exchange_n((p), (LONG)(v), __ATOMIC_SEQ_CST))
#define InterlockedExchange64(p, v)        ((LONG64)__atomic_exchange_n((p), (LONG64)(v), __ATOMIC_SEQ_CST))
#define InterlockedExchangeAdd64(p, v)     ((LONG64)__atomic_fetch_add((p), (LONG64)(v), __ATOMIC_SEQ_CST))
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG expected)
{
    __atomic_compare_exchange_n(p, &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

/* ---- locks ---- */
typedef pthread_mutex_t  CRITICAL_SECTION;
typedef pthread_cond_t   CONDITION_VARIABLE;
typedef pthread_rwlock_t SRWLOCK;
typedef struct { pthread_mutex_t m; int done; } INIT_ONCE, *PINIT_ONCE;
#define SRWLOCK_INIT          PTHREAD_RWLOCK_INITIALIZER
#define INIT_ONCE_STATIC_INIT { PTHREAD_MUTEX_INITIALIZER, 0 }
void InitializeCriticalSection(CRITICAL_SECTION *c);              /* recursive, like Windows' */
#define DeleteCriticalSection(c)     pthread_mutex_destroy(c)
#define EnterCriticalSection(c)      pthread_mutex_lock(c)
#define LeaveCriticalSection(c)      pthread_mutex_unlock(c)
#define AcquireSRWLockExclusive(l)   pthread_rwlock_wrlock(l)
#define AcquireSRWLockShared(l)      pthread_rwlock_rdlock(l)
#define ReleaseSRWLockExclusive(l)   pthread_rwlock_unlock(l)
#define ReleaseSRWLockShared(l)      pthread_rwlock_unlock(l)
void InitializeConditionVariable(CONDITION_VARIABLE *c);
BOOL SleepConditionVariableCS(CONDITION_VARIABLE *c, CRITICAL_SECTION *cs, DWORD ms);
#define WakeAllConditionVariable(c)  pthread_cond_broadcast(c)
BOOL InitOnceExecuteOnce(INIT_ONCE *o, BOOL (*fn)(PINIT_ONCE, PVOID, PVOID *), PVOID param, PVOID *ctx);

/* ---- events, threads, waiting ---- */
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT  258u
#define WAIT_FAILED   0xFFFFFFFFu
HANDLE    CreateEventW(void *sa, BOOL manual, BOOL set, const wchar_t *name);     /* manual-reset only */
BOOL      SetEvent(HANDLE h);
uintptr_t _beginthreadex(void *sa, unsigned stack, unsigned (*fn)(void *), void *arg, unsigned flags, unsigned *id);
DWORD     WaitForSingleObject(HANDLE h, DWORD ms);
DWORD     WaitForMultipleObjects(DWORD n, const HANDLE *h, BOOL all, DWORD ms);   /* all = TRUE only */
BOOL      CloseHandle(HANDLE h);
void      Sleep(DWORD ms);
DWORD     GetCurrentThreadId(void);

/* ---- time ---- */
BOOL QueryPerformanceCounter(LARGE_INTEGER *c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f);
void GetSystemTime(SYSTEMTIME *st);
void GetSystemTimeAsFileTime(FILETIME *ft);
BOOL SystemTimeToFileTime(const SYSTEMTIME *st, FILETIME *ft);
BOOL FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *st);

/* ---- files ---- */
#define GENERIC_READ              0x80000000u
#define GENERIC_WRITE             0x40000000u
#define FILE_SHARE_READ           1u
#define FILE_SHARE_WRITE          2u
#define CREATE_ALWAYS             2u
#define OPEN_EXISTING             3u
#define OPEN_ALWAYS               4u
#define FILE_ATTRIBUTE_HIDDEN     0x02u
#define FILE_ATTRIBUTE_DIRECTORY  0x10u
#define FILE_ATTRIBUTE_NORMAL     0x80u
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000u
#define FILE_BEGIN                0u
#define FSCTL_SET_SPARSE          0x000900C4u
typedef struct { DWORD dwFileAttributes; wchar_t cFileName[260]; } WIN32_FIND_DATAW;
/* a file opened for writing without FILE_SHARE_WRITE is locked (flock): a second
   program that wants to write to it gets ERROR_SHARING_VIOLATION, as on Windows */
HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sa, DWORD how, DWORD flags, HANDLE tmpl);
BOOL   ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, OVERLAPPED *ov);
BOOL   WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, OVERLAPPED *ov);
BOOL   SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *now, DWORD from);
BOOL   SetEndOfFile(HANDLE h);
BOOL   GetFileSizeEx(HANDLE h, LARGE_INTEGER *size);
BOOL   FlushFileBuffers(HANDLE h);
BOOL   SetFileTime(HANDLE h, const FILETIME *created, const FILETIME *read, const FILETIME *written);
BOOL   DeviceIoControl(HANDLE h, DWORD code, void *in, DWORD inlen, void *out, DWORD outlen, DWORD *ret, void *ov);
HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *fd);
BOOL   FindNextFileW(HANDLE h, WIN32_FIND_DATAW *fd);
BOOL   FindClose(HANDLE h);
DWORD  GetFullPathNameW(const wchar_t *path, DWORD n, wchar_t *out, wchar_t **name);
DWORD  GetTempPathW(DWORD n, wchar_t *out);
unsigned GetTempFileNameW(const wchar_t *dir, const wchar_t *prefix, unsigned unique, wchar_t *out);
#define STD_INPUT_HANDLE  ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
HANDLE GetStdHandle(DWORD which);
DWORD  GetEnvironmentVariableA(const char *name, char *buf, DWORD n);

/* ---- C runtime names ---- */
#define _stricmp   strcasecmp
#define _strnicmp  strncasecmp
#define _wcsnicmp  wcsncasecmp
#define _strtoi64  strtoll
#define _fseeki64  fseeko
char *_strlwr(char *s);
DWORD CharLowerBuffW(wchar_t *s, DWORD n);

/* ---- sockets ---- */
typedef int SOCKET;
#define INVALID_SOCKET      (-1)
#define SOCKET_ERROR        (-1)
#define WSAEWOULDBLOCK      EAGAIN
#define WSAETIMEDOUT        ETIMEDOUT
#define WSAECONNRESET       ECONNRESET
#define WSAECONNREFUSED     ECONNREFUSED
#define WSAEMSGSIZE         EMSGSIZE
#define WSAHOST_NOT_FOUND   11001
#define HANDLE_FLAG_INHERIT 1
#define IOC_VENDOR          0
#define _WSAIOW(a, b)       (b)
typedef struct { int unused; } WSADATA;
typedef struct addrinfo ADDRINFOW;
#define MAKEWORD(a, b)      ((WORD)((a) | (b) << 8))
#define WSAStartup(v, d)    ((void)(d), 0)
#define WSAGetLastError()   errno
static inline int WSAIoctl(SOCKET s, DWORD c, void *i, DWORD il, void *o, DWORD ol, DWORD *r, void *ov, void *cb)
{
    (void)s; (void)c; (void)i; (void)il; (void)o; (void)ol; (void)r; (void)ov; (void)cb;
    return 0;
}
#define SetHandleInformation(h, m, f) ((void)0)          /* every descriptor is close-on-exec already */
#define FIONBIO             0
int ioctlsocket(SOCKET s, long cmd, u_long *on);            /* FIONBIO only */
int closesocket(SOCKET s);
int GetAddrInfoW(const wchar_t *host, const wchar_t *port, const ADDRINFOW *hints, ADDRINFOW **res);
#define FreeAddrInfoW       freeaddrinfo
int oda_socket(int family, int type, int proto);
int oda_connect(SOCKET s, const struct sockaddr *sa, socklen_t len);
int oda_select(fd_set *r, fd_set *w, fd_set *e, struct timeval *tv);
#define socket(f, t, p)        oda_socket(f, t, p)
#define connect(s, a, l)       oda_connect(s, a, l)          /* "in progress" is WSAEWOULDBLOCK, as on Windows */
#define select(n, r, w, e, tv) oda_select(r, w, e, tv)       /* Windows ignores the first argument */

/* ---- hashing, AES, random numbers (CNG) ---- */
typedef struct oda_hash *BCRYPT_HASH_HANDLE;
typedef struct oda_key  *BCRYPT_KEY_HANDLE;
typedef const char      *BCRYPT_ALG_HANDLE;
#define BCRYPT_SHA1_ALGORITHM     "SHA1"
#define BCRYPT_SHA256_ALGORITHM   "SHA256"
#define BCRYPT_AES_ALGORITHM      "AES"
#define BCRYPT_CHAINING_MODE      "ChainingMode"
#define BCRYPT_CHAIN_MODE_CBC     "ChainingModeCBC"
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 2
#define BCRYPT_SUCCESS(s) ((s) >= 0)
#define NT_SUCCESS(s)     ((s) >= 0)
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *alg, const char *name, const char *impl, ULONG flags);
#define  BCryptCloseAlgorithmProvider(a, f) ((void)(a))
#define  BCryptSetProperty(a, p, v, n, f)   ((NTSTATUS)0)
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE alg, BCRYPT_HASH_HANDLE *h, void *o, ULONG ol, void *s, ULONG sl, ULONG f);
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, const unsigned char *p, ULONG n, ULONG f);
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, unsigned char *out, ULONG n, ULONG f);
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h);
NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE alg, BCRYPT_KEY_HANDLE *k, void *o, ULONG ol,
                                    const unsigned char *key, ULONG n, ULONG f);
NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE k, const unsigned char *in, ULONG n, void *pad, unsigned char *iv, ULONG ivn,
                       unsigned char *out, ULONG cap, ULONG *res, ULONG f);
NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE k);
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE alg, unsigned char *out, ULONG n, ULONG f);

/* used inside src/posix only */
double oda_mono(void);                          /* seconds, monotonic */
int    oda_random(void *buf, size_t n);         /* 0 ok */
char  *oda_ascii_host(const wchar_t *host);     /* "münchen.de" -> "xn--mnchen-3ya.de" */
void   oda_thread(void *(*fn)(void *), void *arg);   /* detached; runs fn here when it cannot start */

#endif
