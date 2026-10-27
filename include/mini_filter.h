/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_MINI_FILTER_H
#define DW_MINI_FILTER_H
#include "filter_binding.h"
/* Explicit Mini-only production wiring. Registration opens/writes nothing.
 * Stock Bilbo must be stopped before using this provider. The vendor startup
 * owns export/direction; connect checks exported idle outputs without movement.
 * No retained descriptors; cleanup never changes GPIO state or filter position. */
dw_filter_binding *dw_mini_filter_create(dw_controller *);
#endif
