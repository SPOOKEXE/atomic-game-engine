// The view's impostors: the parts far enough away to be one, drawn into the
// G-buffer after the plants, and the frame's share of baking. Plants past their
// last mesh are drawn by the `foliage` node with the rest of theirs.

#include "capture/ViewPreparation.hpp"
#include "capture/ViewRecording.hpp"
#include "impostor/PartImpostors.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/presentation/QualityScales.hpp>

#include <cmath>
#include <memory>

namespace engine::render {
	void ViewRecording::RegisterImpostorNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("impostors"), &ViewRecording::RecordNodeImpostors);
	}

	bool ViewRecording::RecordNodeImpostors(const graph::RunContext &context) {
		if (State->Impostors == nullptr) return true;
		ENGINE_PROFILE_CAT("impostors", core::ProfileCategory::Render);
		EnterNamedPass(context.Name);
		PartImpostors *const parts = State->PartImpostorDraws.get();
		if (parts != nullptr && parts->Draws() && parts->Send(*State, Live.Command)) {
			TargetFormats formats;
			SDL_GPURenderPass *const pass = OpenSurfacePass(formats);
			if (pass == nullptr) return false;
			Result.DrawCalls +=
				parts->Draw(*State, Live.Command, pass, Prepared.Matrices.ViewProjection, formats);
			Result.Triangles += uint64_t(parts->Counts().Shown) * 2;
			SDL_EndGPURenderPass(pass);
		}
		// After every draw of an atlas that may be baked again or let go.
		State->Impostors->Step(*State, Live.Command);
		State->ActivePipeline = {};
		return true;
	}

	PartPictureLook ViewRecording::PartPictureLookOf(
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		float scale,
		uint32_t height,
		std::span<const uint8_t> drawn
	) const {
		const float detail = QualityScalesOf(State->Quality).Detail;
		return {
			.Used = true,
			.ViewProjection = viewProjection,
			.Eye =
				{.Position = eye,
				 .Focal = 0.5f * float(height) * std::abs(scale) * detail,
				 .Flat = ImpostorEye(viewProjection).w == 0.0f,
				 .Detail = detail},
			.Drawn = drawn,
		};
	}

	void ViewRecording::PreparePartPictures(std::span<const PartPictureLook> looks) {
		if (State->PartImpostorDraws == nullptr || !GraphEnabled(core::Name("impostors")) ||
			!Input.Source->ObjectLabels.empty())
			return;
		State->PartImpostorDraws->SelectPictures(
			*State,
			Live.Command,
			*Input.Source,
			Prepared.SceneReflected,
			looks,
			State->SceneInstances.data() == Prepared.Instances.data() ? Prepared.InstanceRevision : 0
		);
	}

	void ViewRecording::HidePartPicture(size_t picture, std::vector<uint8_t> &mask) const {
		if (State->PartImpostorDraws != nullptr)
			State->PartImpostorDraws->Hide(picture, Prepared.SceneReflected, mask);
	}

	void ViewRecording::DrawPartPicture(
		SDL_GPURenderPass *pass,
		size_t picture,
		const LightingUniforms &lighting,
		const FrameUniforms &frame,
		const glm::mat4 &viewProjection
	) {
		PartImpostors *const parts = State->PartImpostorDraws.get();
		if (parts == nullptr || !parts->DrawsPicture(picture)) return;
		ENGINE_PROFILE_CAT("picture.impostors", core::ProfileCategory::Portals);
		const TargetFormats formats = State->ActiveFormats;
		Result.DrawCalls += parts->DrawPicture(
			*State,
			Live.Command,
			pass,
			picture,
			viewProjection,
			LightForwardPicture(viewProjection, lighting),
			formats
		);
		Result.Triangles += uint64_t(parts->ShownInPicture(picture)) * 2;
		State->ActivePipeline = {};
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
	}

	bool ViewRecording::ImpostorsIdle() const {
		return State->Impostors == nullptr ||
			   (!State->Impostors->Pending() &&
				(State->PartImpostorDraws == nullptr || !State->PartImpostorDraws->Draws()));
	}

	void ViewPreparation::ChoosePartImpostors() {
		if (!Recording.GraphEnabled(core::Name("impostors"))) {
			if (State->PartImpostorDraws != nullptr) State->PartImpostorDraws->Clear();
			return;
		}
		if (State->Impostors == nullptr) State->Impostors = std::make_shared<ImpostorLibrary>();
		if (State->PartImpostorDraws == nullptr) State->PartImpostorDraws = std::make_shared<PartImpostors>();
		State->Impostors->Begin(State->Device, State->FrameCounter);
		// A label picture shows the mesh itself.
		if (!Input.Source->ObjectLabels.empty()) {
			State->PartImpostorDraws->Clear();
			return;
		}
		const glm::mat4 &projection = Prepared.BehaviourMatrices.Projection;
		const float detail = QualityScalesOf(State->Quality).Detail;
		const PartImpostorEye eye{
			.Position = Input.VisibilityCameraFrame.Position,
			.Focal = 0.5f * float(Prepared.SceneHeight) * std::abs(projection[1][1]) * detail,
			.Flat = projection[3][3] != 0.0f,
			.Detail = detail,
		};
		State->PartImpostorDraws->Select(
			*State, *Input.Source, eye, Prepared.Instances, State->DrawOrder, Prepared.OpaqueCount, Facts
		);
	}
}
