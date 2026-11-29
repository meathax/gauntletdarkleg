#ifndef GDL_UPDATE_CHECK_H
#define GDL_UPDATE_CHECK_H
// Title-screen update check (setting update_check, default on). Once per run,
// on a background thread, asks GitHub for the latest published release of
// meathax/gauntletdarkleg and compares its tag with the version this build was
// made from (GDL_RELEASE_VERSION, a git tag such as "v1.2"). Any failure (no
// network, repository not reachable, unknown build version, odd reply) is
// silent: available() simply stays false.

#include <atomic>
#include <string>
#include <thread>

namespace gdl {

// "v1.2.3" / "1.2" -> numeric parts compared in order (missing parts are 0).
// Returns >0 when `latest` is newer than `current`, 0 when equal, <0 when older,
// and 0 when either cannot be read as a version.
int compare_release_versions(const std::string &latest,const std::string &current);
// The "tag_name" of a GitHub release JSON reply ("" if absent).
std::string release_tag_from_json(const std::string &json);
// The version this executable was built from ("" when unknown).
const char *build_release_version();

class UpdateChecker {
public:
    UpdateChecker()=default;
    UpdateChecker(const UpdateChecker&)=delete;
    UpdateChecker &operator=(const UpdateChecker&)=delete;
    ~UpdateChecker();
    // Starts the one check of this run (later calls do nothing).
    void start();
    bool started() const {return started_;}
    // A newer release was found.
    bool available() const {return available_.load(std::memory_order_acquire);}
private:
    bool started_=false;
    std::atomic<bool> available_{false};
    std::thread worker_;
};

} // namespace gdl

#endif
