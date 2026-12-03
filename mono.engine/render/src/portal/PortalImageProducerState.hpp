// PortalImageProducer::Impl, the producer state shared by the producer and pump sources.
#pragma once

#include "portal/PortalImageRuntimeInternal.hpp"

namespace engine::render {
	struct PortalImageProducer::Impl {
		Impl(
			world::Universe &universe,
			Renderer &renderer,
			world::WorldId world,
			world::PresentationAddress requests,
			core::Name ownerName,
			PortalResidentImages *resident
		)
			: Universe(universe), Render(renderer), World(world), Requests(std::move(requests)),
			  OwnerName(ownerName), Resident(resident), ContentOwner(OwnerName) {}

		world::Universe &Universe;
		PortalRenderOperations Render;
		world::WorldId World;
		world::PresentationAddress Requests;
		core::Name OwnerName;
		PortalResidentImages *Resident = nullptr;
		const world::PresentationBindings *EndpointBindings = nullptr;
		core::Name ContentOwner = OwnerName;
		std::unique_ptr<ShaderLibrary> OwnedShaders;
		ShaderLibrary *Shaders = nullptr;
		bool PostProcessing = true;
		bool EyeDiagnostic = std::getenv("PORTAL_EYE_PRODUCER_DIAGNOSTIC") != nullptr;
		size_t EyeDiagnosticCount = 0;
		std::vector<core::Name> GuiShaders;
		uint64_t GuiShaderSignature = 0;
		std::vector<WorldContentOwner> ForeignContentOwners;
		EditableImageUploader EditableImages;
		EditableMeshUploader EditableMeshes;
		std::optional<Time> LastTime;
		std::array<bool, 4> PipelineReady{};
		WorldViewFrame WorldFrame;
		struct PresentationFrame {
			std::vector<scene::DrawInstance> EntranceRows;
			std::optional<int16_t> Entrance;
			// Each capture owns one clock. Imported body packets replace this
			// destination clock so their materials and temporal passes agree.
			double PresentationSeconds = 0;
			WorldCameraFrame Camera;
			std::vector<SurfaceView> Surfaces;
			InterfacePass Interface;
			bool InterfaceReady = false;
		};
		std::array<PresentationFrame, MAX_WAITING_CAPTURES> Frames;
		static constexpr size_t MAX_CAPTURE_WORLD_DEPENDENCIES = 256;
		struct Capture {
			world::PresentationAddress ReplyTo;
			std::vector<std::string> WorldDependencies;
			size_t WorldDependencyBytes = 0;
			bool WorldDependenciesKnown = true;
			bool WorldProvenanceComplete = false;
			PortalImageReply Reply;
			std::vector<std::byte> Wire;
			bool TransferEye = false;
			uint64_t Token = 0;
			std::array<uint64_t, MAX_PORTAL_TRANSPARENT_LAYERS + 1> LayerTokens{};
			uint64_t OverlayToken = 0;
			PortalCaptureTreeEndpoint Producer;
			PortalCaptureLenses Lenses;
			std::optional<PortalCaptureTree> Tree;
			Time Deadline;
		};
		static void RetainWorld(Capture &capture, std::string_view world) {
			constexpr size_t MAX_BYTES = 16384;
			if (!capture.WorldDependenciesKnown || world.empty() ||
				std::find(capture.WorldDependencies.begin(), capture.WorldDependencies.end(), world) !=
					capture.WorldDependencies.end())
				return;
			if (capture.WorldDependencies.size() == MAX_CAPTURE_WORLD_DEPENDENCIES ||
				world.size() > MAX_BYTES - capture.WorldDependencyBytes) {
				capture.WorldDependenciesKnown = false;
				capture.WorldDependencies.clear();
				return;
			}
			try {
				capture.WorldDependencies.emplace_back(world);
			} catch (const std::bad_alloc &) {
				capture.WorldDependenciesKnown = false;
				capture.WorldDependencies.clear();
				return;
			}
			capture.WorldDependencyBytes += world.size();
		}
		void RetainContentWorlds(Capture &capture) const {
			const auto add = [&](core::Name world) {
				if (world.IsValid()) RetainWorld(capture, world.Text());
			};
			add(ContentOwner);
			for (const auto &binding : ForeignContentOwners) {
				add(binding.World);
				add(binding.Owner);
			}
		}
		std::vector<Capture> Captures;
		std::vector<Capture> FailureReplies;
		struct Child {
			PortalImageDemand Demand;
			world::PresentationAddress Producer;
			uint64_t RequestId = 0;
			PortalImageVersion Version;
			std::optional<PortalCaptureTree> Tree;
			PortalCaptureTreeEdge Edge;
		};
		struct Job {
			PortalImageRequest Request;
			Capture Output;
			View Viewpoint;
			size_t Slot = 0;
			bool Collected = false;
			bool ViewPrepared = false;
			bool Waiting = false;
			bool KeepChildren = false;
			PortalImageStatus FailureStatus = PortalImageStatus::Unavailable;
			std::vector<Child> Children;
			std::vector<PortalView> Portals;
			uint64_t LocalPixels = 0;
			std::string Failure;
		};
		struct PendingSlot {
			std::optional<Job> Work;
			world::PresentationAddress Replies;
			std::unique_ptr<PortalImageSource> Source;
			bool PayloadSource = false;
		};
		std::array<PendingSlot, MAX_WAITING_CAPTURES> Pending;
		void Finish(size_t slot, bool keepChildren = false) {
			auto &pending = Pending[slot];
			if (pending.Source && !keepChildren) pending.Source->Clear();
			pending.Work.reset();
		}

