// On-disk cache of what texture preparation derives from an HD texture (scene_assets.inl prepare(): statistics, special-fx
// palette, the de-lit copy's texels). The key is a hash of the decoded texels and of every option that changes the
// result, so an entry can only be found by exactly the input it was made from; the folder is named after the build of
// the renderer (the estimator code itself), so a new build never reads an older build's entries and removes them.
//
// Layout: <dir>/<build stamp>/<key>.gtx, one file per texture: a fixed header (magic, format version, key, sizes, payload
// hash), the caller's meta block, then the payload. Files are written by a background thread through
// shader_cache_store() (temporary file + rename: a crash or a full disk never leaves a truncated entry), and checked on
// load (magic, version, key, sizes, payload hash); anything that does not match is a miss. The folder is kept under a
// byte budget, oldest files first.
//
// Several builds can share one root (the game and an older or newer install, ready/ and a dev build): each build's folder
// holds a "last_used" file rewritten when a cache of that build starts. Other builds' folders are removed unless they are
// among the kKeepOtherBuilds most recently used and were used in the last kKeepOtherDays days, so two builds run in turn
// keep their entries instead of deleting each other's (the budget applies per build folder).
//
// Class-scope snippet next to scene_textures_prep.h (it uses texprep): scene_assets.inl includes both inside
// SceneRenderer::Impl, whose translation unit has the standard headers, <filesystem> and shader_disk_cache.h at file scope.

    class TextureDiskCache {
    public:
        static constexpr uint32_t kMagic = 0x31585447u;      // "GTX1"
        static constexpr uint32_t kFormat = 1;               // header layout; bump when it changes
        // dir: the cache root (created if needed); stamp: names the build's sub-folder; budget: bytes kept on disk.
        TextureDiskCache(std::string dir, std::string stamp, uint64_t budget)
            : root_(std::move(dir)), stamp_(std::move(stamp)), budget_(budget) {
            folder_ = root_ + "/" + stamp_;
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(shader_cache_wide(folder_)), ec);
            ok_ = !ec;
            if (ok_) worker_ = std::thread([this] { run(); });
        }
        ~TextureDiskCache() { close(); }
        TextureDiskCache(const TextureDiskCache&) = delete;
        TextureDiskCache& operator=(const TextureDiskCache&) = delete;

        bool ok() const { return ok_; }
        // Stops the writer. With drain_ms, first gives the writer up to that long to finish the queue; what is still queued
        // after that is dropped (it is only a cache) and counted in dropped(). The writer is raised to the caller's priority
        // (at least normal) from here, whatever it is doing: a below-normal writer starved on a loaded machine, or still in
        // its start-up scan, otherwise never got to the queue in time and dropped all of it (seen 2026-12-17: 21 of 21
        // entries dropped in every offline render of town-g1).
        void close(unsigned drain_ms = 0) {
            if (drain_ms && ok_ && worker_.joinable()) {
#ifdef _WIN32
                const int caller = GetThreadPriority(GetCurrentThread());
                SetThreadPriority(static_cast<HANDLE>(worker_.native_handle()),
                                  caller == THREAD_PRIORITY_ERROR_RETURN ? THREAD_PRIORITY_NORMAL : std::max(caller, static_cast<int>(THREAD_PRIORITY_NORMAL)));
#endif
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(drain_ms);
                std::unique_lock lock(mutex_);
                idle_.wait_until(lock, until, [&] { return stop_ || (!busy_ && queue_.empty()); });
            }
            {
                std::lock_guard lock(mutex_);
                stop_ = true;
                dropped_.fetch_add(queue_.size(), std::memory_order_relaxed);
                queue_.clear();
                queued_bytes_ = 0;
            }
            wake_.notify_all();
            if (worker_.joinable()) worker_.join();
        }

        // Any thread. True and meta / payload filled when a valid entry of this key exists.
        bool load(const texprep::Hash128& key, std::vector<uint8_t>& meta, std::vector<uint8_t>& payload) {
            if (!ok_) return false;
            std::string bytes;
            if (!shader_cache_read_any(path_of(key), bytes, size_t(256) << 20)) { misses_.fetch_add(1, std::memory_order_relaxed); return false; }
            Header h{};
            const bool sane = bytes.size() >= sizeof(Header) && (std::memcpy(&h, bytes.data(), sizeof(Header)), true) &&
                              h.magic == kMagic && h.format == kFormat && h.key_lo == key.lo && h.key_hi == key.hi &&
                              uint64_t(sizeof(Header)) + h.meta_bytes + h.payload_bytes == bytes.size();
            if (!sane) { rejected_.fetch_add(1, std::memory_order_relaxed); return false; }
            const uint8_t* p = reinterpret_cast<const uint8_t*>(bytes.data()) + sizeof(Header);
            const texprep::Hash128 check = texprep::hash_bytes(p, size_t(h.meta_bytes + h.payload_bytes), kMagic);
            if (check.lo != h.body_lo || check.hi != h.body_hi) { rejected_.fetch_add(1, std::memory_order_relaxed); return false; }
            meta.assign(p, p + h.meta_bytes);
            payload.assign(p + h.meta_bytes, p + h.meta_bytes + h.payload_bytes);
            hits_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        // Any thread: queues an entry for the writer (dropped when the queue already holds kQueueBudget bytes).
        void store(const texprep::Hash128& key, std::vector<uint8_t> meta, const uint8_t* payload, size_t payload_bytes) {
            if (!ok_) return;
            Header h{};
            h.magic = kMagic; h.format = kFormat; h.key_lo = key.lo; h.key_hi = key.hi;
            h.meta_bytes = meta.size(); h.payload_bytes = payload_bytes;
            std::vector<uint8_t> file(sizeof(Header) + meta.size() + payload_bytes);
            std::memcpy(file.data() + sizeof(Header), meta.data(), meta.size());
            if (payload_bytes) std::memcpy(file.data() + sizeof(Header) + meta.size(), payload, payload_bytes);
            const texprep::Hash128 body = texprep::hash_bytes(file.data() + sizeof(Header), meta.size() + payload_bytes, kMagic);
            h.body_lo = body.lo; h.body_hi = body.hi;
            std::memcpy(file.data(), &h, sizeof(Header));
            {
                std::lock_guard lock(mutex_);
                if (stop_ || queued_bytes_ + file.size() > kQueueBudget || !pending_.insert(key.lo ^ key.hi).second) return;
                queued_bytes_ += file.size();
                queue_.push_back(Job{key, std::move(file)});
            }
            wake_.notify_one();
        }
        uint64_t hits() const { return hits_.load(std::memory_order_relaxed); }
        uint64_t misses() const { return misses_.load(std::memory_order_relaxed); }
        uint64_t rejected() const { return rejected_.load(std::memory_order_relaxed); }
        uint64_t written() const { return written_.load(std::memory_order_relaxed); }
        uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }   // still queued at close()
        // Writer thread is idle, nothing is queued and the other builds' folders were swept (tests, benchmarks).
        bool idle() { std::lock_guard lock(mutex_); return queue_.empty() && !busy_ && scanned_ && swept_; }

        static constexpr size_t kKeepOtherBuilds = 2;      // other builds' folders kept (most recently used first) ...
        static constexpr int kKeepOtherDays = 7;           // ... when used within this many days
        static constexpr int kTempMinutes = 10;            // a temporary file older than this is one a crash left

    private:
        struct Header {
            uint32_t magic, format;
            uint64_t key_lo, key_hi;
            uint64_t meta_bytes, payload_bytes;
            uint64_t body_lo, body_hi;
        };
        struct Job { texprep::Hash128 key; std::vector<uint8_t> file; };
        struct OnDisk { std::filesystem::path path; uint64_t bytes; std::filesystem::file_time_type time; };
        static constexpr uint64_t kQueueBudget = uint64_t(256) << 20;
        static constexpr const char kUsedFile[] = "last_used";   // per build folder: its write time is the build's last use

        std::string path_of(const texprep::Hash128& key) const {
            char name[40];
            std::snprintf(name, sizeof(name), "/%016llx%016llx.gtx", static_cast<unsigned long long>(key.hi), static_cast<unsigned long long>(key.lo));
            return folder_ + name;
        }
        // Writer thread, when nothing is queued: removes other builds' folders file by file (a whole pack's worth after an
        // update), stopping early on close; what is left goes on a later run. Kept: the kKeepOtherBuilds most recently used
        // other builds, when used within kKeepOtherDays (their last_used file); a folder without one counts as never used.
        void sweep_other_builds() {
            std::error_code ec;
            const std::filesystem::path root(shader_cache_wide(root_)), mine(shader_cache_wide(folder_));
            // only folders named like a stamp (16 hex digits) are ours to remove
            auto stamp_like = [](const std::wstring& n) { return n.size() == 16 && n.find_first_not_of(L"0123456789abcdef") == std::wstring::npos; };
            std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> others;
            for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code e2;
                if (!it->is_directory(e2) || it->path().filename() == mine.filename() || !stamp_like(it->path().filename().wstring())) continue;
                const std::filesystem::file_time_type used = std::filesystem::last_write_time(it->path() / kUsedFile, e2);
                others.emplace_back(e2 ? std::filesystem::file_time_type::min() : used, it->path());
            }
            std::sort(others.begin(), others.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            const auto recent = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * kKeepOtherDays);
            std::vector<std::filesystem::path> old;
            for (size_t i = 0; i < others.size(); ++i)
                if (i >= kKeepOtherBuilds || others[i].first < recent) old.push_back(others[i].second);
            for (const std::filesystem::path& dir : old) {
                for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                    if (stopping_or_queued()) return;
                    std::error_code e2;
                    std::filesystem::remove(it->path(), e2);
                }
                std::error_code e2;
                std::filesystem::remove_all(dir, e2);
            }
        }
        bool stopping_or_queued() { std::lock_guard lock(mutex_); return stop_ || !queue_.empty(); }
        // Writer thread: marks this build's folder used and measures it, then writes queued entries and keeps the folder
        // under budget (oldest written first); other builds' folders are swept while it has nothing to write.
        void run() {
            gdl::perf::name_thread("texture_cache");
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
            shader_cache_store(folder_ + "/" + kUsedFile, stamp_.data(), stamp_.size());
            std::deque<OnDisk> files;      // oldest first
            uint64_t total = 0;
            {
                std::error_code ec;
                const std::filesystem::path mine(shader_cache_wide(folder_));
                const auto stale = std::filesystem::file_time_type::clock::now() - std::chrono::minutes(kTempMinutes);
                std::vector<OnDisk> found;
                for (std::filesystem::directory_iterator it(mine, ec), end; !ec && it != end && !stopping(); it.increment(ec)) {
                    std::error_code e2;
                    if (!it->is_regular_file(e2)) continue;
                    const std::filesystem::path p = it->path();
                    const std::filesystem::file_time_type time = it->last_write_time(e2);
                    if (p.extension() != ".gtx") {
                        // shader_cache_store's "<entry>.gtx.tmp<pid>_<n>": one another live cache of this build (a second
                        // renderer or process) is writing is renamed within milliseconds; an old one is a crash's leftover
                        if (p.filename().wstring().find(L".gtx.tmp") != std::wstring::npos && !e2 && time < stale) std::filesystem::remove(p, e2);
                        continue;
                    }
                    const uint64_t bytes = it->file_size(e2);
                    found.push_back({p, e2 ? 0 : bytes, time});
                }
                std::sort(found.begin(), found.end(), [](const OnDisk& a, const OnDisk& b) { return a.time < b.time; });
                for (OnDisk& f : found) { total += f.bytes; files.push_back(std::move(f)); }
            }
            { std::lock_guard lock(mutex_); scanned_ = true; }
            for (;;) {
                Job job;
                {
                    std::unique_lock lock(mutex_);
                    busy_ = false;
                    if (queue_.empty()) idle_.notify_all();
                    if (!swept_ && !stop_ && queue_.empty()) {
                        lock.unlock();
                        sweep_other_builds();
                        lock.lock();
                        swept_ = !stop_ && queue_.empty();   // an interrupted sweep is resumed when the queue empties again
                        continue;
                    }
                    wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
                    if (stop_) return;
                    job = std::move(queue_.front());
                    queue_.pop_front();
                    queued_bytes_ -= job.file.size();
                    busy_ = true;
                }
                const std::string file = path_of(job.key);
                if (shader_cache_store(file, job.file.data(), job.file.size())) {
                    written_.fetch_add(1, std::memory_order_relaxed);
                    files.push_back({std::filesystem::path(shader_cache_wide(file)), job.file.size(), std::filesystem::file_time_type::clock::now()});
                    total += job.file.size();
                }
                while (total > budget_ && !files.empty()) {
                    std::error_code ec;
                    std::filesystem::remove(files.front().path, ec);   // an entry another thread has open stays (Windows): counted as gone
                    total -= std::min(total, files.front().bytes);
                    files.pop_front();
                }
                std::lock_guard lock(mutex_);
                pending_.erase(job.key.lo ^ job.key.hi);
            }
        }
        bool stopping() { std::lock_guard lock(mutex_); return stop_; }

        std::string root_, stamp_, folder_;
        uint64_t budget_ = 0;
        bool ok_ = false;
        std::mutex mutex_;
        std::condition_variable wake_, idle_;
        std::deque<Job> queue_;
        std::unordered_set<uint64_t> pending_;
        uint64_t queued_bytes_ = 0;
        bool stop_ = false, busy_ = false, scanned_ = false, swept_ = false;
        std::atomic<uint64_t> hits_{0}, misses_{0}, rejected_{0}, written_{0}, dropped_{0};
        std::thread worker_;
    };
