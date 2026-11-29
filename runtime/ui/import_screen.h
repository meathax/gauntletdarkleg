#ifndef GDL_UI_IMPORT_SCREEN_H
#define GDL_UI_IMPORT_SCREEN_H
// First-start setup (docs/pc_front_end.md, "First start"): one short guided flow
//   Game files -> Installing (every check and step with progress) -> Ready.
// "Set up game files" on the Data page of the options runs it again (starting at Game files).
#include "host_screen.h"
#include "game_data.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
namespace gdl {
class ImportScreen final:public HostScreen {
public:
    enum class Mode {FirstRun,Reimport};
    enum class Step {Welcome,Files,Installing,Ready};
    // `window` parents the file dialogs (may be null).
    ImportScreen(Mode mode,std::filesystem::path data_folder,void *window);
    ~ImportScreen() override;
    bool process_event(const SDL_Event &event) override;
    void draw(float ui_scale) override;
    bool done() const override {return done_;}
    bool succeeded() const {return succeeded_;}
    bool exit_requested() const {return exit_;}
    const import::GameData &result() const {return result_;}
    // Diagnostics (headless checks): choose files as if picked in the dialogs, start the import.
    void choose(const std::string &rom_zip,const std::string &disk);
    void start();
    import::Stage stage() const {return import::Stage(progress_.stage.load());}
    std::string error() const {return progress_.error();}
    bool running() const {return running_;}
    // Diagnostic (layout gallery): show a step with sample content, nothing runs.
    void show_for_test(const std::string &name);
private:
    void open_dialog(bool roms);
    void finish_worker();
    void set_zip(const std::string &path);
    void set_disk(const std::string &path);
    void auto_detect();
    void go(Step step);
    void back();
    Mode mode_;std::filesystem::path folder_;void *window_;
    Step step_=Step::Welcome;
    std::string zip_,disk_;bool copy_raw_=false;
    // Quick checks as soon as a file is chosen (the full check runs while installing).
    std::string zip_note_,disk_note_;bool zip_ok_=false,disk_ok_=false;
    std::shared_ptr<std::atomic<int>> zip_check_; // 0 running, 1 ok, 2 bad
    std::shared_ptr<std::string> zip_check_text_;std::shared_ptr<std::mutex> zip_check_mutex_;
    import::Progress progress_;std::thread worker_;
    bool running_=false,done_=false,succeeded_=false,exit_=false,test_view_=false;
    double finished_at_=0;
    int focus_frames_=0,max_rank_=-1;
    import::GameData result_;
};
}
#endif
