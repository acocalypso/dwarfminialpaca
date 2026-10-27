/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_TIME_SYNC_H
#define DW_TIME_SYNC_H
#include "controller.h"
#include "network_time.h"
typedef struct dw_time_sync dw_time_sync;
typedef struct {
    const char *address;
    unsigned port,timeout_ms,retry_ms;
    void *context;
    /* Optional bounded test/provider query; same read-only result contract.
     * Context remains live until successful stop. NULL selects the UDP client. */
    int (*query)(void *,const char *,unsigned,unsigned,dw_network_time *);
} dw_time_sync_config;
/* Starts a background query/retry worker; no hardware or OS clock changes.
 * Stops after a successful application UTC seed, client UTC, or shutdown.
 * Every publication atomically checks that UTC is still unset. */
dw_time_sync *dw_time_sync_start(dw_controller *,const dw_time_sync_config *);
/* Cooperative cancel wakes retry wait and joins the bounded current query.
 * Failure retains the job for retry. Owner serializes stop; never call on worker. */
int dw_time_sync_stop(dw_time_sync *);
/* Read-only completion state; finished workers still require stop/join. */
int dw_time_sync_finished(const dw_time_sync *);
#endif
