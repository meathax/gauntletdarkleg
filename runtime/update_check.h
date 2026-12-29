#ifndef GDL_UPDATE_CHECK_H
#define GDL_UPDATE_CHECK_H
// Title-screen update check (setting update_check, default on). Once per run,
// on a background thread, asks GitHub for the latest published release of
// meathax/gauntletdarkleg and compares its tag with the version this build was
// made from (GDL_RELEASE_VERSION: the committed RELEASE_VERSION file, such as
// "v1.5"; see CMakeLists.txt). It reads the release list and takes the highest
// VERSION (GitHub's "latest" is the most recently created release, which is not
// always the newest version). The note needs a newer tag, a published release
// (no draft, no pre-release) AND a finished package of that release for this
// system (Windows, Linux or macOS asset). Any failure (no
// network, repository not reachable, unknown build version, odd reply) is
// silent: available() simply stays false.

#include <atomic>
#include <memory>
#include <string>
#include <thread>

namespace gdl {

// "v1.2.3" / "1.2" -> numeric parts compared in order (missing parts are 0).
// Returns >0 when `latest` is newer than `current`, 0 when equal, <0 when older,
// and 0 when either cannot be read as a version.
int compare_release_versions(const std::string &latest,const std::string &current);
// The "tag_name" of a GitHub release JSON reply ("" if absent).
std::string release_tag_from_json(const std::string &json);
// From a GitHub reply (one release or the release list): the tag of the highest
// version that is newer than `current`, is neither a draft nor a pre-release and
// carries an uploaded package for `token` ("" when there is none).
std::string newest_release_from_json(const std::string &json,const std::string &current,const std::string &token);
// The web page of a release ("" for a tag that is not a plain version tag).
std::string release_page_url(const std::string &tag);
// The version this executable was built from ("" when unknown).
const char *build_release_version();
// The word a release asset of this system carries in its file name: "windows",
// "linux" or "macos" ("" on anything else).
const char *build_platform_token();
// The release JSON lists a downloadable package (.zip, .tar.gz, .AppImage) whose
// file name contains `token` (case-insensitive).
bool release_has_platform_asset(const std::string &json,const std::string &token);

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
    // The newer release's tag ("" until available()).
    std::string latest() const {return available()?latest_:std::string();}
    // Where that release is published ("" until available()).
    std::string url() const {return release_page_url(latest());}
private:
    struct FetchState;
    bool started_=false;
    std::atomic<bool> available_{false};
    std::string latest_;
    std::shared_ptr<FetchState> fetch_;
    std::thread worker_;
};

} // namespace gdl

#endif
