#include "EditorState.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/render/pipeline/PipelineAdmission.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <studio/Editor.hpp>
#include <studio/RenderPipelineGraph.hpp>
#include <utility>

namespace studio {
	bool ValidateRenderPipelineAdmission(
		const engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		const engine::render::Renderer &renderer,
		std::string &error
	) {
		error.clear();
		if (engine::graph::IsSubgraph(document)) {
			engine::graph::RenderGraph graph;
			engine::graph::PipelineDocumentError refused;
			if (engine::graph::ReplayDocument(document, &library, graph, refused) ==
				engine::graph::PipelineDocumentStatus::Ok)
				return true;
			error = std::move(refused.Reason);
			return false;
		}
		const engine::render::PipelineAdmissionResult admission =
			renderer.ValidatePipelineDocument(document, &library);
		if (admission) return true;
		error = engine::render::FormatPipelineFailure(*admission.Failure);
		return false;
	}

	namespace {
		// Under this name the renderer holds the profile for one world.
		engine::core::Name InstalledPipeline(engine::core::Name profile, WorldId world) {
			return engine::core::Name(std::string(profile.Text()) + "#" + std::to_string(world.Index));
		}

		engine::graph::PipelineAdmission AdmittedBy(const engine::render::Renderer &renderer) {
			return [&renderer](
					   const engine::graph::PipelineDocument &document,
					   const engine::graph::PipelineSet &library,
					   std::string &error
				   ) { return ValidateRenderPipelineAdmission(document, library, renderer, error); };
		}
	}

