/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_ALPACA_CONTRACT_H
#define DW_ALPACA_CONTRACT_H
#include "alpaca.h"
/* Official interface registry, not a device capability/implementation claim.
 * 0: registered member/verb and required parameter names present; -1: HTTP400.
 * PUT operation names are exact case; GET query names are case insensitive.
 * Values remain the device handler's responsibility, including ASCOM errors.
 * ClientID and ClientTransactionID are optional. */
int dw_alpaca_contract(const dw_alpaca_request *request);
#endif
