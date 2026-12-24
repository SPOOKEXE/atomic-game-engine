#include "ContentProcessing.hpp"

#include "EditorState.hpp"

#include <engine/core/Clock.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <cdn/WorkPage.hpp>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <string_view>
#include <studio/Editor.hpp>
#include <vector>

namespace studio {

	namespace {
		namespace http = engine::net::http;
		using engine::assets::WorkLog;
		using engine::assets::WorkSpan;
		using engine::assets::WorkStageCost;

		constexpr double SECOND = 1e9;

		// How far back the graph goes and how it is cut.
		struct WindowChoice {
			const char *Label;
			uint64_t ColumnNanoseconds;
			size_t Columns;
		};
		constexpr std::array<WindowChoice, 3> WINDOWS = {
			WindowChoice{"30 s", 125'000'000, 240},
			WindowChoice{"2 min", 500'000'000, 240},
			WindowChoice{"10 min", 2'500'000'000, 240},
		};

		constexpr ImU32 PLOT = IM_COL32(10, 10, 10, 255);
		constexpr ImU32 HAIRLINE = IM_COL32(31, 31, 35, 255);
		constexpr ImU32 LINE = IM_COL32(228, 228, 231, 255);
		constexpr ImU32 MUTED = IM_COL32(161, 161, 170, 255);
		// Time whose record is not whole: dropped already, or still being made.
		constexpr ImU32 PARTIAL = IM_COL32(39, 39, 42, 150);

		constexpr const char *MEASURED =
			"CPU: processor time of the threads that did content work, for each second. 1.00 is one core "
			"busy.\n"
			"GPU: time between two GPU timestamps around an image graph's passes, for each second. Cooking "
			"uses no GPU, so an import shows none.\n"
			"Memory: what the whole process has resident. No allocator says what one asset holds.\n"
			"A piece of work counts as spread evenly between its start and its end, and is recorded when it "
			"ends.\n"
			"There is no FLOPS line. Nothing in the engine counts them, and the processor's own counters "
			"usually need a permission, so any number here would be a guess.";

		std::string ReadableBytes(double bytes) {
			static constexpr const char *UNITS[] = {"B", "KB", "MB", "GB", "TB"};
			size_t unit = 0;
			while (bytes >= 1024.0 && unit + 1 < std::size(UNITS)) {
				bytes /= 1024.0;
				unit++;
			}
			char text[32];
			std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", bytes, UNITS[unit]);
			return text;
		}

		// How long ago, in whole seconds, so that a still graph is a still picture.
		std::string Ago(uint64_t time, uint64_t now) {
			const uint64_t seconds = (now - std::min(now, time)) / 1'000'000'000;
			char text[32];
			if (seconds < 60)
				std::snprintf(text, sizeof(text), "%" PRIu64 " s ago", seconds);
			else
				std::snprintf(
					text, sizeof(text), "%" PRIu64 ":%02" PRIu64 " ago", seconds / 60, seconds % 60
				);
			return text;
		}

		std::string SourceIdentity(const engine::delivery::Source &source) {
			return source.Location + "\n" + source.IngestKey;
		}

		// A cell of numbers, against its right edge.
		void NumberCell(const char *text, bool quiet) {
			ImGui::TableNextColumn();
			const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x;
			if (room > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room);
			if (quiet)
				ImGui::TextDisabled("%s", text);
			else
				ImGui::TextUnformatted(text);
		}

		void Milliseconds(double nanoseconds, bool quiet) {
			if (nanoseconds <= 0.0) return NumberCell("-", true);
			char text[32];
			std::snprintf(text, sizeof(text), "%.2f", nanoseconds / 1e6);
			NumberCell(text, quiet);
		}

		void CostCells(const WorkStageCost &cost, double total, bool quiet) {
			char text[32];
			Milliseconds(cost.CpuNanoseconds, quiet);
			std::snprintf(
				text, sizeof(text), "%.1f%%", total > 0.0 ? cost.CpuNanoseconds / total * 100.0 : 0.0
			);
			NumberCell(text, quiet);
			Milliseconds(cost.GpuNanoseconds, quiet);
			Milliseconds(cost.WholeCpuNanoseconds, quiet);
			NumberCell(
				cost.BytesIn > 0 ? ReadableBytes(static_cast<double>(cost.BytesIn)).c_str() : "-", quiet
			);
			NumberCell(
				cost.BytesOut > 0 ? ReadableBytes(static_cast<double>(cost.BytesOut)).c_str() : "-", quiet
			);
			std::snprintf(text, sizeof(text), "%u", cost.Pieces);
			NumberCell(text, quiet);
		}

		// One lane of the graph: its box, and the three lines of text beside it.
		struct Lane {
			const char *Name;
			std::string Value;
			std::string Scale;
		};

		// `narrow` leaves the lesser columns to a right click on the header, so the
		// names keep their room.
		void DrawTable(const WorkMoment &moment, const std::vector<WorkRow> &rows, bool narrow) {
			constexpr ImGuiTableFlags FLAGS = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
											  ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable;
			if (!ImGui::BeginTable(
					narrow ? "content work beside" : "content work",
					8,
					FLAGS | (narrow ? ImGuiTableFlags_Hideable : 0),
					ImGui::GetContentRegionAvail()
				))
				return;
			struct Column {
				const char *Name;
				float Width;
				const char *About;
				bool Lesser = false;
			};
			constexpr std::array<Column, 8> COLUMNS = {{
				{"Asset", 0.0f, "The asset, with its stages under it when it had more than one."},
				{"CPU ms", 72.0f, "Processor time spent in this moment."},
				{"Share", 56.0f, "Part of all processor time content work spent in this moment."},
				{"GPU ms", 64.0f, "GPU time in this moment, where a pass had timestamps."},
				{"Whole ms", 80.0f, "Processor time of the same pieces from their start to their end."},
				{"In", 72.0f, "Bytes the pieces read, from their start to their end.", true},
				{"Out", 72.0f, "Bytes the pieces made, from their start to their end.", true},
				{"Pieces", 52.0f, "How many pieces of work ran in this moment.", true},
			}};
			for (const Column &column : COLUMNS)
				ImGui::TableSetupColumn(
					column.Name,
					(column.Width > 0.0f ? ImGuiTableColumnFlags_WidthFixed
										 : ImGuiTableColumnFlags_WidthStretch) |
						(narrow && column.Lesser ? ImGuiTableColumnFlags_DefaultHide : 0),
					column.Width
				);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			for (const Column &column : COLUMNS) {
				ImGui::TableNextColumn();
				ImGui::TableHeader(column.Name);
				ImGui::SetItemTooltip("%s", column.About);
			}

			const double total = moment.Cost.Total.CpuNanoseconds;
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(rows.size()));
			while (clipper.Step()) {
				for (int at = clipper.DisplayStart; at < clipper.DisplayEnd; at++) {
					const WorkRow &row = rows[static_cast<size_t>(at)];
					const engine::assets::WorkAssetCost &asset = moment.Cost.Assets[row.Asset];
					const bool whole = row.Stage == WorkRow::ASSET;
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (whole) {
						ImGui::TextUnformatted(asset.Asset.c_str());
						if (asset.Stages.size() == 1) {
							ImGui::SameLine();
							ImGui::TextDisabled("%s", engine::assets::Describe(asset.Stages[0].Stage));
						}
					} else {
						ImGui::TextDisabled(
							"    %s", engine::assets::Describe(asset.Stages[row.Stage].Stage)
						);
					}
					CostCells(whole ? asset.Total : asset.Stages[row.Stage], total, !whole);
				}
			}
			ImGui::EndTable();
		}

