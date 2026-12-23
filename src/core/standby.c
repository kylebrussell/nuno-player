#include "nuno/standby.h"

void Standby_Init(Standby *standby, const StandbyInput *input) {
    standby->usb = input->usb;
    standby->hold = input->hold;
}

bool Standby_ShouldStart(Standby *standby, const StandbyInput *input) {
    bool start = (input->usb && !standby->usb) ||
                 (!input->hold && standby->hold) ||
                 (!input->hold && input->buttons != 0u) ||
                 (input->battery_low && !input->usb);
    standby->usb = input->usb;
    standby->hold = input->hold;
    return start;
}
