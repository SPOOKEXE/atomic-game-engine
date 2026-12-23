// The transfer stage, and the CPU stages that resolve before it.
//
// **Every one of these is a node the graph reaches, and none of them opens a
// render pass.** The CPU stages have already run - `ViewPreparation::Begin`
// culls, filters and orders before any handler is called - so what they do
// here is close their timing span and hand back the wall time the entity
// stage measured for them. See `ViewRecording::FinishCpuNode`.

#include "capture/ViewRecording.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

namespace engine::render {

	void ViewRecording::RegisterUploadNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		// **The CPU half of the pipeline, named rather than blank.** Frustum
		// culling, distance culling, tag filtering and the draw-order sort all
		// ran in `Begin`; these are the nodes the frame graph attributes them to,
		// and without them those hundreds of microseconds read as a hole at the
		// top of the frame.
		for (const char *kind :
			 {"world", "camera", "entities", "cull-frustum", "cull-distance", "filter-tag", "order-draw"}) {
			frameNodes.Set(core::Name(kind), &ViewRecording::RecordNodeCpuStage);
		}

		frameNodes.Set(core::Name("mesh-residency"), &ViewRecording::RecordNodeMeshResidency);

		frameNodes.Set(core::Name("delta-upload"), &ViewRecording::RecordNodeDeltaUpload);

		frameNodes.Set(core::Name("select-lod"), &ViewRecording::RecordNodeSelectLod);
	}

	bool ViewRecording::RecordNodeCpuStage(const graph::RunContext &context) {
		return FinishCpuNode(context);
	}

	bool ViewRecording::RecordNodeMeshResidency(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		const auto *scheduled = ScheduledFor(context.Node);
		return RecordMeshResidency(
			scheduled != nullptr && scheduled->Queue == graph::ExecutionQueue::Graphics
		);
	}

	bool ViewRecording::RecordNodeDeltaUpload(const graph::RunContext &context) {
		const auto recordUploads = [this, &context] {
			const auto *scheduled = ScheduledFor(context.Node);
			return RecordUploads(scheduled != nullptr && scheduled->Queue == graph::ExecutionQueue::Graphics);
		};

		EnterNamedPass(context.Name);
		return recordUploads();
	}

	bool ViewRecording::RecordNodeSelectLod(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		const scene::CameraMatrices visibility =
			Input.Source->Projection
				? scene::ResolveSurfaceCamera(Input.VisibilityCameraFrame, *Input.Source->Projection)
				: scene::ResolveCamera(
					  Input.VisibilityCameraFrame,
					  Input.Camera,
					  float(Prepared.OutputWidth) / float(Prepared.OutputHeight)
				  );
		return State->DispatchLodSelection(
			Live.Command,
			visibility.ViewProjection,
			Input.VisibilityCameraFrame.Position,
			Prepared.SceneWidth,
			Prepared.SceneHeight
		);
	}
}
