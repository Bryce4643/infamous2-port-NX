/* Exercise the Switch input policy through the same pad merge used by gameplay. */
#include "../../engine/libs/input/cellPad.c"
#include <assert.h>

int main(void)
{
    setenv("PS3_MOUSE", "1", 1);
    setenv("PS3_MOUSE_CAPTURE", "1", 1);
    cellPad_host_set_mouse_camera(1);
    assert(!cellPad_host_mouse_active());
    assert(!cellPad_host_mouse_capture_wanted());
    assert(!cellPad_host_mouse_capture_setting());

    PadHostState* pad = &s_host_state[0];
    pad->connected = 1;
    pad->buttons = 0x20;
    pad->analog_lx = 75; pad->analog_ly = 128;
    pad->analog_rx = 48; pad->analog_ry = 221;
    g_pad_mouse_dx = 255;
    g_pad_mouse_dy = -255;
    g_pad_mouse_buttons = 1;
    g_pad_mouse_wheel = 16;
    pad_poll_keys(1);
    assert(pad->buttons == 0x20 && pad->analog_lx == 75);
    assert(pad->analog_rx == 48 && pad->analog_ry == 221);
    assert(!cellPad_host_mouse_stick_axes());
    return 0;
}
