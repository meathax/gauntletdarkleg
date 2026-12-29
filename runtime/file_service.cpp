#include "file_service.h"
#include "fsys.h"
#include "ide.h"

#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace {
std::mutex service_mutex;
std::shared_ptr<const gdl::FsysDisk> disk;
gdl::IdeController* owner = nullptr;
std::string last_error;
std::mutex async_mutex;
uint64_t attachment_generation = 0;
struct AsyncRead {
    std::string directory, name;
    uint32_t offset;
    int32_t length;
    void* destination;
    gdl_file_read_completion completion;
    void* opaque;
    uint64_t generation;
};
std::deque<AsyncRead> async_reads;

std::string bounded_string(const char* value, const char* what) {
    if (!value) throw std::runtime_error(std::string("null ") + what);
    const char* end = static_cast<const char*>(std::memchr(value, 0, 4096));
    if (!end) throw std::runtime_error(std::string(what) + " is not NUL-terminated");
    return std::string(value, static_cast<size_t>(end - value));
}
std::string joined_path(const char* directory, const char* name) {
    const std::string file = bounded_string(name, "file name");
    if (!directory || !*directory) return file;
    std::string result = bounded_string(directory, "directory");
    result.push_back('/');
    result += file;
    return result;
}
int32_t failed(const char* message) {
    last_error = message ? message : "native file service failure";
    return -1;
}
template<class F>
int32_t with_service(F operation) noexcept {
    std::lock_guard<std::mutex> lock(service_mutex);
    if (!disk || !owner || !owner->attached())
        return failed("native file service is not attached");
    try {
        last_error.clear();
        return operation(*disk);
    } catch (const std::exception& e) {
        return failed(e.what());
    } catch (...) {
        return failed("unknown native file service failure");
    }
}
}

namespace gdl {
void file_service_attach(const std::filesystem::path& image, IdeController* controller) {
    std::lock_guard<std::mutex> lock(service_mutex);
    ++attachment_generation;
    {
        std::lock_guard<std::mutex> async_lock(async_mutex);
        async_reads.clear();
    }
    disk.reset(); owner = nullptr; last_error.clear();
    if (!controller) { last_error = "null IDE controller"; return; }
    try {
        std::shared_ptr<const gdl::FsysDisk> next;
        if (controller->overlay_sectors() == 0) {
            next = FsysDisk::open_shared(image, 0);
        } else {
            next = std::make_shared<const FsysDisk>(
                image, 0,
                [controller](uint64_t offset, void* output, size_t length) {
                    controller->read_bytes(offset, output, length);
                },
                [controller](uint64_t offset, const void* input, size_t length) {
                    controller->write_bytes(offset, input, length);
                });
        }
        disk = std::move(next); owner = controller;
    } catch (const std::exception& e) {
        last_error = e.what();
    }
}
void file_service_detach(IdeController* controller) {
    std::lock_guard<std::mutex> lock(service_mutex);
    if (!controller || owner == controller) {
        ++attachment_generation;
        {
            std::lock_guard<std::mutex> async_lock(async_mutex);
            async_reads.clear();
        }
        disk.reset(); owner = nullptr; last_error.clear();
    }
}
}

extern "C" int gdl_file_service_ready(void) {
    std::lock_guard<std::mutex> lock(service_mutex);
    return disk && owner && owner->attached();
}

extern "C" int32_t gdl_file_size(const char* directory, const char* name) {
    return with_service([&](const gdl::FsysDisk& fs) {
        const auto& entry = fs.find(joined_path(directory, name));
        return static_cast<int32_t>(entry.size);
    });
}

extern "C" int32_t gdl_file_exists(const char* directory, const char* name) {
    std::lock_guard<std::mutex> lock(service_mutex);
    if (!disk || !owner || !owner->attached()) {
        failed("native file service is not attached");
        return 0;
    }
    try {
        const auto& entry = disk->find(joined_path(directory, name));
        last_error.clear();
        (void)entry;
        return 1;
    } catch (const gdl::FsysError&) {
        last_error = "file not found";
        return 0;
    } catch (const std::exception& e) {
        failed(e.what());
        return 0;
    }
}

