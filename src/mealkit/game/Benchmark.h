#pragma once

#include "mealkit/core/Profile.h"
#include "mealkit/game/FrameStats.h"

#include <string>
#include <vector>

// Benchmark mode (docs/ROADMAP.md stage 2 "Benchmark mode"): `--benchmark [seconds]` of the shipping exe.
// Fixed seed + bot input, so the same build and data run the same match every time (the camera follows the bot character along the same path).
// Values are collected by game::FrameStats; this accumulates those batches and frame times over the measurement window and writes a text report (benchmark.txt).
//   Benchmark bench({30.0, 3.0});
//   every frame: if (bench.frame(dt, matchRunning, perf.update(...) ? &perf.sample() : nullptr)) { bench.write(...); done }
namespace mealkit::game {

struct BenchmarkConfig {
    f64 seconds = 30.0;      // measurement time
    f64 warmupSeconds = 3.0; // time discarded after match start (warming shaders/caches)
};

// Report header (run environment)
struct BenchmarkInfo {
    std::string game, gameVersion, commit, simVersion, determinismGroup;
    std::string cpu;
    rhi::GpuInfo gpu;
    u32 width = 0, height = 0;
    bool vsync = false;
    u64 seed = 0;
    std::string scene;
    f64 loadSeconds = 0.0; // from the start of the program to the first frame after the match was loaded
    u32 lightsSubmitted = 0, lightsUsed = 0; // point lights of the last main view (render::Renderer::lightStats)
    bool lightClusters = false;              // lit through Forward+ clusters in the last frame
    f32 gpuBudgetMs[render::kGpuPassCount + 1] = {}; // pass order + last slot is headroom (mealkit.project gpuBudget*)
};

struct BenchmarkResult {
    f64 seconds = 0.0;
    u32 frames = 0;
    f64 frameMs = 0.0, p99FrameMs = 0.0, worstFrameMs = 0.0, fps = 0.0;
    bool hasCpuTime = false;
    f64 cpuMs = 0.0; // main thread without its waits (FrameSample::cpuMs)
    bool hasSim = false;
    f64 simMsPerTick = 0.0;
    f64 drawCalls = 0.0, instances = 0.0; // averages
    bool hasGpuTime = false;
    f64 gpuMs = 0.0;
    f64 gpuPassMs[render::kGpuPassCount] = {};
    u64 processMemoryPeak = 0, gpuMemoryPeak = 0, gpuMemoryBudget = 0;
    // Main thread heap allocations in the render + UI part of measured frames (core/AllocCount.h; dev game exes only)
    bool hasAllocations = false;
    f64 allocationsPerFrame = 0.0;
    u64 allocationsMax = 0, allocationFrames = 0; // most in one frame, frames with any
};

class Benchmark {
public:
    explicit Benchmark(const BenchmarkConfig& config) : m_config(config) {}

    // Once per frame. running: the match is running (time before that and warmup isn't counted).
    // sample: the batch if a FrameStats period ended this frame, otherwise nullptr. true on the frame measurement finishes.
    // allocations: this frame's render + UI heap allocations, or -1 when not counted
    bool frame(f64 dt, bool running, const FrameSample* sample, i64 allocations = -1);
    // The zones' own times (core/Profile.h) of the interval this frame's dt covers: call before frame(), which keeps them
    // with that frame. Without a call a run has no zone file
    void zones(u32 count, const f64* seconds);
    bool done() const { return m_done; }
    BenchmarkResult result() const;
    // Every measured frame's time, one line in milliseconds each: written beside the report as <report>.frames, for a tool that
    // draws them (MkQA)
    std::string framesText() const;
    // Which part of the game each of those frames went into: written as <report>.zones. A first line of zone names and one
    // line per frame of milliseconds under them, tab-separated. A line may be shorter than the first: a zone that hadn't run yet.
    // Empty when zones() was never called
    std::string zonesText(const char* (*name)(u32)) const;

    // Report text (benchmark.txt). Passes over their target are marked "over target"
    static std::string report(const BenchmarkInfo& info, const BenchmarkResult& result);
    // One line read by automated tests: "BENCHMARK frames=... avg=... p99=... gpu=... load=..."
    static std::string summaryLine(const BenchmarkResult& result, f64 loadSeconds = 0.0);

private:
    BenchmarkConfig m_config;
    f64 m_warm = 0.0, m_measured = 0.0;
    bool m_done = false;
    std::vector<f64> m_frameTimes;
    u32 m_zoneCount = 0;                           // of the frame about to be counted
    f64 m_zoneNow[profile::kMaxZones] = {};
    std::vector<f32> m_zoneMs;                     // every measured frame's, one after another
    std::vector<u32> m_zoneEnd;                    // where each frame's end in m_zoneMs
    // Sum of period batches (weighted by period length)
    f64 m_sampleSeconds = 0.0, m_simSeconds = 0.0, m_gpuSeconds = 0.0, m_cpuSeconds = 0.0;
    f64 m_sim = 0.0, m_draws = 0.0, m_instances = 0.0, m_gpu = 0.0, m_cpu = 0.0;
    f64 m_gpuPass[render::kGpuPassCount] = {};
    u64 m_processPeak = 0, m_gpuPeak = 0, m_gpuBudget = 0;
    bool m_hasAllocs = false;
    u64 m_allocs = 0, m_allocMax = 0, m_allocFrames = 0;
};

} // namespace mealkit::game