		// A line through the columns that have a value. A negative one is a gap.
		template <class Value>
		void Trace(ImVec2 from, ImVec2 to, const std::vector<Value> &values, double low, double high) {
			ImDrawList *draw = ImGui::GetWindowDrawList();
			const float step = (to.x - from.x) / static_cast<float>(std::max<size_t>(values.size(), 1));
			const double range = std::max(high - low, 1e-12);
			std::vector<ImVec2> points;
			points.reserve(values.size());
			const auto flush = [&] {
				if (points.size() > 1)
					draw->AddPolyline(
						points.data(), static_cast<int>(points.size()), LINE, ImDrawFlags_None, 1.0f
					);
				else if (points.size() == 1)
					draw->AddLine(points[0], {points[0].x + step, points[0].y}, LINE);
				points.clear();
			};
			for (size_t column = 0; column < values.size(); column++) {
				const auto value = static_cast<double>(values[column]);
				if (value < 0.0) {
					flush();
					continue;
				}
				const auto height = static_cast<float>(std::clamp((value - low) / range, 0.0, 1.0));
				points.push_back(
					{from.x + (static_cast<float>(column) + 0.5f) * step, to.y - height * (to.y - from.y)}
				);
			}
			flush();
		}
	}

	const char *Describe(RemoteWorkState state) {
		switch (state) {
		case RemoteWorkState::Asking:
			return "Asking the origin.";
		case RemoteWorkState::Reading:
			return "Reading the origin.";
		case RemoteWorkState::NoKey:
			return "This source has no ingest key. Set it in Preferences, under Content.";
		case RemoteWorkState::BadAddress:
			return "The source's location is not an address and a port.";
		case RemoteWorkState::Unreachable:
			return "The origin does not answer.";
		case RemoteWorkState::NotShared:
			return "The origin does not share its work. Start it with --share-work and an --ingest-key.";
		case RemoteWorkState::Refused:
			return "The origin refused this source's ingest key.";
		case RemoteWorkState::Unreadable:
			return "The origin answered something this Studio cannot read.";
		}
		return "";
	}

