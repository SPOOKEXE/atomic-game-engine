#pragma once

#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/render/portal/PortalImageRuntime.hpp>

namespace engine::world {
	class HostLink;
}
namespace engine::render {
	// Host policy resolves authored destination names to the correct player replica.
	// Remote endpoints must already be authenticated and registered with the universe.
	struct PortalImageDestination {
		// Authored world name used by the source portal.
		core::Name Authored;
		// Resolved world instance that produces the image.
		world::WorldId World;
	};

	// Borrowed only during SubmitEye. The body world can differ from the reply
	// owner while a successor waits; the camera is already in the destination.
	struct PortalEyeGeometrySource {
		// World whose copied rows describe the eye's body.
		world::WorldId World;
		// Body draw rows copied during SubmitEye.
		std::span<const scene::DrawInstance> Instances;
		// Joint poses referenced by the copied body rows.
		std::span<const core::CFrame> JointFrames;
	};

	// One render-owner adapter shared by all viewports. The universe's presentation
	// bus is configured by the host before use. Universe and renderer outlive this
	// object; remove worlds/viewports before destroying their associated state.
	class PortalImageHost {
	  public:
		// Monotonic clock used for capture leases and request expiry.
		using Time = PortalImageInbox::Time;
		// A supplied library outlives this host; otherwise all producers share a host-owned one.
		PortalImageHost(
			world::Universe &universe,
			Renderer &renderer,
			ShaderLibrary *shaders = nullptr,
			bool postProcessing = true
		);
		~PortalImageHost();
		PortalImageHost(const PortalImageHost &) = delete;
		PortalImageHost &operator=(const PortalImageHost &) = delete;
		// Advertise this local world's producer without requiring a local viewport.
		// Host control traffic authenticates and distributes the returned endpoint.
		world::PresentationAddress Serve(world::WorldId world);
		// Applies to existing and subsequently opened local producers for this world.
		// Bindings are copied and retire with RemoveWorld or Clear.
		void SetContentOwner(
			world::WorldId world, core::Name owner, std::span<const WorldContentOwner> foreign = {}
		);
		// Service an inherited, trusted driver link outside world ticks. False means
		// stop or disconnect; the caller ends its product loop before another tick.
		bool PumpDriverLink(world::HostLink &link);
		// Trusted connection adapter: creates and retires remote route worlds.
		world::PresentationStatus AcceptDriverRoutes(const world::PresentationDirectory &directory);
		// Submits admitted portal demands after resolving authored destinations.
		size_t Submit(
			world::WorldId source,
			size_t viewSlot,
			std::span<const PortalImageDemand> demands,
			std::span<const PortalImageDestination> destinations,
			Time now
		);
		// Selects the shared eye graph and submits a mapped camera to a named
		// destination. World fields become the local image owner's identity.
		// A missing destination retires the viewport image and selects the empty eye graph.
		// After Pump, refresh EyeImage with Image(view.Slot, view.EyeImageKey).
		size_t SubmitEye(
			world::WorldId source,
			const PortalImageDestination &destination,
			View &view,
			const PortalImageDemandSettings &settings,
			Time now,
			const PortalEyeGeometrySource &geometry = {},
			bool transferEye = false
		);
		// Pump once after submitting all demanded views. CPU snapshots remain joined
		// to their destination presentation; only owned messages cross worlds.
		// Only the named world may borrow an already completed presentation. Other
		// producers must run PreRender before capturing their draw rows.
		PortalProducerProgress Pump(
			float frameSeconds,
			float alpha,
			Time now,
			world::WorldId presentedWorld = {},
			world::WorldId alsoPresentedWorld = {}
		);
		// Latest inbox totals, accumulated while Pump already visits each source.
		PortalInboxUsage InboxUsage() const;
		// Render a view to submit queued groups even when displayed pixels are cached.
		bool HasPendingUploads() const;
		// Borrows the latest accepted image for a viewport portal, or zero.
		uint64_t Image(size_t viewSlot, core::Name portal) const;
		// Requires a completed current request. Pump first to retire expired receipts.
		uint64_t CurrentImage(size_t viewSlot, core::Name portal) const;
		// Accepted image and camera for this viewport, including retained replies
		// while a newer request is pending. Pump first; the copy does not own pixels.
		std::optional<PortalImageCapture> Capture(size_t viewSlot, core::Name portal) const;
		// Call after authenticated route replacement when the carrying connection
		// changes. Retained images and topology keep their original expiry times.
		void RestartRequests();
		// Retires images and jobs owned by one viewport.
		void RemoveViewport(size_t viewSlot);
		// Collect owned live endpoints if rename cleanup can leave other work untouched.
		bool RenameReceipts(world::WorldId world, std::vector<world::PresentationAddress> &receipts) const;
		// Retires producer and destination state for one world.
		void RemoveWorld(world::WorldId world, core::Name previousName = {});
		// Retires all cached images, routes and pending jobs.
		void Clear();

	  private:
		struct Impl;
		std::unique_ptr<Impl> State;
	};
}
