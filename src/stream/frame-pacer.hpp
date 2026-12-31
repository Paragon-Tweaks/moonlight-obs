/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace moonlight_obs {

// Called under the source's frame mutex. Count frames at the OBS latch, independently
// of the decoder's FPS. A decoded frame may wait several ticks or never be shown.
class FramePacer {
public:
	struct Stats {
		uint64_t repeated = 0;
		uint64_t skipped = 0;
		uint64_t outOfOrder = 0;
		uint64_t singleAdvances = 0;
	};

	void configure(int fpsX100, uint64_t tickNs, bool unbuffered)
	{
		// OBS intervals are rounded to whole nanoseconds. Snap tiny errors
		// around integral ratios so a 1:1 stream never starts a tick short.
		uint64_t step = static_cast<uint64_t>(std::max(fpsX100, 1)) * tickNs;
		const uint64_t nearest = ((step + kUnit / 2) / kUnit) * kUnit;
		if (std::max(step, nearest) - std::min(step, nearest) < kUnit / 100000) {
			step = nearest;
		}
		const uint64_t frameNs = kUnit / static_cast<uint64_t>(std::max(fpsX100, 1));
		if (step != step_ || unbuffered != unbuffered_ || tickNs_ != tickNs) {
			phase_ = 0;
			recoveryNs_ = 0;
			surplusNs_ = 0;
		}
		step_ = step;
		inputFrameNs_ = frameNs;
		tickNs_ = tickNs;
		unbuffered_ = unbuffered;
	}

	void reset()
	{
		stats_ = {};
		phase_ = 0;
		recoveryNs_ = 0;
		started_ = false;
		surplusNs_ = 0;
		lastSubmitNs_ = 0;
	}

	// Defensive boundary for older decoder backends delivering late completions.
	bool accept(uint64_t submitNs)
	{
		if (submitNs && submitNs < lastSubmitNs_) {
			++stats_.outOfOrder;
			return false;
		}
		if (submitNs) {
			lastSubmitNs_ = submitNs;
		}
		return true;
	}

	void evicted() { ++stats_.skipped; }

	// A late GPU completion may arrive with a burst of fresh pictures. Advance
	// past just the expired prefix to the first fresh one. If all are stale,
	// show the latest and leave no backlog after an OBS stall.
	template<typename AgeAt> size_t advance(size_t available, AgeAt ageAt)
	{
		size_t expired = 0;
		uint64_t age = 0;
		while (expired < available) {
			age = ageAt(expired);
			if (age <= kMaxAgeNs)
				break;
			++expired;
		}
		return selectFrames(available, age, expired, false);
	}

	size_t advanceLatest(size_t available) { return selectFrames(available, 0, 0, true); }

	const Stats &stats() const { return stats_; }
	uint64_t tickNs() const { return tickNs_; }
	bool unbuffered() const { return unbuffered_; }
	bool doubleRate() const { return step_ == 2 * kUnit; }

private:
	// Return the number of entries to consume, latching the last of those entries.
	// Never carry a deficit into the next tick. After an underrun the next burst
	// replenishes the queue instead of immediately being discarded to catch up.
	size_t selectFrames(size_t available, uint64_t oldestAgeNs, size_t expired, bool latestOnly)
	{
		const bool hadPicture = started_;
		if (!started_ && !available) {
			return 0;
		}
		phase_ += step_;
		size_t due = static_cast<size_t>(phase_ / kUnit);
		phase_ %= kUnit;
		if (!started_) {
			started_ = true;
			if (due == 0) {
				// Present the first picture immediately even below OBS FPS.
				due = 1;
				phase_ = 0;
			}
		}

		size_t take = std::min(due, available);
		if (latestOnly || unbuffered_ || expired == available) {
			take = available;
		} else {
			if (expired) {
				take = std::max(take, expired + 1);
			}
			// Four fresh inputs within one matched-rate tick form a burst.
			// Spreading them across four ticks prevents a skip and a hold.
			// Older backlogs still keep at most two output periods.
			const bool together = hadPicture && step_ == kUnit && !expired && oldestAgeNs <= tickNs_ &&
					      oldestAgeNs + 2 * tickNs_ <= kMaxAgeNs;
			const size_t reserve = together ? 3 : static_cast<size_t>((2 * step_ + kUnit - 1) / kUnit);
			if (available > reserve) {
				take = std::max(take, available - reserve);
			}
		}
		// At 120 -> 60 we can keep one more input frame (8.33 ms) in reserve.
		// At 60 -> 60 a whole frame costs 16.67 ms. Only delay the normal trim
		// briefly after an actual underrun, leaving steady startup unchanged.
		const uint64_t trimAge = tickNs_ + tickNs_ / 2;
		const uint64_t slack = std::min({kExtraWaitNs, tickNs_ / 2, inputFrameNs_});
		if (!unbuffered_ && !latestOnly && due && !take) {
			recoveryNs_ = 1500000000ULL;
		} else {
			recoveryNs_ -= std::min(recoveryNs_, tickNs_);
		}
		const bool spareFits = inputFrameNs_ <= kExtraWaitNs && step_ >= 2 * kUnit;
		const bool protect = spareFits || (step_ >= kUnit && recoveryNs_ > 0);
		if (take && take < available && oldestAgeNs > trimAge + (protect ? slack : 0)) {
			surplusNs_ += tickNs_;
			if (surplusNs_ >= 500000000ULL) {
				++take;
				surplusNs_ = 0;
			}
		} else {
			surplusNs_ = 0;
		}
		if (take == 0) {
			++stats_.repeated;
		} else if (hadPicture && doubleRate() && take == 1 && !latestOnly && !unbuffered_) {
			// A fresh picture can still be only half an output interval ahead.
			++stats_.singleAdvances;
		} else if (take > std::max<size_t>(due, 1)) {
			// Normal rate conversion (e.g. every other frame at 120 -> 60) is intentional.
			stats_.skipped += take - std::max<size_t>(due, 1);
		}
		return take;
	}

	static constexpr uint64_t kUnit = 100000000000ULL; // nanoseconds per second x 100
	static constexpr uint64_t kMaxAgeNs = 50000000ULL;
	static constexpr uint64_t kExtraWaitNs = 9000000ULL;
	uint64_t inputFrameNs_ = 16666667;
	uint64_t step_ = kUnit;
	uint64_t tickNs_ = 16666667;
	uint64_t phase_ = 0;
	uint64_t lastSubmitNs_ = 0;
	uint64_t recoveryNs_ = 0;
	uint64_t surplusNs_ = 0;
	bool started_ = false;
	bool unbuffered_ = false;
	Stats stats_;
};

} // namespace moonlight_obs
