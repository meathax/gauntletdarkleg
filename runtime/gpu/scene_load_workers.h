#pragma once
#include <exception>
#include <functional>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>

namespace gdl {
// One scene preparation thread dispatches synchronous batches. Helpers sleep
// between loads and never retain the batch's captured objects after run().
class SceneLoadWorkers {
    using Task = std::function<void()>;
    struct Helper {
        std::binary_semaphore ready{0}, done{0};
        const Task* task = nullptr;
        std::exception_ptr error;
        std::thread thread;

        explicit Helper(void (*init)()) : thread([this, init] {
            init();
            for (;;) {
                ready.acquire();
                if (!task) return;
                try { (*task)(); }
                catch (...) { error = std::current_exception(); }
                done.release();
            }
        }) {}
        ~Helper() {
            task = nullptr;
            ready.release();
            thread.join();
        }
    };
    std::vector<std::unique_ptr<Helper>> helpers;
public:
    void run(unsigned threads, const Task& task, void (*init)()) {
        if (threads <= 1) { task(); return; }
        const unsigned count = threads - 1;
        // Finish all potentially throwing allocations before sharing the task.
        while (helpers.size() < count) helpers.push_back(std::make_unique<Helper>(init));
        for (unsigned i = 0; i < count; ++i) {
            helpers[i]->task = &task;
            helpers[i]->ready.release();
        }
        std::exception_ptr error;
        try { task(); } catch (...) { error = std::current_exception(); }
        for (unsigned i = 0; i < count; ++i) {
            auto& h = *helpers[i];
            h.done.acquire();
            h.task = nullptr;
            if (!error) error = h.error;
            h.error = nullptr;
        }
        if (error) std::rethrow_exception(error);
    }
};
} // namespace gdl
