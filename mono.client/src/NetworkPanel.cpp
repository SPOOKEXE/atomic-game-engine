#include <algorithm>
#include <client/DebugPanel.hpp>
#include <client/NetworkPanel.hpp>
#include <cstdio>
#include <imgui.h>

namespace client {
	using engine::net::ConditionField;
	using engine::net::DirectionConditions;
	using engine::net::LossStatistics;
	using engine::net::NetworkProfile;
	using engine::replication::ChannelTraffic;
	using engine::replication::LinkHistory;
	using engine::replication::LinkSample;

	namespace {
		// The panel's one graph height, in unscaled pixels.
		constexpr float GRAPH_HEIGHT = 34.0f;

		std::string Text(const char *format, double value) {
			char text[48];
			std::snprintf(text, sizeof(text), format, value);
			return text;
		}

		std::string Count(uint64_t value) {
			return std::to_string(value);
		}

		void Cell(const std::string &text) {
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(text.c_str());
		}

		void Row(const char *label, const std::string &down, const std::string &up) {
			ImGui::TableNextRow();
			Cell(label);
			Cell(down);
			Cell(up);
		}

		// One minute of one number, with its newest value and its peak in the
		// label so the picture never has to be read for a figure.
		void Graph(const char *label, const std::vector<float> &values, const char *format) {
			const float newest = values.empty() ? 0.0f : values.back();
			const float peak = values.empty() ? 0.0f : *std::ranges::max_element(values);
			ImGui::TableNextRow();
			Cell(label);
			Cell(Text(format, newest));
			Cell(Text(format, peak));
			ImGui::TableNextColumn();
			ImGui::PushID(label);
			ImGui::PlotLines(
				"##minute",
				values.data(),
				static_cast<int>(values.size()),
				0,
				nullptr,
				0.0f,
				std::max(peak, 1.0f),
				ImVec2(-1.0f, GRAPH_HEIGHT)
			);
			ImGui::PopID();
		}

		void ConditionCounters(const LossStatistics &down, const LossStatistics &up) {
			Row("offered", Count(down.Arrived), Count(up.Arrived));
			Row("lost", Count(down.Dropped), Count(up.Dropped));
			Row("  in a burst", Count(down.DroppedInBurst), Count(up.DroppedInBurst));
			Row("  at the queue", Count(down.DroppedInQueue), Count(up.DroppedInQueue));
			Row("  interrupted", Count(down.DroppedInterrupted), Count(up.DroppedInterrupted));
			Row("duplicated", Count(down.Duplicated), Count(up.Duplicated));
			Row("reordered", Count(down.Reordered), Count(up.Reordered));
			Row("waiting", FormatBytes(down.WaitingBytes), FormatBytes(up.WaitingBytes));
		}
	}

	NetworkPanelSample NetworkPanelSampleOf(const LinkHistory &history) {
		NetworkPanelSample sample;
		if (history.Size() == 0) return sample;
		sample.Total = history.Ago(0);
		sample.Recent = history.Over(1.0);
		for (size_t ago = history.Size(); ago-- > 0;) {
			const LinkSample &now = history.Ago(ago);
			sample.RoundTrip.push_back(now.Link.RoundTripMilliseconds);
			sample.Queue.push_back(now.Link.QueueMilliseconds);
			// The first sample has nothing before it to differ from.
			if (ago + 1 == history.Size()) continue;
			const LinkSample &before = history.Ago(ago + 1);
			const double seconds = std::max(now.AtSeconds - before.AtSeconds, 1e-3);
			// A counter that went back is a new connection's.
			const auto since = [](uint64_t newer, uint64_t older) {
				return static_cast<double>(newer >= older ? newer - older : newer);
			};
			const auto loss = [](const LinkSample &at) { return at.Link.PacketsLost + at.Link.SendsLost; };
			sample.Down.push_back(
				static_cast<float>(
					since(now.Link.BytesReceived, before.Link.BytesReceived) / seconds / 1024.0
				)
			);
			sample.Up.push_back(
				static_cast<float>(since(now.Link.BytesSent, before.Link.BytesSent) / seconds / 1024.0)
			);
			sample.Lost.push_back(static_cast<float>(since(loss(now), loss(before))));
			sample.Corrections.push_back(
				static_cast<float>(since(now.Prediction.Corrections, before.Prediction.Corrections))
			);
		}
		return sample;
	}

	void
	DescribeNetwork(NetworkPanelSample &sample, const engine::net::NetworkSetup &network, bool changeable) {
		sample.Network = network.Profile;
		sample.Changeable = changeable;
		sample.Known.clear();
		for (const NetworkProfile &profile : network.Extra)
			sample.Known.push_back(profile.Name);
		for (const NetworkProfile &profile : engine::net::PresetProfiles())
			sample.Known.push_back(profile.Name);
	}

