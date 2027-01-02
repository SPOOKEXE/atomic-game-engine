#include "NetworkTotals.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/replication/LinkHistory.hpp>

#include <algorithm>

namespace studio {
	namespace {
		constexpr uint32_t NO_ROW = engine::core::FrameGraph::NO_PARENT;

		// Long enough that a tick with nothing to say does not read as a stop.
		constexpr double TRAFFIC_SECONDS = 1.0;
	}

	void StageTotals::Observe(std::span<const DiagnosticSpan> spans, float frameMilliseconds) {
		Observed++;
		Milliseconds += frameMilliseconds;
		for (StageRow &row : Held)
			row.FrameMilliseconds = row.FrameSelfMilliseconds = row.FrameIdleMilliseconds = 0.0f;

		// The row of each span. One without a row leaves those inside it without one too,
		// so that none of them passes for a stage of its own.
		std::vector<uint32_t> rowOf(spans.size(), NO_ROW);
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			const bool inside = span.Parent < index;
			const uint32_t parent = inside ? rowOf[span.Parent] : NO_ROW;
			if (inside && parent == NO_ROW) continue;

			std::vector<uint32_t> &beside = parent == NO_ROW ? Outermost : Inside[parent];
			const auto known = std::ranges::find_if(beside, [&](uint32_t row) {
				return Held[row].Reported == span.Reported && Held[row].Name == span.Name;
			});
			uint32_t at = 0;
			if (known != beside.end()) {
				at = *known;
			} else {
				if (Held.size() >= MAXIMUM_ROWS) continue;
				at = static_cast<uint32_t>(Held.size());
				// Before `Inside` grows, which moves its lists.
				beside.push_back(at);
				Inside.emplace_back();
				StageRow row;
				row.Name = span.Name;
				row.Parent = parent;
				row.Depth = parent == NO_ROW ? 0 : Held[parent].Depth + 1;
				row.Reported = span.Reported;
				Held.push_back(std::move(row));
			}
			rowOf[index] = at;

			StageRow &row = Held[at];
			row.Runs++;
			row.TotalMilliseconds += span.Milliseconds;
			row.FrameMilliseconds += span.Milliseconds;
			row.FrameSelfMilliseconds += span.SelfMilliseconds;
			row.FrameIdleMilliseconds += span.IdleMilliseconds;
		}
	}

	void StageTotals::Clear() {
		*this = {};
	}

	std::vector<const StageRow *> StageTotals::Rows() const {
		std::vector<const StageRow *> rows;
		rows.reserve(Held.size());
		std::vector<uint32_t> left(Outermost.rbegin(), Outermost.rend());
		while (!left.empty()) {
			const uint32_t at = left.back();
			left.pop_back();
			rows.push_back(&Held[at]);
			left.insert(left.end(), Inside[at].rbegin(), Inside[at].rend());
		}
		return rows;
	}

	NetworkRates PlayTraffic(std::span<const engine::replication::LinkHistory *const> links) {
		NetworkRates rates;
		for (const engine::replication::LinkHistory *link : links) {
			if (link == nullptr) continue;
			const engine::replication::LinkSample recent = link->Over(TRAFFIC_SECONDS);
			if (!(recent.AtSeconds > 0.0)) continue;
			rates.DownPerSecond += static_cast<double>(recent.Link.BytesReceived) / recent.AtSeconds;
			rates.UpPerSecond += static_cast<double>(recent.Link.BytesSent) / recent.AtSeconds;
			rates.WindowSeconds = std::max(rates.WindowSeconds, recent.AtSeconds);
		}
		return rates;
	}

	void MissingContent::Note(std::string_view name) {
		Count++;
		if (Names.size() < LISTED) Names.emplace_back(name);
	}
}
