#include "input_adapter.h"
namespace gdl {
uint8_t calibrate_axis49(int16_t raw,bool reverse) {
    // MAME's analog field math reverses around zero before applying separate
    // positive/negative scales and nearest rounding (ioport.cpp 3652,3783).
    // The PC calibration is linear: SDL16 -> centered +/-65536 domain.
    int64_t value=int64_t(raw)*2;if(reverse)value=-value;
    const int64_t scale=(value>=0?55:56)*256;
    const int64_t rounded=(value*scale+(value>=0?(INT64_C(1)<<23):-(INT64_C(1)<<23)))/(INT64_C(1)<<24);
    return uint8_t(0x38+rounded);
}
namespace {
uint32_t neutral_opposites(uint32_t buttons) {
    if((buttons&(Left|Right))==(Left|Right))buttons&=~(Left|Right);
    if((buttons&(Up|Down))==(Up|Down))buttons&=~(Up|Down);
    return buttons;
}
}
GauntdlInputs map_pad_inputs(const std::array<PadState,4>& pads,bool use_49way) {
    GauntdlInputs input;
    if(use_49way)input.dips&=uint16_t(~0x2000u);
    static constexpr uint16_t coin[]={0x0001,0x0002,0x0080,0x0100};
    static constexpr uint16_t start[]={0x0004,0x0020,0x0200,0x0400};
    for(unsigned p=0;p<4;p++) {
        const auto &pad=pads[p];
        input.companion_choices[p]=pad.flags>>kCompanionShift;
        const uint32_t digital=neutral_opposites(pad.digital_buttons|(!pad.connected?pad.buttons:0));
        input.pressed[p]=uint8_t(neutral_opposites(use_49way?digital:pad.buttons)&0x7f);
        if(pad.buttons&Coin)input.system&=uint16_t(~coin[p]);
        if(pad.buttons&Start)input.system&=uint16_t(~start[p]);
        int16_t x=pad.x,y=pad.y;
        if(digital&Left)x=INT16_MIN;else if(digital&Right)x=INT16_MAX;
        if(digital&Up)y=INT16_MIN;else if(digital&Down)y=INT16_MAX;
        if((pad.digital_buttons&(Left|Right))==(Left|Right))x=0;
        if((pad.digital_buttons&(Up|Down))==(Up|Down))y=0;
        input.axis_x[p]=calibrate_axis49(x,false);
        input.axis_y[p]=calibrate_axis49(y,true); // Verified PORT_REVERSE on all four Y fields.
    }
    return input;
}
}