	NetworkPanelChoice DrawNetworkConditions(
		const char *id, const NetworkPanelSample &sample, std::span<const NetworkProfile> extra
	) {
		NetworkPanelChoice choice;
		ImGui::PushID(id);
		if (!sample.Changeable) {
			ImGui::TextDisabled("this build cannot simulate a network");
			ImGui::PopID();
			return choice;
		}

		ImGui::SetNextItemWidth(160.0f);
		if (ImGui::BeginCombo("network", sample.Network.Name.c_str())) {
			for (const std::string &name : sample.Known) {
				if (!ImGui::Selectable(name.c_str(), name == sample.Network.Name)) continue;
				std::string error;
				choice.Change = engine::net::ParseProfileSpec(name, extra, error);
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Interrupt 2 s")) choice.InterruptSeconds = 2.0;

		if (ImGui::BeginTable("conditions", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
			ImGui::TableSetupColumn("condition", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableSetupColumn("down");
			ImGui::TableSetupColumn("up");
			ImGui::TableHeadersRow();
			for (const ConditionField &field : engine::net::ConditionFields()) {
				const std::string key(field.Key);
				ImGui::TableNextRow();
				Cell(key);
				ImGui::PushID(key.c_str());
				const auto edit = [&](const char *side, DirectionConditions NetworkProfile::*direction) {
					ImGui::TableNextColumn();
					ImGui::SetNextItemWidth(-1.0f);
					auto value = static_cast<float>(field.Read(sample.Network.*direction));
					// Taken on Enter: every change starts the interruption times
					// again, so one for each key would never reach any of them.
					if (ImGui::InputFloat(
							side, &value, 0.0f, 0.0f, "%.6g", ImGuiInputTextFlags_EnterReturnsTrue
						)) {
						NetworkProfile changed = sample.Network;
						field.Write(
							changed.*direction, std::clamp(static_cast<double>(value), 0.0, field.Maximum)
						);
						if (!changed.Name.ends_with('*')) changed.Name += "*";
						choice.Change = changed;
					}
				};
				edit("##down", &NetworkProfile::Down);
				edit("##up", &NetworkProfile::Up);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		ImGui::PopID();
		return choice;
	}

	void DrawNetworkInspector(const char *id, const NetworkPanelSample &sample) {
		ImGui::PushID(id);
		const LinkSample &total = sample.Total;
		const LinkSample &recent = sample.Recent;
		const double seconds = std::max(recent.AtSeconds, 1e-3);
		constexpr ImGuiTableFlags TABLE = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;

		if (ImGui::BeginTable("minute", 4, TABLE)) {
			ImGui::TableSetupColumn("last minute");
			ImGui::TableSetupColumn("now");
			ImGui::TableSetupColumn("peak");
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 3.0f);
			ImGui::TableHeadersRow();
			Graph("down KiB/s", sample.Down, "%.1f");
			Graph("up KiB/s", sample.Up, "%.1f");
			Graph("round trip ms", sample.RoundTrip, "%.1f");
			Graph("queue ms", sample.Queue, "%.1f");
			Graph("lost", sample.Lost, "%.0f");
			Graph("corrections", sample.Corrections, "%.0f");
			ImGui::EndTable();
		}

		if (ImGui::BeginTable("link", 3, TABLE)) {
			ImGui::TableSetupColumn("link", ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableSetupColumn("down");
			ImGui::TableSetupColumn("up");
			ImGui::TableHeadersRow();
			const auto rate = [&](uint64_t bytes) {
				return FormatBytes(static_cast<uint64_t>(static_cast<double>(bytes) / seconds)) + "/s";
			};
			Row("rate", rate(recent.Link.BytesReceived), rate(recent.Link.BytesSent));
			Row("total", FormatBytes(total.Link.BytesReceived), FormatBytes(total.Link.BytesSent));
			Row("packets", Count(total.Link.PacketsReceived), Count(total.Link.PacketsSent));
			Row("lost", Count(total.Link.PacketsLost), Count(total.Link.SendsLost));
			Row("refused", Count(total.Link.PacketsRefused), Count(total.Link.SendsOverBudget));
			const auto channel = [&](const char *label, engine::net::ChannelKind kind) {
				const ChannelTraffic down = engine::replication::TrafficOn(total.Received, kind);
				const ChannelTraffic up = engine::replication::TrafficOn(total.Sent, kind);
				Row(label, FormatBytes(down.Bytes), FormatBytes(up.Bytes));
			};
			channel("reliable", engine::net::ChannelKind::Reliable);
			channel("unreliable", engine::net::ChannelKind::Unreliable);
			ImGui::EndTable();
		}

		if (ImGui::BeginTable("levels", 4, TABLE)) {
			const auto pair = [](const char *label, const std::string &value) {
				Cell(label);
				Cell(value);
			};
			ImGui::TableNextRow();
			pair(
				"round trip",
				Text("%.1f", total.Link.RoundTripMilliseconds) + " +/- " +
					Text("%.1f ms", total.Link.RoundTripVarianceMilliseconds)
			);
			pair("queue", Text("%.1f ms", total.Link.QueueMilliseconds));
			ImGui::TableNextRow();
			pair("rows /s", Text("%.0f", static_cast<double>(recent.Rows) / seconds));
			pair("rows behind", Count(total.RowsBehind));
			ImGui::TableNextRow();
			pair("incomplete ticks", Count(total.Incomplete));
			pair("stale messages", Count(total.Stale));
			ImGui::TableNextRow();
			pair(
				"corrections",
				Count(total.Prediction.Corrections) + " of " + Count(total.Prediction.Reconciles)
			);
			pair("furthest", Text("%.2f studs", total.Prediction.Furthest));
			ImGui::EndTable();
		}

		if (ImGui::CollapsingHeader("Traffic by message", ImGuiTreeNodeFlags_DefaultOpen))
			DrawTrafficBreakdown("traffic", total.Received, total.Sent, "down", "up");

		if (total.Arriving.Arrived + total.Leaving.Arrived != 0 &&
			ImGui::CollapsingHeader("What the simulated network did") && ImGui::BeginTable("did", 3, TABLE)) {
			ImGui::TableSetupColumn("datagrams", ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableSetupColumn("down");
			ImGui::TableSetupColumn("up");
			ImGui::TableHeadersRow();
			ConditionCounters(total.Arriving, total.Leaving);
			ImGui::EndTable();
		}
		ImGui::PopID();
	}
}
