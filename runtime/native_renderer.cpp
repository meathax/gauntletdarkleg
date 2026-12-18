// SPDX-License-Identifier: BSD-3-Clause
#include "native_renderer.h"
#include "data_pack.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

namespace gdl::render {

namespace {
constexpr uint64_t kNoFrame = ~uint64_t(0);

struct OwnedBackend {
    std::unique_ptr<RendererBackend> backend;
    explicit OwnedBackend(std::unique_ptr<RendererBackend> value) : backend(std::move(value)) {}
};

std::mutex owner_mutex;
std::shared_ptr<OwnedBackend> owner;
// An upload may call back into the data-pack API. Pin its immutable snapshot
// until the backend has consumed the pixels, without holding a lock across it.
std::shared_ptr<const gdl::mods::DataPack> data_pack;
thread_local std::string error;
thread_local uint64_t frame_sequence = kNoFrame;

int fail(const char* text) {
    error = text;
    return 0;
}

std::shared_ptr<OwnedBackend> require_backend() {
    std::lock_guard lock(owner_mutex);
    if (!owner || !owner->backend) {
        error = "GDL native renderer has no installed backend";
        return {};
    }
    return owner;
}

bool valid_draw(const gdl_native_draw& draw) {
    if (!draw.vertices || draw.vertex_count == 0) return false;
    if (draw.vertex_count > (size_t(1) << 26)) return false;
    switch (draw.topology) {
    case GDL_NATIVE_TRIANGLES: return draw.vertex_count % 3 == 0;
    case GDL_NATIVE_TRIANGLE_STRIP:
    case GDL_NATIVE_TRIANGLE_FAN: return draw.vertex_count >= 3;
    default: return false;
    }
}
}

struct NativeRendererAdapter::Impl {
    std::unique_ptr<RendererBackend> backend;
};

NativeRendererAdapter::NativeRendererAdapter(std::unique_ptr<RendererBackend> backend)
    : impl_(std::make_unique<Impl>()) {
    if (!backend) throw std::invalid_argument("native renderer backend is required");
    impl_->backend = std::move(backend);
}

NativeRendererAdapter::~NativeRendererAdapter() = default;
RendererBackend& NativeRendererAdapter::backend() { return *impl_->backend; }

void NativeRendererAdapter::install(std::unique_ptr<RendererBackend> backend) {
    if (!backend) throw std::invalid_argument("native renderer backend is required");
    std::lock_guard lock(owner_mutex);
    if (owner) throw std::logic_error("a native renderer backend is already installed");
    owner = std::make_shared<OwnedBackend>(std::move(backend));
}

void NativeRendererAdapter::uninstall() {
    std::shared_ptr<OwnedBackend> retired;
    {
        std::lock_guard lock(owner_mutex);
        retired = std::move(owner);
    }
}

namespace {
int call_backend(int (RendererBackend::*member)(const gdl_native_state&), const gdl_native_state& state) {
    if (auto backend = require_backend()) return (backend->backend.get()->*member)(state);
    return 0;
}
}
} // namespace gdl::render

extern "C" {

enum gdl_renderer_mode gdl_renderer_mode_read(void) {
    const char* value = std::getenv("GDL_RENDERER");
    if (value && std::string_view(value) == "native") return GDL_RENDERER_MODE_NATIVE;
    return GDL_RENDERER_MODE_ARCADE_EXACT;
}

int gdl_native_renderer_enabled(void) {
    return gdl_renderer_mode_read() == GDL_RENDERER_MODE_NATIVE;
}

int gdl_native_renderer_set_state(const gdl_native_state* state) {
    if (!state) return gdl::render::fail("native renderer state is null");
    return gdl::render::call_backend(&gdl::render::RendererBackend::set_state, *state);
}

int gdl_native_renderer_upload_texture(uint32_t id, uint32_t width, uint32_t height,
                                       uint32_t format, uint32_t mip_count,
                                       const void* pixels, size_t bytes) {
    if (!pixels || !width || !height || !mip_count || !bytes)
        return gdl::render::fail("native renderer texture upload is empty");
    const auto backend = gdl::render::require_backend();
    if (!backend) return 0;
    const auto pack = std::atomic_load(&gdl::render::data_pack);
    if (const auto* replacement = pack ? pack->texture(id) : nullptr) {
        return backend->backend->upload_texture(
            id, replacement->width, replacement->height, replacement->format,
            replacement->mip_count, replacement->pixels.data(), replacement->pixels.size());
    }
    return backend->backend->upload_texture(id, width, height, format, mip_count, pixels, bytes);
}

int gdl_native_renderer_load_data_pack(const char* manifest_or_directory) {
    if (!manifest_or_directory || !*manifest_or_directory)
        return gdl::render::fail("native renderer data pack path is empty");
    std::string problem;
    gdl::mods::DataPack candidate;
    if (!candidate.load(std::filesystem::u8path(manifest_or_directory), problem))
        return gdl::render::fail(problem.c_str());
    std::atomic_store(&gdl::render::data_pack,
                      std::make_shared<const gdl::mods::DataPack>(std::move(candidate)));
    return 1;
}

void gdl_native_renderer_clear_data_pack(void) {
    std::atomic_store(&gdl::render::data_pack, std::shared_ptr<const gdl::mods::DataPack>{});
}

int gdl_data_pack_read(const char* key, void* destination, size_t destination_bytes,
                       size_t* required_bytes) {
    if (!key || !required_bytes) return gdl::render::fail("data pack read arguments are incomplete");
    const auto pack = std::atomic_load(&gdl::render::data_pack);
    const auto* replacement = pack ? pack->data(key) : nullptr;
    if (!replacement) return gdl::render::fail("data pack key was not found");
    *required_bytes = replacement->bytes.size();
    if (!destination || destination_bytes < replacement->bytes.size()) return 1;
    std::memcpy(destination, replacement->bytes.data(), replacement->bytes.size());
    return 1;
}

int gdl_native_renderer_bind_texture(unsigned tmu, uint32_t id) {
    if (tmu > 1) return gdl::render::fail("native renderer texture unit is out of range");
    if (auto backend = gdl::render::require_backend())
        return backend->backend->bind_texture(tmu, id);
    return 0;
}

int gdl_native_renderer_draw(const gdl_native_draw* draw) {
    if (!draw || !gdl::render::valid_draw(*draw))
        return gdl::render::fail("native renderer draw is not a complete triangle topology");
    if (auto backend = gdl::render::require_backend())
        return backend->backend->draw(*draw);
    return 0;
}

int gdl_native_renderer_swap(uint32_t interval, uint64_t sequence) {
    if (gdl::render::frame_sequence == gdl::render::kNoFrame) gdl::render::frame_sequence = 0;
    if (sequence == 0) sequence = ++gdl::render::frame_sequence;
    else gdl::render::frame_sequence = sequence;
    if (auto backend = gdl::render::require_backend())
        return backend->backend->swap(interval, sequence);
    return 0;
}

void gdl_native_renderer_reset(void) {
    if (auto backend = gdl::render::require_backend()) backend->backend->reset();
    gdl::render::frame_sequence = gdl::render::kNoFrame;
}

const char* gdl_native_renderer_error(void) {
    return gdl::render::error.empty() ? "" : gdl::render::error.c_str();
}

} // extern "C"
