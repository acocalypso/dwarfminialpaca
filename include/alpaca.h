/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DW_ALPACA_H
#define DW_ALPACA_H
#include "dwarf.h"
#include "image_frame.h"

#define DW_AUTHOR "Christian W\xc3\xb6hrle"

/* Native controller: no vendor transport, process, or workflow dependency.
 * Bounds below describe simulation only, never physical motor limits. */
enum { DW_CAMERA, DW_TELESCOPE, DW_FOCUSER, DW_FILTERWHEEL, DW_DEVICE_COUNT };
enum { DW_NOT_IMPLEMENTED=1024, DW_INVALID_VALUE=1025, DW_VALUE_NOT_SET=1026,
       DW_NOT_CONNECTED=1031, DW_PARKED=1032, DW_INVALID_OPERATION=1035,
       DW_HARDWARE_UNAVAILABLE=1280, DW_CAPTURE_FAILED=1281 };
typedef struct { char name[64], value[256]; } dw_alpaca_param;
typedef struct {
    int put, device;
    unsigned number; /* Alpaca DeviceNumber, independent of device type. */
    char member[64];
    dw_alpaca_param params[32];
    size_t count;
} dw_alpaca_request;
typedef struct {
    int width,height,start_x,start_y,bin_x,bin_y,gain,light;
    double duration;
    dw_image_frame *frame; /* Optional immutable source, otherwise simulator. */
} dw_sim_image;
typedef struct {
    uint32_t transaction, client_transaction;
    int error, has_value, image;
    char message[128], value[4096];
    dw_sim_image snapshot;
} dw_alpaca_reply;
/* Explicit provider policy, not inferred physical sensor limits. Bayer12 only;
 * zero pixel pitch means unknown. No gain/full-well calibration is invented. */
typedef struct {
    unsigned width,height;
    int gain_min,gain_max;
    double exposure_min,exposure_max,exposure_resolution;
    double pixel_size_x,pixel_size_y;
    /* Optional provider identity, copied with the profile. Empty is unknown.
     * Printable ASCII excluding JSON quote/backslash, at most63 characters. */
    char sensor_name[64];
    unsigned bayer_offset_x,bayer_offset_y; /* Relative to an RGGB origin. */
} dw_raw_camera_profile;
typedef struct {
    dw_backend backend;
    char device_identifier[65];
    unsigned camera_number;
    int wide_camera_available;
    uint32_t transaction;
    int connected[DW_DEVICE_COUNT];
    int num_x,num_y,start_x,start_y,bin_x,bin_y,gain;
    int exposing,ready,light;
    double exposure_start,exposure_duration,last_duration;
    char last_start[32];
    double exposure_start_utc; /* UTC snapshot at admission, NAN if unset. */
    dw_sim_image last_image;
    uint64_t exposure_generation;
    int external_capture; /* A bound capture worker, never elapsed-time readiness. */
    int raw_profile_active;
    dw_raw_camera_profile raw_profile;
    int capture_failed;
    double ra,dec,target_ra,target_dec,site_lat,site_lon,site_elevation;
    double utc_reference,utc_monotonic;
    int utc_set;
    int site_lat_set,site_lon_set,site_elevation_set;
    int target_ra_set,target_dec_set,tracking,tracking_rate,parked,slewing;
    double slew_from_ra,slew_from_dec,slew_ra,slew_dec,slew_start,slew_end;
    double axis_rate[2],last_tick;
    /* Simulation-only guide rates/velocities in degrees per second. Axes are
     * RA then Dec; each pulse snapshots its rate and has its own deadline. */
    double guide_rate[2],guide_velocity[2],guide_until[2];
    int focus_position,focus_from,focus_target,focus_moving;
    double focus_start,focus_end;
    int filter_position,filter_target;
    double filter_end;
} dw_native;
void dw_native_init(dw_native *state, dw_backend backend, double monotonic);
/* Set before serving clients; caller serializes access. Identifier is1..64
 * ASCII letters/digits/_/-, safe for names and stable per-device UniqueIDs.
 * This setter opens nothing. Failure leaves the previous identity unchanged. */
int dw_native_set_identifier(dw_native *state,const char *identifier);
/* Init requires new/destroyed state; destroy requires quiescent backend users. */
void dw_native_destroy(dw_native *state);
/* Requires disconnected, idle camera. Opens nothing and does not register a
 * physical provider or enable connection. Caller serializes with dispatch. */
int dw_native_configure_raw_camera(dw_native *,const dw_raw_camera_profile *);
void dw_native_update(dw_native *state,double monotonic);
void dw_alpaca_dispatch(dw_native *state, const dw_alpaca_request *request,
                       dw_alpaca_reply *reply, double monotonic);
unsigned dw_sim_pixel(const dw_sim_image *image, int x, int y);
unsigned dw_image_sample(const dw_sim_image *image,int x,int y);
/* Borrow frame, retain on success. Reject stale/cancelled jobs and unsupported
 * binned RAW views. Native metadata/capabilities still belong to the provider. */
int dw_native_complete_image(dw_native *state,uint64_t generation,
                              dw_image_frame *frame,double reported_duration);
int dw_native_fail_image(dw_native *state,uint64_t generation);
/* ImageArray replies own a frame reference. Release after encoding/use; copies
 * of a reply do not create another reference. NULL-source simulation is a no-op. */
void dw_alpaca_reply_release(dw_alpaca_reply *reply);
enum { DW_IMAGE_JSON=0, DW_IMAGE_BYTES=1, DW_IMAGE_NOT_ACCEPTABLE=-1 };
#define DW_IMAGEBYTES_HEADER_SIZE 44
/* Content negotiation is specific to GET Camera.ImageArray. Wildcards retain
 * JSON; binary requires explicit application/imagebytes consent. */
int dw_alpaca_image_format(const char *accept);
/* Wire encoders do not copy a host C struct. Header and uint16 pixels are
 * explicitly little endian, independent of CPU byte order and padding. */
int dw_imagebytes_header(const dw_alpaca_reply *reply,
                         uint8_t header[DW_IMAGEBYTES_HEADER_SIZE], size_t *body_size);
size_t dw_imagebytes_pixels(const dw_sim_image *image, size_t first,
                            uint8_t *out, size_t capacity);
int dw_alpaca_server(const char *address, unsigned port, unsigned discovery_port,
                     dw_backend backend);
#endif
