// What a viewport's `adornments` pass draws: every adornment instance of the
// world on show, the diagnostic lines the editor adds to it, what baked probes
// hold, and the paint of surface masks.
//
// Resolving is all that happens here. `render::AdornmentGeometry` keeps its rows
// while nothing moved, and the pass uploads them only when they change.

#include "EditorState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/View.hpp>
#include <engine/render/diagnostics/RuntimeDiagnostics.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <span>
#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>
#include <utility>

namespace studio {

	void Editor::ResolveAdornments(size_t viewport, WorldId world, engine::render::View &view) {
		// The thumbnail slot sits past the last panel and shows no tools.
		if (viewport >= State->Adornments.size() || !world.IsValid() || Universe->IsRemote(world)) return;
		ENGINE_PROFILE_CAT("adornment geometry", engine::core::ProfileCategory::Render);

		const ViewportState *extra = ExtraAt(viewport);
		const ViewportDiagnostics &diagnostics =
			extra != nullptr ? extra->Diagnostics : MainViewportDiagnostics;
		std::vector<engine::render::AdornmentLine> &lines = State->DiagnosticLines;
		lines.clear();

		if (diagnostics.FrustumLocked) {
			// The captured camera, pose and lens, so the marker stays fixed in the
			// world while the inspection camera moves around it.
			const engine::scene::Camera marker = diagnostics.FrozenLens.value_or(view.Camera);
			float aspect = diagnostics.FrozenAspectRatio;
			if (!(aspect > 0.0f))
				aspect =
					view.Target != nullptr && view.Target->Height > 0
						? static_cast<float>(view.Target->Width) / static_cast<float>(view.Target->Height)
						: 1.0f;
			engine::render::AppendCameraLockAdornment(lines, diagnostics.FrozenFrustum, marker, aspect, 8.0f);
		}

		engine::render::AdornmentGeometry &geometry = State->Adornments[viewport];
		ProbeView &probes = State->Probes[viewport];
		Universe->Enter(world, [&](engine::ecs::Store &store) {
			const auto *drawList =
				diagnostics.ShowLightInfluence ? store.Resource<engine::render::DrawList>() : nullptr;
			if (drawList != nullptr) {
				const engine::core::Vector3 eye =
					diagnostics.FrustumLocked
						? engine::scene::ViewerOf(
							  diagnostics.FrozenFrustum, diagnostics.FrozenLens.value_or(view.Camera)
						  )
							  .Position
						: view.SeenFrom().Position;
				(void)engine::render::CollectLights(store, eye, DiagnosticLights);
				LightPathProbes.Build(DiagnosticLights, drawList->Instances);
				for (const engine::render::LightProbeSegment &segment : LightPathProbes.Segments())
					lines.push_back(segment.Line);
			}
			std::shared_ptr<const std::vector<engine::render::AdornmentFace>> faces;
			ShowMaskPaint(viewport, store, view.CameraFrame.Position, lines, faces);
			// What is selected is so in one world.
			const bool here = world == SelectionWorld;
			probes.Build(
				store,
				ShowProbes,
				here ? std::span<const engine::ecs::Entity>(Selection)
					 : std::span<const engine::ecs::Entity>{},
				lines
			);
			geometry.Build(store, lines, std::move(faces));
		});
		view.LightProbeOrbs = probes.Lights;
		view.ReflectionProbeOrbs = probes.Reflections;
		view.Adornments = &geometry;
	}
}
