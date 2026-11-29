#include "select3d_bridge.h"

#include <atomic>
#include <mutex>

namespace gdl::select3d {
namespace {
struct Hub {
    std::mutex mutex;
    Request request;
    bool fresh = false;
    Status status;
};
Hub& hub() { static Hub* h = new Hub; return *h; }   // never destroyed: the presenter thread may outlive static destruction
std::atomic<bool> g_available{false};
std::atomic<double> g_presenter_frame{0.0};
std::atomic<CpuRenderFn> g_cpu{nullptr};
}

void publish_request(const Request& r) { Hub& h = hub(); std::lock_guard lock(h.mutex); h.request = r; h.fresh = true; }
bool take_request(Request& out) {
    Hub& h = hub(); std::lock_guard lock(h.mutex);
    if (!h.fresh) return false;
    out = h.request; h.fresh = false;
    return true;
}
bool latest_request(Request& out) { Hub& h = hub(); std::lock_guard lock(h.mutex); out = h.request; return h.request.serial != 0; }
void publish_status(const Status& s) { Hub& h = hub(); std::lock_guard lock(h.mutex); h.status = s; }
Status status() { Hub& h = hub(); std::lock_guard lock(h.mutex); return h.status; }
bool renderer_available() { return g_available.load(); }
void set_renderer_available(bool available) { g_available.store(available); }
void note_presenter_frame(double now) { g_presenter_frame.store(now); }
double last_presenter_frame() { return g_presenter_frame.load(); }
void set_cpu_renderer(CpuRenderFn fn) { g_cpu.store(fn); }
CpuRenderFn cpu_renderer() { return g_cpu.load(); }

} // namespace gdl::select3d
