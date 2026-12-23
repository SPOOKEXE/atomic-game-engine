#pragma once

// Pointer pixels to world rays, for `Camera:ViewportPointToRay` and its kin.
//
// A camera's own transform and lens say where it looks. The image size comes
// from whoever draws the world: `ActiveCamera` carries it for the live camera.
// A host that presents a world from an eye the camera row does not hold, such
// as Studio's edit viewport, writes a `PresentedView` so scripts in that world
// map the pointer through the eye that was actually drawn.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The live camera's image in the logical pixels the interface and the pointer
	// use, on a display where those are not physical ones. `SetViewportSize`
	// writes it. Never saved: it describes a host's screen, not the world.
	struct ViewportPoints {
		// Logical width and height.
		core::Vector2 Size;
	};

	// The eye, lens and image a host last presented one camera through.
	//
	// A resource that stays between frames, unlike `ViewEye`, so a script
	// running outside the draw reads the view the pointer was over. Never
	// saved: it describes a host's panel, not the world.
	struct PresentedView {
		// The camera this view stands in for. Null disables it.
		ecs::Entity Camera;

		// Where the presented image was drawn from.
		core::CFrame Frame;

		// Vertical field of view of the presented image, in radians. Zero takes the
		// camera's own lens.
		float FieldOfViewRadians = 0.0f;

		// The presented image's size, in the pixels `GetMouseLocation` reports.
		core::Vector2 Size;
	};

	// What a camera maps pointer pixels through.
	struct CameraViewport {
		// The eye.
		core::CFrame Frame;

		// The lens.
		Camera Lens;

		// The image size in pixels. Zero when nothing has drawn this camera.
		core::Vector2 Size;
	};

	// Resolves the eye, lens and image size one camera maps pixels through.
	//
	// A `PresentedView` naming the camera wins. Otherwise the eye is
	// `ResolveViewEye`'s, the lens is the camera's, and the size is the
	// `ActiveCamera` viewport when this is the live camera, else the camera's
	// fixed `ImageWidth` and `ImageHeight`.
	//
	// @param store  The world holding the camera.
	// @param camera The camera.
	// @param[out] viewport The resolved view.
	// @return False when the instance is not a live camera.
	bool ResolveCameraViewport(const ecs::Store &store, ecs::Entity camera, CameraViewport &viewport);

	// The ray from the eye through one pixel of the image.
	//
	// Pixels count from the top-left. The origin sits `depth` metres along the
	// ray from the eye and the direction is unit length, which is Roblox's
	// `Camera:ViewportPointToRay`. An image of zero size gives the look ray. A camera
	// without a vanishing point gives parallel rays from the plane of the eye.
	//
	// @param viewport The resolved view.
	// @param point    The pixel.
	// @param depth    How far from the eye the ray starts, in metres.
	// @return The ray.
	core::Ray ViewportPointToRay(const CameraViewport &viewport, core::Vector2 point, float depth = 0.0f);

	// The pixel a world position is drawn at, the reverse of `ViewportPointToRay`.
	//
	// @param position   A world position.
	// @param[out] point The pixel. Outside the image for a position beside the view.
	// @return How far in front of the eye the position is, along the view. Zero or
	//         less is behind it, and `point` is then the image's middle. An image of
	//         no size answers zero.
	// @since v0.28
	float
	WorldToViewportPoint(const CameraViewport &viewport, const core::Vector3 &position, core::Vector2 &point);
}
