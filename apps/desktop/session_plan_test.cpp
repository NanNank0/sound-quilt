// Tests the session, plan-commit rule and timeline writer used by MainWindow.
// Build without Qt. Optional arguments: paths to demo/join/front.wav and C.wav.
#include "session_plan.hpp"
#include "../cli/timeline.hpp"
#include "soundquilt/audio/wav_reader.hpp"

#include <array>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace soundquilt;
using namespace soundquilt::desktop;

namespace {
	void check(bool ok, const char* message) {
		if (!ok) throw std::runtime_error(message);
	}

	void testCommitAndReset() {
		using Positions = std::vector<std::optional<double>>;
		const Positions ready{0.0, 1.06};
		const Positions fresh{0.0, std::nullopt};
		const AlignmentPlan partial{fresh, {0.0, 0.0}};
		const AlignmentPlan complete{Positions{0.0, 0.15}, {0.0, 25.0}};
		const std::vector<StitchRange> cuts{{0, 81600}, {30720, 85248}};
		check(!canUseAlignment(partial, ready, cuts), "failed alignment replaced a join");
		check(!canUseAlignment(partial, fresh, cuts), "partial alignment dropped trims");
		check(!canUseAlignment(partial, ready, {}), "partial alignment replaced a manual start");
		check(canUseAlignment(partial, fresh, {}), "fresh import cannot accept partial positions");
		check(canUseAlignment(complete, ready, cuts), "complete alignment rejected");
		check(!canUseAlignment(AlignmentPlan{ready, {}}, fresh, {}), "size mismatch accepted");
		const std::array<AudioBuffer, 3> tracks{{
			{8000, 1, std::vector<float>(8000, 0.1f)},
			{48000, 1, std::vector<float>(47997, 0.2f)},
			{48000, 1, std::vector<float>(24000, 0.3f)}}};
		const auto restored = wholeTrackStarts(tracks);
		check(restored.size() == 3 && restored[0] == 0.0 && restored[1] == 1.0
			&& restored[2] == 95997.0 / 48000, "wrong restored positions");
		const std::array<double, 3> starts{*restored[0], *restored[1], *restored[2]};
		const auto result = stitchAligned(tracks, starts).value();
		check(result.audio.frameCount() == 119997 && result.sections.size() == 3,
			"restoring full ranges lost samples or inserted a gap");
	}

	void testTimeline() {
		StitchResult out{{48000, 1, {}}, 0.0, {{0, 81600, 0}, {81600, 54528, 1}, {136128, 48, {}}}};
		auto& b = out.sections[1];
		b.sourceStartSeconds = 0.64;
		b.sourceEndSeconds = 1.776;
		b.gain = 0.5;
		b.fadeInStartSeconds = 1.7;
		b.fadeInEndSeconds = 1.705;
		b.driftPpm = 25.0;
		std::ostringstream stream;
		writeTimeline(stream, out, true, [](std::optional<std::size_t> source) {
			return source ? "[" + std::to_string(*source + 1) + "] REC001.wav" : std::string("missing");
		});
		std::istringstream lines(stream.str());
		std::string line;
		int count = 0;
		while (std::getline(lines, line)) {
			check(std::ranges::count(line, '\t') == 11, "unexpected column count");
			if (count == 2) {
				check(line.starts_with("1.700000\t2.836000\t[2] REC001.wav\t2\t0.640000000000\t1.776000000000")
					&& line.ends_with("\t25.000000000000"), "missing source details");
			}
			++count;
		}
		check(count == 4, "missing output rows");
	}

