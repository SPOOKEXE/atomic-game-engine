#include <engine/core/Log.hpp>
#include <engine/ui/Interface.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cctype>
#include <client/Actions.hpp>
#include <client/DebugPanel.hpp>
#include <cstdio>
#include <cstring>
#include <format>
#include <imgui.h>

namespace client {
	namespace {
		bool Contains(const std::string &text, const char *filter) {
			if (filter == nullptr || filter[0] == '\0') return true;
			const auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
			std::string a = text;
			std::string b = filter;
			std::transform(a.begin(), a.end(), a.begin(), lower);
			std::transform(b.begin(), b.end(), b.begin(), lower);
			return a.find(b) != std::string::npos;
		}

		void Row(const char *label, const std::string &value) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(label);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(value.c_str());
		}

		std::string Number(uint64_t value) {
			return std::to_string(value);
		}

	}

	std::string FormatBytes(uint64_t bytes) {
		return engine::core::FormatMemory(bytes);
	}

	void DrawTrafficBreakdown(
		const char *id,
		const engine::replication::TrafficBreakdown &inbound,
		const engine::replication::TrafficBreakdown &outbound,
		const char *inLabel,
		const char *outLabel
	) {
		const ImGuiTableFlags flags =
			ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV;
		if (!ImGui::BeginTable(id, 5, flags)) return;
		const std::string inMessages = std::string(inLabel) + " msgs";
		const std::string inBytes = std::string(inLabel) + " bytes";
		const std::string outMessages = std::string(outLabel) + " msgs";
		const std::string outBytes = std::string(outLabel) + " bytes";
		ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableSetupColumn(inMessages.c_str());
		ImGui::TableSetupColumn(inBytes.c_str());
		ImGui::TableSetupColumn(outMessages.c_str());
		ImGui::TableSetupColumn(outBytes.c_str());
		ImGui::TableHeadersRow();
		const auto row = [](const char *name, uint64_t im, uint64_t ib, uint64_t om, uint64_t ob) {
			if (im == 0 && om == 0) return;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(name);
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(im));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(FormatBytes(ib).c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(om));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(FormatBytes(ob).c_str());
		};
		uint64_t inCount = inbound.UnknownMessages;
		uint64_t outCount = outbound.UnknownMessages;
		for (size_t kind = 0; kind < engine::replication::MESSAGE_KINDS; ++kind) {
			row(engine::replication::Describe(static_cast<engine::replication::MessageKind>(kind)),
				inbound.Messages[kind],
				inbound.Bytes[kind],
				outbound.Messages[kind],
				outbound.Bytes[kind]);
			inCount += inbound.Messages[kind];
			outCount += outbound.Messages[kind];
		}
		row("other",
			inbound.UnknownMessages,
			inbound.UnknownBytes,
			outbound.UnknownMessages,
			outbound.UnknownBytes);
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted("total");
		ImGui::TableNextColumn();
		ImGui::Text("%llu", static_cast<unsigned long long>(inCount));
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(FormatBytes(inbound.TotalBytes()).c_str());
		ImGui::TableNextColumn();
		ImGui::Text("%llu", static_cast<unsigned long long>(outCount));
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(FormatBytes(outbound.TotalBytes()).c_str());
		ImGui::EndTable();
	}

	DebugPanel::DebugPanel() = default;

	DebugPanel::~DebugPanel() {
		Shutdown();
	}

	bool DebugPanel::Toggle(engine::render::Renderer &renderer, SDL_Window *window) {
		if (Open) {
			Open = false;
			return true;
		}
		if (Ui == nullptr) {
			if (window == nullptr) {
				ENGINE_INFO(
					"{}: no debug panel without a window", GetActionBinding(Action::ToggleDebugPanel)
				);
				return false;
			}
			auto made = std::make_unique<engine::ui::Interface>();
			engine::ui::InterfaceSettings settings;
			settings.Docking = false;
			settings.Scale =
				SDL_GetWindowDisplayScale(window) > 0.0f ? SDL_GetWindowDisplayScale(window) : 1.0f;
			if (!made->Initialise(renderer, window, settings)) {
				ENGINE_WARN(
					"{}: the debug panel could not start its interface",
					GetActionBinding(Action::ToggleDebugPanel)
				);
				return false;
			}
			Ui = std::move(made);
		}
		Open = true;
		return true;
	}

	bool DebugPanel::ProcessEvent(const SDL_Event &event) {
		if (!Open || Ui == nullptr) return false;
		Ui->ProcessEvent(event);
		const bool mouse = event.type == SDL_EVENT_MOUSE_MOTION ||
						   event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
						   event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL ||
						   event.type == SDL_EVENT_PEN_DOWN || event.type == SDL_EVENT_PEN_BUTTON_DOWN;
		const bool keyboard = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
							  event.type == SDL_EVENT_TEXT_INPUT;
		return (mouse && Ui->WantsMouse()) || (keyboard && Ui->WantsKeyboard());
	}

	bool DebugPanel::IsTypedIn() const {
		return Open && Ui != nullptr && Ui->WantsText();
	}

	engine::render::FrameOverlayHook *DebugPanel::Hook() {
		return Open && Ui != nullptr && Ui->IsDrawable() ? Ui.get() : nullptr;
	}

	void DebugPanel::Shutdown() {
		if (Ui != nullptr) Ui->Shutdown();
		Ui.reset();
		Open = false;
	}

	void DebugPanel::DrawUpdates(const DebugPanelSample &shown) {
		using engine::core::DeltaNode;
		using engine::core::DeltaVerdict;
		static constexpr ImVec4 SUSPECT_COLOUR{0.96f, 0.72f, 0.26f, 1.0f};
		ImGui::SetNextItemWidth(160);
		ImGui::InputTextWithHint("##updates", "filter", UpdateFilter.data(), UpdateFilter.size());
		ImGui::SameLine();
		ImGui::Checkbox("suspects", &OnlySuspectUpdates);
		ImGui::SameLine();
		if (ImGui::Button("Reset")) engine::core::DeltaProfile::Reset();
		ImGui::SameLine();
		ImGui::Text("%llu frames", static_cast<unsigned long long>(shown.UpdateFrames));
		const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
									  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
		if (!ImGui::BeginTable("updates", 6, flags)) return;
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("place", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("calls");
		ImGui::TableSetupColumn("rows");
		ImGui::TableSetupColumn("new");
		ImGui::TableSetupColumn("ran in");
		ImGui::TableSetupColumn("verdict", ImGuiTableColumnFlags_WidthStretch, 1.2f);
		ImGui::TableHeadersRow();
		const double frames = static_cast<double>(std::max<uint64_t>(shown.UpdateFrames, 1));
		for (const DeltaNode &node : shown.Updates) {
			if (OnlySuspectUpdates && node.Suspects == 0) continue;
			if (!Contains(node.Path, UpdateFilter.data())) continue;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			const float indent = 10.0f * static_cast<float>(node.Depth) + 0.001f;
			ImGui::Indent(indent);
			ImGui::TextUnformatted(node.Label.c_str());
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", node.Path.c_str());
			ImGui::Unindent(indent);
			ImGui::TableNextColumn();
			ImGui::Text("%.1f", static_cast<double>(node.Total.Hits) / frames);
			ImGui::TableNextColumn();
			// A place that counts no rows, and all below it neither, has none to show.
			if (node.Total.Visited > 0) ImGui::Text("%.1f", static_cast<double>(node.Total.Visited) / frames);
			ImGui::TableNextColumn();
			if (node.Total.Visited > 0) ImGui::Text("%.1f", static_cast<double>(node.Total.Changed) / frames);
			ImGui::TableNextColumn();
			ImGui::Text("%.0f%%", 100.0 * static_cast<double>(node.ActiveShare));
			ImGui::TableNextColumn();
			if (node.Verdict != DeltaVerdict::None) {
				const std::string verdict(engine::core::GetDeltaVerdictName(node.Verdict));
				ImGui::TextColored(SUSPECT_COLOUR, "%s", verdict.c_str());
				if (ImGui::IsItemHovered()) {
					const std::string advice(engine::core::DescribeDeltaVerdict(node.Verdict));
					ImGui::SetTooltip("%s", advice.c_str());
				}
			} else if (node.Suspects > 0) {
				ImGui::TextColored(SUSPECT_COLOUR, "%u below", node.Suspects);
			}
		}
		ImGui::EndTable();
	}

	void DebugPanel::DrawMemoryGraph(engine::ui::MemoryGraphPanel &panel) {
		// One switch holds every tab, whichever of its two boxes was pressed.
		panel.Paused = Paused;
		panel.Draw();
		Paused = panel.Paused;
	}

	NetworkPanelChoice DebugPanel::Draw(const DebugPanelSample &sample) {
		NetworkPanelChoice choice;
		if (!Open || Ui == nullptr) return choice;
		const uint64_t now = SDL_GetTicksNS();
		const float frameSeconds =
			LastDrawNanoseconds == 0 ? 1.0f / 60.0f : static_cast<float>(now - LastDrawNanoseconds) * 1e-9f;
		LastDrawNanoseconds = now;
		if (!Paused) {
			// Device frames resolve a few CPU frames late, so most samples carry
			// none; keep the last one instead of blanking the tab.
			if (!sample.GpuFresh) {
				std::vector<DebugSpan> gpu = std::move(Held.GpuSpans);
				const float gpuMilliseconds = Held.GpuMilliseconds;
				Held = sample;
				Held.GpuSpans = std::move(gpu);
				Held.GpuMilliseconds = gpuMilliseconds;
			} else {
				Held = sample;
			}
		}
		CpuTabShown = false;
		GpuTabShown = false;
		GpuHeapTabShown = false;
		UpdatesTabShown = false;
		const DebugPanelSample &shown = Held;

		Ui->Begin(frameSeconds);
		ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
		// Wide enough for the names of all tabs, where the window of the game is.
		const float width = std::clamp(ImGui::GetIO().DisplaySize.x - 32.0f, 320.0f, 900.0f);
		ImGui::SetNextWindowSize(ImVec2(width, 440), ImGuiCond_FirstUseEver);
		bool keep = true;
		static const std::string title =
			std::format("Debug ({})", GetActionBinding(Action::ToggleDebugPanel));
		if (ImGui::Begin(title.c_str(), &keep)) {
			ImGui::Checkbox("Pause", &Paused);
			ImGui::SameLine();
			ImGui::Text(
				"frame %.2f ms  unmarked %.2f ms", shown.FrameMilliseconds, shown.UnmarkedMilliseconds
			);
			if (ImGui::BeginTabBar("debug tabs")) {
				if (ImGui::BeginTabItem("CPU FrameGraph")) {
					CpuTabShown = true;
					ImGui::Checkbox("precise breakdown", &CpuPreciseBreakdown);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Every scope. Off, one line for each system that ran.");
					ImGui::SameLine();
					ImGui::SetNextItemWidth(160);
					ImGui::InputTextWithHint("##filter", "filter", SpanFilter.data(), SpanFilter.size());
					ImGui::SameLine();
					ImGui::SetNextItemWidth(110);
					ImGui::SliderFloat("min ms", &MinimumMilliseconds, 0.0f, 2.0f, "%.2f");
					ImGui::SameLine();
					ImGui::SetNextItemWidth(90);
					// The systems are few, and stand deeper than many scopes.
					ImGui::BeginDisabled(!CpuPreciseBreakdown);
					ImGui::SliderInt("depth", &DepthLimit, 1, 16);
					ImGui::EndDisabled();
					const std::vector<DebugSpan> &spans =
						CpuPreciseBreakdown ? shown.Spans : shown.SystemSpans;
					if (spans.empty()) ImGui::TextUnformatted("no spans recorded yet");
					const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
												  ImGuiTableFlags_SizingStretchProp |
												  ImGuiTableFlags_Resizable;
					if (ImGui::BeginTable("spans", 3, flags)) {
						ImGui::TableSetupScrollFreeze(0, 1);
						ImGui::TableSetupColumn("span", ImGuiTableColumnFlags_WidthStretch, 2.5f);
						ImGui::TableSetupColumn("ms");
						ImGui::TableSetupColumn("self ms");
						ImGui::TableHeadersRow();
						for (const DebugSpan &span : spans) {
							if (CpuPreciseBreakdown && static_cast<int>(span.Depth) >= DepthLimit) continue;
							if (span.Milliseconds < MinimumMilliseconds) continue;
							if (!Contains(span.Name, SpanFilter.data())) continue;
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::Indent(10.0f * static_cast<float>(span.Depth) + 0.001f);
							ImGui::TextUnformatted(span.Name.c_str());
							ImGui::Unindent(10.0f * static_cast<float>(span.Depth) + 0.001f);
							ImGui::TableNextColumn();
							ImGui::Text("%.3f", span.Milliseconds);
							ImGui::TableNextColumn();
							ImGui::Text("%.3f", span.SelfMilliseconds);
						}
						ImGui::EndTable();
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("GPU FrameGraph")) {
					GpuTabShown = true;
					ImGui::Checkbox("enabled", &GpuEnabled);
					ImGui::SameLine();
					ImGui::Checkbox("precise breakdown", &GpuPreciseBreakdown);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("A range per shader pass. Off, one range per frame.");
					if (!GpuEnabled) {
						ImGui::TextUnformatted("disabled - nothing is recorded");
					} else {
						ImGui::Text("device %.3f ms", shown.GpuMilliseconds);
						if (shown.GpuDropped > 0) {
							ImGui::SameLine();
							ImGui::Text("  %zu marks dropped; the pool grows", shown.GpuDropped);
						}
						if (shown.GpuSpans.empty()) ImGui::TextUnformatted("no device frame resolved yet");
						const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
													  ImGuiTableFlags_SizingStretchProp;
						if (ImGui::BeginTable("gpu spans", 3, flags)) {
							ImGui::TableSetupScrollFreeze(0, 1);
							ImGui::TableSetupColumn("pass", ImGuiTableColumnFlags_WidthStretch, 2.5f);
							ImGui::TableSetupColumn("ms");
							ImGui::TableSetupColumn("share");
							ImGui::TableHeadersRow();
							for (const DebugSpan &span : shown.GpuSpans) {
								if (!Contains(span.Name, SpanFilter.data())) continue;
								ImGui::TableNextRow();
								ImGui::TableNextColumn();
								ImGui::TextUnformatted(span.Name.c_str());
								ImGui::TableNextColumn();
								ImGui::Text("%.3f", span.Milliseconds);
								ImGui::TableNextColumn();
								ImGui::Text(
									"%.0f%%",
									shown.GpuMilliseconds > 0.0f
										? 100.0f * span.Milliseconds / shown.GpuMilliseconds
										: 0.0f
								);
							}
							ImGui::EndTable();
						}
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("CPU Memory Graph")) {
					DrawMemoryGraph(CpuMemory);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("GPU Memory Graph")) {
					DrawMemoryGraph(GpuMemory);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Updates")) {
					UpdatesTabShown = true;
					DrawUpdates(shown);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Network Diagnostics")) {
					if (ImGui::CollapsingHeader("Simulated network"))
						choice = DrawNetworkConditions("conditions", shown.Network, shown.Profiles);
					if (!shown.Connected) {
						ImGui::TextUnformatted("not connected (run with --connect)");
					} else {
						const auto &link = shown.Link;
						DrawNetworkInspector("inspector", shown.Network);
						if (ImGui::CollapsingHeader("Replica") &&
							ImGui::BeginTable("replica", 2, ImGuiTableFlags_SizingStretchProp)) {
							Row("joined", link.Joined ? "yes" : "no");
							Row("applied tick", Number(link.AppliedTick));
							char rate[32];
							std::snprintf(rate, sizeof(rate), "%.1f Hz", link.TickRate);
							Row("tick rate", rate);
							std::snprintf(rate, sizeof(rate), "%.2f", link.BehindTicks);
							Row("ticks behind", rate);
							Row("snapshots", Number(link.Snapshots));
							Row("deltas", Number(link.Deltas));
							Row("structures", Number(link.Structures));
							Row("malformed", Number(link.Malformed));
							Row("stale", Number(link.Stale));
							Row("stalls", Number(link.Stalls));
							Row("interpolated", Number(link.Interpolated));
							Row("held", Number(link.Held));
							Row("entities", Number(link.Entities));
							Row("drawn", Number(link.Drawn));
							ImGui::EndTable();
						}
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("CPU Heap")) {
					size_t entities = 0;
					size_t components = 0;
					size_t storage = 0;
					for (const auto &world : shown.Worlds) {
						entities += world.Entities;
						components += world.Components.size();
						storage += world.ResidentBytes;
					}
					if (ImGui::BeginTable("memory", 2, ImGuiTableFlags_SizingStretchProp)) {
						Row("entities", Number(entities));
						Row("component types", Number(components));
						Row("ecs storage", FormatBytes(storage));
						Row("resident", FormatBytes(shown.ResidentBytes));
						Row("cpu heap live",
							shown.HeapCompiledIn
								? FormatBytes(
									  static_cast<uint64_t>(std::max<int64_t>(shown.Heap.LiveBytes, 0))
								  )
								: std::string("not compiled in"));
						if (shown.HeapCompiledIn)
							Row(
								"cpu heap peak",
								FormatBytes(static_cast<uint64_t>(std::max<int64_t>(shown.Heap.PeakBytes, 0)))
							);
						ImGui::EndTable();
					}
					ImGui::SetNextItemWidth(160);
					ImGui::InputTextWithHint(
						"##components", "component filter", ComponentFilter.data(), ComponentFilter.size()
					);
					for (const auto &world : shown.Worlds) {
						const std::string heading = world.Name + "  " + Number(world.Entities) +
													" entities, " + FormatBytes(world.ResidentBytes) + "###" +
													world.Name;
						if (!ImGui::CollapsingHeader(heading.c_str())) continue;
						ImGui::Text("%zu tables", world.Tables);
						const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Sortable |
													  ImGuiTableFlags_SizingStretchProp |
													  ImGuiTableFlags_ScrollY;
						const float height =
							std::min(240.0f, 24.0f + 20.0f * static_cast<float>(world.Components.size()));
						if (!ImGui::BeginTable(
								("components" + world.Name).c_str(), 3, flags, ImVec2(0, height)
							))
							continue;
						ImGui::TableSetupScrollFreeze(0, 1);
						ImGui::TableSetupColumn("component", ImGuiTableColumnFlags_WidthStretch, 2.0f);
						ImGui::TableSetupColumn("rows");
						ImGui::TableSetupColumn(
							"bytes",
							ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending
						);
						ImGui::TableHeadersRow();
						std::vector<const DebugWorldMemory::Component *> order;
						for (const auto &component : world.Components)
							if (Contains(component.Name, ComponentFilter.data())) order.push_back(&component);
						const ImGuiTableSortSpecs *sort = ImGui::TableGetSortSpecs();
						const int column =
							sort != nullptr && sort->SpecsCount > 0 ? sort->Specs[0].ColumnIndex : 2;
						const bool ascending = sort != nullptr && sort->SpecsCount > 0 &&
											   sort->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
						std::sort(order.begin(), order.end(), [&](const auto *a, const auto *b) {
							bool less = column == 0	  ? a->Name < b->Name
										: column == 1 ? a->Rows < b->Rows
													  : a->Bytes < b->Bytes;
							bool greater = column == 0	 ? b->Name < a->Name
										   : column == 1 ? b->Rows < a->Rows
														 : b->Bytes < a->Bytes;
							return ascending ? less : greater;
						});
						for (const auto *component : order) {
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(component->Name.c_str());
							ImGui::TableNextColumn();
							ImGui::Text("%zu", component->Rows);
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(FormatBytes(component->Bytes).c_str());
						}
						ImGui::EndTable();
					}
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("GPU Heap")) {
					GpuHeapTabShown = true;
					ImGui::Checkbox("precise", &GpuHeapPreciseRows);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(
							"Bytes per CPU heap tag open when each resource was made (dev build)."
						);
					if (ImGui::BeginTable("gpu heap", 2, ImGuiTableFlags_SizingStretchProp)) {
						Row("gpu live", FormatBytes(shown.Gpu.LiveBytes));
						Row("gpu peak", FormatBytes(shown.Gpu.PeakBytes));
						Row("gpu textures",
							Number(shown.Gpu.Textures) + " / " + FormatBytes(shown.Gpu.TextureBytes));
						Row("gpu buffers",
							Number(shown.Gpu.Buffers) + " / " + FormatBytes(shown.Gpu.BufferBytes));
						Row("gpu transfers",
							Number(shown.Gpu.TransferBuffers) + " / " +
								FormatBytes(shown.Gpu.TransferBufferBytes));
						ImGui::EndTable();
					}
					if (GpuHeapPreciseRows && ImGui::BeginTable("gpu tags", 3, ImGuiTableFlags_RowBg)) {
						ImGui::TableSetupColumn("made under", ImGuiTableColumnFlags_WidthStretch, 3.0f);
						ImGui::TableSetupColumn("resources");
						ImGui::TableSetupColumn("bytes");
						ImGui::TableHeadersRow();
						for (const auto &tag : shown.GpuTags) {
							ImGui::TableNextRow();
							ImGui::TableNextColumn();
							const std::string path = tag.Tag == engine::core::HeapProfile::ROOT
														 ? std::string("(untagged)")
														 : engine::core::HeapProfile::Path(tag.Tag);
							ImGui::TextUnformatted(path.c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(Number(tag.Resources).c_str());
							ImGui::TableNextColumn();
							ImGui::TextUnformatted(FormatBytes(tag.Bytes).c_str());
						}
						ImGui::EndTable();
					}
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}
		ImGui::End();
		Ui->End();
		if (!keep) Open = false;
		return choice;
	}
}
