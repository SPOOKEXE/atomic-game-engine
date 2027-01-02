#include "EditorState.hpp"

#include <engine/core/GpuFrameGraph.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/capture/SceneTextures.hpp>

#include <algorithm>
#include <format>
#include <imgui.h>
#include <studio/Editor.hpp>
#include <studio/RenderPipelineGraph.hpp>

namespace studio {
	namespace {
		template <typename Draw>
		bool DrawStageImages(
			const engine::graph::PipelineProfile &profile, const engine::graph::Node &node, Draw draw
		) {
			const auto &images = node.Writes.empty() ? node.Reads : node.Writes;
			bool drew = false;
			for (const engine::graph::ResourceId id : images)
				for (const auto &resource : profile.Resources)
					if (resource.Id == id && (resource.Kind == engine::graph::ResourceKind::Colour ||
											  resource.Kind == engine::graph::ResourceKind::Depth ||
											  resource.Kind == engine::graph::ResourceKind::Texture ||
											  resource.Kind == engine::graph::ResourceKind::Storage)) {
						drew = true;
						draw(resource);
					}
			return drew;
		}

		// Whether the node that previews this resource shows its spectrum reversed.
		bool ReversedSpectrum(const RenderPipelineWorkspace &pipelines, engine::core::Name resource) {
			const RenderPipelineTrace *trace = pipelines.Trace();
			if (trace == nullptr) return false;
			for (const engine::ang::NodeInstance &node : pipelines.Canvas().Nodes()) {
				const engine::graph::ResourceDesc *shown = trace->Output(
					node.Id, RenderPipelinePreviewPort(pipelines.Catalogue().TypeOf(node).Outputs)
				);
				if (shown == nullptr || shown->Name != resource) continue;
				const engine::ang::Value reverse = RenderPipelineParam(node, "preview.reverse-spectrum");
				return reverse.Get<bool>() != nullptr && *reverse.Get<bool>();
			}
			return false;
		}

		// A copy of a frame's image that stays alive while the interface draws it. The
		// image itself is freed in the frame that changes its format or its size, after
		// the interface has recorded its draws.
		void *ProfilePicture(
			engine::render::Renderer &renderer,
			const RenderPipelineWorkspace &pipelines,
			engine::core::Name pipeline,
			engine::core::Name resource,
			size_t slot
		) {
			engine::render::RefreshResourcePreview(
				renderer, pipeline, resource, slot, ReversedSpectrum(pipelines, resource)
			);
			return renderer.ResourcePreviewTexture(pipeline, resource, slot);
		}

