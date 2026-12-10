/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "filter_binding.h"
#include <assert.h>
#include <errno.h>
#include <string.h>

typedef struct {
    dw_controller controller;
    unsigned gpio[72];
    unsigned commands;
    int fail_idle_write;
    int check_cleanup_race;
} fixture;

static dw_alpaca_reply request(fixture *f, int device, int put, const char *member,
                              const char *key, const char *value)
{
    dw_alpaca_request q = {.device = device, .put = put};
    strcpy(q.member, member);
    if (key) {
        q.count = 1;
        strcpy(q.params[0].name, key);
        strcpy(q.params[0].value, value);
    }
    dw_alpaca_reply reply;
    dw_controller_alpaca(&f->controller, &q, &reply);
    return reply;
}

static int filter_connect(fixture *f, const char *connected)
{
    return request(f, DW_FILTERWHEEL, 1, "connected", "Connected", connected).error;
}

static void expect_position(fixture *f, const char *position)
{
    dw_alpaca_reply reply = request(f, DW_FILTERWHEEL, 0, "position", NULL, NULL);
    assert(!reply.error && reply.has_value && !strcmp(reply.value, position));
}

static int probe(void *context)
{
    fixture *f = context;
    return f->gpio[71] && f->gpio[3] ? 0 : -1;
}

static int write_gpio(void *context, unsigned gpio, unsigned value)
{
    fixture *f = context;
    if (gpio == 71 && !value) ++f->commands;
    if (gpio == 71 && value && f->fail_idle_write) {
        errno = EIO;
        return -1;
    }
    f->gpio[gpio] = value;
    return 0;
}

static int delay(void *context, unsigned microseconds)
{
    (void)context;
    assert(microseconds == 150000);
    return 0;
}

static int ready(void *context)
{
    (void)context;
    return 0;
}

static int camera_start(void *context, uint64_t generation, double seconds,
                        int gain, int light)
{
    (void)context;
    (void)generation;
    (void)seconds;
    (void)gain;
    (void)light;
    return 0;
}

static int camera_stop(void *context)
{
    fixture *f = context;
    if (f->check_cleanup_race) {
        unsigned commands = f->commands;
        /* Exercise the filter request at the exact point where the camera's
         * native state has changed but its stop callback has not returned. */
        assert(filter_connect(f, "true") == DW_INVALID_OPERATION);
        assert(f->commands == commands);
    }
    return 0;
}

static dw_filter_binding *start_fixture(fixture *f)
{
    assert(!dw_controller_init(&f->controller, DW_BACKEND_UNAVAILABLE));
    f->gpio[71] = f->gpio[3] = 1;
    const dw_filter_binding_config config = {
        .context = f, .probe = probe, .cleanup = ready,
        .write_gpio = write_gpio, .delay = delay
    };
    dw_filter_binding *binding = dw_filter_binding_create(&f->controller, &config);
    assert(binding);
    return binding;
}

static void stop_fixture(fixture *f, dw_filter_binding *binding)
{
    assert(!dw_filter_binding_destroy(binding));
    assert(!dw_controller_destroy(&f->controller));
}

static void test_camera_cleanup_excludes_filter_connect(void)
{
    fixture f = {0};
    dw_filter_binding *binding = start_fixture(&f);
    const dw_raw_camera_profile profile = {
        .width = 1, .height = 1, .gain_max = 10,
        .exposure_min = .001, .exposure_max = 1, .exposure_resolution = .001
    };
    const dw_camera_provider camera = {
        .context = &f, .connect = ready, .start = camera_start, .stop = camera_stop
    };
    assert(!dw_controller_bind_camera(&f.controller, &profile, &camera));
    assert(!request(&f, DW_CAMERA, 1, "connected", "Connected", "true").error);
    const dw_alpaca_request exposure = {
        .device = DW_CAMERA, .put = 1, .member = "startexposure",
        .count = 2, .params = {{"Duration", "1"}, {"Light", "true"}}
    };
    dw_alpaca_reply reply;
    dw_controller_alpaca(&f.controller, &exposure, &reply);
    assert(!reply.error);
    assert(filter_connect(&f, "true") == DW_INVALID_OPERATION);
    f.check_cleanup_race = 1;
    assert(!request(&f, DW_CAMERA, 1, "abortexposure", NULL, NULL).error);
    assert(!request(&f, DW_CAMERA, 1, "connected", "Connected", "false").error);
    f.check_cleanup_race = 0;
    assert(!filter_connect(&f, "true"));
    expect_position(&f, "0");
    stop_fixture(&f, binding);
}

static void test_reconnect_reasserts_previous_slot_after_reset(void)
{
    fixture f = {0};
    dw_filter_binding *binding = start_fixture(&f);
    assert(!filter_connect(&f, "true"));
    expect_position(&f, "0");
    assert(!request(&f, DW_FILTERWHEEL, 1, "position", "Position", "1").error);
    assert(f.gpio[70] == 1 && f.gpio[2] == 1);
    assert(!filter_connect(&f, "false"));

    /* A reset changes the selection while leaving both strobes idle. */
    f.gpio[2] = 0;
    assert(!filter_connect(&f, "true"));
    assert(f.commands == 3 && f.gpio[70] == 1 && f.gpio[2] == 1);
    expect_position(&f, "1");
    stop_fixture(&f, binding);
}

static void test_cleanup_retries_failed_idle_write(void)
{
    fixture f = {0};
    dw_filter_binding *binding = start_fixture(&f);
    f.fail_idle_write = 1;
    assert(filter_connect(&f, "true") == DW_HARDWARE_UNAVAILABLE);
    assert(f.gpio[71] == 0 && f.gpio[3] == 1);
    assert(filter_connect(&f, "false") == DW_HARDWARE_UNAVAILABLE);
    assert(filter_connect(&f, "true") == DW_HARDWARE_UNAVAILABLE);
    assert(f.commands == 1);

    f.fail_idle_write = 0;
    assert(!filter_connect(&f, "false"));
    assert(f.gpio[71] == 1 && f.gpio[3] == 1);
    assert(!filter_connect(&f, "true"));
    expect_position(&f, "0");
    stop_fixture(&f, binding);
}

int main(void)
{
    test_camera_cleanup_excludes_filter_connect();
    test_reconnect_reasserts_previous_slot_after_reset();
    test_cleanup_retries_failed_idle_write();
    return 0;
}
