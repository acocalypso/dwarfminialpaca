/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_MINI_MOTOR_H
#define DW_MINI_MOTOR_H
#include "controller.h"
#include "motor_session.h"
/* Mini main MCU: stock must be stopped first. Registration opens nothing.
 * Focus ID3 remains read-only unless motion is explicitly enabled.
 * Sky coordinates require explicit sync; no automatic alignment is invented. */
typedef struct dw_mini_motor dw_mini_motor;
typedef struct {
    void *context;
    int (*open)(void *);
    int (*close)(void *);
    int (*query)(void *,unsigned motor,motor_protocol_event *);
    int (*run)(void *,const motor_protocol_run_fields *);
    int (*stop)(void *,unsigned motor);
    double (*seconds)(void *); /* Optional monotonic test clock. */
    int (*focus_position)(void *,motor_protocol_event *); /* P, ID3, selector8. */
} dw_mini_motor_ops;
dw_mini_motor *dw_mini_motor_create(dw_controller *,int mount,int focuser_readonly);
/* Directions are explicit validated wiring calibration, each0/1; -1 gates all
 * MoveAxis capability. No direction is guessed by the default constructor. */
dw_mini_motor *dw_mini_motor_create_configured(dw_controller *,int mount,int focuser_readonly,int positive_yaw,int positive_pitch);
/* Injected operations must obey the same bounded ownership contract. */
dw_mini_motor *dw_mini_motor_create_with_ops(dw_controller *,int mount,int focuser_readonly,const dw_mini_motor_ops *);
/* Quiescent caller required; failure retains context and owned UART for retry. */
int dw_mini_motor_set_directions(dw_mini_motor *,int positive_yaw,int positive_pitch);
/* Explicit bounded slew/tracking envelope about this session's relative step
 * origin. Requires separate SyncToAltAz/Coordinates before sky movement. */
int dw_mini_motor_set_travel(dw_mini_motor *,double yaw,double pitch);
int dw_mini_motor_set_unrestricted(dw_mini_motor *);
/* Set physical geometry before connecting: 0=AltAz, +1=north EQ, -1=south EQ.
 * EQ requires the primary axis physically aimed at the selected celestial pole. */
int dw_mini_motor_set_mode(dw_mini_motor *,int polar);
/* Healthy Mini only. No homing or movement; position/direction are read on
 * connection. Uses the observed stock 0..702 pulse domain and finite runs. */
int dw_mini_motor_enable_focuser(dw_mini_motor *);
/* Serialized maintenance tick. Production runs it every50ms; injected ops use
 * explicit ticks for deterministic tests. Finite segments are renewed only
 * after actual halt. A3s owner-contact timeout stops logical manual motion. */
int dw_mini_motor_service(dw_mini_motor *);
/* Feedback observer; caller must own the auxiliary admission mutex or be
 * quiescent. Limit/error feedback latches a fault and prevents segment renewal. */
void dw_mini_motor_feedback(dw_mini_motor *,const motor_protocol_event *);
int dw_mini_motor_destroy(dw_mini_motor *);
#endif
