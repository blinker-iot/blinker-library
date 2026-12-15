#ifndef BLINKER_UNO_PHYSICAL_SETUP_BUTTON_H
#define BLINKER_UNO_PHYSICAL_SETUP_BUTTON_H
#include <stdint.h>
namespace blinker {
// Product GPIO adapter supplies pressed/clock. No serial/App/API input can
// trigger this detector. A boot-held/stuck-low switch never grants admission.
class UnoPhysicalSetupButton {
public:
    UnoPhysicalSetupButton():pressedAt_(0),released_(false),pressing_(false),consumed_(false){}
    bool sample(bool pressed,uint32_t now,uint32_t& originalOpenedAt){
        if(!pressed){released_=true;pressing_=false;consumed_=false;return false;}
        if(!released_ || consumed_)return false;
        if(!pressing_){pressedAt_=now;pressing_=true;return false;}
        if(now-pressedAt_<3000U)return false;
        consumed_=true;originalOpenedAt=pressedAt_+3000U;return true;
    }
private:uint32_t pressedAt_;bool released_,pressing_,consumed_;
};
}
#endif