	void RemoteWork::Settle(RemoteWorkState state, uint64_t now, uint64_t wait) {
		Answered = state;
		Asked = {};
		DueAt = now + wait;
	}

	void RemoteWork::Poll(const engine::delivery::Source &source, uint64_t now, WorkHistory &history) {
		if (Asked.IsValid()) {
			Fetcher->Pump();
			const http::FetchState state = Fetcher->StateOf(Asked);
			if (state == http::FetchState::Pending) {
				if (now - AskedAt < TIMEOUT_NANOSECONDS) return;
				Fetcher->Cancel(Asked);
				return Settle(RemoteWorkState::Unreachable, now, INTERVAL_NANOSECONDS);
			}
			const std::optional<http::Response> answer = Fetcher->Take(Asked);
			if (state != http::FetchState::Ready || !answer)
				return Settle(RemoteWorkState::Unreachable, now, INTERVAL_NANOSECONDS);
			if (answer->Code == http::Status::NotFound)
				return Settle(RemoteWorkState::NotShared, now, INTERVAL_NANOSECONDS);
			if (answer->Code == http::Status::Forbidden)
				return Settle(RemoteWorkState::Refused, now, INTERVAL_NANOSECONDS);
			std::optional<engine::assets::WorkPage> page;
			if (answer->Code == http::Status::Ok)
				page = cdn::ReadWorkPage(
					{reinterpret_cast<const char *>(answer->Body.data()), answer->Body.size()}
				);
			// A page that says there is more and does not move on would be asked for
			// again for ever, as fast as it is answered.
			if (!page || (page->More && page->Run == history.Run && page->Next <= history.Cursor))
				return Settle(RemoteWorkState::Unreadable, now, INTERVAL_NANOSECONDS);
			const bool more = history.Take(std::move(*page));
			ReadAt = now;
			Settle(RemoteWorkState::Reading, now, more ? 0 : INTERVAL_NANOSECONDS);
		}
		if (now < DueAt) return;

		if (source.IngestKey.empty()) return Settle(RemoteWorkState::NoKey, now, INTERVAL_NANOSECONDS);
		const std::optional<engine::net::Endpoint> address = engine::net::Endpoint::Parse(source.Location);
		if (!address) return Settle(RemoteWorkState::BadAddress, now, INTERVAL_NANOSECONDS);
		if (Fetcher == nullptr) {
			http::ClientSettings settings;
			settings.MaximumOutstanding = 1;
			// A full page of the longest names is about a third of a megabyte.
			settings.Limits.BodyBytes = 1u << 20;
			Fetcher = http::MakeClient(settings);
		}
		http::Request request;
		request.Verb = http::Method::Get;
		request.Target = "/work/" + std::to_string(history.Cursor);
		request.Headers.push_back({.Name = "x-atomic-ingest", .Value = source.IngestKey});
		Asked = Fetcher->Submit(*address, request, source.Location);
		AskedAt = now;
		if (!Asked.IsValid()) Settle(RemoteWorkState::Unreachable, now, INTERVAL_NANOSECONDS);
	}

