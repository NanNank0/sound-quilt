#pragma once

#include "soundquilt/audio/audio_stitch.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace soundquilt::desktop {
	// A partial alignment may populate a fresh import, but must not invalidate a
	// prior join, manual edit, or completed preview. Commit a plan as a unit.
	inline bool canUseAlignment(const AlignmentPlan& plan,
		std::span<const std::optional<double>> current, std::span<const StitchRange> ranges) {
		if (plan.positions.size() != current.size() || plan.driftPpm.size() != current.size()) {
			return false;
		}
		if (std::ranges::all_of(plan.positions, [](const auto& s) { return s.has_value(); })) {
			return true;
		}
		if (!ranges.empty()) {
			return false;
		}
		for (std::size_t i = 0; i < current.size(); ++i) {
			if (current[i] && (i != 0 || *current[i] != 0.0)) {
				return false;
			}
		}
		return true;
	}

	// Round each duration on the same grid as stitchAligned to avoid
	// a one-sample hole on manual restoration of mixed sample rates.
	inline std::vector<std::optional<double>> wholeTrackStarts(std::span<const AudioBuffer> audio) {
		std::vector<std::optional<double>> starts;
		if (audio.empty()) {
			return starts;
		}
		const auto rate = std::ranges::max_element(audio, {}, &AudioBuffer::sampleRate)->sampleRate;
		double next = 0.0;
		starts.reserve(audio.size());
		for (const auto& track : audio) {
			starts.emplace_back(next / rate);
			next += std::max(1.0, std::round(static_cast<double>(track.frameCount()) * rate / track.sampleRate));
		}
		return starts;
	}

	// A trim belongs to a pair of neighbours, not to a file. Keep manual
	// positions attached to their files, but never carry cuts to a new list.
	struct SessionPlan {
		std::vector<std::optional<double>> starts;
		std::vector<double> driftPpm;
		std::vector<StitchRange> ranges;

		bool pending() const noexcept { return pending_; }
		bool hasPins() const { return std::ranges::find(pinned_, 1) != pinned_.end(); }
		bool ready() const {
			return !pending_ && starts.size() >= 2 &&
				std::ranges::all_of(starts, [](const auto& s) { return s.has_value(); });
		}

		void append(std::span<const AudioBuffer> audio) {
			const auto fresh = starts.empty();
			starts.resize(audio.size());
			driftPpm.resize(audio.size(), 0.0);
			pinned_.resize(audio.size(), 0);
			if (fresh && !audio.empty()) starts.front() = 0.0;
			onListChanged(audio);
		}

		void erase(std::size_t row, std::span<const AudioBuffer> remaining) {
			starts.erase(starts.begin() + row);
			driftPpm.erase(driftPpm.begin() + row);
			pinned_.erase(pinned_.begin() + row);
			onListChanged(remaining);
		}

		void swapRows(std::size_t a, std::size_t b, std::span<const AudioBuffer> audio) {
			std::swap(starts[a], starts[b]);
			std::swap(driftPpm[a], driftPpm[b]);
			std::swap(pinned_[a], pinned_[b]);
			onListChanged(audio);
		}

		void editStart(std::size_t row, std::optional<double> start) {
			starts[row] = start;
			pinned_[row] = 1; // An explicitly cleared position also stays unlocated.
		}

		void align(AlignmentPlan plan) {
			reset(Mode::independent, plan.positions.size());
			starts = std::move(plan.positions);
			driftPpm = std::move(plan.driftPpm);
		}

		void restore(std::span<const AudioBuffer> audio) {
			reset(Mode::whole, audio.size());
			starts = wholeTrackStarts(audio);
		}

		void join(OrderedStitchPlan plan) {
			// An explicit join starts over. A list-triggered join keeps user edits.
			if (!pending_) reset(Mode::ordered, plan.startSeconds.size());
			for (std::size_t i = 0; i < starts.size(); ++i) {
				if (!pinned_[i]) starts[i] = plan.startSeconds[i];
			}
			ranges = std::move(plan.ranges);
			pending_ = false;
		}

		void cancelRejoin() {
			// An unsuccessful automatic join must not restore obsolete cuts.
			// Unpinned tracks remain unlocated until a new plan is chosen.
			pending_ = false;
			mode_ = Mode::independent;
		}

	private:
		enum class Mode { independent, ordered, whole };
		Mode mode_ = Mode::independent;
		std::vector<unsigned char> pinned_;
		bool pending_ = false;

		void reset(Mode mode, std::size_t count) {
			mode_ = mode;
			pending_ = false;
			ranges.clear();
			starts.assign(count, std::nullopt);
			driftPpm.assign(count, 0.0);
			pinned_.assign(count, 0);
		}

		void onListChanged(std::span<const AudioBuffer> audio) {
			if (audio.empty()) {
				reset(Mode::independent, 0);
				return;
			}
			// Independent timelines retain their own origins and clock rates.
			if (mode_ == Mode::independent) return;
			ranges.clear();
			pending_ = mode_ == Mode::ordered && audio.size() >= 2;
			auto next = pending_ ? std::vector<std::optional<double>>(audio.size()) : wholeTrackStarts(audio);
			for (std::size_t i = 0; i < starts.size(); ++i) {
				if (!pinned_[i]) starts[i] = next[i];
			}
		}
	};
}
