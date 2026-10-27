/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_NETWORK_TIME_H
#define DW_NETWORK_TIME_H
#include <stddef.h>
#include <stdint.h>
typedef struct {
    double unix_seconds,round_trip_seconds;
    unsigned stratum,leap;
} dw_network_time;
/* Read-only SNTP snapshot; never sets any clock. Numeric IPv4/IPv6 only, no DNS.
 * One request, no retries, timeout1..5000ms. Connected UDP restricts the peer;
 * an echoed per-request nonce rejects unrelated/stale replies. No NTS/authentication.
 * Result is unchanged on error. UTC era policy accepts2020..2099 inclusive. */
int dw_network_time_query(const char *address,unsigned port,unsigned timeout_ms,dw_network_time *);
/* Pure decoder for an unauthenticated base48-byte server reply. RTT is measured
 * with CLOCK_MONOTONIC; server processing is excluded from half-RTT correction.
 * A snapshot estimate, not disciplined time or a guarantee of symmetric latency. */
int dw_network_time_decode(const uint8_t *packet,size_t size,const uint8_t nonce[8],
    double round_trip_seconds,dw_network_time *);
#endif
