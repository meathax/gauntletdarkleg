#ifndef GDL_SETTINGS_TRANSACTION_H
#define GDL_SETTINGS_TRANSACTION_H

// Preview/confirm/timeout workflow adapted from VideoSettings in
// sabishii-bit/Gauntlet-Dark-Legacy-PC-Port, commit
// 1abe4d96ef6e631e33f2300307a26396d6b2ffd0 (GPL-3.0-only).
// This host implementation adds transactional error recovery and uses PcSettings.
#include "settings.h"
#include <functional>
#include <string>

namespace gdl {
class SettingsTransaction {
public:
    using Apply=std::function<void(const PcSettings&)>;
    using Clock=std::function<double()>;
    enum class Result { Unchanged, Saved, Confirm, Reverted, Failed };
    static constexpr int confirm_seconds=15;

    SettingsTransaction(PcSettings initial,Apply apply,Apply persist,Clock clock={});
    PcSettings &draft(){return draft_;}
    const PcSettings &draft()const{return draft_;}
    const PcSettings &saved()const{return saved_;}
    bool changed()const{return draft_!=saved_;}
    bool pending()const{return pending_;}
    bool rollback_failed()const{return rollback_failed_;}
    bool requires_revert()const{return runtime_may_differ_;}
    int remaining()const;
    const std::string &error()const{return error_;}
    const std::string &notice()const{return notice_;}
    void clear_message(){error_.clear();notice_.clear();}
    void adopt(const PcSettings &settings);

    Result apply_and_save();
    Result confirm();
    Result revert();
    bool cancel();
    void tick();

private:
    PcSettings saved_,draft_,trial_;
    Apply apply_,persist_;
    Clock clock_;
    double deadline_=0;
    bool pending_=false,runtime_may_differ_=false,rollback_failed_=false;
    std::string error_,notice_;
    Result persist_trial();
    Result restore(const std::string &notice,const std::string &error={});
};
}

#endif
