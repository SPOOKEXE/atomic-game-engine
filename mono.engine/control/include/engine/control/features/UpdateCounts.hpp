#pragma once

// What a program updates in each frame, and what of it was for nothing, as one
// control tool over `core::DeltaProfile`.
//
// The host owns the profiler's switch, because other readers in the program want it
// too. The tool only asks for it, once and for good.
//
// @tier L13 · shared

#include <engine/control/Surface.hpp>
#include <engine/core/DeltaProfile.hpp>

#include <cstdint>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::control {

	// What the tool needs of its host. Called on the thread that pumps the surface.
	struct UpdateCountHost {
		// What one frame is: `frame`, or `tick` for a server.
		std::string Unit = "frame";

		// Switches the profiler on and keeps it on, whoever else stops reading it.
		std::function<void()> Collect;
	};

	// Reads the update profiler.
	inline Tool UpdateCountsTool(UpdateCountHost host) {
		using nlohmann::json;
		return Tool{
			"update_counts",
			"Which places of the engine updated something, how often, over how many rows, and how many "
			"rows were new. Finds what runs in every " +
				host.Unit +
				" although nothing changed. `verdict` is `unchanged`, `scan`, `split` or `always` for a "
				"suspect, explained in `verdicts`, and `none` otherwise. Suspects come first, the worst on "
				"top. `total` is since collection began or `reset`, over `closed_frames`; `shown` is one "
				"statistic of the last ten. `visited` and `changed` are null where a place does not count "
				"rows. The first call switches collection on and holds nothing: call again after a few "
				"seconds. Collection stays on and costs about a microsecond for each system that runs.",
			[] {
				return json{
					{"type", "object"},
					{"properties",
					 {{"statistic",
					   {{"type", "string"},
						{"enum", {"raw", "q50", "q90", "max"}},
						{"description",
						 "What `shown` holds: the newest one, or half, nine in ten or all of "
						 "the last ten are at or below it. raw when left out."}}},
					  {"limit",
					   {{"type", "integer"},
						{"minimum", 1},
						{"description", "Places to answer with, 50 when left out."}}},
					  {"only_suspects",
					   {{"type", "boolean"}, {"description", "Leave out what is not suspect."}}},
					  {"reset",
					   {{"type", "boolean"},
						{"description", "Forget every count after this answer, for a fresh measurement."}}}}},
					{"additionalProperties", false}
				};
			},
			[host = std::move(host)](const json &arguments, std::string &failure) -> json {
				for (const auto &[name, value] : arguments.items()) {
					if (name != "statistic" && name != "limit" && name != "only_suspects" &&
						name != "reset") {
						failure = "there is no argument '" + name + "'.";
						return nullptr;
					}
				}
				core::DeltaView view{.Statistic = core::FrameStatistic::Count};
				const json statistic = arguments.value("statistic", json("raw"));
				for (int index = 0; index < static_cast<int>(core::FrameStatistic::Count); index++) {
					const auto known = static_cast<core::FrameStatistic>(index);
					if (statistic.is_string() &&
						statistic.get_ref<const std::string &>() == core::GetFrameStatisticName(known))
						view.Statistic = known;
				}
				if (view.Statistic == core::FrameStatistic::Count) {
					failure = "statistic must be raw, q50, q90 or max.";
					return nullptr;
				}
				const json limit = arguments.value("limit", json(50));
				if (!limit.is_number_integer() || limit.get<int64_t>() < 1) {
					failure = "limit must be a whole number of at least 1.";
					return nullptr;
				}
				const json onlySuspects = arguments.value("only_suspects", json(false));
				const json reset = arguments.value("reset", json(false));
				if (!onlySuspects.is_boolean() || !reset.is_boolean()) {
					failure = "only_suspects and reset must be true or false.";
					return nullptr;
				}

				const bool started = !core::DeltaProfile::IsEnabled();
				host.Collect();
				core::DeltaSample sample;
				core::DeltaProfile::Read(sample, view);
				if (reset.get<bool>()) core::DeltaProfile::Reset();

				const auto figures = [](const core::DeltaCount &count, bool hasRows) {
					return json{
						{"hits", count.Hits},
						{"visited", hasRows ? json(count.Visited) : json(nullptr)},
						{"changed", hasRows ? json(count.Changed) : json(nullptr)},
					};
				};
				json places = json::array();
				json verdicts = json::object();
				size_t suspects = 0;
				size_t matching = 0;
				for (const core::DeltaRank &rank : core::RankDeltas(sample)) {
					const bool suspect = rank.Verdict != core::DeltaVerdict::None;
					suspects += suspect ? 1 : 0;
					if (onlySuspects.get<bool>() && !suspect) continue;
					matching++;
					if (places.size() >= static_cast<size_t>(limit.get<int64_t>())) continue;
					const core::DeltaSource &source = *rank.Source;
					const std::string verdict(core::GetDeltaVerdictName(rank.Verdict));
					if (suspect) verdicts[verdict] = core::DescribeDeltaVerdict(rank.Verdict);
					places.push_back(
						json{
							{"name", source.Name},
							{"verdict", verdict},
							{"shown", figures(source.Shown, source.HasRows)},
							{"total", figures(source.Total, source.HasRows)},
							{"active_frames", source.ActiveFrames},
							{"changed_frames", source.ChangedFrames},
							{"streak", source.Streak},
						}
					);
				}
				return json{
					{"unit", host.Unit},
					{"collection_started_now", started},
					{"closed_frames", sample.ClosedFrames},
					{"statistic", core::GetFrameStatisticName(view.Statistic)},
					{"suspects", suspects},
					{"left_out", matching - places.size()},
					{"verdicts", std::move(verdicts)},
					{"places", std::move(places)},
				};
			}
		};
	}
}