		void Cancel(Capture &capture) {
			Render.CancelResourceImage(capture.OverlayToken);
			capture.OverlayToken = 0;
			Render.CancelResourceImage(capture.Token);
			capture.Token = 0;
			for (auto &token : capture.LayerTokens) {
				Render.CancelResourceImage(token);
				token = 0;
			}
		}
		bool CollectLayers(Capture &capture, Time now) {
			std::array tokens{
				capture.Token,
				capture.LayerTokens[0],
				capture.LayerTokens[1],
				capture.LayerTokens[2],
				capture.OverlayToken
			};
			const bool overlay = capture.OverlayToken != 0;
			const size_t colourCount = overlay ? 5 : 4;
			auto images = Render.TakeResourceImages(std::span(tokens).first(colourCount));
			if (!images && now < capture.Deadline) return false;
			Cancel(capture);
			capture.Reply.Status = PortalImageStatus::Failed;
			capture.Reply.Diagnostic =
				images ? "destination layer capture failed" : "destination layer capture expired";
			if (!images) return true;
			const auto &opaque = images->front();
			for (size_t index = 0; index < colourCount; ++index) {
				const auto &image = (*images)[index];
				if (image.Status != ResourceImageStatus::Ok || image.CaptureFrame == 0 ||
					image.CaptureFrame != opaque.CaptureFrame || image.Width != opaque.Width ||
					image.Height != opaque.Height ||
					image.Depth.size() != (index < 4 ? size_t(image.Width) * image.Height * 4 : 0) ||
					image.Normal.size() != (index == 0 ? size_t(image.Width) * image.Height * 4 : 0) ||
					image.AmbientResponse.size() !=
						(index == 0 ? size_t(image.Width) * image.Height * 16 : 0) ||
					image.LightingBaseline.size() !=
						(index == 0 ? size_t(image.Width) * image.Height * 16 : 0) ||
					image.DirectionalResponse.size() !=
						(index == 0 ? size_t(image.Width) * image.Height * 16 : 0))
					return true;
			}
			const auto &overflow = (*images)[3];
			if (std::any_of(overflow.Depth.begin(), overflow.Depth.end(), [](std::byte value) {
					return value != std::byte{};
				})) {
				capture.Reply.Status = PortalImageStatus::BudgetExceeded;
				capture.Reply.Diagnostic = "destination transparency exceeds two ordered layers";
				core::Metrics::Count("render.portal_images.layer_overflow", 1);
				return true;
			}
			capture.Reply.Status = PortalImageStatus::Ok;
			capture.Reply.Diagnostic.clear();
			PortalImageLayerSet layers;
			layers.Lenses = std::move(capture.Lenses);
			layers.Transparent.resize(MAX_PORTAL_TRANSPARENT_LAYERS);
			for (size_t index = 0; index <= MAX_PORTAL_TRANSPARENT_LAYERS; ++index) {
				auto &reply = index == 0 ? layers.Opaque : layers.Transparent[index - 1];
				auto &image = (*images)[index];
				reply = capture.Reply;
				reply.Width = image.Width;
				reply.Height = image.Height;
				reply.RowStride = image.RowStride;
				reply.Pixels = std::move(image.Pixels);
				reply.Depth = std::move(image.Depth);
				reply.PixelHash = assets::Hasher::Of(reply.Pixels);
				reply.DepthHash = assets::Hasher::Of(reply.Depth);
				if (index == 0) {
					reply.Normal = std::move(image.Normal);
					reply.AmbientResponse = std::move(image.AmbientResponse);
					reply.LightingBaseline = std::move(image.LightingBaseline);
					reply.DirectionalResponse = std::move(image.DirectionalResponse);
					reply.NormalHash = assets::Hasher::Of(reply.Normal);
					reply.AmbientResponseHash = assets::Hasher::Of(reply.AmbientResponse);
					reply.LightingBaselineHash = assets::Hasher::Of(reply.LightingBaseline);
					reply.DirectionalResponseHash = assets::Hasher::Of(reply.DirectionalResponse);
				}
			}
			if (overlay) {
				layers.SpatialOverlay = capture.Reply;
				auto &reply = *layers.SpatialOverlay;
				auto &image = (*images)[4];
				reply.Width = image.Width;
				reply.Height = image.Height;
				reply.RowStride = image.RowStride;
				reply.Pixels = std::move(image.Pixels);
				reply.PixelHash = assets::Hasher::Of(reply.Pixels);
			}
			std::string error;
			bool encoded = false;
			if (capture.Tree) {
				capture.Tree->Nodes.front().Layers = std::move(layers);
				encoded = EncodePortalCaptureTree(*capture.Tree, capture.Wire, error);
				for (const auto &node : capture.Tree->Nodes)
					RetainWorld(capture, node.Producer.World);
				capture.WorldProvenanceComplete = true;
				capture.Tree.reset();
			} else {
				encoded = EncodePortalImageLayerSet(layers, capture.Wire, error);
			}
			if (!encoded) {
				capture.Reply.Status = PortalImageStatus::Failed;
				capture.Reply.Diagnostic = "destination layer encoding failed: " + error;
			}
			return true;
		}

