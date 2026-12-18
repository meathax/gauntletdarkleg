// Member definitions of SceneRenderer::Impl: optional GPU timestamps per pass (profiling only).
//
// GDL_SCENE_GPU_PASSES=<file>: every finished frame appends one line "frame,total_ms,name=ms,..." to <file>, the GPU time
// between consecutive marks of the frame (gpu_mark() in render()); the first segment starts at the frame's start stamp, the
// last ends at its end stamp. The same marks feed the in-game diagnostic overlay (F8, runtime/perf_hub.h) while it is on,
// with the host time between the marks. Neither (the default): no extra queries are recorded, nothing changes.

    static constexpr uint32_t kPassMarks = 96;                 // timestamps 2 .. 2 + kPassMarks - 1 of the query heap
    FILE* pass_log = nullptr;
    bool pass_on = false;                                       // this frame records marks (latched in pass_profiler_begin)
    double pass_cpu_mark = 0;                                   // overlay: host time of the previous mark
    uint64_t pass_frame = 0;
    uint32_t pass_n[kFrameContexts] = {};
    const char* pass_names[kFrameContexts][kPassMarks] = {};

    void pass_profiler_open() {
        if (const char* path = std::getenv("GDL_SCENE_GPU_PASSES")) if (*path) pass_log = std::fopen(path, "ab");
    }
    void pass_profiler_close() { if (pass_log) { std::fclose(pass_log); pass_log = nullptr; } }
    static constexpr uint32_t kPassPre = 2 + kPassMarks;        // the stamp at the top of the command list, before the frame's start stamp
    void pass_list_begin() { if (pass_on) cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, kPassPre); }
    void pass_list_end() { if (pass_on) cmd->ResolveQueryData(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, kPassPre, 1, fx->query_buf.get(), 8 * kPassPre); }
    // At the start of a frame (the context's old stamps have been read).
    void pass_profiler_begin() {
        pass_on = pass_log != nullptr || gdl::perf::on();
        pass_n[ctx_index] = 0;
        pass_cpu_mark = pass_on ? gdl::perf::now_seconds() : 0;
    }
    void pass_cpu(const char* name) {      // overlay: host time since the previous mark
        if (!pass_on || !gdl::perf::on()) return;
        const double now = gdl::perf::now_seconds();
        gdl::perf::hub().cpu(name, (now - pass_cpu_mark) * 1000.0);
        pass_cpu_mark = now;
    }
    // Render thread, command list open: a named point between two passes.
    void prof_mark(const char* name) {
        if (prof_on) {   // GDL_SCENE_LOAD_PROFILE: host time of each stage, printed for a long frame
            const auto now = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(now - prof_mark0).count(); prof_mark0 = now;
            if (ms > 5.0 && prof_marks.size() < 400) { char b[64]; std::snprintf(b, sizeof b, " %s %.0f", name, ms); prof_marks += b; }
        }
    }
    void gpu_mark(const char* name) {
        prof_mark(name);
        if (!pass_on) return;
        pass_cpu(name);
        uint32_t& n = pass_n[ctx_index];
        if (n >= kPassMarks) return;
        pass_names[ctx_index][n] = name;
        cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 + n);
        ++n;
    }
    uint32_t pass_query_count() const { return 2 + pass_n[ctx_index]; }
    // read_gpu_time(): the stamps of a finished frame (ticks[0] start, ticks[1] end, ticks[2..] the marks).
    void pass_profiler_frame(const FrameCtx& c, const uint64_t* ticks, double freq) {
        const unsigned ci = static_cast<unsigned>(&c - ctx);
        const uint32_t n = pass_n[ci];
        if (!n) return;
        if (gdl::perf::on()) {
            gdl::perf::Item items[kPassMarks + 2];
            uint64_t at = ticks[0];
            for (uint32_t k = 0; k < n; ++k) {
                const uint64_t t = std::max(ticks[2 + k], at);
                items[k] = {pass_names[ci][k], static_cast<double>(t - at) * 1000.0 / freq};
                at = t;
            }
            items[n] = {"deliver", static_cast<double>(std::max(ticks[1], at) - at) * 1000.0 / freq};
            items[n + 1] = {"frame_begin", static_cast<double>(ticks[0] - std::min(ticks[kPassPre], ticks[0])) * 1000.0 / freq};   // uploads, skinning, cloth
            gdl::perf::hub().gpu(items, n + 2);
        }
        if (!pass_log) return;
        std::fprintf(pass_log, "%llu,%.4f", static_cast<unsigned long long>(pass_frame++), static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / freq);
        uint64_t prev = ticks[0];
        for (uint32_t k = 0; k < n; ++k) {
            const uint64_t t = ticks[2 + k] < prev ? prev : ticks[2 + k];
            std::fprintf(pass_log, ",%s=%.4f", pass_names[ci][k], static_cast<double>(t - prev) * 1000.0 / freq);
            prev = t;
        }
        std::fprintf(pass_log, ",tail=%.4f\n", static_cast<double>((ticks[1] > prev ? ticks[1] : prev) - prev) * 1000.0 / freq);
    }