	void testListChanges() {
		std::vector<AudioBuffer> audio{
			{8000, 1, std::vector<float>(8000)},
			{8000, 1, std::vector<float>(4000)},
			{8000, 1, std::vector<float>(2000)}};
		SessionPlan session;
		session.append(audio);
		check(session.starts[0] == 0 && !session.starts[1] && !session.starts[2] &&
			!session.ready() && !session.pending(), "import silently joined unrelated tracks");
		session.align({{0.0, 0.15, -0.3}, {0.0, 25.0, -50.0}});
		session.editStart(1, 0.12);
		std::swap(audio[0], audio[1]);
		session.swapRows(0, 1, audio);
		check(!session.pending() && session.ready() && session.starts[0] == 0.12 &&
			session.starts[1] == 0 && session.driftPpm[0] == 25.0 && session.driftPpm[1] == 0.0,
			"independent positions or drift moved to another source");
		audio.erase(audio.begin() + 1);
		session.erase(1, audio);
		check(session.starts[1] == -0.3 && session.driftPpm[1] == -50.0 && !session.pending(),
			"removal disturbed alignment");
		audio.push_back({8000, 1, std::vector<float>(8000)});
		session.append(audio);
		check(!session.starts.back() && !session.ready() && !session.pending(),
			"new independent input was auto-placed");
		session.join(planOrderedStitch(audio).value());
		check(session.ready() && !session.hasPins() && session.driftPpm[0] == 0.0,
			"explicit join did not clear previous edits");
		session.editStart(0, -0.125);
		session.editStart(1, std::nullopt);
		std::swap(audio[0], audio[2]);
		session.swapRows(0, 2, audio);
		check(session.pending() && !session.ready() && session.ranges.empty(),
			"stale plan exposed during reorder");
		session.join(planOrderedStitch(audio).value());
		check(session.starts[2] == -0.125 && !session.starts[1] && !session.ready() &&
			session.starts[0] == 0, "manual positions lost during rejoin");
		session.join(planOrderedStitch(audio).value());
		check(!session.hasPins() && session.ready(), "manual rejoin cannot reset positions");
		std::swap(audio[0], audio[2]);
		session.swapRows(0, 2, audio);
		session.cancelRejoin();
		check(!session.pending() && !session.ready() && session.ranges.empty(),
			"failed rejoin enabled a stale preview");
		session.restore(audio);
		check(session.ready() && session.starts[2] == 0.75, "whole-track reset failed");
		audio.erase(audio.begin() + 1);
		session.erase(1, audio);
		check(session.starts[1] == 0.5 && !session.pending() && session.ranges.empty(),
			"whole-track reset left a gap after deleting a track");
		session.join(planOrderedStitch(audio).value());
		audio.erase(audio.begin());
		session.erase(0, audio);
		check(!session.ready() && !session.pending() && session.ranges.empty() && session.starts[0] == 0,
			"last surviving track retained a cut");
		audio.push_back({8000, 1, std::vector<float>(4000)});
		session.append(audio);
		check(session.pending(), "single survivor forgot the ordered workflow");
		// Two rapid removals before a queued rejoin.
		audio.pop_back();
		session.erase(1, audio);
		audio.pop_back();
		session.erase(0, audio);
		audio.push_back({8000, 1, std::vector<float>(4000)});
		audio.push_back({8000, 1, std::vector<float>(8000)});
		session.append(audio);
		check(!session.ready() && !session.pending() && !session.starts[1], "empty list did not reset mode");
	}

	StitchResult renderPlan(const SessionPlan& plan, std::span<const AudioBuffer> audio) {
		check(plan.ready(), "preview requested while the plan is incomplete");
		std::vector<double> starts;
		for (const auto& start : plan.starts) starts.push_back(start.value());
		return stitchAligned(audio, starts, plan.ranges, plan.driftPpm).value();
	}

