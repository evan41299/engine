#include "bench.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

namespace gfxbench {

const Cube& cube() {
    static const Cube c = [] {
        Cube r{};
        // face: normal axis, sign; corners walk the other two axes
        for (int f = 0; f < 6; ++f) {
            const int ax = f / 2, u = (ax + 1) % 3, v = (ax + 2) % 3;
            const float s = (f & 1) ? -0.5f : 0.5f;
            constexpr float cu[4] = {-0.5f, 0.5f, 0.5f, -0.5f}, cv[4] = {-0.5f, -0.5f, 0.5f, 0.5f};
            for (int k = 0; k < 4; ++k) {
                float* p = &r.pos[(f * 4 + k) * 3];
                float* n = &r.nrm[(f * 4 + k) * 3];
                p[ax] = s, p[u] = cu[k] * (s > 0 ? 1.f : -1.f), p[v] = cv[k];
                n[ax] = s * 2.f, n[u] = n[v] = 0.f;
            }
            constexpr std::uint32_t q[6] = {0, 1, 2, 0, 2, 3};
            for (int k = 0; k < 6; ++k) r.idx[f * 6 + k] = f * 4 + q[k];
        }
        return r;
    }();
    return c;
}

// Square shells: any first k*k offsets fill a k-by-k square from the origin, so one buffer serves every count.
std::vector<Vec4> offsets(int n) {
    std::vector<Vec4> o(n);
    for (int i = 0; i < n; ++i) {
        const int r = int(std::sqrt(double(i))), k = i - r * r; // ring r adds column x=r (k<=r) then row z=r
        const int x = k <= r ? r : k - r - 1, z = k <= r ? k : r;
        o[i] = {float(x) * 2.f, std::sin(i * 0.37f), float(z) * 2.f, 0.f};
    }
    return o;
}

namespace {

Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr)
            for (int k = 0; k < 4; ++k) r[c * 4 + rr] += a[k * 4 + rr] * b[c * 4 + k];
    return r;
}

// Looks down at the whole grid of n cubes from 45 degrees (GL clip depth; backends remap if they need 0..1).
Mat4 viewProj(int n, float aspect) {
    const float half = std::sqrt(float(std::max(n, 1))), d = half * 2.f + 6.f;
    const float c = half, ex = c, ey = d * 0.75f, ez = c - d * 0.75f; // eye; target is the square's centre (c, 0, c)
    float f[3] = {c - ex, -ey, c - ez};
    const float fl = std::hypot(f[0], f[1], f[2]);
    for (float& x : f) x /= fl;
    float s[3] = {-f[2], 0, f[0]}; // f x up(0,1,0)
    const float sl = std::hypot(s[0], s[2]);
    s[0] /= sl, s[2] /= sl;
    const float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    const Mat4 view{s[0], u[0], -f[0], 0, s[1], u[1], -f[1], 0, s[2], u[2], -f[2], 0,
                    -(s[0] * ex + s[1] * ey + s[2] * ez), -(u[0] * ex + u[1] * ey + u[2] * ez), f[0] * ex + f[1] * ey + f[2] * ez, 1};
    const float t = 1.f / std::tan(0.5f * 60.f * 3.14159265f / 180.f), zn = 0.5f, zf = d * 4.f;
    const Mat4 proj{t / aspect, 0, 0, 0, 0, t, 0, 0, 0, 0, (zf + zn) / (zn - zf), -1, 0, 0, 2 * zf * zn / (zn - zf), 0};
    return mul(proj, view);
}

struct Scenario {
    std::string name;
    int n;
    std::function<void(Backend&)> draw;
    bool needsPacked = false;
};

struct Stats { double submitMed, submitP95, frameMed, frameP95; };

Stats summarize(std::vector<double> sub, std::vector<double> frm) {
    auto pct = [](std::vector<double>& v, double p) {
        auto it = v.begin() + std::ptrdiff_t(p * double(v.size() - 1));
        std::nth_element(v.begin(), it, v.end());
        return *it;
    };
    return {pct(sub, .5), pct(sub, .95), pct(frm, .5), pct(frm, .95)};
}

