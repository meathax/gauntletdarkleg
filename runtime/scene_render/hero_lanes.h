#pragma once
// Background threads for the full hero solves (cloth, hair, fitting, skinning). The render thread posts a hero's solve and
// keeps drawing the last finished one, carried by its bones, until this one is done, so a solve never costs a frame time.
// A job owns the solver state of its hero from post() until finished() is true or wait() has returned.
#include "../perf_hub.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>

namespace gdl::hero {
class SolveLanes {
public:
    struct Job {
        void (*run)(void*)=nullptr;   // nonthrowing
        void* data=nullptr;
        bool idle()const{return state.load(std::memory_order_acquire)==kIdle;}
        bool finished()const{return state.load(std::memory_order_acquire)==kDone;}
    private:
        friend class SolveLanes;
        enum:int{kIdle,kQueued,kRunning,kDone};
        std::atomic<int> state{kIdle};
    };
    SolveLanes()=default;
    SolveLanes(const SolveLanes&)=delete;
    SolveLanes& operator=(const SolveLanes&)=delete;
    ~SolveLanes(){
        {std::lock_guard lock(mutex_);stopping_=true;for(Job* j:queue_)j->state=Job::kIdle;queue_.clear();}
        changed_.notify_all();
        for(auto& t:threads_)if(t.joinable())t.join();
    }
    // Render thread only, with an idle job. Without any thread the job runs here.
    void post(Job& job){
        if(!started_)start();
        if(!threads_[0].joinable()){job.run(job.data);job.state.store(Job::kDone,std::memory_order_release);return;}
        {std::lock_guard lock(mutex_);job.state=Job::kQueued;queue_.push_back(&job);}
        changed_.notify_one();
    }
    // Returns once the job is not queued or running. A job no thread has picked up yet runs on the caller.
    void wait(Job& job){
        if(job.idle()||job.finished())return;
        std::unique_lock lock(mutex_);
        const auto at=std::find(queue_.begin(),queue_.end(),&job);
        if(at!=queue_.end()){
            queue_.erase(at);
            lock.unlock();
            job.run(job.data);
            job.state.store(Job::kDone,std::memory_order_release);
            return;
        }
        done_.wait(lock,[&]{return job.finished();});
    }
    // Returns with the job idle and its result dropped: a job no thread has picked up yet never runs.
    void cancel(Job& job){
        if(job.idle())return;
        {
            std::unique_lock lock(mutex_);
            const auto at=std::find(queue_.begin(),queue_.end(),&job);
            if(at!=queue_.end())queue_.erase(at);
            else done_.wait(lock,[&]{return job.finished();});
        }
        release(job);
    }
    // The result was taken (or is not wanted): the job can be posted again.
    void release(Job& job){job.state.store(Job::kIdle,std::memory_order_release);}
private:
    // Four heroes need well under half a core together. Two lanes halve the delay when all four become due at once.
    void start(){
        started_=true;
        const unsigned n=std::thread::hardware_concurrency()>=6?2:1;
        for(unsigned i=0;i<n;++i){
            try{threads_[i]=std::thread([this]{lane();});}
            catch(const std::system_error&){break;}
        }
    }
    void lane(){
        gdl::perf::name_thread("hero_animation");
        std::unique_lock lock(mutex_);
        for(;;){
            changed_.wait(lock,[&]{return stopping_||!queue_.empty();});
            if(stopping_)return;
            Job* job=queue_.front();queue_.pop_front();
            job->state=Job::kRunning;
            lock.unlock();
            job->run(job->data);
            lock.lock();
            job->state.store(Job::kDone,std::memory_order_release);
            done_.notify_all();
        }
    }
    std::array<std::thread,2> threads_;
    std::mutex mutex_;
    std::condition_variable changed_,done_;
    std::deque<Job*> queue_;
    bool stopping_=false,started_=false;
};
} // namespace gdl::hero