	void testTeamEdits(const std::filesystem::path& folder) {
		auto read = [&](const char* file) { return readWavePcm16(folder / file).value(); };
		std::vector<AudioBuffer> audio{read("A.wav"), read("B.wav")};
		SessionPlan plan;
		plan.append(audio);
		plan.join(planOrderedStitch(audio).value());
		audio.push_back(read("C.wav"));
		plan.append(audio);
		check(plan.pending() && !plan.ready() && plan.ranges.empty(), "import kept old cuts");
		plan.join(planOrderedStitch(audio).value());
		const auto three = renderPlan(plan, audio);
		check(three.audio.frameCount() == 136128 && three.sections.size() == 3 &&
			three.sections[1].source == 1 && three.sections[2].source == 2,
			"appending C did not replan the shared A/B seam");
		audio.erase(audio.begin() + 1);
		plan.erase(1, audio);
		check(!plan.ready() && plan.pending() && plan.ranges.empty(), "deletion kept old cuts");
		plan.join(planOrderedStitch(audio).value());
		const auto two = renderPlan(plan, audio);
		check(two.audio.frameCount() == 136128 && two.sections.size() == 2 &&
			two.sections[0].source == 0 && two.sections[0].frameCount == 81600 &&
			two.sections[1].source == 1 && two.sections[1].startFrame == 81600,
			"removing B produced a hole or loss");
		audio[0] = read("front.wav");
		plan.join(planOrderedStitch(audio).value());
		std::swap(audio[0], audio[1]);
		plan.swapRows(0, 1, audio);
		check(plan.pending() && !plan.ready() && plan.ranges.empty(), "move kept old cuts");
		plan.join(planOrderedStitch(audio).value());
		const auto reversed = renderPlan(plan, audio);
		check(reversed.sections.size() == 2 && reversed.sections[0].source == 0 &&
			reversed.sections[1].source == 1 && reversed.sections[1].startFrame == audio[0].frameCount() &&
			reversed.audio.frameCount() == audio[0].frameCount() + audio[1].frameCount(),
			"reordered tracks were cut or rendered in old order");
		std::swap(audio[0], audio[1]);
		plan.swapRows(0, 1, audio);
		plan.join(planOrderedStitch(audio).value());
		check(renderPlan(plan, audio).audio.frameCount() == 136128, "moving back lost the original join");
		plan.restore(audio);
		const auto full = renderPlan(plan, audio);
		check(plan.ranges.empty() && full.audio.frameCount() == 175104 &&
			full.sections[1].sourceStartSeconds == 0.0, "restore kept a trim");
		std::cout << "Team edits: append C " << three.audio.frameCount() << " frames, remove B "
			<< two.audio.frameCount() << " frames (0 missing), reverse "
			<< reversed.audio.frameCount() << " frames in list order, restore "
			<< full.audio.frameCount() << " frames.\n";
	}

	void testDemo(const std::filesystem::path& front, const std::filesystem::path& back) {
		const std::array<AudioBuffer, 2> tracks{readWavePcm16(front).value(), readWavePcm16(back).value()};
		const auto join = planOrderedStitch(tracks).value();
		std::vector<std::optional<double>> current(join.startSeconds.begin(), join.startSeconds.end());
		const auto render = stitchAligned(tracks, join.startSeconds, join.ranges).value();
		const auto next = planAlignment(tracks);
		const auto committed = canUseAlignment(next, current, join.ranges);
		check(!committed && !next.positions.at(1), "unrelated speech unexpectedly accepted as aligned");
		check(render.sections.size() == 2 && render.audio.frameCount() == 136128
			&& render.sections[1].startFrame == 81600, "team join changed");
		check(std::abs(render.sections[1].sourceStartSeconds - 0.64) < 1e-6,
			"team source mapping inconsistent");
		std::cout << "Team recording retained 1.700 s cut, 0.640 s source in-point, 2.836 s duration.\n";
	}
}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) try {
#else
int main(int argc, char* argv[]) try {
#endif
	testCommitAndReset();
	testListChanges();
	testTimeline();
	if (argc == 3) {
		testDemo(argv[1], argv[2]);
		const auto folder = std::filesystem::path(argv[1]).parent_path();
		if (std::filesystem::exists(folder / "A.wav") && std::filesystem::exists(folder / "B.wav"))
			testTeamEdits(folder);
	}
	else if (argc != 1) return 2;
	std::cout << "Plan and timeline checks passed.\n";
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
