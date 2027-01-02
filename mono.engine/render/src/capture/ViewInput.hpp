#pragma once

// What the caller asks of one view, read-only for the whole recording.
//
// `PreparedView` is what is worked out from it and `RecordingState` what the
// passes do about it.

#include "RenderTypes.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::render {
	// One view, exactly as `Renderer::RenderView` was asked for it. Borrowed
	// spans and pointers, so it lives no longer than that call.
	struct ViewInput {
		core::CFrame CameraFrame;
		core::CFrame VisibilityCameraFrame;
		scene::Camera Camera;
		// Where `CameraFrame` and `VisibilityCameraFrame` see the picture from: what a
		// distance or an angle to a surface is measured from.
		scene::Viewer Viewer;
		scene::Viewer VisibilityViewer;
		std::span<const scene::DrawInstance> Instances;
		std::span<const core::CFrame> JointFrames;
		OverlayImage *Overlay = nullptr;
		std::span<const SurfaceView> Surfaces;
		FrameOverlayHook *GameInterfaceHook = nullptr;
		FrameOverlayHook *HostOverlayHook = nullptr;
		const SceneTarget *Target = nullptr;
		size_t TargetSlot = 0;
		const View *Source = nullptr;
		std::span<const ParticleBatch> Particles;
		std::span<const effects::RibbonVertex> RibbonVertices;
		std::span<const effects::RibbonRun> RibbonRuns;
		std::span<const SceneLight> Lights;
		bool Present = false;
		core::Name Pipeline;
		uint64_t World = 0;

		// What the caller saw change. `PreparedView::Damage` is what the passes go by.
		PresentationDamage Damage;
	};
}
