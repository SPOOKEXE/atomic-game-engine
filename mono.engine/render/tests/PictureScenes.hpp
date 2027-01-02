#pragma once

// A mirror and a passage, for tests and measurements of what they show.

#include <engine/render/Renderer.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <stdexcept>

namespace engine::render::test {

	// An upright mirror that looks along Z, and the part it is on.
	struct MirrorScene {
		SurfaceView Surface;
		scene::DrawInstance Part;

		// @param wide, high  Half its sides, in metres.
		MirrorScene(
			const core::CFrame &camera,
			const core::Vector3 &centre,
			float wide,
			float high,
			uint32_t pixelsWide,
			uint32_t pixelsHigh,
			float farPlane = 1000.0f
		) {
			scene::SurfacePane pane;
			pane.Centre = centre;
			pane.Normal = {0.0f, 0.0f, 1.0f};
			pane.First = {wide, 0.0f, 0.0f};
			pane.Second = {0.0f, high, 0.0f};
			pane.FarPlane = farPlane;
			const auto eye = scene::ReflectCamera(pane, camera, {});
			// Benchmarks use this too, and they have no `REQUIRE`.
			if (!eye.Renders) throw std::runtime_error("the camera does not see the mirror");
			Surface.Frame = eye.Frame;
			Surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
			Surface.PaneCentre = pane.Centre;
			Surface.PaneNormal = pane.Normal;
			Surface.PaneFirst = pane.First;
			Surface.PaneSecond = pane.Second;
			Surface.PaneFar = farPlane;
			Surface.Width = pixelsWide;
			Surface.Height = pixelsHigh;
			Part.Source = 2;
			Part.Frame.Position = centre - core::Vector3{0.0f, 0.0f, 0.05f};
			Part.HalfExtent = {wide, high, 0.05f};
			Part.Surface = 0;
		}
	};

	// Two mouths of one world that look the same way: flat ones for a box, else round.
	inline scene::WormholeState PassageScene(
		scene::WormholeShape shape,
		const core::Vector3 &from,
		const core::Vector3 &to,
		const core::Vector2 &half
	) {
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{from};
		pair.FrameB = core::CFrame{to};
		pair.EntityA = 71;
		pair.EntityB = 72;
		pair.Shape = shape;
		if (shape == scene::WormholeShape::Box) {
			pair.Size = {half.X, half.Y, 0.01f};
			pair.Depth = pair.Softness = 0.01f;
		} else {
			pair.Size = {half.X, half.Y, half.X};
			pair.Depth = 0.3f;
			pair.Softness = 0.1f;
		}
		return pair;
	}
}