		// Draws one image of a frame, or says that it has none.
		//
		// @return Whether it was clicked.
		bool DrawFrameImage(
			void *texture, engine::core::Name resource, uint32_t width, uint32_t height, float maximumWidth
		) {
			const std::string name(resource.Text());
			ImGui::TextUnformatted(name.c_str());
			if (texture == nullptr || width == 0 || height == 0) {
				ImGui::TextDisabled("No image is allocated for this viewport.");
				return false;
			}
			const float available = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
			const float shown = std::min(available, maximumWidth);
			const float aspect = static_cast<float>(width) / static_cast<float>(height);
			ImGui::Image(
				reinterpret_cast<ImTextureID>(texture), ImVec2{shown, shown / std::max(aspect, 0.01f)}
			);
			const bool clicked = ImGui::IsItemClicked();
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Click to inspect %s with its histogram.", name.c_str());
			}
			return clicked;
		}
	}

	bool Editor::AimPipelineProfile() {
		std::vector<ProfiledViewport> viewports(Extras.size() + 1);
		for (size_t index = 0; index < viewports.size(); index++)
			viewports[index] = {
				.Drawn = index < Overlays.size() && Overlays[index].Drawn,
				.Focused = index == FocusedViewport,
				.Client = IsReplicaWorld(ViewportWorld(index)),
			};
		PipelineProfileTarget target;
		engine::render::WorldFrame asked;
		const std::optional<size_t> viewport = ChooseProfiledViewport(viewports);
		if (viewport) {
			const engine::render::SceneTarget &drawn =
				*viewport == 0 ? WorldTarget : Extras[*viewport - 1].Target;
			target.View = {.Slot = *viewport, .Panels = viewports.size()};
			target.World = ViewportWorld(*viewport);
			target.Width = drawn.Width;
			target.Height = drawn.Height;
			// A client's world is drawn with the frame of the world behind it.
			const uint32_t visual = VisualWorldOf(target.World).Index;
			if (const auto held = PipelineSelected.find(visual); held != PipelineSelected.end())
				target.Installed = held->second;
			if (const auto wanted = PipelineRequested.find(visual); wanted != PipelineRequested.end())
				asked = wanted->second;
		}
		State->PipelineProfile.Aim(target, asked, RenderingProfiles);
		return viewport.has_value();
	}

	void Editor::DrawPipelineProfile() {
		PipelineProfileSource &source = State->PipelineProfile;
		// Closes the pass before this one, so a hidden panel stops the records.
		source.Frames.EndPanels();
		source.Visible = false;
		const auto stopInspecting = [this] {
			if (Renderer.Inspecting().IsValid()) Renderer.Inspect({});
		};
		if (!ShowPipelineProfile) {
			stopInspecting();
			return;
		}
		if (!BeginPanel("Pipeline Profile", &ShowPipelineProfile)) {
			stopInspecting();
			ImGui::End();
			return;
		}
		source.Visible = true;

		if (!AimPipelineProfile()) {
			stopInspecting();
			ImGui::TextWrapped(
				"No viewport is on screen. Open one, or bring its tab to the front, to measure its frames."
			);
			ImGui::End();
			return;
		}
		const PipelineProfileTarget &target = source.Target();
		const std::string shown(Universe->NameOf(target.World).Text());
		const RenderPipelineTrace *trace = source.Pipelines.Trace();
		if (trace == nullptr) {
			stopInspecting();
			ImGui::TextWrapped(
				"%s in %s: %s",
				shown.c_str(),
				ViewportTitle(target.View.Slot),
				target.Installed.IsValid() ? source.Pipelines.Status.c_str()
										   : "its first frame has not been drawn yet"
			);
			ImGui::End();
			return;
		}
		const engine::graph::RenderGraph &graph = trace->Graph;

		source.Frames.Read(target.Installed, target.View);
		engine::graph::PipelineProfile profile = source.Profile();
		engine::graph::ExecutionSchedule schedule;
		engine::core::Name scheduleOffender;
		std::vector<engine::graph::PlannedCommandBuffer> commandBuffers;
		if (engine::graph::CompileSchedule(graph, schedule, scheduleOffender) ==
			engine::graph::ScheduleStatus::Ok) {
			commandBuffers = engine::graph::PlanCommandBuffers(schedule);
		}
		const auto mib = [](uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
		ImGui::Text(
			"%s in %s, drawn with \"%s\" at %ux%u",
			shown.c_str(),
			ViewportTitle(target.View.Slot),
			std::string(source.Document().Text()).c_str(),
			target.Width,
			target.Height
		);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click another viewport to measure that one.");
		int profilingTier = static_cast<int>(source.Timing);
		const char *profilingTiers[] = {"Off", "CPU", "Full"};
		ImGui::SetNextItemWidth(110.0f);
		if (ImGui::Combo("Timing", &profilingTier, profilingTiers, 3)) {
			source.Timing = static_cast<engine::render::ProfilingTier>(profilingTier);
			source.AskForFrames();
		}
		if (Renderer.DroppedProfileMarks() > 0) {
			ImGui::SameLine();
			ImGui::TextColored(
				ImVec4(1.0f, 0.55f, 0.2f, 1.0f),
				"%zu GPU marks dropped; timings are partial",
				Renderer.DroppedProfileMarks()
			);
		}
		const bool wantsGpu = source.Timing == engine::render::ProfilingTier::Full && Renderer.Timed();
		const bool measured =
			std::ranges::any_of(profile.Passes, [wantsGpu](const engine::graph::ProfilePass &pass) {
				return wantsGpu ? pass.Elapsed > 0.0 : pass.Wall > 0.0;
			});
		if (source.Timing != engine::render::ProfilingTier::Off && source.WantsFrame(measured))
			VisualResourceRevision++;
		if (source.Timing == engine::render::ProfilingTier::Off) {
			ImGui::TextDisabled("Timing is off. Choose CPU or Full to time each pass.");
		} else if (source.Timing == engine::render::ProfilingTier::Full && !Renderer.Timed()) {
			ImGui::TextDisabled("This device gives no GPU times here. Wall times are measured.");
		} else if (wantsGpu && engine::core::GpuFrameGraph::IsEnabled() &&
				   !engine::core::GpuFrameGraph::IsPrecise()) {
			ImGui::TextDisabled(
				"The GPU frame graph times whole frames now. Pause it, or make it precise, to time each pass."
			);
		} else if (!measured) {
			ImGui::TextDisabled(
				"Waiting for a timed frame. A still scene is not drawn again: move its camera."
			);
		}

		ImGui::Text("%zu passes, %zu resources", profile.Passes.size(), profile.Resources.size());
		ImGui::SameLine();
		ImGui::TextDisabled(
			"%.2f MiB peak / %.2f MiB declared / %.2f MiB transient allocation",
			mib(profile.PeakBytes),
			mib(profile.TotalBytes),
			mib(profile.AllocatedBytes)
		);
		if (!commandBuffers.empty()) {
			size_t gpuNodes = 0;
			for (const engine::graph::PlannedCommandBuffer &buffer : commandBuffers) {
				gpuNodes += buffer.Nodes.size();
			}
			ImGui::TextDisabled(
				"compile: %zu GPU nodes -> %zu command buffers (%zu fused boundaries), %u aliased targets",
				gpuNodes,
				commandBuffers.size(),
				gpuNodes > commandBuffers.size() ? gpuNodes - commandBuffers.size() : 0,
				profile.AliasedResources
			);
		}
		ImGui::SeparatorText("Stage images and timings");
		if (ImGui::BeginTable(
				"##pipeline-timings", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
			)) {
			ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch, 0.55f);
			ImGui::TableSetupColumn("GPU ms", ImGuiTableColumnFlags_WidthFixed, 80.0f);
			ImGui::TableSetupColumn("Wall ms", ImGuiTableColumnFlags_WidthFixed, 80.0f);
			ImGui::TableHeadersRow();
			const auto row = [](const std::string &name, double gpu, double wall) {
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(name.c_str());
				for (const double microseconds : {gpu, wall}) {
					ImGui::TableNextColumn();
					if (microseconds > 0.0) {
						ImGui::Text("%.3f", microseconds / 1000.0);
					} else {
						ImGui::TextDisabled("unmeasured");
					}
				}
			};
			for (const RenderPipelinePassGroup &group : GroupRenderPasses(*trace, profile)) {
				if (group.Composite.IsValid()) {
					row(std::string(group.Composite.Text()), group.Elapsed, group.Wall);
				}
				for (const size_t index : group.Passes) {
					const engine::graph::ProfilePass &pass = profile.Passes[index];
					const std::string indent(group.Composite.IsValid() ? "    " : "");
					row(indent + std::string(pass.Name.Text()), pass.Elapsed, pass.Wall);
					if (pass.Kind != engine::core::Name("surface-capture")) continue;
					const auto depths = source.Frames.Captures(pass.Name);
					for (size_t level = 0; level < depths.size() && depths[level].Views != 0; level++)
						row(std::format(
								"{}    depth {}  {} views  {} px",
								indent,
								level + 1,
								depths[level].Views,
								depths[level].Pixels
							),
							depths[level].Gpu * 1000.0,
							0.0);
				}
			}
			ImGui::EndTable();
		}
		for (const engine::graph::ProfilePass &pass : profile.Passes) {
			ImGui::PushID(static_cast<int>(pass.Node.Value));
			const std::string name(pass.Name.Text());
			const bool open = ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
			ImGui::SameLine();
			if (pass.Elapsed > 0.0 || pass.Wall > 0.0) {
				if (pass.Elapsed > 0.0) {
					ImGui::TextDisabled(
						"GPU %.3f ms  wall %.3f ms", pass.Elapsed / 1000.0, pass.Wall / 1000.0
					);
				} else {
					ImGui::TextDisabled("GPU pending  wall %.3f ms", pass.Wall / 1000.0);
				}
			} else {
				ImGui::TextDisabled(
					Renderer.Timed() ? "GPU pending  wall %.3f ms" : "GPU unavailable  wall %.3f ms",
					pass.Wall / 1000.0
				);
			}
			if (open) {
				const engine::graph::Node *node = graph.Find(pass.Node);
				const bool drewImage =
					node != nullptr && DrawStageImages(profile, *node, [&](const auto &resource) {
						void *texture = ProfilePicture(
							Renderer, source.Pipelines, target.Installed, resource.Name, target.View.Slot
						);
						if (DrawFrameImage(texture, resource.Name, resource.Width, resource.Height, 320.0f))
							ProfileWatched = resource.Name;
					});
				if (!drewImage) {
					ImGui::TextDisabled("This stage does not produce an image.");
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		if (ImGui::BeginTable(
				"resource-access",
				static_cast<int>(profile.Passes.size()) + 1,
				ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX |
					ImGuiTableFlags_SizingFixedFit
			)) {
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthFixed, 190.0f);
			for (const engine::graph::ProfilePass &pass : profile.Passes) {
				ImGui::TableSetupColumn(
					std::string(pass.Name.Text()).c_str(), ImGuiTableColumnFlags_WidthFixed, 76.0f
				);
			}
			ImGui::TableHeadersRow();

			for (size_t row = 0; row < profile.Resources.size(); row++) {
				const engine::graph::ProfileResource &resource = profile.Resources[row];
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				const std::string label(resource.Name.Text());
				const bool watched = ProfileWatched == resource.Name;
				if (ImGui::Selectable(label.c_str(), watched, ImGuiSelectableFlags_SpanAllColumns)) {
					ProfileWatched = watched ? engine::core::Name{} : resource.Name;
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip(
						"%s, %s, %ux%u, %.2f MiB%s",
						engine::graph::Describe(resource.Kind),
						engine::graph::Describe(resource.Format),
						resource.Width,
						resource.Height,
						mib(resource.Bytes),
						resource.External ? ", external" : ", transient"
					);
				}

				for (size_t column = 0; column < profile.Passes.size(); column++) {
					ImGui::TableSetColumnIndex(static_cast<int>(column) + 1);
					const engine::graph::Access access = profile.At(row, column);
					if (access != engine::graph::Access::None) {
						ImGui::TextUnformatted(engine::graph::Describe(access));
					} else if (resource.LiveAt(static_cast<uint32_t>(column))) {
						ImGui::TextDisabled("alive");
					}
				}
			}
			ImGui::EndTable();
		}

		DrawProfileWatch();
		ImGui::End();
	}
	void Editor::DrawProfileImage(
		engine::core::Name resource, uint32_t width, uint32_t height, float maximumWidth
	) {
		const auto drawn = RenderPipelineRenderedSlots.find(RenderPipelineWorld.Index);
		void *texture = ProfilePicture(
			Renderer,
			State->RenderPipelines,
			RenderPipelineInstalledName,
			resource,
			drawn == RenderPipelineRenderedSlots.end() ? 0 : drawn->second
		);
		if (DrawFrameImage(texture, resource, width, height, maximumWidth)) {
			ProfileWatched = resource;
			ShowPipelineProfile = true;
		}
	}

	void Editor::DrawProfileWatch() {
		if (!ProfileWatched.IsValid()) {
			if (Renderer.Inspecting().IsValid()) Renderer.Inspect({});
			ImGui::TextDisabled("Select a resource to inspect its output.");
			return;
		}

		ImGui::Separator();
		const std::string name(ProfileWatched.Text());
		const PipelineProfileSource &source = State->PipelineProfile;
		const PipelineProfileTarget &target = source.Target();
		const size_t slot = target.View.Slot;
		void *texture = ProfilePicture(Renderer, source.Pipelines, target.Installed, ProfileWatched, slot);
		if (texture == nullptr || target.Width == 0 || target.Height == 0) {
			ImGui::TextDisabled("%s has no allocated image in this viewport.", name.c_str());
			return;
		}
		Renderer.Inspect(ProfileWatched, slot);

		const engine::render::Renderer::ReadbackImage readback = Renderer.Readback();
		const bool matching =
			readback.IsValid() && readback.Source == ProfileWatched && readback.Slot == slot;
		ImGui::Text("%s, %ux%u", name.c_str(), target.Width, target.Height);
		ImGui::SameLine();
		const bool histogramSupported = ProfileWatched == engine::core::Name("colour") ||
										ProfileWatched == engine::core::Name("display") ||
										ProfileWatched == engine::core::Name("window") ||
										ProfileWatched == engine::core::Name("albedo") ||
										ProfileWatched == engine::core::Name("material");
		if (matching) {
			ImGui::TextDisabled("histogram %llu frame(s) old", static_cast<unsigned long long>(readback.Age));
		} else if (!histogramSupported) {
			ImGui::TextDisabled("live GPU image, histogram unavailable for this format");
		} else {
			ImGui::TextDisabled("histogram waiting");
		}

		const float available = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
		const float shown = std::min(available, 420.0f);
		const float aspect = static_cast<float>(target.Width) / static_cast<float>(target.Height);
		ImGui::Image(reinterpret_cast<ImTextureID>(texture), ImVec2{shown, shown / std::max(aspect, 0.01f)});

		if (!matching) {
			return;
		}

		const auto histogram = [](const char *label,
								  const engine::render::ChannelHistogram &channel,
								  ImU32 colour) {
			uint32_t peak = 1;
			for (const uint32_t count : channel.Buckets) {
				peak = std::max(peak, count);
			}
			ImGui::TextDisabled("%s", label);
			ImGui::SameLine();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = std::min(std::max(ImGui::GetContentRegionAvail().x - 72.0f, 64.0f), 280.0f);
			const float height = 28.0f;
			const float step = width / static_cast<float>(engine::render::HISTOGRAM_BUCKETS);
			for (size_t bucket = 0; bucket < engine::render::HISTOGRAM_BUCKETS; bucket++) {
				const float tall =
					height * static_cast<float>(channel.Buckets[bucket]) / static_cast<float>(peak);
				ImGui::GetWindowDrawList()->AddRectFilled(
					ImVec2{origin.x + step * bucket, origin.y + height - tall},
					ImVec2{origin.x + step * (bucket + 1) - 1.0f, origin.y + height},
					colour
				);
			}
			ImGui::Dummy(ImVec2{width, height});
			ImGui::SameLine();
			ImGui::TextDisabled("%u..%u", channel.Minimum, channel.Maximum);
		};

		histogram("R", readback.Histogram.Red, IM_COL32(230, 90, 90, 255));
		histogram("G", readback.Histogram.Green, IM_COL32(100, 215, 100, 255));
		histogram("B", readback.Histogram.Blue, IM_COL32(100, 140, 240, 255));
		histogram("A", readback.Histogram.Alpha, IM_COL32(205, 205, 205, 255));

		if (readback.Histogram.Uniform()) {
			ImGui::TextColored(
				ImVec4{0.95f, 0.75f, 0.35f, 1.0f}, "Every pixel is identical. The pass may not have run."
			);
		} else if (readback.Histogram.Alpha.Blank()) {
			ImGui::TextColored(
				ImVec4{0.95f, 0.75f, 0.35f, 1.0f}, "Alpha is blank. This format may be wasting a channel."
			);
		}
	}
}