		world::PresentationStatus Send(Capture &capture, PortalProducerProgress &progress) {
			if (capture.Wire.empty()) {
				if (capture.Reply.Status != PortalImageStatus::Ok) {
					capture.Reply.CaptureLighting.reset();
					capture.Tree.reset();
				}
				std::string error;
				if (!EncodePortalImageReply(capture.Reply, capture.Wire, error)) {
					++progress.Refused;
					return world::PresentationStatus::Invalid;
				}
				// Keep one canonical owned image while transport is full. Retrying
				// does not hash, encode, copy GPU pixels or redraw the world again.
				std::vector<std::byte>().swap(capture.Reply.Pixels);
				std::vector<std::byte>().swap(capture.Reply.Depth);
				std::vector<std::byte>().swap(capture.Reply.Normal);
				std::vector<std::byte>().swap(capture.Reply.AmbientResponse);
				std::vector<std::byte>().swap(capture.Reply.LightingBaseline);
				std::vector<std::byte>().swap(capture.Reply.DirectionalResponse);
			}
			const auto priority = capture.TransferEye ? world::PresentationPriority::TransferEye
													  : world::PresentationPriority::Routine;
			std::array<std::string_view, 1 + MAX_CAPTURE_WORLD_DEPENDENCIES + MAX_PORTAL_CAPTURE_TREE_NODES>
				references;
			std::optional<std::span<const std::string_view>> worldReferences;
			if (capture.WorldDependenciesKnown && (capture.WorldProvenanceComplete || capture.Tree) &&
				(!capture.Tree || capture.Tree->Nodes.size() <= MAX_PORTAL_CAPTURE_TREE_NODES)) {
				size_t count = 0;
				if (!capture.Producer.World.empty()) references[count++] = capture.Producer.World;
				for (const auto &dependency : capture.WorldDependencies)
					references[count++] = dependency;
				if (capture.Tree)
					for (const auto &node : capture.Tree->Nodes)
						references[count++] = node.Producer.World;
				worldReferences = std::span(references).first(count);
			}
			const auto status = Universe.SendPresentation(
				World,
				Requests,
				capture.ReplyTo,
				capture.Reply.Key.RequestId,
				capture.Wire,
				priority,
				worldReferences
			);
			if (EyeDiagnostic && capture.Reply.Key.PortalKey == "viewport-eye" && EyeDiagnosticCount++ < 64)
				ENGINE_WARN(
					"portal eye producer send world={} request={} reply_status={} transport={} bytes={} "
					"diagnostic={}",
					Requests.World,
					capture.Reply.Key.RequestId,
					static_cast<int>(capture.Reply.Status),
					static_cast<int>(status),
					capture.Wire.size(),
					capture.Reply.Diagnostic
				);
			if (status == world::PresentationStatus::Ok) {
				++progress.Sent;
				ENGINE_TRACE(
					"portal image sent: {} {} request {} bytes {} diagnostic {}",
					capture.ReplyTo.Channel,
					Requests.World,
					capture.Reply.Key.RequestId,
					capture.Wire.size(),
					capture.Reply.Diagnostic
				);
			} else {
				++progress.Refused;
			}
			return status;
		}
		void SendFailure(Capture &capture, PortalProducerProgress &progress) {
			// Failed requests need delivery too. Bound retries separately so a full
			// reply mailbox cannot consume the GPU capture slots.
			if (Send(capture, progress) == world::PresentationStatus::Full &&
				FailureReplies.size() < MAX_WAITING_CAPTURES) {
				FailureReplies.push_back(std::move(capture));
			}
		}
	};
}
