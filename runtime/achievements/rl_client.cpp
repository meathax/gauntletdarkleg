#include "rl_client.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

namespace gdl::achievements {

std::string json_escape(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
            else out += static_cast<char>(c);
        }
    }
    return out;
}

LauncherClient::~LauncherClient() { close(); }

void LauncherClient::close() {
#ifdef _WIN32
    if (pipe_) CloseHandle(static_cast<HANDLE>(pipe_));
    pipe_ = nullptr;
#else
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
#endif
    inbox_.clear();
    connected_ = false;
}

bool LauncherClient::connect(const std::string &version) {
    if (connected_) return true;
    const char *session = std::getenv("RL_SESSION");
    if (!session || !*session) return false;
#ifdef _WIN32
    std::string path = session;
    if (path.rfind("\\\\.\\pipe\\", 0) != 0) path = "\\\\.\\pipe\\" + path;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 4; ++attempt) {
        h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeA(path.c_str(), 1000)) break;
    }
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;   // a full pipe makes WriteFile return at once (send_line bounds the wait)
    SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
    pipe_ = h;
#else
    sockaddr_un addr{};
    if (std::strlen(session) >= sizeof addr.sun_path) return false;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    addr.sun_family = AF_UNIX;
    std::strcpy(addr.sun_path, session);
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) { ::close(fd); return false; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    { const int on = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on); }   // macOS has no MSG_NOSIGNAL
#endif
    fd_ = fd;
#endif
    connected_ = true;
    std::string hello = "{\"t\":\"hello\",\"sdk\":1,\"console\":\"\",\"memory\":false";
    if (!version.empty()) hello += ",\"version\":\"" + json_escape(version) + "\"";
    hello += "}";
    if (!send_line(hello)) return false;
    std::fprintf(stderr, "Achievements: connected to RecompLauncher\n");
    return true;
}

bool LauncherClient::send_line(const std::string &json) {
    if (!connected_) return false;
    const std::string line = json + "\n";
#ifdef _WIN32
    size_t sent = 0;
    int stalls = 0;   // a launcher that stops reading must not hang the game thread: give up after about 0.25 s (as on Linux)
    while (sent < line.size()) {
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(pipe_), line.data() + sent, DWORD(line.size() - sent), &written, nullptr)) { close(); return false; }
        if (written) { sent += written; continue; }
        if (++stalls >= 250) { close(); return false; }
        Sleep(1);
    }
#else
    size_t sent = 0;
    int stalls = 0;   // a launcher that stops reading must not hang the game thread: give up after about 0.25 s
    while (sent < line.size()) {
        const ssize_t n = ::send(fd_, line.data() + sent, line.size() - sent, MSG_NOSIGNAL);
        if (n > 0) { sent += size_t(n); continue; }
        if (n < 0 && (errno == EAGAIN || errno == EINTR) && ++stalls < 250) { usleep(1000); continue; }
        close();
        return false;
    }
#endif
    return true;
}

void LauncherClient::event(const std::string &name, uint64_t frame) {
    send_line("{\"t\":\"event\",\"name\":\"" + json_escape(name) + "\",\"frame\":" + std::to_string(frame) + "}");
}

void LauncherClient::pump() {
    if (!connected_) return;
    char buf[8192];
    for (;;) {
#ifdef _WIN32
        DWORD avail = 0;
        if (!PeekNamedPipe(static_cast<HANDLE>(pipe_), nullptr, 0, nullptr, &avail, nullptr)) { close(); return; }
        if (!avail) break;
        DWORD got = 0;
        if (!ReadFile(static_cast<HANDLE>(pipe_), buf, avail < sizeof buf ? avail : DWORD(sizeof buf), &got, nullptr) || !got) { close(); return; }
        inbox_.append(buf, got);
#else
        const ssize_t got = ::recv(fd_, buf, sizeof buf, 0);
        if (got == 0) { close(); return; }
        if (got < 0) { if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break; close(); return; }
        inbox_.append(buf, size_t(got));
#endif
        if (inbox_.size() > 256 * 1024) inbox_.clear();
    }
    size_t nl;
    while ((nl = inbox_.find('\n')) != std::string::npos) {
        const std::string line = inbox_.substr(0, nl);
        inbox_.erase(0, nl + 1);
        // Only "list" needs an answer: an events game has no memory rules, boards or presence for the launcher to load.
        if (line.find("\"t\":\"list\"") != std::string::npos)
            send_line("{\"t\":\"list_ok\",\"rules\":0,\"boards\":0,\"presence\":false}");
    }
}

}  // namespace gdl::achievements
