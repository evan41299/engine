#include "engine/core/Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <limits>

namespace eng {

namespace {
constexpr size_t kClosed = std::numeric_limits<size_t>::max(); // a scope opened while not recording
} // namespace

Profiler::Profiler() : ring_(kRing) {}

Profiler& Profiler::get() noexcept {
    static Profiler profiler;
    return profiler;
}

double Profiler::now() const noexcept {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Profiler::Id Profiler::intern(std::string_view name) {
    std::scoped_lock lock(namesMutex_);
    if (const auto it = ids_.find(name); it != ids_.end()) return it->second;
    if (names_.size() >= std::numeric_limits<Id>::max()) return 0;
    const auto id = static_cast<Id>(names_.size());
    names_.emplace_back(name);
    ids_.emplace(names_.back(), id);
    return id;
}

std::string Profiler::liveStack() const {
    const int depth = std::min(liveDepth_.load(std::memory_order_acquire), kLive);
    std::string out;
    std::scoped_lock lock(namesMutex_);
    for (int i = 0; i < depth; ++i) {
        const Id id = live_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
        if (!out.empty()) out += " > ";
        out += id < names_.size() ? names_[id] : std::string("?");
    }
    return out.empty() ? std::string("(between zones)") : out;
}

void Profiler::liveStackRaw(char* out, size_t size) const noexcept {
    if (!size) return;
    size_t at = 0;
    const auto put = [&](const char* s, size_t n) {
        for (size_t i = 0; i < n && at + 1 < size; ++i) out[at++] = s[i];
    };
    const int depth = std::min(liveDepth_.load(std::memory_order_acquire), kLive);
    for (int i = 0; i < depth; ++i) {
        const Id id = live_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
        if (i) put(" > ", 3);
        if (id < names_.size()) put(names_[id].data(), names_[id].size());
        else put("?", 1);
    }
    if (depth == 0) put("(between zones)", 15);
    out[at] = '\0';
}

void Profiler::beginFrame() {
    liveDepth_.store(0, std::memory_order_release);
    heartbeat_.fetch_add(1, std::memory_order_relaxed);
    recording_ = !paused_;
    inFrame_ = true;
    stack_.clear();
    gpuStack_.clear();
    if (gpu_.backend) resolveGpu(); // even while paused: the last frames' answers still arrive
    gpu_.active = false;
    if (!recording_) return;
    Frame& f = current();
    f.index = ++frameIndex_;
    f.cpuMs = 0.0f;
    f.gpuMs = -1.0f;
    f.cpu.clear();
    f.gpu.clear();
    f.counters.clear();
    frameStart_ = now();

    gpu_.active = gpu_.backend != nullptr;
    if (!gpu_.active) return;
    gpu_.slot = (gpu_.slot + 1) % gpu_.slots.size();
    GpuSlot& s = gpu_.slots[gpu_.slot];
    s.frame = f.index; // a slot still pending here belongs to a frame the GPU is far behind on: dropped
    s.used = 0;
    s.pending = false;
}

void Profiler::endFrame() {
    if (!inFrame_) return;
    inFrame_ = false;
    while (!stack_.empty()) pop(); // close anything left open (an early return between push/pop)
    while (!gpuStack_.empty()) gpuPop();
    if (!recording_) return;
    current().cpuMs = static_cast<float>(now() - frameStart_);
    if (gpu_.active) gpu_.slots[gpu_.slot].pending = gpu_.slots[gpu_.slot].used > 0;
    if (gpu_.active && current().gpu.empty()) current().gpuMs = 0.0f;
    head_ = (head_ + 1) % kRing;
    count_ = std::min(count_ + 1, kHistory);
}

void Profiler::push(Id zone) {
    if (const int d = liveDepth_.load(std::memory_order_relaxed); d < kLive) live_[static_cast<size_t>(d)].store(zone, std::memory_order_relaxed);
    liveDepth_.fetch_add(1, std::memory_order_release);
    if (!inFrame_ || !recording_) return stack_.push_back(kClosed);
    Frame& f = current();
    stack_.push_back(f.cpu.size());
    f.cpu.push_back({zone, static_cast<uint16_t>(stack_.size() - 1), static_cast<float>(now() - frameStart_), 0.0f});
}

void Profiler::pop() {
    if (liveDepth_.load(std::memory_order_relaxed) > 0) liveDepth_.fetch_sub(1, std::memory_order_release);
    if (stack_.empty()) return;
    const size_t i = stack_.back();
    stack_.pop_back();
    if (i == kClosed || !recording_) return;
    Zone& z = current().cpu[i];
    z.ms = static_cast<float>(now() - frameStart_) - z.start;
}

void Profiler::gpuPush(Id zone) {
    if (!inFrame_ || !recording_ || !gpu_.active) return gpuStack_.push_back(kClosed);
    GpuSlot& s = gpu_.slots[gpu_.slot];
    if (s.queries.size() < s.used + 2) {
        const size_t old = s.queries.size(), grow = std::max<size_t>(16, old);
        s.queries.resize(old + grow);
        gpu_.backend->create(static_cast<int>(grow), s.queries.data() + old);
    }
    Frame& f = current();
    gpuStack_.push_back(f.gpu.size());
    f.gpu.push_back({zone, static_cast<uint16_t>(gpuStack_.size() - 1), 0.0f, 0.0f});
    gpu_.backend->flush();
    gpu_.backend->timestamp(s.queries[s.used]);
    s.used += 2;
}

void Profiler::gpuPop() {
    if (gpuStack_.empty()) return;
    const size_t i = gpuStack_.back();
    gpuStack_.pop_back();
    if (i == kClosed || !recording_ || !gpu_.active) return;
    gpu_.backend->flush();
    gpu_.backend->timestamp(gpu_.slots[gpu_.slot].queries[i * 2 + 1]);
}

void Profiler::count(Id counter, double value) {
    if (!inFrame_ || !recording_) return;
    auto& c = current().counters;
    if (const auto it = std::ranges::find(c, counter, &std::pair<Id, double>::first); it != c.end()) it->second = value;
    else c.emplace_back(counter, value);
}

Profiler::Frame* Profiler::find(uint64_t index) noexcept {
    for (size_t i = 0; i < count_; ++i) {
        Frame& f = ring_[(head_ + kRing - 1 - i) % kRing]; // newest completed first
        if (f.index == index) return &f;
        if (f.index < index) break;
    }
    return nullptr;
}

void Profiler::resolveGpu() {
    for (GpuSlot& s : gpu_.slots) {
        if (!s.pending || !gpu_.backend->available(s.queries[s.used - 1])) continue;
        s.pending = false;
        Frame* f = find(s.frame);
        if (!f || f->gpu.size() * 2 != s.used) continue;
        const uint64_t base = gpu_.backend->result(s.queries[0]);
        float total = 0.0f;
        for (size_t z = 0; z < f->gpu.size(); ++z) {
            const uint64_t a = gpu_.backend->result(s.queries[z * 2]), b = gpu_.backend->result(s.queries[z * 2 + 1]);
            f->gpu[z].start = static_cast<float>(static_cast<double>(a - base) * 1e-6);
            f->gpu[z].ms = static_cast<float>(static_cast<double>(b > a ? b - a : 0) * 1e-6);
            if (f->gpu[z].depth == 0) total += f->gpu[z].ms;
        }
        f->gpuMs = total;
    }
}

std::vector<Profiler::Stats> Profiler::stats(size_t first, size_t n, bool gpu) const {
    std::vector<Stats> byId(names_.size());
    std::vector<float> perFrame(names_.size());
    std::vector<size_t> open; // stack of zone indices
    size_t frames = 0;
    for (size_t i = first; i < std::min(first + n, count_); ++i) {
        const Frame& f = frame(i);
        if (gpu && f.gpuMs < 0.0f) continue; // GPU answer not in yet
        ++frames;
        const auto& zones = gpu ? f.gpu : f.cpu;
        std::ranges::fill(perFrame, 0.0f);
        open.clear();
        for (size_t z = 0; z < zones.size(); ++z) {
            const Zone& zone = zones[z];
            while (open.size() > zone.depth) open.pop_back();
            if (!open.empty()) byId[zones[open.back()].name].selfMs -= zone.ms; // time inside a child isn't the parent's own
            Stats& s = byId[zone.name];
            s.name = zone.name;
            s.totalMs += zone.ms;
            s.selfMs += zone.ms;
            s.calls += 1.0f;
            perFrame[zone.name] += zone.ms;
            open.push_back(z);
        }
        for (size_t id = 0; id < perFrame.size(); ++id) byId[id].maxMs = std::max(byId[id].maxMs, perFrame[id]);
    }
    std::vector<Stats> out;
    for (Stats& s : byId) {
        if (s.calls == 0.0f) continue;
        const auto k = static_cast<float>(std::max<size_t>(frames, 1));
        s.totalMs /= k, s.selfMs = std::max(0.0f, s.selfMs / k), s.calls /= k;
        out.push_back(s);
    }
    std::ranges::sort(out, std::greater{}, &Stats::selfMs);
    return out;
}

} // namespace eng
