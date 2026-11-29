#include "settings_transaction.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace {
double now_seconds(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
bool display_changed(const gdl::PcSettings &a,const gdl::PcSettings &b){
    return a.width!=b.width||a.height!=b.height||a.window_mode!=b.window_mode||a.fullscreen_refresh!=b.fullscreen_refresh;
}
std::string current_error(){
    try{throw;}catch(const std::exception &e){return e.what();}catch(...){return "Unexpected host error";}
}
}

namespace gdl {
SettingsTransaction::SettingsTransaction(PcSettings initial,Apply apply,Apply persist,Clock clock)
    :saved_(std::move(initial)),draft_(saved_),trial_(saved_),apply_(std::move(apply)),persist_(std::move(persist)),
     clock_(clock?std::move(clock):Clock{now_seconds}){
    saved_.validate();
}
int SettingsTransaction::remaining()const{
    if(!pending_||rollback_failed_)return 0;
    return static_cast<int>(std::ceil(std::clamp(deadline_-clock_(),0.0,double(confirm_seconds))));
}
void SettingsTransaction::adopt(const PcSettings &settings){
    saved_=draft_=trial_=settings;
    deadline_=0;pending_=false;runtime_may_differ_=false;rollback_failed_=false;
    error_.clear();notice_.clear();
}
SettingsTransaction::Result SettingsTransaction::restore(const std::string &notice,const std::string &error){
    error_=error;notice_.clear();
    if(runtime_may_differ_){
        try{
            if(!apply_)throw std::runtime_error("The settings apply callback is unavailable");
            apply_(saved_);
        }catch(...){
            if(!error_.empty())error_+=". ";
            error_+="Could not restore previous settings: "+current_error();
            rollback_failed_=true;
            return Result::Failed;
        }
    }
    pending_=false;runtime_may_differ_=false;rollback_failed_=false;deadline_=0;
    draft_=saved_;trial_=saved_;notice_=notice;
    return error_.empty()?Result::Reverted:Result::Failed;
}
SettingsTransaction::Result SettingsTransaction::persist_trial(){
    try{
        if(!persist_)throw std::runtime_error("Saving settings is unavailable");
        persist_(trial_);
    }catch(...){
        return restore({},"Settings were not saved: "+current_error());
    }
    saved_=trial_;draft_=saved_;
    pending_=false;runtime_may_differ_=false;rollback_failed_=false;deadline_=0;
    error_.clear();notice_="Settings saved";
    return Result::Saved;
}
SettingsTransaction::Result SettingsTransaction::apply_and_save(){
    clear_message();
    if(runtime_may_differ_){error_="Finish or revert the current display preview first";return Result::Failed;}
    try{draft_.validate();}catch(...){error_=current_error();return Result::Failed;}
    if(!changed()){notice_="Settings are already saved";return Result::Unchanged;}
    trial_=draft_;
    // Set before entering host code: a throwing apply may have changed a subset
    // of the window/audio/input state and must also get a rollback attempt.
    runtime_may_differ_=true;
    try{
        if(!apply_)throw std::runtime_error("Applying settings is unavailable");
        apply_(trial_);
    }catch(...){
        return restore({},"Could not apply settings: "+current_error());
    }
    if(display_changed(saved_,trial_)){
        pending_=true;deadline_=clock_()+confirm_seconds;
        notice_="Confirm the new display settings";
        return Result::Confirm;
    }
    return persist_trial();
}
SettingsTransaction::Result SettingsTransaction::confirm(){
    if(!pending_||rollback_failed_){error_="There is no display preview to confirm";return Result::Failed;}
    if(remaining()==0)return restore("Display changes reverted after 15 seconds");
    return persist_trial();
}
SettingsTransaction::Result SettingsTransaction::revert(){return restore("Changes reverted");}
bool SettingsTransaction::cancel(){
    if(runtime_may_differ_){restore("Changes discarded");if(runtime_may_differ_)return false;}
    draft_=saved_;
    return true;
}
void SettingsTransaction::tick(){
    if(pending_&&!rollback_failed_&&remaining()==0)restore("Display changes reverted after 15 seconds");
}
}
