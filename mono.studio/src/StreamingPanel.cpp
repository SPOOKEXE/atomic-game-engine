// The World Streaming panel and its viewport overlay.
//
// The table is read from the active world each frame the panel is open. Every
// edit goes through `StreamingCells.hpp`, inside one recording, so undo and
// team edit see declarations and properties and never residency.

#include "EditorState.hpp"
#include "NetworkTotals.hpp"
#include "StreamingCells.hpp"
#include "WorldActivity.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellState.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Viewports.hpp>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::Store;

		// How long a bake may hold up one frame.
		constexpr double BAKE_SECONDS = 0.008;

		// Refusals listed above the table. The rest are in their rows.
		constexpr size_t LISTED_REFUSALS = 12;

		const ImVec4 PROBLEM{1.0f, 0.45f, 0.35f, 1.0f};

		// Whoever asks for cells, drawn in one viewport.
		constexpr size_t OVERLAY_SOURCES = 64;

		// Draws the twelve edges of a box.
		void DrawBox(
			ImDrawList *list,
			const PanelProjection &projection,
			const engine::core::AABB &box,
			ImU32 colour,
			float thickness
		) {
			const Vector3 low = box.Minimum;
			const Vector3 high = box.Maximum;
			const auto corner = [&](int bits) {
				return Vector3{
					(bits & 1) != 0 ? high.X : low.X,
					(bits & 2) != 0 ? high.Y : low.Y,
					(bits & 4) != 0 ? high.Z : low.Z
				};
			};
			for (int from = 0; from < 8; from++)
				for (int axis = 1; axis < 8; axis <<= 1) {
					if ((from & axis) != 0) continue;
					glm::vec2 a{};
					glm::vec2 b{};
					if (projection.ProjectSegment(corner(from), corner(from | axis), a, b))
						list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, thickness);
				}
		}

		// Draws a region as it stands: the box it is, turned or not, or the three
		// circles of a ball.
		void DrawRegion(
			ImDrawList *list,
			const PanelProjection &projection,
			const engine::world::CellVolume &volume,
			ImU32 colour,
			float thickness
		) {
			const auto line = [&](const Vector3 &from, const Vector3 &to) {
				glm::vec2 a{};
				glm::vec2 b{};
				if (projection.ProjectSegment(
						volume.Frame.PointToWorldSpace(from), volume.Frame.PointToWorldSpace(to), a, b
					))
					list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, thickness);
			};
			const Vector3 &half = volume.HalfExtent;
			if (!volume.Ball) {
				const auto corner = [&](int bits) {
					return Vector3{
						(bits & 1) != 0 ? half.X : -half.X,
						(bits & 2) != 0 ? half.Y : -half.Y,
						(bits & 4) != 0 ? half.Z : -half.Z
					};
				};
				for (int from = 0; from < 8; from++)
					for (int axis = 1; axis < 8; axis <<= 1)
						if ((from & axis) == 0) line(corner(from), corner(from | axis));
				return;
			}
			constexpr int SEGMENTS = 48;
			const float radius = std::min({half.X, half.Y, half.Z});
			for (int plane = 0; plane < 3; plane++) {
				const auto on = [&](int segment) {
					const float angle = 6.2831853f * static_cast<float>(segment) / SEGMENTS;
					const float a = std::cos(angle) * radius;
					const float b = std::sin(angle) * radius;
					return plane == 0	? Vector3{a, b, 0.0f}
						   : plane == 1 ? Vector3{a, 0.0f, b}
										: Vector3{0.0f, a, b};
				};
				for (int segment = 0; segment < SEGMENTS; segment++)
					line(on(segment), on(segment + 1));
			}
		}

		const char *LoadText(engine::scene::RegionLoad load) {
			switch (load) {
			case engine::scene::RegionLoad::Always:
				return "Always";
			case engine::scene::RegionLoad::Range:
				return "Range";
			case engine::scene::RegionLoad::Inside:
				return "Inside";
			case engine::scene::RegionLoad::Manual:
				return "Manual";
			}
			return "-";
		}

		// Draws a level circle.
		void DrawRange(
			ImDrawList *list,
			const PanelProjection &projection,
			const Vector3 &centre,
			float radius,
			ImU32 colour
		) {
			constexpr int SEGMENTS = 48;
			if (!(radius > 0.0f)) return;
			const auto on = [&](int segment) {
				const float angle = 6.2831853f * static_cast<float>(segment) / static_cast<float>(SEGMENTS);
				return centre + Vector3{std::cos(angle) * radius, 0.0f, std::sin(angle) * radius};
			};
			for (int segment = 0; segment < SEGMENTS; segment++) {
				glm::vec2 a{};
				glm::vec2 b{};
				if (projection.ProjectSegment(on(segment), on(segment + 1), a, b))
					list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, 1.0f);
			}
		}

		// Cells drawn in one viewport, nearest the eye first.
		constexpr size_t OVERLAY_CELLS = 512;

		// The reasons a cell is wanted, as the letters of `world::InterestKind`.
		std::string ReasonText(uint32_t bits) {
			std::string text;
			for (uint32_t kind = 0; kind < 32; kind++)
				if ((bits & (1u << kind)) != 0) {
					if (!text.empty()) text += ' ';
					text += engine::world::Describe(static_cast<engine::world::InterestKind>(kind));
				}
			return text;
		}

		std::string ByteText(uint64_t bytes) {
			char text[32];
			if (bytes >= 1024 * 1024)
				std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
			else
				std::snprintf(text, sizeof(text), "%.1f KB", static_cast<double>(bytes) / 1024.0);
			return text;
		}

		// How many cells a bake found in each state, leaving out the empty ones.
		std::string NotesText(const std::map<engine::world::CellCoordinate, CellBakeNote> &notes) {
			std::map<CellBakeState, size_t> counts;
			for (const auto &[coordinate, note] : notes)
				counts[note.State]++;
			std::string text;
			for (const auto &[state, count] : counts)
				text += (text.empty() ? "" : "  ") + std::to_string(count) + " " + Describe(state);
			return text.empty() ? "no cells" : text;
		}

		bool CellMatches(const StreamingCellRow &row, const std::string &filter) {
			return filter.empty() || row.Name.find(filter) != std::string::npos;
		}

		// The colour a cell is drawn in: what it does, brighter when picked.
		ImU32 CellColour(const StreamingCellRow &row, bool picked) {
			const int alpha = picked ? 255 : 150;
			if (row.Declaration.Policy == engine::world::CellPolicy::AlwaysLoaded)
				return IM_COL32(120, 160, 255, alpha);
			if (row.Ring == "Stored") return IM_COL32(110, 110, 110, alpha);
			if (row.Ring == "Resting") return IM_COL32(230, 180, 60, alpha);
			if (row.Live && row.Residency.Life.State == engine::world::CellState::Failed)
				return IM_COL32(255, 80, 80, alpha);
			if (row.Live && row.Residency.Life.State != engine::world::CellState::Active)
				return IM_COL32(200, 200, 200, alpha / 2);
			return IM_COL32(90, 220, 120, alpha);
		}
	}

	void Editor::StepStreamingProxies() {
		StreamingPanel &panel = State->Streaming;
		WorldBakeStep step = WorldBakeStep::Failed;
		std::string error = "the world is gone or busy";
		Universe->Enter(panel.BakeWorld, [&](Store &store) {
			step = StepProxyBake(
				*panel.ProxyBake,
				store,
				Commands->HistoryRevision(),
				engine::assets::DefaultLocalPaths().Baked,
				BAKE_SECONDS,
				error
			);
		});
		if (step == WorldBakeStep::Working) return;
		if (step == WorldBakeStep::Done) {
			const auto recording = Commands->TryBeginRecording("Bake cell proxies");
			bool placed = false;
			if (!recording) error = "finish the active edit first";
			if (recording)
				Universe->Enter(panel.BakeWorld, [&](Store &store) {
					placed = FinishProxyBake(*panel.ProxyBake, store, panel.BakeWorld, *Commands, error);
				});
			if (recording)
				FinishRecording(*recording, placed ? FinishOperation::Commit : FinishOperation::Cancel);
			if (!placed) step = WorldBakeStep::Failed;
		}
		if (step == WorldBakeStep::Done) {
			const engine::game::CellProxyReport &report = panel.ProxyBake->Baker->Report();
			uint64_t triangles = 0;
			for (const engine::game::BakedProxy &proxy : report.Baked) {
				triangles += proxy.Triangles;
				if (proxy.MeshContent.empty()) continue;
				RegisterBakedAsset(proxy.PictureBytes, proxy.PictureContent);
				RegisterBakedAsset(proxy.MeshBytes, proxy.MeshContent);
			}
			panel.Status = std::to_string(report.Baked.size()) + " proxies baked, " +
						   std::to_string(report.Unchanged) + " unchanged, " +
						   std::to_string(report.SourceTriangles) + " triangles became " +
						   std::to_string(triangles) + ", " + ByteText(report.Bytes);
			if (!report.Missing.empty())
				panel.Status += ". " + std::to_string(report.Missing.size()) +
								" meshes or textures are not on this machine, first " +
								std::string(report.Missing.front().Text());
			if (!report.Baked.empty() || report.Removed != 0) MarkModified();
		} else {
			panel.Status = "no proxies baked: " + error;
		}
		panel.ProxyBake.reset();
	}

	void Editor::DrawStreamingActivity() {
		StreamingPanel &panel = State->Streaming;
		if (const double now = ImGui::GetTime(); now - panel.MeasuredAt >= StreamingPanel::MEASURE_SECONDS) {
			panel.MeasuredAt = now;
			panel.Worlds.clear();
			panel.WorldsLeftOut = 0;
			std::vector<engine::world::WorldId> seen;
			const auto measure = [&](engine::world::WorldId world, const PlayLink *link) {
				if (!world.IsValid() || Universe->IsRemote(world) ||
					std::ranges::find(seen, world) != seen.end())
					return;
				seen.push_back(world);
				if (panel.Worlds.size() >= StreamingPanel::MEASURED_WORLDS) {
					panel.WorldsLeftOut++;
					return;
				}
				MeasuredWorld row;
				row.Name = std::string(Universe->NameOf(world).Text());
				Universe->Enter(world, [&](Store &store) { row.Activity = ReadWorldActivity(store); });
				if (link != nullptr) {
					const engine::replication::LinkHistory *const history = &link->History();
					const NetworkRates traffic = PlayTraffic({&history, 1});
					row.Client = true;
					row.DownPerSecond = traffic.DownPerSecond;
					row.UpPerSecond = traffic.UpPerSecond;
					row.Entities = link->Report().ClientEntities;
					row.ServerEntities = link->Report().ServerEntities;
				}
				panel.Worlds.push_back(std::move(row));
			};
			for (const WorldRun &run : Runs) {
				measure(run.World, nullptr);
				// A client that teleported has another server than the run it is of.
				for (const std::unique_ptr<PlayLink> &link : run.Links)
					if (link != nullptr) measure(link->AuthorityWorld(), nullptr);
			}
			for (const WorldRun &run : Runs)
				for (const std::unique_ptr<PlayLink> &link : run.Links)
					if (link != nullptr) measure(link->ReplicaWorld(), link.get());
			if (Runs.empty()) measure(Active, nullptr);
		}

		const auto &worlds = panel.Worlds;
		if (!worlds.empty() && ImGui::BeginTable(
								   "##activity",
								   static_cast<int>(worlds.size()) + 1,
								   ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
									   ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp
							   )) {
			ImGui::TableSetupColumn("");
			for (const MeasuredWorld &world : worlds)
				ImGui::TableSetupColumn(world.Name.c_str());
			ImGui::TableHeadersRow();

			// One quantity of every world. `text` gives a dash for a world without it.
			const auto row = [&](const char *label, const char *note, const auto &text) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(label);
				ImGui::SetItemTooltip("%s", note);
				for (const MeasuredWorld &world : worlds) {
					ImGui::TableNextColumn();
					ImGui::TextWrapped("%s", text(world).c_str());
				}
			};
			const auto metres = [](float distance) { return std::to_string(std::lround(distance)) + " m"; };
			row("Viewers",
				"Players and cameras this world is streamed round",
				[](const MeasuredWorld &world) { return std::to_string(world.Activity.Viewers); });
			row("Cells",
				"Cells with something in this world, of those declared",
				[](const MeasuredWorld &world) {
					const WorldActivity &at = world.Activity;
					if (!at.Partitioned) return std::string("not cut into cells");
					std::string text = std::to_string(at.CellsHere) + " of " + std::to_string(at.Cells);
					if (at.CellsLoading > 0) text += ", " + std::to_string(at.CellsLoading) + " loading";
					if (at.CellsFailed > 0) text += ", " + std::to_string(at.CellsFailed) + " failed";
					if (at.CellsRunning + at.CellsResting + at.CellsStored > 0)
						text += ", " + std::to_string(at.CellsRunning) + " run, " +
								std::to_string(at.CellsResting) + " rest, " + std::to_string(at.CellsStored) +
								" stored";
					return text;
				});
			row("Cell range",
				"How far from a viewer a cell is loaded, kept and simulated",
				[&](const MeasuredWorld &world) {
					const WorldActivity &at = world.Activity;
					return at.Partitioned ? metres(at.LoadRange) + ", kept to " + metres(at.LeaveRange) +
												", simulated to " + metres(at.SimulationRange)
										  : std::string("-");
				});
			row("Terrain",
				"Squares bodies stand on, made round each viewer, and regions somebody edited",
				[](const MeasuredWorld &world) {
					const WorldActivity &at = world.Activity;
					if (!at.Ground) return std::string("-");
					std::string text = std::to_string(at.GroundSquares) + " solid squares";
					if (at.GroundEdits > 0) text += ", " + std::to_string(at.GroundEdits) + " edited regions";
					return text;
				});
			row("Terrain range", "How far the ground is drawn", [&](const MeasuredWorld &world) {
				return world.Activity.GroundRange > 0.0f ? metres(world.Activity.GroundRange)
														 : std::string("-");
			});
			row("Vegetation",
				"What stands now. A server no panel looks at keeps the trunks near its players and no plants",
				[](const MeasuredWorld &world) {
					const WorldActivity &at = world.Activity;
					if (at.PlantLayers == 0) return std::string("-");
					std::string text = std::to_string(at.PlantChunks) + " chunks";
					if (at.PlantChunksWaiting > 0)
						text += ", " + std::to_string(at.PlantChunksWaiting) + " growing";
					return text + ", " + std::to_string(at.Trees) + " trees, " +
						   std::to_string(at.GroundPlants) + " ground plants, " + ByteText(at.PlantBytes);
				});
			row("Vegetation range", "The farthest any layer grows", [&](const MeasuredWorld &world) {
				return world.Activity.PlantLayers > 0 ? metres(world.Activity.PlantRange) : std::string("-");
			});
			row("Entities",
				"With a place in the world: here, of those its server has",
				[](const MeasuredWorld &world) {
					return world.Client ? std::to_string(world.Entities) + " of " +
											  std::to_string(world.ServerEntities)
										: std::string("-");
				});
			row("Traffic", "From and to its server, over the last second", [](const MeasuredWorld &world) {
				return world.Client ? ByteText(static_cast<uint64_t>(world.DownPerSecond)) + "/s down, " +
										  ByteText(static_cast<uint64_t>(world.UpPerSecond)) + "/s up"
									: std::string("-");
			});
			ImGui::EndTable();
		}
		if (panel.WorldsLeftOut > 0) ImGui::TextDisabled("and %zu more worlds", panel.WorldsLeftOut);

		// One renderer and one content client serve every world the editor has open.
		if (const engine::render::GroundResidency ground = Renderer.DrawnGround();
			ground.Chunks + ground.ChunksWaiting > 0)
			ImGui::Text(
				"terrain of the last view drawn: %u chunks, %u to send, %s%s",
				ground.Chunks,
				ground.ChunksWaiting,
				ByteText(ground.Bytes).c_str(),
				ground.Settled ? "" : ", more on the way"
			);
		if (ContentClient != nullptr) {
			const engine::delivery::RequestDiagnostics requests = ContentClient->Diagnostics();
			ImGui::Text(
				"assets: %zu to ask for, %zu asked, %zu on the wire, %zu to take in, %zu here, %llu not "
				"found",
				WantedContent.size(),
				requests.Pending,
				requests.TransportActive,
				requests.Ready,
				ContentAssetProfiles.size(),
				static_cast<unsigned long long>(State->ContentMissing.Count)
			);
		}
	}

	void Editor::DrawWorldStreaming() {
		if (Universe == nullptr) return;
		// A cell being edited in a running world is kept running, and a bake
		// goes on, whether the panel is open or not.
		if (StreamingPanel &panel = State->Streaming; SelectionWorld.IsValid() && IsRunning(SelectionWorld))
			Universe->Enter(SelectionWorld, [&](Store &store) {
				HoldEditedCells(store, Selection, panel.Edited);
			});
		if (StreamingPanel &panel = State->Streaming; panel.Bake) {
			WorldBakeStep step = WorldBakeStep::Failed;
			std::string error = "the world is gone or busy";
			Universe->Enter(panel.BakeWorld, [&](Store &store) {
				step = StepWorldBake(
					*panel.Bake,
					store,
					Commands->HistoryRevision(),
					engine::assets::DefaultLocalPaths().Baked,
					BAKE_SECONDS,
					error
				);
				if (step == WorldBakeStep::Working) return;
				panel.Notes = CompareBake(store, panel.Bake->Baker->Report());
				panel.NotesWorld = panel.BakeWorld;
				panel.NotesHistory = Commands->HistoryRevision();
			});
			if (step == WorldBakeStep::Done) {
				panel.Status = (panel.Bake->Writes ? "baked: " : "compared: ") + NotesText(panel.Notes);
				if (panel.Bake->Writes) MarkModified();
			} else if (step == WorldBakeStep::Failed) {
				panel.Status = std::string(
								   panel.Bake->Writes ? "not baked, the last bundles stay: "
													  : "a publish would be refused: "
							   ) +
							   error;
			}
			if (step != WorldBakeStep::Working) panel.Bake.reset();
		}
		if (StreamingPanel &panel = State->Streaming; panel.ProxyBake) StepStreamingProxies();
		// A preview ends with the panel, with play and with another world.
		if (StreamingPanel &panel = State->Streaming; panel.Previewed != StandInPreview::Cells &&
													  (!ShowWorldStreaming || Active != panel.PreviewWorld ||
													   IsRunning(Active) || panel.Bake || panel.ProxyBake)) {
			Universe->Enter(panel.PreviewWorld, [&](Store &store) {
				ShowStandIns(store, StandInPreview::Cells);
			});
			panel.Preview = panel.Previewed = StandInPreview::Cells;
		}
		if (!ShowWorldStreaming) return;
		if (!BeginPanel("World Streaming", &ShowWorldStreaming)) {
			ImGui::End();
			return;
		}
		ImGui::SeparatorText("Streamed in");
		DrawStreamingActivity();
		ImGui::SeparatorText("Cells");
		StreamingPanel &panel = State->Streaming;
		const bool editable = Active.IsValid() && !IsReplicaWorld(Active) && Commands != nullptr;
		// Cells are cut from what was authored, never from where play has moved it.
		const bool authored = editable && !IsRunning(Active);

		// --- read ---------------------------------------------------------------
		std::vector<StreamingCellRow> rows;
		std::vector<StreamingRegionRow> regions;
		StreamingCounters counters;
		engine::scene::StreamingSettings settings;
		bool streamed = false;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				streamed = engine::scene::WorldStreamingServiceOf(store) != engine::ecs::NULL_ENTITY;
				settings = engine::scene::StreamingSettingsOf(store);
				const uint64_t version = engine::scene::StreamingDeclarationVersion(store);
				if (streamed && authored &&
					(panel.MemberWorld != store.Identity() || panel.MemberVersion != version)) {
					(void)engine::scene::AssignCells(store);
					panel.MemberWorld = store.Identity();
					panel.MemberVersion = version;
				}
				ReadStreamingCells(store, rows, counters);
				regions = ReadStreamingRegions(store);
				if (panel.Recording && panel.Path.size() < StreamingPanel::PATH_POINTS &&
					(panel.Path.empty() || (panel.Path.back() - CameraFrame.Position).Magnitude() >= 1.0f))
					panel.Path.push_back(CameraFrame.Position);
			});
		if (!streamed) {
			ImGui::TextUnformatted("This world has no WorldStreamingService.");
			ImGui::End();
			return;
		}

		ImGui::Text(
			"%s  cell %.0f x %.0f x %.0f m  range %.0f/%.0f m  sim %.0f m",
			settings.Enabled ? "streamed" : "not streamed: one always-loaded cell",
			settings.CellSize.X,
			settings.CellSize.Y,
			settings.CellSize.Z,
			settings.StreamingRange,
			settings.LeaveRange,
			settings.SimulationRange
		);
		ImGui::Text(
			"%u cells  %u baked  %u always  %u members  %u unplaced  |  req %u  prep %u  active %u  cool %u  "
			"failed %u  pinned %u  |  run %u  rest %u  stored %u  |  %s",
			counters.Declared,
			counters.Baked,
			counters.AlwaysLoaded,
			counters.Members,
			counters.Unplaced,
			counters.Requested,
			counters.Preparing,
			counters.Active,
			counters.Cooling,
			counters.Failed,
			counters.Pinned,
			counters.Running,
			counters.Resting,
			counters.Stored,
			ByteText(counters.Bytes).c_str()
		);

		// --- commands -----------------------------------------------------------
		bool declare = false;
		bool alwaysLoaded = false;
		bool validate = false;
		ImGui::BeginDisabled(!editable);
		declare = ImGui::Button("Declare cells");
		ImGui::SameLine();
		alwaysLoaded = ImGui::Button("Selection always loaded");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!authored);
		const bool split = ImGui::Button("Split");
		ImGui::SetItemTooltip("Halve CellSize: every cell becomes up to eight");
		ImGui::SameLine();
		const bool merge = ImGui::Button("Merge");
		ImGui::SetItemTooltip("Double CellSize: every eight cells become one");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!authored || !settings.Enabled);
		bool rebake = ImGui::Button("Rebake");
		ImGui::SetItemTooltip("Write every cell's bundle. A publish sends them");
		ImGui::SameLine();
		const bool compare = ImGui::Button("Compare");
		ImGui::SetItemTooltip("Find the cells that no longer match their bundle. Writes nothing");
		ImGui::SameLine();
		const bool proxies = ImGui::Button("Bake proxies");
		ImGui::SetItemTooltip(
			"Make what is seen of each cell, and of each block of cells, while it is not loaded. Shift bakes "
			"the unchanged ones too"
		);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
		constexpr const char *PREVIEWS[] = {"Cells", "Proxies", "Far proxies"};
		if (int shown = static_cast<int>(panel.Preview);
			ImGui::Combo("##preview", &shown, PREVIEWS, IM_ARRAYSIZE(PREVIEWS)))
			panel.Preview = static_cast<StandInPreview>(shown);
		ImGui::SetItemTooltip("What this viewport draws: the cells, or what stands in for them");
		ImGui::EndDisabled();
		ImGui::SameLine();
		validate = ImGui::Button("Validate");
		ImGui::SameLine();
		ImGui::Checkbox("Overlay", &ShowStreamingCells);
		ImGui::SameLine();
		if (ImGui::Button(panel.Recording ? "Stop path" : "Record path")) {
			if (!panel.Recording) panel.Path.clear();
			panel.Recording = !panel.Recording;
			panel.Budget.reset();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(panel.Path.empty());
		const bool simulate = ImGui::Button("Budget");
		ImGui::EndDisabled();
		ImGui::SameLine();
		const bool portals = ImGui::Button("Wormhole cost");
		ImGui::SetItemTooltip("What wormholes add along the path, or at the eye without one");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
		(void)engine::ui::TextField("##filter", panel.Filter, "filter");
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}
		if (panel.Budget) {
			const StreamingBudget &budget = *panel.Budget;
			ImGui::Text(
				"path %zu points  peak %u cells, %u instances  %u cells touched  at most %u arriving at once "
				" %u "
				"points past MaximumActiveCells",
				budget.Points,
				budget.PeakCells,
				budget.PeakInstances,
				budget.Touched,
				budget.PeakArrivals,
				budget.OverCells
			);
		} else if (panel.Recording) {
			ImGui::Text("recording the eye: %zu points", panel.Path.size());
		}
		if (panel.Portals) {
			const StreamingPortalCost &cost = *panel.Portals;
			if (cost.Mouths + cost.OtherWorlds == 0)
				ImGui::TextUnformatted("wormholes: none open in this world");
			else
				ImGui::Text(
					"wormholes: %u mouths, %u to other worlds  %zu points  at most %u far sides seen, %u to "
					"arrive at, %u deep  %u loops  %u left out  |  peak %u cells, %u cells and %u instances "
					"for wormholes, at %.0f %.0f %.0f",
					cost.Mouths,
					cost.OtherWorlds,
					cost.Points,
					cost.Worst.Views,
					cost.Worst.Arrivals,
					cost.Worst.Deepest,
					cost.Worst.Cycles,
					cost.Worst.Clipped,
					cost.PeakCells,
					cost.PeakExtraCells,
					cost.PeakExtraInstances,
					cost.Where.X,
					cost.Where.Y,
					cost.Where.Z
				);
		}
		const bool noted = panel.NotesWorld == Active && !panel.Notes.empty();
		if (noted) {
			if (Commands != nullptr && panel.NotesHistory != Commands->HistoryRevision())
				ImGui::TextUnformatted("edited since the last bake or comparison");
			size_t listed = 0;
			for (const auto &[coordinate, note] : panel.Notes)
				if (note.State == CellBakeState::Refused && listed++ < LISTED_REFUSALS)
					ImGui::TextColored(PROBLEM, "%s", note.Why.c_str());
			if (listed > LISTED_REFUSALS)
				ImGui::TextColored(PROBLEM, "and %zu more refused", listed - LISTED_REFUSALS);
		}
		if (panel.Validated) {
			if (panel.Issues.empty()) ImGui::TextUnformatted("no problems found");
			for (const std::string &issue : panel.Issues)
				ImGui::TextColored(PROBLEM, "%s", issue.c_str());
		}

		// --- regions ------------------------------------------------------------
		std::optional<Entity> pickedRegion;
		if (!regions.empty() && ImGui::BeginTable(
									"##regions",
									7,
									ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
										ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg,
									ImVec2(
										0.0f,
										ImGui::GetTextLineHeightWithSpacing() *
											static_cast<float>(std::min<size_t>(regions.size(), 6) + 1)
									)
								)) {
			ImGui::TableSetupScrollFreeze(1, 1);
			for (const char *column : {"Region", "Load", "Cell", "Size", "Simulate", "Asked for", "Players"})
				ImGui::TableSetupColumn(column);
			ImGui::TableHeadersRow();
			for (const StreamingRegionRow &region : regions) {
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::PushID(static_cast<int>(region.Instance.Id));
				if (ImGui::Selectable(
						region.Name.c_str(), IsSelected(region.Instance), ImGuiSelectableFlags_SpanAllColumns
					))
					pickedRegion = region.Instance;
				ImGui::PopID();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(LoadText(region.Settings.Load));
				ImGui::TableNextColumn();
				if (region.Settings.Group)
					ImGui::Text("group %u", region.Settings.Number);
				else
					ImGui::TextUnformatted("of the grid");
				ImGui::TableNextColumn();
				const Vector3 size = region.Volume.HalfExtent * 2.0f;
				if (region.Volume.Ball)
					ImGui::Text("ball %.1f m", std::min({size.X, size.Y, size.Z}));
				else
					ImGui::Text("%.1f x %.1f x %.1f m", size.X, size.Y, size.Z);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(region.Settings.Simulate ? "yes" : "no");
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(region.Asked ? "yes" : "-");
				ImGui::TableNextColumn();
				ImGui::Text("%u", region.Players);
			}
			ImGui::EndTable();
		}

		// --- table --------------------------------------------------------------
		std::optional<engine::world::CellCoordinate> focus;
		if (ImGui::BeginTable(
				"##cells",
				12,
				ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX |
					ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg
			)) {
			ImGui::TableSetupScrollFreeze(1, 1);
			// Wide enough for a cell's whole name. Fitted to the first rows shown, it
			// would cut off the coordinates that tell two cells apart.
			ImGui::TableSetupColumn("Cell", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 18.0f);
			ImGui::TableSetupColumn("Policy");
			ImGui::TableSetupColumn("Simulation");
			ImGui::TableSetupColumn("Bundle");
			ImGui::TableSetupColumn("Bake");
			ImGui::TableSetupColumn("Proxy");
			ImGui::TableSetupColumn("State");
			ImGui::TableSetupColumn("Ring");
			ImGui::TableSetupColumn("Wanted by");
			ImGui::TableSetupColumn("Members");
			ImGui::TableSetupColumn("Instances");
			ImGui::TableSetupColumn("Bytes");
			ImGui::TableHeadersRow();
			for (const StreamingCellRow &row : rows) {
				if (!CellMatches(row, panel.Filter)) continue;
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				const bool picked = panel.Picked == row.Declaration.Coordinate;
				ImGui::PushID(static_cast<int>(row.Row.Id));
				if (ImGui::Selectable(row.Name.c_str(), picked, ImGuiSelectableFlags_SpanAllColumns)) {
					panel.Picked = row.Declaration.Coordinate;
					focus = row.Declaration.Coordinate;
				}
				ImGui::PopID();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(engine::world::Describe(row.Declaration.Policy));
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(engine::world::Describe(row.Declaration.Simulation));
				ImGui::TableNextColumn();
				if (row.Declaration.IsBaked())
					ImGui::Text(
						"%s %02x%02x%02x%02x",
						row.Declaration.Bundle.Text().data(),
						row.Declaration.Root[0],
						row.Declaration.Root[1],
						row.Declaration.Root[2],
						row.Declaration.Root[3]
					);
				else
					ImGui::TextUnformatted("-");
				ImGui::TableNextColumn();
				if (const auto note = panel.Notes.find(row.Declaration.Coordinate);
					noted && note != panel.Notes.end()) {
					if (note->second.State == CellBakeState::Refused) {
						ImGui::TextColored(PROBLEM, "%s", Describe(note->second.State));
						ImGui::SetItemTooltip("%s", note->second.Why.c_str());
					} else {
						ImGui::TextUnformatted(Describe(note->second.State));
					}
				} else {
					ImGui::TextUnformatted("-");
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Proxy.c_str());
				ImGui::TableNextColumn();
				if (!row.Live)
					ImGui::TextUnformatted("-");
				else if (row.Residency.Failure != engine::world::CellFailure::None)
					// The revision shown before the failure stays live.
					ImGui::TextColored(
						PROBLEM,
						"%s r%" PRIu64 ": %s, tried %u, again at tick %" PRIu64,
						engine::world::Describe(row.Residency.Life.State),
						row.Residency.Life.Revision,
						engine::world::Describe(row.Residency.Failure),
						row.Residency.Attempts,
						row.Residency.RetryTick
					);
				else
					ImGui::Text(
						"%s r%" PRIu64 "%s",
						engine::world::Describe(row.Residency.Life.State),
						row.Residency.Life.Revision,
						row.Residency.Pinned ? " pinned" : ""
					);
				ImGui::TableNextColumn();
				ImGui::Text(
					"%s%s",
					row.Ring.empty() ? "-" : row.Ring.c_str(),
					std::ranges::binary_search(panel.Edited.Cells, row.Declaration.Coordinate) ? " edited"
																							   : ""
				);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Live ? ReasonText(row.Residency.Reasons).c_str() : "-");
				ImGui::TableNextColumn();
				ImGui::Text("%u", row.Members);
				ImGui::TableNextColumn();
				ImGui::Text("%u", row.Instances);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Live ? ByteText(row.Residency.Bytes).c_str() : "-");
			}
			ImGui::EndTable();
		}

		// --- act ----------------------------------------------------------------
		if (focus && Active.IsValid()) {
			std::vector<Entity> members;
			Universe->Enter(Active, [&](Store &store) { members = CellMembersOf(store, *focus); });
			ReplaceSelection(Active, std::move(members));
		}
		if (pickedRegion && Active.IsValid()) ReplaceSelection(Active, {*pickedRegion});
		if (validate && Active.IsValid()) {
			Universe->Enter(Active, [&](Store &store) {
				// A part moved since the last look may be in another cell now.
				if (authored) (void)engine::scene::AssignCells(store);
				panel.Issues = ValidateStreaming(
					store,
					[&](engine::core::Name name) { return Universe->Find(name).IsValid(); },
					[](std::string_view name) { return IsStored(name); }
				);
			});
			panel.Validated = true;
		}
		if (simulate && Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				panel.Budget = SimulateStreamingBudget(store, panel.Path);
			});
		if (portals && Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				panel.Portals = PreviewPortalCost(
					store, panel.Path.empty() ? std::vector{CameraFrame.Position} : panel.Path
				);
			});

		// One recorded edit. `edit` answers whether it changed the world.
		const auto record = [&](const char *name, const auto &edit) {
			const auto recording = Commands->TryBeginRecording(name);
			if (!recording) {
				panel.Status = "finish the active edit first";
				return false;
			}
			bool changed = false;
			Universe->Enter(Active, [&](Store &store) { changed = edit(store); });
			FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
			if (changed) MarkModified();
			return true;
		};
		const auto declareCells = [&](Store &store) {
			const DeclaredCells made = DeclareStreamingCells(store, Active, *Commands);
			panel.Status =
				std::to_string(made.Declared) + " declared, " + std::to_string(made.Removed) + " removed";
			return made.Declared + made.Removed != 0;
		};
		if (declare && editable) (void)record("Declare cells", declareCells);
		if (alwaysLoaded && editable) {
			const std::vector<Entity> selected = Selection;
			(void)record("Move to always loaded", [&](Store &store) {
				const size_t changed = MoveToAlwaysLoaded(store, Active, selected, *Commands);
				panel.Status = std::to_string(changed) + " always loaded";
				return changed != 0;
			});
		}
		bool remake = false;
		if ((split || merge) && authored)
			(void)record(split ? "Split cells" : "Merge cells", [&](Store &store) {
				const ResizedCells resized = ResizeStreamingCells(store, Active, split, *Commands);
				panel.Status = resized.Refused.empty() ? std::to_string(resized.Before) + " cells became " +
															 std::to_string(resized.After)
													   : resized.Refused;
				// The old bundles are of the old grid.
				rebake = rebake || resized.WasBaked;
				remake = resized.HadProxies;
				return resized.Refused.empty();
			});
		if ((rebake || compare) && authored && settings.Enabled && !panel.Bake &&
			(!rebake || (FlushExportBuffers() && record("Declare cells", declareCells))))
			Universe->Enter(Active, [&](Store &store) {
				if (!rebake) (void)engine::scene::AssignCells(store);
				panel.Bake = BeginWorldBake(
					store, std::string(Universe->NameOf(Active).Text()), Commands->HistoryRevision(), rebake
				);
				panel.BakeWorld = Active;
			});

		// After the bundles, because each bake is over as soon as the world is edited.
		panel.WantsProxies = (panel.WantsProxies || proxies || remake) && authored && settings.Enabled;
		if (panel.WantsProxies && !panel.Bake && !panel.ProxyBake) {
			panel.WantsProxies = false;
			if (FlushExportBuffers() && record("Declare cells", declareCells))
				Universe->Enter(Active, [&](Store &store) {
					ShowStandIns(store, StandInPreview::Cells);
					panel.Preview = panel.Previewed = StandInPreview::Cells;
					panel.ProxyBake = BeginProxyBake(
						store,
						Universe->NameOf(Active).Text(),
						Commands->HistoryRevision(),
						engine::assets::DefaultLocalPaths().Baked,
						ImGui::GetIO().KeyShift
					);
					panel.BakeWorld = Active;
				});
		}
		if (authored && settings.Enabled && !panel.Bake && !panel.ProxyBake)
			Universe->Enter(Active, [&](Store &store) {
				const uint64_t version = engine::scene::StreamingDeclarationVersion(store);
				if (panel.Preview == panel.Previewed &&
					(panel.Preview == StandInPreview::Cells || version == panel.PreviewVersion))
					return;
				ShowStandIns(store, panel.Preview);
				panel.Previewed = panel.Preview;
				panel.PreviewWorld = Active;
				panel.PreviewVersion = version;
			});

		// --- progress -----------------------------------------------------------
		constexpr const char *BAKE_POPUP = "Cell Bake Progress";
		if ((panel.Bake || panel.ProxyBake) && !ImGui::IsPopupOpen(BAKE_POPUP)) ImGui::OpenPopup(BAKE_POPUP);
		ImGui::SetNextWindowSize(ImVec2(engine::ui::Scaled(460.0f), 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopupModal(
				BAKE_POPUP, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings
			)) {
			if (!panel.Bake && !panel.ProxyBake) {
				ImGui::CloseCurrentPopup();
			} else {
				const size_t done = panel.Bake ? panel.Bake->Baker->Done() : panel.ProxyBake->Baker->Done();
				const size_t total =
					panel.Bake ? panel.Bake->Baker->Total() : panel.ProxyBake->Baker->Total();
				if (panel.Bake)
					ImGui::Text(
						"%s: %zu of %zu cells", panel.Bake->Writes ? "baking" : "comparing", done, total
					);
				else
					ImGui::Text("baking: %zu of %zu proxies", done, total);
				ImGui::ProgressBar(
					total == 0 ? 1.0f : static_cast<float>(done) / static_cast<float>(total),
					ImVec2(-1.0f, 0.0f)
				);
				if (ImGui::Button("Cancel")) {
					panel.Status =
						panel.Bake ? "cancelled, the last bundles stay" : "cancelled, the last proxies stay";
					panel.Bake.reset();
					panel.ProxyBake.reset();
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::EndPopup();
		}
		ImGui::End();
	}

	void Editor::DrawStreamingCells(size_t viewport, const PanelProjection &projection) {
		if (!ShowStreamingCells || Universe == nullptr) return;
		OverlaySlot &slot = Overlays[viewport];
		ImDrawList *list = slot.List;
		if (list == nullptr) return;
		const engine::world::WorldId world = ViewportWorld(viewport);
		const Vector3 eye = CameraFrame.Position;
		std::vector<StreamingCellRow> rows;
		StreamingCounters counters;
		std::vector<engine::world::InterestSource> sources;
		engine::world::CellGrid grid;
		std::vector<StreamingRegionRow> regions;
		Universe->Enter(world, [&](Store &store) {
			ReadStreamingCells(store, rows, counters);
			sources = StreamingSourcesOf(store, IsRunning(world), eye);
			grid = engine::scene::StreamingGridOf(store);
			regions = ReadStreamingRegions(store);
		});
		// A group is drawn as its region and not as the box around that.
		std::erase_if(rows, [](const StreamingCellRow &row) {
			return engine::world::IsGroup(row.Declaration.Coordinate);
		});
		for (const StreamingRegionRow &region : regions)
			DrawRegion(
				list,
				projection,
				region.Volume,
				region.Asked			? IM_COL32(255, 120, 220, 255)
				: region.Settings.Group ? IM_COL32(120, 200, 255, 230)
										: IM_COL32(120, 200, 255, 120),
				IsSelected(region.Instance) ? 3.0f : 1.5f
			);
		std::sort(rows.begin(), rows.end(), [&](const StreamingCellRow &a, const StreamingCellRow &b) {
			return engine::world::DistanceSquaredTo(a.Bounds, eye) <
				   engine::world::DistanceSquaredTo(b.Bounds, eye);
		});
		if (rows.size() > OVERLAY_CELLS) rows.resize(OVERLAY_CELLS);
		const StreamingPanel &panel = State->Streaming;
		for (const StreamingCellRow &row : rows) {
			const bool picked = panel.Picked == row.Declaration.Coordinate;
			// What may not be let go is drawn thicker.
			const bool pinned = row.Residency.Pinned ||
								std::ranges::binary_search(panel.Edited.Cells, row.Declaration.Coordinate);
			DrawBox(list, projection, row.Bounds, CellColour(row, picked), pinned ? 3.0f : 1.0f);
			const engine::world::CellSpan &reach = row.Declaration.Reach;
			if (picked && reach.Count() > 1) {
				// Everything the picked cell's contents touch.
				engine::core::AABB touched = grid.BoundsOf(reach.Minimum);
				touched.Maximum = grid.BoundsOf(reach.Maximum).Maximum;
				DrawBox(list, projection, touched, IM_COL32(255, 255, 255, 200), 1.0f);
			}
		}

		// Ranges lie on the floor of the cell each asks from, so one around the
		// eye is not seen edge on.
		if (sources.size() > OVERLAY_SOURCES) sources.resize(OVERLAY_SOURCES);
		for (const engine::world::InterestSource &source : sources) {
			const auto cell = grid.CoordinateOf(source.Position);
			if (!cell) continue;
			if (source.HalfExtent != Vector3{}) {
				// A lease is the box it asks for.
				DrawBox(
					list,
					projection,
					{source.Position - source.HalfExtent, source.Position + source.HalfExtent},
					IM_COL32(255, 120, 220, 200),
					1.0f
				);
				continue;
			}
			const Vector3 floor{source.Position.X, grid.BoundsOf(*cell).Minimum.Y, source.Position.Z};
			const bool through = source.Kind == engine::world::InterestKind::Portal;
			DrawRange(
				list,
				projection,
				floor,
				source.EnterRange,
				through ? IM_COL32(190, 110, 255, 220) : IM_COL32(255, 255, 255, 200)
			);
			DrawRange(
				list,
				projection,
				floor,
				source.LeaveRange,
				through ? IM_COL32(190, 110, 255, 110) : IM_COL32(255, 255, 255, 90)
			);
		}
	}
}
