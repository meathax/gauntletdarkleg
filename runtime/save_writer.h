// SPDX-License-Identifier: BSD-3-Clause
// Background writer for the periodic play saves (2026-12-09). Header only.
//
// The simulation thread used to write the NVRAM files and the disk overlay itself (temp file, flush, rename with
// write-through): an occasional 5 to 50 ms stall inside the pacing loop. Now it copies the bytes (a snapshot) and hands
// the durable write to this one thread: one job at a time, in submission order; a job under the same key that has not
// started yet is replaced by the newer snapshot ("latest wins"). The write procedure itself is unchanged (the caller's
// closure). flush() waits for everything submitted: it is called before anything reads a save file back, at exit, at
// Exit to Menu, at a board reset, before the saves are wiped and before a synchronous write, so no save is lost or
// written out of order. Results (done, failed, superseded) are picked up on the simulation thread with take_results().
#pragma once
#include "perf_hub.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gdl {

class SaveWriter {
public:
    struct Result {std::string key;uint64_t ticket=0;bool ok=false,superseded=false;std::string error;};
    static SaveWriter &get(){static SaveWriter writer;return writer;}
    SaveWriter()=default;
    SaveWriter(const SaveWriter &)=delete;
    SaveWriter &operator=(const SaveWriter &)=delete;
    ~SaveWriter(){
        {std::unique_lock lock(mutex_);idle_.wait(lock,[&]{return queue_.empty()&&!busy_;});stop_=true;}
        wake_.notify_all();
        if(thread_.joinable())thread_.join();
    }
    // Queue `work` (the durable write; it may throw). Returns the ticket that names this job in take_results().
    uint64_t submit(const std::string &key,std::function<void()> work){
        std::lock_guard lock(mutex_);
        if(!thread_.joinable())thread_=std::thread([this]{run();});
        const uint64_t ticket=++next_ticket_;
        for(auto &job:queue_)
            if(job.key==key){   // not started: the newer snapshot replaces it in place
                results_.push_back({key,job.ticket,false,true,{}});
                job.ticket=ticket;job.work=std::move(work);
                wake_.notify_one();
                return ticket;
            }
        queue_.push_back({key,ticket,std::move(work)});
        wake_.notify_one();
        return ticket;
    }
    // Every job submitted so far has finished (written or failed). Any thread.
    void flush(){
        std::unique_lock lock(mutex_);
        idle_.wait(lock,[&]{return queue_.empty()&&!busy_;});
    }
    bool idle(){std::lock_guard lock(mutex_);return queue_.empty()&&!busy_;}
    std::vector<Result> take_results(){
        std::lock_guard lock(mutex_);
        std::vector<Result> out;out.swap(results_);
        return out;
    }
private:
    struct Job {std::string key;uint64_t ticket;std::function<void()> work;};
    void run(){
        gdl::perf::name_thread("save_writer");
        std::unique_lock lock(mutex_);
        for(;;){
            wake_.wait(lock,[&]{return stop_||!queue_.empty();});
            if(queue_.empty()){if(stop_)return;continue;}
            Job job=std::move(queue_.front());queue_.pop_front();busy_=true;
            lock.unlock();
            Result result{job.key,job.ticket,true,false,{}};
            try{job.work();}
            catch(const std::exception &error){result.ok=false;result.error=error.what();}
            catch(...){result.ok=false;result.error="unknown error";}
            lock.lock();
            results_.push_back(std::move(result));
            busy_=false;
            if(queue_.empty())idle_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_,idle_;
    std::deque<Job> queue_;
    std::vector<Result> results_;
    std::thread thread_;
    uint64_t next_ticket_=0;
    bool busy_=false,stop_=false;
};

// While one of these lives on a thread, the disk overlay save of that thread (IdeController::save_overlay) takes its
// snapshot and returns; the file is written by SaveWriter. Without it every save is synchronous (exit, tests).
class AsyncSaveScope {
public:
    AsyncSaveScope():previous_(flag()){flag()=true;}
    ~AsyncSaveScope(){flag()=previous_;}
    AsyncSaveScope(const AsyncSaveScope &)=delete;
    AsyncSaveScope &operator=(const AsyncSaveScope &)=delete;
    static bool active(){return flag();}
private:
    static bool &flag(){static thread_local bool value=false;return value;}
    bool previous_;
};

}  // namespace gdl