extern "C" int32_t gdl_file_read(const char* directory, const char* name,
                                  uint32_t offset, int32_t length,
                                  void* destination) {
    return with_service([&](const gdl::FsysDisk& fs) {
        const auto path = joined_path(directory, name);
        const auto& entry = fs.find(path);
        if (entry.is_directory) throw gdl::FsysError("file read requested on directory");
        if (offset >= entry.size) return 0;
        const size_t available = static_cast<size_t>(entry.size - offset);
        const int64_t result = static_cast<int64_t>(available);
        if (available) {
            size_t count = available;
            if (length > 0 && static_cast<uint64_t>(length) < count)
                count = static_cast<size_t>(length);
            if (!destination) throw gdl::FsysError("null file read destination");
            fs.pread_with(path, offset, destination, count,
                          [](uint64_t off, void* out, size_t len) {
                              owner->read_bytes(off, out, len);
                          });
        }

        return result > std::numeric_limits<int32_t>::max()
            ? std::numeric_limits<int32_t>::max() : static_cast<int32_t>(result);
    });
}

extern "C" int gdl_file_read_async(const char* directory, const char* name,
                                  uint32_t offset, int32_t length,
                                  void* destination,
                                  gdl_file_read_completion completion,
                                  void* opaque) {
    // last_error is guarded by service_mutex, so every failed() call below runs under it.
    std::lock_guard<std::mutex> lock(service_mutex);
    if (!completion || !destination) {
        failed("invalid asynchronous file read");
        return 0;
    }
    try {
        if (!disk || !owner || !owner->attached()) {
            failed("native file service is not attached");
            return 0;
        }
        AsyncRead request{bounded_string(directory ? directory : "", "directory"),
                          bounded_string(name, "file name"), offset, length,
                          destination, completion, opaque, attachment_generation};
        std::lock_guard<std::mutex> async_lock(async_mutex);
        async_reads.push_back(std::move(request));
        last_error.clear();
        return 1;
    } catch (const std::exception& e) {
        failed(e.what());
        return 0;
    }
}

extern "C" int gdl_file_service_pump(void) {
    AsyncRead request;
    {
        std::lock_guard<std::mutex> async_lock(async_mutex);
        if (async_reads.empty()) return 0;
        request = std::move(async_reads.front());
        async_reads.pop_front();
    }

    int32_t status = 0, bytes = 0;
    {
        std::lock_guard<std::mutex> lock(service_mutex);
        if (!disk || !owner || !owner->attached() ||
            request.generation != attachment_generation) {
            status = -1;
            last_error = request.generation != attachment_generation
                ? "native file service attachment changed"
                : "native file service is not attached";
        } else {
            try {
                const std::string path = request.directory.empty()
                    ? request.name : request.directory + "/" + request.name;
                const auto& entry = disk->find(path);
                if (entry.is_directory) throw gdl::FsysError("file read requested on directory");
                const uint64_t available = request.offset >= entry.size
                    ? 0 : uint64_t(entry.size) - request.offset;
                uint64_t count = available;
                if (request.length > 0 && uint64_t(request.length) < count)
                    count = static_cast<uint64_t>(request.length);
                if (count > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()))
                    throw gdl::FsysError("asynchronous file read is too large");
                bytes = static_cast<int32_t>(
                    disk->pread_with(path, request.offset, request.destination,
                                     static_cast<size_t>(count),
                                     [](uint64_t off, void* out, size_t len) {
                                         owner->read_bytes(off, out, len);
                                     }));
                last_error.clear();
            } catch (const std::exception& e) {
                status = -1;
                last_error = e.what();
            }
        }
    }
    request.completion(status, bytes, request.offset, request.opaque);
    return 1;
}

extern "C" int32_t gdl_file_write(const char* directory, const char* name,
                                   uint32_t offset, int32_t length,
                                   const void* source) {
    return with_service([&](const gdl::FsysDisk& fs) {
        if (length < 0) throw gdl::FsysError("negative file write length");
        if (length && !source) throw gdl::FsysError("null file write source");
        fs.pwrite_with(joined_path(directory, name), offset, source,
                       static_cast<size_t>(length),
                       [](uint64_t off, const void* in, size_t len) {
                           owner->write_bytes(off, in, len);
                       });
        return 0;
    });
}

extern "C" const char* gdl_file_service_last_error(void) {
    thread_local std::string tls_error;
    std::lock_guard<std::mutex> lock(service_mutex);
    tls_error = last_error;
    return tls_error.c_str();
}
