// Member definitions of SceneRenderer::Impl: optional GPU timestamps per pass (profiling only).
//
// GDL_SCENE_GPU_PASSES=<file>: every finished frame appends one line "frame,total_ms,name=ms,..." to <file>, the GPU time
// between consecutive marks of the frame (gpu_mark() in render()); the first segment starts at the frame's start stamp, the
// last ends at its end stamp. Unset (the default): no extra queries are recorded, nothing changes.

    static constexpr uint32_t kPassMarks = 48;                 // timestamps 2 .. 2 + kPassMarks - 1 of the query heap
    FILE* pass_log = nullptr;
    uint64_t pass_frame = 0;
    uint32_t pass_n[kFrameContexts] = {};
    const char* pass_names[kFrameContexts][kPassMarks] = {};

    void pass_profiler_open() {
        if (const char* path = std::getenv("GDL_SCENE_GPU_PASSES")) if (*path) pass_log = std::fopen(path, "ab");
    }
    void pass_profiler_close() { if (pass_log) { std::fclose(pass_log); pass_log = nullptr; } }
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
        if (!pass_log) return;
        uint32_t& n = pass_n[ctx_index];
        if (n >= kPassMarks) return;
        pass_names[ctx_index][n] = name;
        cmd->EndQuery(query_heap.get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 + n);
        ++n;
    }
    uint32_t pass_query_count() const { return pass_log ? 2 + pass_n[ctx_index] : 2; }
    // read_gpu_time(): the stamps of a finished frame (ticks[0] start, ticks[1] end, ticks[2..] the marks).
    void pass_profiler_frame(const FrameCtx& c, const uint64_t* ticks, double freq) {
        if (!pass_log) return;
        const unsigned ci = static_cast<unsigned>(&c - ctx);
        const uint32_t n = pass_n[ci];
        std::fprintf(pass_log, "%llu,%.4f", static_cast<unsigned long long>(pass_frame++), static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / freq);
        uint64_t prev = ticks[0];
        for (uint32_t k = 0; k < n; ++k) {
            const uint64_t t = ticks[2 + k] < prev ? prev : ticks[2 + k];
            std::fprintf(pass_log, ",%s=%.4f", pass_names[ci][k], static_cast<double>(t - prev) * 1000.0 / freq);
            prev = t;
        }
        std::fprintf(pass_log, ",tail=%.4f\n", static_cast<double>((ticks[1] > prev ? ticks[1] : prev) - prev) * 1000.0 / freq);
    }
