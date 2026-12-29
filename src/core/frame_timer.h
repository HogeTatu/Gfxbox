#pragma once

#include <chrono>
#include <cstdint>

namespace gfxbox {

class FrameTimer {
public:
    FrameTimer() {
        const auto now = Clock::now();
        startTime_ = now;
        lastTime_ = now;
        sampleStartTime_ = now;
    }

    void Tick() {
        const auto now = Clock::now();
        const std::chrono::duration<double> dt = now - lastTime_;
        lastTime_ = now;

        deltaSeconds_ = static_cast<float>(dt.count());
        if (deltaSeconds_ < 0.0f) {
            deltaSeconds_ = 0.0f;
        }
        // Clamp extreme deltas (e.g. debugger pause) for animation stability.
        if (deltaSeconds_ > 0.25f) {
            deltaSeconds_ = 0.25f;
        }

        const std::chrono::duration<double> elapsed = now - sampleStartTime_;
        elapsedSeconds_ = static_cast<float>(elapsed.count());

        const double instantMs = dt.count() * 1000.0;
        if (smoothedFrameMs_ <= 0.0) {
            smoothedFrameMs_ = instantMs;
        } else {
            constexpr double kAlpha = 0.1;
            smoothedFrameMs_ = smoothedFrameMs_ * (1.0 - kAlpha) + instantMs * kAlpha;
        }

        ++totalFrames_;
        ++sampleFrames_;
    }

    void ResetSampleClock() {
        sampleStartTime_ = Clock::now();
        sampleFrames_ = 0;
        elapsedSeconds_ = 0.0f;
    }

    float DeltaSeconds() const { return deltaSeconds_; }
    float ElapsedSeconds() const { return elapsedSeconds_; }
    uint64_t TotalFrames() const { return totalFrames_; }
    uint64_t SampleFrames() const { return sampleFrames_; }

    double SmoothedFrameMs() const { return smoothedFrameMs_; }
    double SmoothedFps() const {
        return (smoothedFrameMs_ > 1e-6) ? (1000.0 / smoothedFrameMs_) : 0.0;
    }

private:
    using Clock = std::chrono::steady_clock;

    Clock::time_point startTime_{};
    Clock::time_point lastTime_{};
    Clock::time_point sampleStartTime_{};
    float deltaSeconds_ = 0.0f;
    float elapsedSeconds_ = 0.0f;
    double smoothedFrameMs_ = 0.0;
    uint64_t totalFrames_ = 0;
    uint64_t sampleFrames_ = 0;
};

} // namespace gfxbox