int intArg(int argc, char** argv, const char* key, int def) {
    for (int i = 1; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], key)) return std::atoi(argv[i + 1]);
    return def;
}

} // namespace
} // namespace gfxbench

int main(int argc, char** argv) {
    using namespace gfxbench;
    using clock = std::chrono::steady_clock;
    const int w = intArg(argc, argv, "--width", 1600), h = intArg(argc, argv, "--height", 900);
    const int warm = intArg(argc, argv, "--warmup", 60), frames = intArg(argc, argv, "--frames", 300);
    const bool shots = std::any_of(argv + 1, argv + argc, [](const char* a) { return !std::strcmp(a, "--shots"); });

    const std::vector<Scenario> scenarios{
        {"instanced 100k cubes", 100'000, [](Backend& b) { b.instanced(100'000); }},
        {"instanced 1M cubes", 1'000'000, [](Backend& b) { b.instanced(1'000'000); }},
        {"separate 2k draws", 2'000, [](Backend& b) { b.separate(2'000); }},
        {"separate 10k draws", 10'000, [](Backend& b) { b.separate(10'000); }},
        {"packed 10k draws", 10'000, [](Backend& b) { b.packed(10'000); }, true},
        {"fill 4 heavy passes", 0, [](Backend& b) { b.fill(4); }},
        {"fill 12 heavy passes", 0, [](Backend& b) { b.fill(12); }},
    };

    auto be = makeBackend();
    be->open(w, h, offsets(1'000'000));
    std::printf("gfxbench %s  %dx%d  warmup %d  frames %d\n", be->name(), w, h, warm, frames);
    std::printf("%-24s %10s %10s %10s %10s %8s\n", "scenario", "cpu med", "cpu p95", "frame med", "frame p95", "fps");

    const std::string csvName = std::string("gfxbench_") + be->name() + ".csv";
    FILE* csv = std::fopen(csvName.c_str(), "w");
    if (csv) std::fprintf(csv, "backend,scenario,cpu_med_ms,cpu_p95_ms,frame_med_ms,frame_p95_ms\n");

    for (std::size_t si = 0; si < scenarios.size(); ++si) {
        const Scenario& s = scenarios[si];
        if (s.needsPacked && !be->hasPacked()) {
            std::printf("%-24s %10s\n", s.name.c_str(), "n/a");
            continue;
        }
        be->title(("gfxbench " + std::string(be->name()) + ": " + s.name).c_str());
        const Mat4 vp = viewProj(std::max(s.n, 1), float(w) / float(h));
        std::vector<double> sub, frm;
        sub.reserve(frames), frm.reserve(frames);
        auto prev = clock::now();
        for (int f = 0; f < warm + frames && be->alive(); ++f) {
            const auto t0 = clock::now();
            be->begin(vp);
            s.draw(*be);
            const auto t1 = clock::now(); // CPU cost of recording/submitting the frame's draws
            be->end();
            const auto t2 = clock::now();
            if (shots && f == warm - 1)
                be->shot((std::string("gfxbench_") + be->name() + "_" + std::to_string(si) + ".png").c_str());
            if (f >= warm) {
                sub.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                frm.push_back(std::chrono::duration<double, std::milli>(t2 - prev).count());
            }
            prev = t2;
        }
        if (!be->alive() || sub.empty()) break;
        const Stats st = summarize(std::move(sub), std::move(frm));
        std::printf("%-24s %8.3fms %8.3fms %8.3fms %8.3fms %8.0f\n", s.name.c_str(), st.submitMed, st.submitP95,
                    st.frameMed, st.frameP95, 1000.0 / st.frameMed);
        std::fflush(stdout);
        if (csv)
            std::fprintf(csv, "%s,%s,%.4f,%.4f,%.4f,%.4f\n", be->name(), s.name.c_str(), st.submitMed, st.submitP95,
                         st.frameMed, st.frameP95);
    }
    if (csv) std::fclose(csv), std::printf("wrote %s\n", csvName.c_str());
    return 0;
}
