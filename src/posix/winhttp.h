/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - the part of WinHTTP that http.c uses (winhttp.c).
 * The numbers are WinHTTP's own, so messages and logs read the same everywhere.
 */
#ifndef ODA_POSIX_WINHTTP_H
#define ODA_POSIX_WINHTTP_H
#include "windows.h"

#define ERROR_WINHTTP_TIMEOUT                 12002
#define ERROR_WINHTTP_INVALID_URL             12005
#define ERROR_WINHTTP_NAME_NOT_RESOLVED       12007
#define ERROR_WINHTTP_OPERATION_CANCELLED     12017
#define ERROR_WINHTTP_CANNOT_CONNECT          12029
#define ERROR_WINHTTP_CONNECTION_ERROR        12030
#define ERROR_WINHTTP_SECURE_CERT_DATE_INVALID 12037
#define ERROR_WINHTTP_SECURE_CERT_CN_INVALID  12038
#define ERROR_WINHTTP_SECURE_INVALID_CA       12045
#define ERROR_WINHTTP_HEADER_NOT_FOUND        12150
#define ERROR_WINHTTP_INVALID_SERVER_RESPONSE 12152
#define ERROR_WINHTTP_SECURE_FAILURE          12175
#define ODA_ERROR_PROXY                       12901     /* the proxy refused, or is of an unknown kind */
#define ODA_ERROR_NO_CERTIFICATES             12902     /* no list of trusted certificates on this system */

#define WINHTTP_ACCESS_TYPE_DEFAULT_PROXY     0
#define WINHTTP_ACCESS_TYPE_NAMED_PROXY       3
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY   4
#define WINHTTP_NO_PROXY_NAME                 NULL
#define WINHTTP_NO_PROXY_BYPASS               NULL
#define WINHTTP_NO_REFERER                    NULL
#define WINHTTP_DEFAULT_ACCEPT_TYPES          NULL
#define WINHTTP_NO_ADDITIONAL_HEADERS         NULL
#define WINHTTP_NO_REQUEST_DATA               NULL
#define WINHTTP_HEADER_NAME_BY_INDEX          NULL
#define WINHTTP_NO_HEADER_INDEX               NULL
#define WINHTTP_FLAG_SECURE                   0x00800000
#define WINHTTP_ADDREQ_FLAG_ADD               0x20000000
#define WINHTTP_ADDREQ_FLAG_REPLACE           0x80000000u
#define WINHTTP_OPTION_SECURITY_FLAGS         31
#define WINHTTP_OPTION_DISABLE_FEATURE        63
#define WINHTTP_OPTION_MAX_CONNS_PER_SERVER   73
#define WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER 74
#define WINHTTP_OPTION_DECOMPRESSION          118
#define WINHTTP_DECOMPRESSION_FLAG_ALL        3
#define WINHTTP_DISABLE_COOKIES               1
#define WINHTTP_DISABLE_REDIRECTS             2
#define SECURITY_FLAG_IGNORE_UNKNOWN_CA       0x0100
#define SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE 0x0200
#define SECURITY_FLAG_IGNORE_CERT_CN_INVALID  0x1000
#define SECURITY_FLAG_IGNORE_CERT_DATE_INVALID 0x2000
#define WINHTTP_QUERY_CONTENT_TYPE            1
#define WINHTTP_QUERY_CONTENT_LENGTH          5
#define WINHTTP_QUERY_LAST_MODIFIED           11
#define WINHTTP_QUERY_STATUS_CODE             19
#define WINHTTP_QUERY_RAW_HEADERS_CRLF        22
#define WINHTTP_QUERY_CONTENT_ENCODING        29
#define WINHTTP_QUERY_LOCATION                33
#define WINHTTP_QUERY_RETRY_AFTER             36
#define WINHTTP_QUERY_SET_COOKIE              43
#define WINHTTP_QUERY_CONTENT_DISPOSITION     47
#define WINHTTP_QUERY_CONTENT_RANGE           53
#define WINHTTP_QUERY_ETAG                    54
#define WINHTTP_QUERY_FLAG_NUMBER             0x20000000
#define WINHTTP_QUERY_FLAG_REQUEST_HEADERS    0x80000000u
#define INTERNET_SCHEME_HTTP                  1
#define INTERNET_SCHEME_HTTPS                 2

typedef struct {
    DWORD    dwStructSize;
    wchar_t *lpszScheme;    DWORD dwSchemeLength;
    int      nScheme;
    wchar_t *lpszHostName;  DWORD dwHostNameLength;
    INTERNET_PORT nPort;
    wchar_t *lpszUrlPath;   DWORD dwUrlPathLength;
    wchar_t *lpszExtraInfo; DWORD dwExtraInfoLength;
} URL_COMPONENTS;

HINTERNET WinHttpOpen(const wchar_t *agent, DWORD access, const wchar_t *proxy, const wchar_t *bypass, DWORD flags);
HINTERNET WinHttpConnect(HINTERNET session, const wchar_t *host, INTERNET_PORT port, DWORD reserved);
HINTERNET WinHttpOpenRequest(HINTERNET conn, const wchar_t *verb, const wchar_t *path, const wchar_t *version,
                             const wchar_t *referrer, const wchar_t **accept, DWORD flags);
BOOL WinHttpCloseHandle(HINTERNET h);          /* from another thread: whoever is waiting on it returns at once */
BOOL WinHttpSetOption(HINTERNET h, DWORD option, void *value, DWORD len);
BOOL WinHttpSetTimeouts(HINTERNET h, int resolve, int connect_ms, int send_ms, int receive);
BOOL WinHttpCrackUrl(const wchar_t *url, DWORD len, DWORD flags, URL_COMPONENTS *uc);
BOOL WinHttpAddRequestHeaders(HINTERNET h, const wchar_t *headers, DWORD len, DWORD flags);
BOOL WinHttpSendRequest(HINTERNET h, const wchar_t *headers, DWORD hlen, void *body, DWORD blen, DWORD total, uintptr_t ctx);
BOOL WinHttpReceiveResponse(HINTERNET h, void *reserved);
BOOL WinHttpQueryHeaders(HINTERNET h, DWORD what, const wchar_t *name, void *buf, DWORD *len, DWORD *index);
BOOL WinHttpQueryDataAvailable(HINTERNET h, DWORD *n);
BOOL WinHttpReadData(HINTERNET h, void *buf, DWORD len, DWORD *got);

#endif
