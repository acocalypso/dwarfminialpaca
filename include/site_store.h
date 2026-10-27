/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_SITE_STORE_H
#define DW_SITE_STORE_H
typedef struct {double latitude,longitude,elevation;unsigned valid;} dw_site_config;
typedef struct {int directory,lock;char name[256];unsigned sequence;} dw_site_store;
/* Missing file is an empty configuration. Other read failures are fatal.
 * Single writer owns the lock until close. Callers serialize save operations. */
int dw_site_store_open(dw_site_store *,const char *,dw_site_config *);
/* 0 durable, -1 not published, -2 published but directory sync failed. */
int dw_site_store_save(dw_site_store *,const dw_site_config *);
void dw_site_store_close(dw_site_store *);
#endif
