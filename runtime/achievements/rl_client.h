#pragma once
// RecompLauncher achievements channel (Recomp Achievements protocol, "events" source).
// The launcher starts the game with RL_SESSION naming a pipe (Windows: \\.\pipe\<name>) or a Unix socket path.
// Each message is one JSON object per line. This client sends hello once, then {"t":"event","name":...,"frame":N}
// for each unlock; it answers the launcher's "list" with list_ok (no memory rules) and ignores everything else.
// The launcher maps event names to achievements through the hosted list (runtime/achievements/recomp_achievements.json).
// Without RL_SESSION every call is a no-op. Written from the protocol; no SDK code is included.
#include <cstdint>
#include <string>

namespace gdl::achievements {

class LauncherClient {
public:
    ~LauncherClient();
    // Connects when RL_SESSION is set and sends hello. Returns true when connected.
    bool connect(const std::string &version);
    bool connected() const { return connected_; }
    void event(const std::string &name, uint64_t frame);
    void pump();             // drain launcher messages (non-blocking)
private:
    bool send_line(const std::string &json);
    void close();
    bool connected_ = false;
    std::string inbox_;
#ifdef _WIN32
    void *pipe_ = nullptr;
#else
    int fd_ = -1;
#endif
};

std::string json_escape(const std::string &text);

}  // namespace gdl::achievements
