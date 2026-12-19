#define QUILT_IMPLEMENTATION
#include "engine/core/Jobs.hpp"

#include <algorithm>
#include <thread>

namespace eng {

uint32_t Jobs::autoWorkers() noexcept {
    const uint32_t cores = std::thread::hardware_concurrency();
    return std::min(cores > 1 ? cores - 1 : 0u, kMaxAuto);
}

void Jobs::start(uint32_t workers) {
    if (running() && workers == this->workers()) return;
    stop();
    if (workers > 0) scheduler_.init(std::min<uint32_t>(workers, QUILT_MAX_THREADS));
}

void Jobs::stop() {
    if (!running()) return;
    drain(); // work that waits on its own group (GI) is finished by its owner, not cut off
    scheduler_.shutdown(); // finishes what else was submitted
}

size_t Jobs::addDrain(std::function<void()> finish) {
    drains_.emplace_back(nextDrain_, std::move(finish));
    return nextDrain_++;
}

void Jobs::removeDrain(size_t handle) {
    std::erase_if(drains_, [&](const auto& d) { return d.first == handle; });
}

void Jobs::drain() {
    for (const auto& [handle, finish] : drains_) finish();
}

void* Jobs::run(void (*task)(void*), void* context) {
    if (!running()) {
        task(context);
        return nullptr;
    }
    // A free handle: slots are taken and given back in order, so this almost never loops.
    for (uint32_t tries = 0; tries < slots_.size(); ++tries) {
        Slot& s = slots_[next_.fetch_add(1, std::memory_order_relaxed) % slots_.size()];
        bool expected = false;
        if (!s.used.compare_exchange_strong(expected, true, std::memory_order_acquire)) continue;
        scheduler_.dispatch(quilt::Priority::HIGH, [task, context](quilt::TaskContext&) { task(context); }, &s.group);
        return &s;
    }
    task(context); // every handle in use: run it here
    return nullptr;
}

void Jobs::wait(void* handle) {
    auto& s = *static_cast<Slot*>(handle);
    scheduler_.wait(s.group); // runs other queued jobs on this thread meanwhile
    s.used.store(false, std::memory_order_release);
}

} // namespace eng