	uint64_t RemoteWork::ClockAt(uint64_t now, const WorkHistory &history) const {
		return history.Now == 0 ? 0 : history.Now + (now - std::min(now, ReadAt));
	}

	void Editor::DrawContentProcessing() {
		if (!ShowContentProcessing) return;
		if (!BeginPanel("Content Processing", &ShowContentProcessing)) {
			ImGui::End();
			return;
		}
		ContentProcessingPanel &panel = State->Processing;

		// --- the source and the window -----------------------------------------

		std::vector<const engine::delivery::Source *> origins;
		for (const auto *list : {&Content.UniverseSources, &Content.Sources})
			for (const engine::delivery::Source &source : *list)
				if (source.Kind == engine::delivery::SourceKind::Http) origins.push_back(&source);
		const engine::delivery::Source *origin = nullptr;
		for (const engine::delivery::Source *source : origins)
			if (SourceIdentity(*source) == panel.Reading) origin = source;
		const auto read = [&panel](std::string identity) {
			const size_t window = panel.Window;
			panel = {};
			panel.Reading = std::move(identity);
			panel.Window = window;
		};
		// The source it read was removed or edited.
		if (origin == nullptr && !panel.Reading.empty()) read({});

		ImGui::SetNextItemWidth(180.0f);
		const std::string shown = origin == nullptr ? "This Studio" : origin->Name;
		if (ImGui::BeginCombo("##work source", shown.c_str())) {
			if (ImGui::Selectable("This Studio", origin == nullptr) && origin != nullptr) read({});
			for (size_t index = 0; index < origins.size(); index++) {
				ImGui::PushID(static_cast<int>(index));
				const std::string label = origins[index]->Name + "  " + origins[index]->Location;
				if (ImGui::Selectable(label.c_str(), origins[index] == origin) && origins[index] != origin) {
					read(SourceIdentity(*origins[index]));
					origin = origins[index];
				}
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		if (panel.Reading.empty()) origin = nullptr;
		for (size_t index = 0; index < WINDOWS.size(); index++) {
			ImGui::SameLine();
			if (ImGui::RadioButton(WINDOWS[index].Label, panel.Window == index)) panel.Window = index;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("(?)");
		if (ImGui::BeginItemTooltip()) {
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
			ImGui::TextUnformatted(MEASURED);
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
		}
		if (origin != nullptr && panel.Remote.State() != RemoteWorkState::Reading) {
			ImGui::SameLine();
			ImGui::TextDisabled("%s", Describe(panel.Remote.State()));
		}

		// --- what is new since the last frame ----------------------------------

		const uint64_t here = engine::core::Clock::Nanoseconds();
		uint64_t now = here;
		WorkHistory &history = panel.History;
		if (origin != nullptr) {
			panel.Remote.Poll(*origin, here, history);
			now = panel.Remote.ClockAt(here, history);
		} else {
			WorkLog::Process().ReadMemory();
			while (history.Take(WorkLog::Process().Read(history.Cursor))) {}
		}

		const WindowChoice &window = WINDOWS[panel.Window];
		const WorkAxis axis = AxisEndingAt(now, window.ColumnNanoseconds, window.Columns);
		ContentProcessingPanel::Worked &drawn = panel.Drawn;
		if (drawn.Revision != history.Revision || drawn.Axis.First != axis.First ||
			drawn.Axis.Width != axis.Width || drawn.Axis.Columns != axis.Columns) {
			drawn.Axis = axis;
			drawn.Series = SeriesOf(history, axis);
			drawn.Revision = history.Revision;
		}
		const WorkSeries &series = drawn.Series;

		// --- where the pointer is ----------------------------------------------

		const float line = ImGui::GetTextLineHeight();
		const float gutter = ImGui::CalcTextSize("0000.0 MB to 0000.0 MB").x + 8.0f;
		constexpr size_t LANES = 3;
		// The bottom dock is wide and short: there the table goes beside the graph,
		// where under it hardly a row would show.
		const ImVec2 space = ImGui::GetContentRegionAvail();
		constexpr float ROWS = static_cast<float>(LANES);
		const float below = line + 6.0f + ImGui::GetTextLineHeightWithSpacing() * 2.0f;
		float laneHeight = line * 3.0f + 8.0f;
		const bool beside =
			space.x >= engine::ui::Scaled(1000.0f) && space.y < laneHeight * ROWS + below + line * 10.0f;
		if (beside) laneHeight = std::clamp((space.y - below) / ROWS, line * 3.0f + 1.0f, laneHeight);
		if (beside) ImGui::BeginChild("graph side", {space.x * 0.5f, 0.0f});
		const ImVec2 corner = ImGui::GetCursorScreenPos();
		const ImVec2 from{corner.x + gutter, corner.y};
		const ImVec2 to{
			std::max(corner.x + ImGui::GetContentRegionAvail().x, from.x + 32.0f),
			corner.y + laneHeight * ROWS
		};
		ImGui::SetCursorScreenPos(from);
		// The button is the graph and nothing else, so a click beside it is not one
		// on it, and neither is one that began elsewhere.
		const bool clicked = ImGui::InvisibleButton("work graph", {to.x - from.x, to.y - from.y});
		std::optional<size_t> under;
		if (ImGui::IsItemHovered()) under = axis.ColumnAt(ImGui::GetMousePos().x - from.x, to.x - from.x);
		std::optional<WorkSpan> pointed;
		if (under) pointed = axis.SpanOf(*under);
		const bool repinned = panel.Pin.Step(history, pointed, clicked);

		// Pinned, the pointer means nothing. With neither, it is the whole graph.
		const bool pinned = panel.Pin.Held.has_value();
		const WorkSpan span = pinned	? panel.Pin.Held->Span
							  : pointed ? *pointed
										: WorkSpan{axis.Begin(), axis.End()};
		auto &table = panel.Shown;
		// What is pinned was copied by the click, so only a click changes it.
		const bool moved =
			!pinned && (table.Revision != history.Revision || table.Running != history.Open.size() ||
						table.Moment.Span.From != span.From || table.Moment.Span.To != span.To);
		if (repinned || moved) {
			table.Moment = pinned ? *panel.Pin.Held : MomentAt(history, span);
			table.Rows = RowsOf(table.Moment.Cost);
			table.Revision = history.Revision;
			table.Running = history.Open.size();
		}
		const WorkMoment &moment = table.Moment;

		// --- the graph ---------------------------------------------------------

		const double seconds = static_cast<double>(span.To - span.From) / SECOND;
		const double coresTop = LaneTop(series.CoresPeak, 1.0);
		const double gpuTop = LaneTop(series.GpuPeak, 1.0);
		// Memory moves little beside its size, so its lane is what it moved through
		// and says both ends. A twentieth of room keeps a still line off the edges.
		const double room =
			std::max((series.MemoryHigh - series.MemoryLow) * 0.05, series.MemoryHigh * 0.005);
		const double memoryLow = std::max(series.MemoryLow - room, 0.0);
		const double memoryTop = series.MemoryHigh + room;
		const bool remembered = series.MemoryHigh > 0.0;
		std::array<Lane, LANES> lanes;
		char text[96];
		std::snprintf(text, sizeof(text), "%.2f cores", moment.Cost.Total.CpuNanoseconds / 1e9 / seconds);
		lanes[0] = {"CPU busy", text, {}};
		std::snprintf(text, sizeof(text), "0 to %g", coresTop);
		lanes[0].Scale = text;
		std::snprintf(text, sizeof(text), "%.2f ms/s", moment.Cost.Total.GpuNanoseconds / 1e6 / seconds);
		lanes[1] = {"GPU busy", moment.Cost.Total.GpuNanoseconds > 0.0 ? text : "-", {}};
		std::snprintf(text, sizeof(text), "0 to %g ms/s", gpuTop);
		lanes[1].Scale = series.GpuTimed ? text : "";
		lanes[2] = {
			"Process memory",
			moment.MemoryBytes > 0 ? ReadableBytes(static_cast<double>(moment.MemoryBytes)) : "-",
			remembered ? ReadableBytes(memoryLow) + " to " + ReadableBytes(memoryTop) : ""
		};

		ImDrawList *draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(from, to, PLOT);
		draw->PushClipRect(from, to, true);
		const float columnWidth = (to.x - from.x) / static_cast<float>(axis.Columns);
		const auto xOf = [&](uint64_t time) {
			const double place =
				std::clamp(axis.PlaceOf(time), -1.0, static_cast<double>(axis.Columns) + 1.0);
			return from.x + static_cast<float>(place) * columnWidth;
		};
		if (axis.PlaceOf(history.CompleteFrom) > 0.0)
			draw->AddRectFilled(from, {xOf(history.CompleteFrom), to.y}, PARTIAL);
		if (!history.Open.empty()) {
			const auto &oldest =
				*std::ranges::min_element(history.Open, {}, &engine::assets::OpenWork::StartNanoseconds);
			draw->AddRectFilled({xOf(oldest.StartNanoseconds), from.y}, to, PARTIAL);
		}
		for (int quarter = 1; quarter < 4; quarter++) {
			const float x = std::floor(from.x + (to.x - from.x) * static_cast<float>(quarter) / 4.0f);
			draw->AddLine({x, from.y}, {x, to.y}, HAIRLINE);
		}
		for (size_t lane = 0; lane < LANES; lane++) {
			const float top = from.y + laneHeight * static_cast<float>(lane);
			const ImVec2 low{from.x, top + 3.0f}, high{to.x, top + laneHeight - 3.0f};
			if (lane > 0) draw->AddLine({from.x, top}, {to.x, top}, HAIRLINE);
			if (lane == 0) {
				Trace(low, high, series.Cores, 0.0, coresTop);
			} else if (lane == 1) {
				if (series.GpuTimed)
					Trace(low, high, series.Gpu, 0.0, gpuTop);
				else
					draw->AddText(
						{from.x + 6.0f, top + (laneHeight - line) * 0.5f},
						MUTED,
						"No content work with GPU timestamps in this window."
					);
			} else if (remembered) {
				Trace(low, high, series.Memory, memoryLow, memoryTop);
			} else {
				draw->AddText(
					{from.x + 6.0f, top + (laneHeight - line) * 0.5f}, MUTED, "This system does not say."
				);
			}
		}
		// The line at the moment, through every lane. Pinned it is solid across its
		// whole column, so it reads apart from one that follows the pointer.
		if (pinned || pointed) {
			const ImU32 accent = engine::ui::AccentColour();
			const float left = xOf(span.From), right = std::max(xOf(span.To), left + 1.0f);
			if (pinned)
				draw->AddRectFilled({left, from.y}, {right, to.y}, (accent & 0x00FFFFFFu) | 0x50000000u);
			const float middle = std::floor((left + right) * 0.5f);
			draw->AddLine({middle, from.y}, {middle, to.y}, accent);
		}
		draw->PopClipRect();
		draw->AddRect(from, to, HAIRLINE);
		for (size_t lane = 0; lane < LANES; lane++) {
			const float top =
				from.y + laneHeight * static_cast<float>(lane) + (laneHeight - line * 3.0f) * 0.5f;
			draw->AddText({corner.x, top}, MUTED, lanes[lane].Name);
			draw->AddText(
				{corner.x, top + line}, ImGui::GetColorU32(ImGuiCol_Text), lanes[lane].Value.c_str()
			);
			draw->AddText({corner.x, top + line * 2.0f}, MUTED, lanes[lane].Scale.c_str());
		}
		// How long ago each quarter was.
		for (int quarter = 0; quarter <= 4; quarter++) {
			const uint64_t whole = axis.Width * axis.Columns;
			const uint64_t back = whole - whole / 4 * static_cast<uint64_t>(quarter);
			std::snprintf(
				text, sizeof(text), quarter == 4 ? "now" : "-%g s", static_cast<double>(back) / SECOND
			);
			const float size = ImGui::CalcTextSize(text).x;
			const float at = from.x + (to.x - from.x) * static_cast<float>(quarter) / 4.0f;
			draw->AddText({std::clamp(at - size * 0.5f, from.x, to.x - size), to.y + 2.0f}, MUTED, text);
		}
		ImGui::SetCursorScreenPos({corner.x, to.y + line + 6.0f});

		// --- what the moment is, always two lines -------------------------------

		const size_t assets = moment.Cost.Assets.size();
		ImGui::Text(
			"%.2f ms CPU  %.2f ms GPU  %zu %s",
			moment.Cost.Total.CpuNanoseconds / 1e6,
			moment.Cost.Total.GpuNanoseconds / 1e6,
			assets,
			assets == 1 ? "asset" : "assets"
		);
		// At one place, whatever the numbers before it are.
		ImGui::SameLine(ImGui::CalcTextSize("0000000.00 ms CPU  000000.00 ms GPU  0000 assets").x);
		if (pinned)
			std::snprintf(
				text,
				sizeof(text),
				"Pinned %s, %g s long. Click the graph to free it.",
				Ago(span.To, now).c_str(),
				seconds
			);
		else if (pointed)
			std::snprintf(
				text, sizeof(text), "%s, %g s long. Click to pin it.", Ago(span.To, now).c_str(), seconds
			);
		else
			std::snprintf(
				text, sizeof(text), "All of the last %g s. Point at the graph for a moment.", seconds
			);
		if (pinned)
			ImGui::TextUnformatted(text);
		else
			ImGui::TextDisabled("%s", text);

		std::string caution;
		if (panel.Pin.LeftKept(history))
			caution = "This moment has left what is kept. The table is what was read when you pinned it.";
		else if (pinned && axis.PlaceOf(span.To) <= 0.0)
			caution = "The pinned moment is left of the graph. A longer window shows its line.";
		else if (!moment.Whole && (pinned || pointed))
			caution = "The record does not reach back to all of this moment, so its cost may be too low.";
		if (const uint32_t ended = panel.Pin.EndedSince(history); ended > 0)
			caution += (caution.empty() ? "" : " ") +
					   std::string("Not counted, because it ended after you pinned: ") +
					   std::to_string(ended) + (ended == 1 ? " piece." : " pieces.") +
					   " Pin again to count it.";
		if (caution.empty() && !moment.Running.empty()) {
			const auto &oldest =
				*std::ranges::min_element(moment.Running, {}, &engine::assets::OpenWork::StartNanoseconds);
			caution = "Not counted, because it had not ended: " + oldest.Asset + " " +
					  engine::assets::Describe(oldest.Stage);
			if (moment.Running.size() > 1)
				caution += " and " + std::to_string(moment.Running.size() - 1) + " more";
			caution += ".";
		}
		if (beside) ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("%s", caution.empty() ? " " : caution.c_str());
		if (beside) {
			ImGui::PopTextWrapPos();
			ImGui::EndChild();
			ImGui::SameLine();
		}

		DrawTable(moment, table.Rows, beside);
		ImGui::End();
	}
}
