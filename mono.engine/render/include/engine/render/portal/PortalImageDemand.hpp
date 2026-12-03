#pragma once

#include <engine/render/SurfaceView.hpp>
#include <engine/render/View.hpp>
#include <engine/render/portal/PortalImageImport.hpp>

namespace engine::render {
	// Pixel and recursion limits used while planning portal captures.
	struct PortalImageDemandSettings {
		// Requested capture width in pixels.
		uint32_t Width = 0;
		// Requested capture height in pixels.
		uint32_t Height = 0;
		// Maximum allowed width or height after demand planning.
		uint32_t MaximumExtent = MAX_PORTAL_IMAGE_EXTENT;
		// Maximum number of nested portal crossings to request.
		uint32_t RecursionDepth = 2;
		// Pixel ceiling shared by the root and recursive captures.
		uint32_t PixelBudget = MAX_PORTAL_IMAGE_PIXELS;
	};

	// One destination capture and its binding to a visible portal.
	struct PortalImageDemand {
		// Stable name of the receiving world.
		core::Name DestinationWorld;
		// Local portal view that will consume the result.
		PortalView Portal;
		// Copied request sent to the destination producer.
		PortalImageRequest Request;
		// Local renderer binding for the accepted image.
		PortalImageBinding Binding;
	};

	// The pose is already in the eye's destination world. Builds an owned camera
	// demand without source geometry or a seam plane. Sampling maps destination-world
	// positions to the capture clip space. Unchanged output on refusal.
	PortalDemandStatus BuildPortalEyeDemand(
		core::Name cameraKey,
		const View &eye,
		const PortalImageDemandSettings &settings,
		PortalImageDemand &demand
	);

	// Maps source-owned ordinary rows crossing directly into destination. Camera
	// culling is deliberately absent: an eye beyond the mouth can see its far half.
	// An eye in the source's authored world carries the live or held local body
	// in source coordinates so its producer can forward that pose into child views.
	// Foreign rows and local synthetic copies are omitted. Output is transactional;
	// no crossing geometry produces an empty payload, not an encoded empty picture.

	// Encodes the retained body's draw rows for an eye whose destination is the
	// store's own world; any other destination gets no rows. Refusal leaves `out`
	// unchanged and explains the reason in `error`.
	bool CollectPortalEyeGeometry(
		ecs::Store &store,
		core::Name destination,
		std::span<const scene::DrawInstance> instances,
		std::span<const core::CFrame> joints,
		std::vector<std::byte> &out,
		std::string &error
	);
}
