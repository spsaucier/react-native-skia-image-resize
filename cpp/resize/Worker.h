#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>

namespace skiaresize {

// One background thread, jobs run in submission order. The process keeps the
// worker for its lifetime: a job may still be running as the process exits.
class Worker {
public:
  static Worker &instance() {
    static Worker *const worker = new Worker;
    return *worker;
  }

  void post(std::function<void()> job) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      jobs_.push(std::move(job));
    }
    cv_.notify_one();
  }

private:
  Worker() : thread_([this] { loop(); }) {}

  void loop() {
    for (;;) {
      std::function<void()> job;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return !jobs_.empty(); });
        job = std::move(jobs_.front());
        jobs_.pop();
      }
      try {
        job();
      } catch (...) {
        // A job reports its own failure. An escaping exception must not
        // stop the worker, or every later resize would hang.
      }
    }
  }

  std::mutex mutex_;
  std::condition_variable cv_;
  std::queue<std::function<void()>> jobs_;
  std::thread thread_;
};

} // namespace skiaresize