	void Editor::LoadRenderPipeline(WorldId world, engine::core::Name wanted) {
		RenderPipelineTriedWorld = world.Index;
		PrepareRenderPipelineCanvas();
		RenderPipelineEditing.clear();
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		if (Universe == nullptr || !world.IsValid()) {
			pipelines = {};
			State->RenderPipelineGeneration = pipelines.Generation();
			RenderPipelineCanvas->GraphChanged();
			RenderPipelineWorld = {};
			pipelines.Status = "no active world";
			return;
		}

		if (RenderingProfiles.Count() == 0) {
			RenderingProfiles.Set(
				engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
				engine::graph::DefaultPbrDocument()
			);
		}
		engine::core::Name selected = wanted;
		if (!selected.IsValid()) {
			selected = Universe->SettingsOf(world).RenderingProfile;
		}
		if (RenderingProfiles.Find(selected) == nullptr &&
			engine::graph::BuiltinDocument(selected) == nullptr) {
			const std::vector<engine::core::Name> frames = engine::graph::FrameNames(RenderingProfiles);
			selected = RenderingProfiles.Find(
						   engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR)
					   ) != nullptr ||
							   frames.empty()
						   ? engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR)
						   : frames.front();
		}
		RenderPipelineWorld = world;
		RenderPipelineInstalledName = InstalledPipeline(selected, world);
		if (pipelines.Open(RenderingProfiles, selected) && pipelines.Trace() != nullptr)
			pipelines.Status = "loaded " + std::string(selected.Text());
		State->RenderPipelineShown = {};
		FollowRenderPipeline();
	}

	void Editor::FollowRenderPipeline() {
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		if (pipelines.Follow(RenderingProfiles)) RenderPipelineEditing.clear();
		if (State->RenderPipelineGeneration == pipelines.Generation()) return;
		State->RenderPipelineGeneration = pipelines.Generation();
		RenderPipelineCanvas->GraphChanged();
		const std::pair shown{pipelines.Shown(), pipelines.Path().size()};
		if (shown == State->RenderPipelineShown) return;
		State->RenderPipelineShown = shown;
		RenderPipelineCanvas->Select({});
		RenderPipelineCanvas->ClearRunFeedback();
		RenderPipelineEditing.clear();
		RenderPipelineFrameWanted = true;
		RenderPipelinePreviewNext = 0.0;
	}

	bool Editor::SaveRenderPipeline() {
		RenderPipelineWorkspace &pipelines = State->RenderPipelines;
		if (Universe == nullptr || !RenderPipelineWorld.IsValid()) {
			pipelines.Status = "no universe to save into";
			return false;
		}
		FollowRenderPipeline();
		switch (pipelines.Save(RenderingProfiles, AdmittedBy(Renderer))) {
		case RenderPipelineWorkspace::SaveResult::Refused:
			return false;
		case RenderPipelineWorkspace::SaveResult::Saved:
			PipelineSelected.clear();
			MarkModified();
			break;
		case RenderPipelineWorkspace::SaveResult::Unchanged:
			break;
		}
		return true;
	}

	bool Editor::RevertRenderPipeline(engine::core::Name graph) {
		std::string &status = State->RenderPipelines.Status;
		const std::string name(graph.Text());
		if (RenderingProfiles.Find(graph) == nullptr || engine::graph::BuiltinDocument(graph) == nullptr) {
			status = "\"" + name + "\" is not a copy of a built-in pipeline";
			return false;
		}
		// A frame may use a port only the copy has.
		engine::graph::PipelineSet without = RenderingProfiles;
		without.Remove(graph);
		const engine::graph::ReplacementPlan plan =
			engine::graph::PlanReplacement(RenderingProfiles, without, AdmittedBy(Renderer));
		if (!plan) {
			status = "\"" + std::string(plan.Refused.Text()) + "\": " + plan.Reason;
			return false;
		}
		std::string error;
		if (!EditRenderingProfile(graph, nullptr, "Revert " + name, error)) {
			status = std::move(error);
			return false;
		}
		FollowRenderPipeline();
		status = "reverted " + name + " to the built-in";
		return true;
	}

	bool Editor::PublishRenderPipeline(
		engine::core::Name graph, engine::core::Name &published, std::string &error
	) {
		engine::graph::PipelineSet with = RenderingProfiles;
		published = engine::graph::PublishSubgraph(with, graph, error);
		if (!published.IsValid()) return false;
		if (RenderingProfiles.Find(published) != nullptr) return true;
		return EditRenderingProfile(
			published, with.Find(published), "Publish " + std::string(published.Text()), error
		);
	}

	bool Editor::ApplyRenderingProfileText(engine::core::Name profile, const std::string &text) {
		if (text.empty()) {
			RenderingProfiles.Remove(profile);
		} else {
			engine::graph::PipelineDocument document;
			engine::core::Name offender;
			if (engine::graph::Read(text, document, offender) != engine::graph::PipelineDocumentStatus::Ok) {
				return false;
			}
			RenderingProfiles.Set(profile, std::move(document));
			engine::graph::OfferFrames(RenderingProfiles);
		}
		PipelineSelected.clear();
		MarkModified();
		return true;
	}

	bool Editor::EditRenderingProfile(
		engine::core::Name profile,
		const engine::graph::PipelineDocument *after,
		std::string description,
		std::string &error
	) {
		// Attributed to the active world, or any world: a profile belongs to the
		// universe, and the world only gives the step somewhere to live.
		const WorldId attributed = Active.IsValid() || Universe == nullptr || Universe->Worlds().empty()
									   ? Active
									   : Universe->Worlds().front();
		if (Commands == nullptr || !attributed.IsValid()) {
			error = "this editor has no history to record a profile edit into";
			return false;
		}
		const engine::graph::PipelineDocument *before = RenderingProfiles.Find(profile);
		if (before != nullptr && engine::graph::IsPublishedName(profile)) {
			error = "\"" + std::string(profile.Text()) + "\" is published and never changes";
			return false;
		}
		std::string beforeText = before != nullptr ? engine::graph::Write(*before) : std::string();
		std::string afterText = after != nullptr ? engine::graph::Write(*after) : std::string();
		Commands->SetRenderingProfileApplier([this](engine::core::Name name, const std::string &text) {
			return ApplyRenderingProfileText(name, text);
		});
		if (!ApplyRenderingProfileText(profile, afterText)) {
			error = "the edited profile could not be read back";
			return false;
		}
		Commands->RecordRenderingProfile(
			attributed, profile, std::move(beforeText), std::move(afterText), std::move(description)
		);
		return true;
	}
}
