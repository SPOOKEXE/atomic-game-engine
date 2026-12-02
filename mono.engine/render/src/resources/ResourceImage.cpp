#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "SecondSurfaceDepth.hpp"
#include "capture/AmbientOcclusionCapture.hpp"
#include "portal/PortalRendererTerminalObserver.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/resources/ResourceImageQueue.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <utility>

namespace engine::render {
	bool CanPublishResourceImage(const Renderer &renderer, uint64_t token, uint32_t width, uint32_t height) {
		const auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "CanPublishResourceImage");
		return token != 0 &&
			   std::any_of(
				   State->GraphResources.Images.begin(),
				   State->GraphResources.Images.end(),
				   [&](const RendererAccess::Impl::ResourceImageSlot &slot) {
					   return slot.Image.Request.Token == token && !slot.Cancelled &&
							  slot.Resident != nullptr &&
							  slot.Image.Request.Delivery == ResourceImageDelivery::Resident &&
							  slot.Image.Status == ResourceImageStatus::Ok && slot.Image.Width == width &&
							  slot.Image.Height == height &&
							  (slot.Phase == RendererAccess::Impl::ResourceImagePhase::Submitted ||
							   slot.Phase == RendererAccess::Impl::ResourceImagePhase::Ready);
				   }
			   );
	}

	uint64_t QueueResourceImage(
		Renderer &renderer,
		core::Name pipeline,
		core::Name node,
		size_t viewSlot,
		ResourceImageDelivery delivery,
		std::string expectedSnapshotId
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "QueueResourceImage");
		if (expectedSnapshotId.empty()) {
			uint64_t token = 0;
			return QueueResourceImages(
					   renderer, pipeline, std::span(&node, 1), viewSlot, delivery, std::span(&token, 1)
				   )
					   ? token
					   : 0;
		}
		if (State->GraphResources.NextResourceImageToken == 0) return 0;
		const ResourceImageRequest request{
			.Token = State->GraphResources.NextResourceImageToken,
			.Pipeline = pipeline,
			.Node = node,
			.ViewSlot = viewSlot,
			.Delivery = delivery,
			.ExpectedSnapshotId = std::move(expectedSnapshotId),
		};
		if (!RequestResourceImage(renderer, request)) return 0;
		return State->GraphResources.NextResourceImageToken++;
	}

	bool QueueResourceImages(
		Renderer &renderer,
		core::Name pipeline,
		std::span<const core::Name> nodes,
		size_t viewSlot,
		ResourceImageDelivery delivery,
		std::span<uint64_t> tokens
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "QueueResourceImages");
		if (nodes.empty() || nodes.size() > State->GraphResources.Images.size() ||
			tokens.size() != nodes.size())
			return false;
		std::array<ResourceImageRequest, std::tuple_size_v<decltype(State->GraphResources.Images)>>
			requests{};
		size_t next = 0;
		// Explicit caller tokens can occupy generated values. The slot array bounds live tokens.
		for (size_t attempt = 0; attempt < nodes.size() + State->GraphResources.Images.size(); ++attempt) {
			if (State->GraphResources.NextResourceImageToken == 0) return false;
			const uint64_t token = State->GraphResources.NextResourceImageToken++;
			const bool occupied = std::any_of(
				State->GraphResources.Images.begin(),
				State->GraphResources.Images.end(),
				[token](const RendererAccess::Impl::ResourceImageSlot &slot) {
					return slot.Phase != RendererAccess::Impl::ResourceImagePhase::Free &&
						   slot.Image.Request.Token == token;
				}
			);
			if (occupied) continue;
			requests[next] = {token, pipeline, nodes[next], viewSlot, delivery};
			if (++next != nodes.size()) continue;
			if (!RequestResourceImages(renderer, std::span(requests).first(next))) return false;
			for (size_t index = 0; index < next; ++index)
				tokens[index] = requests[index].Token;
			return true;
		}
		return false;
	}

	std::optional<ResourceImage> TakeResourceImage(Renderer &renderer, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "TakeResourceImage");
		if (State->Device != nullptr) {
			State->PollSceneFrames();
		}
		for (RendererAccess::Impl::ResourceImageSlot &slot : State->GraphResources.Images) {
			if (slot.Phase == RendererAccess::Impl::ResourceImagePhase::Ready &&
				slot.Image.Request.Token == token &&
				slot.Image.Request.Delivery == ResourceImageDelivery::CopiedPixels) {
				ResourceImage image = std::move(slot.Image);
				slot.Image = {};
				slot.Phase = RendererAccess::Impl::ResourceImagePhase::Free;
				return image;
			}
		}
		return {};
	}

	bool RequestResourceImage(Renderer &renderer, const ResourceImageRequest &request) {
		auto &State = RendererAccess::State(renderer);
		return RequestResourceImages(renderer, std::span(&request, 1));
	}

	bool RequestResourceImages(Renderer &renderer, std::span<const ResourceImageRequest> requests) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "RequestResourceImages");
		if (State->Device == nullptr || requests.empty() ||
			requests.size() > State->GraphResources.Images.size())
			return false;
		const auto &first = requests.front();
		const RendererAccess::Impl::InstalledPipeline *pipeline = State->PipelineFor(first.Pipeline);
		if (pipeline == nullptr || (first.Pipeline.IsValid() && first.Pipeline != pipeline->Name))
			return false;
		for (size_t index = 0; index < requests.size(); ++index) {
			const auto &request = requests[index];
			if (request.Token == 0 || !request.Node.IsValid() || request.Pipeline != first.Pipeline ||
				request.ViewSlot != first.ViewSlot || request.Delivery != first.Delivery ||
				(request.Delivery != ResourceImageDelivery::CopiedPixels &&
				 request.Delivery != ResourceImageDelivery::Resident))
				return false;
			for (size_t previous = 0; previous < index; ++previous)
				if (requests[previous].Token == request.Token) return false;
			bool declared = false;
			for (uint32_t nodeIndex = 1; nodeIndex <= pipeline->Graph.Count(); ++nodeIndex) {
				const graph::Node *node = pipeline->Graph.Find(graph::NodeId{nodeIndex});
				if (node->Name != request.Node || !node->Enabled) continue;
				if (node->Kind == core::Name("shadow-capture")) {
					declared = request.Delivery == ResourceImageDelivery::CopiedPixels &&
							   node->Scope == graph::NodeScope::View && node->Reads.size() == 1 &&
							   node->ReadPorts.size() == 1 && node->ReadPorts.front() == core::Name("shadow");
					break;
				}
				if (node->Kind != core::Name("capture")) continue;
				size_t colour = 0, depth = 0, normal = 0, response = 0, baseline = 0, directional = 0;
				bool portsValid = node->ReadPorts.size() == node->Reads.size();
				if (node->ReadPorts.empty() && node->Reads.size() == 1) {
					colour = 1;
					portsValid = true;
				} else {
					for (const auto port : node->ReadPorts) {
						if (port == core::Name("source"))
							++colour;
						else if (port == core::Name("depth"))
							++depth;
						else if (port == core::Name("normal"))
							++normal;
						else if (port == core::Name("ambient-response"))
							++response;
						else if (port == core::Name("lighting-baseline"))
							++baseline;
						else if (port == core::Name("directional-response"))
							++directional;
						else
							portsValid = false;
					}
				}
				bool hasProducer = false;
				for (uint32_t writerIndex = 1;
					 writerIndex <= pipeline->Graph.Count() && node->Reads.size() == 1;
					 ++writerIndex) {
					const graph::Node *writer = pipeline->Graph.Find(graph::NodeId{writerIndex});
					if (writer != nullptr && writer->Enabled &&
						std::find(writer->Writes.begin(), writer->Writes.end(), node->Reads.front()) !=
							writer->Writes.end()) {
						hasProducer = true;
						break;
					}
				}
				const graph::ResourceDesc *source =
					node->Reads.size() == 1 ? pipeline->Graph.FindResourceDesc(node->Reads.front()) : nullptr;
				const bool residentR8Source =
					source != nullptr && source->Format == graph::ResourceFormat::R8;
				const bool labelIds = source != nullptr && (source->Name == core::Name("object-ids") ||
															source->Name == core::Name("semantic-ids") ||
															source->Name == core::Name("part-ids"));
				const bool pairedAmbient = response == baseline;
				const bool ambientNeedsNormal = response == 0 || normal == 1;
				const bool directionalNeedsAmbient = directional <= response;
				const bool normalNeedsDepth = normal == 0 || depth == 1;
				declared = (!labelIds || hasProducer) && portsValid && colour == 1 && depth <= 1 &&
						   normal <= 1 && pairedAmbient && ambientNeedsNormal && directionalNeedsAmbient &&
						   normalNeedsDepth &&
						   (request.Delivery != ResourceImageDelivery::Resident || !residentR8Source) &&
						   (node->Scope == graph::NodeScope::View ||
							(node->Scope == graph::NodeScope::Frame &&
							 (node->Parameter(core::Name("view")) == nullptr ||
							  node->Integer(core::Name("view"), 0) == request.ViewSlot)));
				break;
			}
			if (!declared) return false;
		}
		State->PollSceneFrames();
		size_t available = 0;
		for (const auto &slot : State->GraphResources.Images) {
			if (slot.Phase == RendererAccess::Impl::ResourceImagePhase::Free) {
				++available;
				continue;
			}
			for (const auto &request : requests)
				if (slot.Image.Request.Token == request.Token) return false;
		}
		if (available < requests.size()) {
			core::Metrics::Count("render.resource_image.queue_full", 1);
			return false;
		}
		// Validation and capacity checks finish before any slot changes ownership.
		size_t next = 0;
		for (auto &slot : State->GraphResources.Images) {
			if (slot.Phase != RendererAccess::Impl::ResourceImagePhase::Free) continue;
			slot.Image = {};
			slot.Image.Request = requests[next++];
			slot.Image.Request.Pipeline = pipeline->Name;
			slot.Cancelled = false;
			slot.Phase = RendererAccess::Impl::ResourceImagePhase::Queued;
			if (next == requests.size()) break;
		}
		return true;
	}

	std::optional<std::vector<ResourceImage>>
	TakeResourceImages(Renderer &renderer, std::span<const uint64_t> tokens) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "TakeResourceImages");
		if (tokens.empty() || tokens.size() > State->GraphResources.Images.size()) return {};
		if (State->Device != nullptr) State->PollSceneFrames();
		std::array<
			RendererAccess::Impl::ResourceImageSlot *,
			std::tuple_size_v<decltype(State->GraphResources.Images)>>
			selected{};
		for (size_t index = 0; index < tokens.size(); ++index) {
			if (tokens[index] == 0) return {};
			for (size_t previous = 0; previous < index; ++previous)
				if (tokens[previous] == tokens[index]) return {};
			for (auto &slot : State->GraphResources.Images) {
				if (slot.Image.Request.Token == tokens[index] &&
					slot.Phase == RendererAccess::Impl::ResourceImagePhase::Ready &&
					slot.Image.Request.Delivery == ResourceImageDelivery::CopiedPixels) {
					selected[index] = &slot;
					break;
				}
			}
			if (selected[index] == nullptr) return {};
		}
		std::vector<ResourceImage> images;
		images.reserve(tokens.size());
		for (size_t index = 0; index < tokens.size(); ++index) {
			auto &slot = *selected[index];
			images.push_back(std::move(slot.Image));
			slot.Image = {};
			slot.Phase = RendererAccess::Impl::ResourceImagePhase::Free;
		}
		return images;
	}

	bool CancelResourceImage(Renderer &renderer, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "CancelResourceImage");
		for (RendererAccess::Impl::ResourceImageSlot &slot : State->GraphResources.Images) {
			if (slot.Phase == RendererAccess::Impl::ResourceImagePhase::Free ||
				slot.Image.Request.Token != token) {
				continue;
			}
#if ENGINE_ASSERTS_ENABLED
			const bool firstCancellation = !slot.Cancelled;
#endif
			slot.Cancelled = true;
			if (slot.Phase == RendererAccess::Impl::ResourceImagePhase::Queued ||
				slot.Phase == RendererAccess::Impl::ResourceImagePhase::Ready) {
				State->ReleaseResidentImage(slot);
				slot.Image = {};
				slot.Phase = RendererAccess::Impl::ResourceImagePhase::Free;
			}
#if ENGINE_ASSERTS_ENABLED
			test_support::ObservePortalRendererTerminal(
				{&renderer,
				 test_support::PortalRendererTerminalKind::CancelResourceImage,
				 token,
				 firstCancellation}
			);
#endif
			return true;
		}
#if ENGINE_ASSERTS_ENABLED
		test_support::ObservePortalRendererTerminal(
			{&renderer, test_support::PortalRendererTerminalKind::CancelResourceImage, token, false}
		);
#endif
		return false;
	}

	std::vector<ResourceImage> TakeResourceImages(Renderer &renderer) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "TakeResourceImages");
		if (State->Device != nullptr) {
			State->PollSceneFrames();
		}
		std::vector<ResourceImage> images;
		for (RendererAccess::Impl::ResourceImageSlot &slot : State->GraphResources.Images) {
			if (slot.Phase != RendererAccess::Impl::ResourceImagePhase::Ready ||
				slot.Image.Request.Delivery != ResourceImageDelivery::CopiedPixels) {
				continue;
			}
			images.push_back(std::move(slot.Image));
			slot.Image = {};
			slot.Phase = RendererAccess::Impl::ResourceImagePhase::Free;
		}
		return images;
	}

	bool Renderer::Impl::HasShadowCaptureRequest(core::Name pipelineName, size_t viewSlot) const {
		const auto *pipeline = PipelineFor(pipelineName);
		if (!pipeline) return false;
		for (const auto &slot : GraphResources.Images) {
			if (slot.Phase != ResourceImagePhase::Queued || slot.Cancelled ||
				slot.Image.Request.Pipeline != pipeline->Name || slot.Image.Request.ViewSlot != viewSlot)
				continue;
			for (uint32_t index = 1; index <= pipeline->Graph.Count(); ++index) {
				const auto *node = pipeline->Graph.Find(graph::NodeId{index});
				if (node && node->Enabled && node->Name == slot.Image.Request.Node &&
					node->Kind == core::Name("shadow-capture"))
					return true;
			}
		}
		return false;
	}

	bool Renderer::Impl::EnsureResourceImageTransfer(ResourceImageSlot &slot, uint32_t bytes) {
		if (bytes > MAX_RESOURCE_IMAGE_STAGING_BYTES) return false;
		if (slot.TransferBytes >= bytes) return true;
		size_t allocated = 0;
		for (const auto &held : GraphResources.Images)
			allocated += held.TransferBytes;
		if (allocated - slot.TransferBytes + bytes > MAX_RESOURCE_IMAGE_STAGING_BYTES) {
			for (auto &held : GraphResources.Images) {
				if (&held == &slot || held.Phase == ResourceImagePhase::Recorded ||
					held.Phase == ResourceImagePhase::Submitted || !held.Transfer)
					continue;
				allocated -= held.TransferBytes;
				gpu::ReleaseTransferBuffer(Device, held.Transfer);
				held.Transfer = nullptr;
				held.TransferBytes = 0;
			}
		}
		if (allocated - slot.TransferBytes + bytes > MAX_RESOURCE_IMAGE_STAGING_BYTES) {
			core::Metrics::Count("render.resource_image.staging_refused", 1);
			return false;
		}
		gpu::ReleaseTransferBuffer(Device, slot.Transfer);
		slot.Transfer = nullptr;
		slot.TransferBytes = 0;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		slot.Transfer = gpu::CreateTransferBuffer(Device, &info);
		if (!slot.Transfer) return false;
		slot.TransferBytes = bytes;
		return true;
	}

	void Renderer::Impl::RecordShadowResourceImages(
		SDL_GPUCommandBuffer *command,
		core::Name pipeline,
		core::Name node,
		size_t viewSlot,
		core::Name resource,
		const NamedTexture &source,
		const ResourceShadowCapture &metadata
	) {
		for (auto &slot : GraphResources.Images) {
			const auto &request = slot.Image.Request;
			if (slot.Phase != ResourceImagePhase::Queued || request.Pipeline != pipeline ||
				request.Node != node || request.ViewSlot != viewSlot)
				continue;
			ENGINE_PROFILE("shadow image download");
			slot.Phase = ResourceImagePhase::Ready;
			slot.Image.CaptureFrame = FrameCounter;
			slot.Image.Kind = ResourceImageKind::DirectionalShadow;
			slot.Image.Resource = slot.Image.DepthResource = resource;
			slot.Image.Shadow = metadata;
			slot.TransferStride = slot.DepthStride = slot.NormalStride = slot.AmbientResponseStride =
				slot.LightingBaselineStride = slot.DirectionalResponseStride = 0;
			if (request.Delivery != ResourceImageDelivery::CopiedPixels || !source.IsValid() ||
				source.Texture != ShadowTexture || source.Format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT ||
				source.Width > SHADOW_RESOLUTION || source.Width != source.Height) {
				slot.Image.Status = ResourceImageStatus::Unsupported;
				continue;
			}
			const uint32_t stride = (source.Width * 4 + 255) / 256 * 256;
			if (!EnsureResourceImageTransfer(slot, stride * source.Height)) continue;
			auto *copy = SDL_BeginGPUCopyPass(command);
			if (!copy) continue;
			SDL_GPUTextureRegion region{};
			region.texture = source.Texture;
			region.w = source.Width;
			region.h = source.Height;
			region.d = 1;
			SDL_GPUTextureTransferInfo destination{};
			destination.transfer_buffer = slot.Transfer;
			destination.pixels_per_row = stride / 4;
			destination.rows_per_layer = source.Height;
			SDL_DownloadFromGPUTexture(copy, &region, &destination);
			SDL_EndGPUCopyPass(copy);
			slot.DepthStride = stride;
			slot.DepthOffset = 0;
			slot.Image.Width = source.Width;
			slot.Image.Height = source.Height;
			slot.Image.RowStride = source.Width * 4;
			slot.Image.Status = ResourceImageStatus::Ok;
			slot.Phase = ResourceImagePhase::Recorded;
			core::Metrics::Count(
				"render.resource_image.download_bytes", size_t(source.Width) * source.Height * 4
			);
			core::Metrics::Count("render.resource_image.downloads", 1);
		}
	}

	namespace {
		bool CaptureFormat(SDL_GPUTextureFormat format, ResourceImageFormat &captured, uint32_t &bytes) {
			switch (format) {
			case SDL_GPU_TEXTUREFORMAT_R8_UNORM:
				captured = ResourceImageFormat::R8_UNorm;
				bytes = 1;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
				captured = ResourceImageFormat::RGBA16_Float;
				bytes = 8;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT:
				captured = ResourceImageFormat::RG16_Float;
				bytes = 4;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
				captured = ResourceImageFormat::RGBA8_UNorm;
				bytes = 4;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
				captured = ResourceImageFormat::RGBA8_SRGB;
				bytes = 4;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R32_UINT:
				captured = ResourceImageFormat::R32_UInt;
				bytes = 4;
				return true;
			case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT:
				captured = ResourceImageFormat::RGBA32_Float;
				bytes = 16;
				return true;
			default:
				return false;
			}
		}

		size_t CaptureWordBytes(ResourceImageFormat format) {
			switch (format) {
			case ResourceImageFormat::R8_UNorm:
			case ResourceImageFormat::RGBA8_UNorm:
			case ResourceImageFormat::RGBA8_SRGB:
				return 1;
			case ResourceImageFormat::RGBA16_Float:
			case ResourceImageFormat::RG16_Float:
				return 2;
			case ResourceImageFormat::R32_UInt:
				return 4;
			case ResourceImageFormat::RGBA32_Float:
				return 4;
			case ResourceImageFormat::Unknown:
				return 0;
			}
			return 0;
		}

	}

	void Renderer::Impl::RecordResourceImages(
		SDL_GPUCommandBuffer *command,
		const RenderObservationContext &observation,
		const DataCaptureSource &captureSource,
		core::Name pipeline,
		core::Name node,
		size_t viewSlot,
		core::Name resource,
		const NamedTexture &source,
		core::Name depthResource,
		const NamedTexture &depth,
		core::Name normalResource,
		const NamedTexture &normal,
		core::Name ambientResponseResource,
		const NamedTexture &ambientResponse,
		core::Name lightingBaselineResource,
		const NamedTexture &lightingBaseline,
		core::Name directionalResponseResource,
		const NamedTexture &directionalResponse
	) {
		const bool withDirectional = directionalResponseResource.IsValid();
		const bool withDepth = depthResource.IsValid();
		const bool withNormal = normalResource.IsValid();
		const bool withAmbientResponse = ambientResponseResource.IsValid();
		const bool withLightingBaseline = lightingBaselineResource.IsValid();
		const bool withAmbient = withAmbientResponse && withLightingBaseline;
		const std::array<const NamedTexture *, 6> planes{
			&source, &depth, &normal, &ambientResponse, &lightingBaseline, &directionalResponse
		};
		ResourceImageFormat sourceCaptureFormat = ResourceImageFormat::Unknown;
		uint32_t sourceBytes = 0;
		const bool supportedSource = CaptureFormat(source.Format, sourceCaptureFormat, sourceBytes);
		const std::array<uint32_t, 6> pixelBytes{sourceBytes, 4, 4, 16, 16, 16};
		const std::array<SDL_GPUTextureFormat, 6> formats{
			source.Format,
			SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
			SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM,
			SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
			SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
			SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT
		};
		const size_t count = withDirectional ? 6 : withAmbient ? 5 : withNormal ? 3 : withDepth ? 2 : 1;
		for (ResourceImageSlot &slot : GraphResources.Images) {
			const auto &request = slot.Image.Request;
			if (slot.Phase != ResourceImagePhase::Queued || request.Pipeline != pipeline ||
				request.Node != node || request.ViewSlot != viewSlot)
				continue;
			ENGINE_PROFILE("resource image download");
			if (!request.ExpectedSnapshotId.empty() &&
				request.ExpectedSnapshotId != captureSource.SnapshotId) {
				slot.Image.Status = ResourceImageStatus::Failed;
				slot.Phase = ResourceImagePhase::Ready;
				continue;
			}
			slot.Image.CaptureFrame = FrameCounter;
			slot.Image.Observation = observation;
			slot.Image.SnapshotId = captureSource.SnapshotId;
			const glm::mat4 camera = captureSource.CameraFrame.ToMatrix();
			for (size_t column = 0; column < 4; ++column)
				for (size_t row = 0; row < 4; ++row)
					slot.Image.CameraWorldFromCamera[column * 4 + row] = camera[column][row];
			slot.Image.CameraFieldOfViewRadians = captureSource.Camera.FieldOfViewRadians;
			slot.Image.CameraProjectionAvailable = captureSource.ProjectionAvailable;
			slot.Image.CameraProjection = captureSource.Projection;
			slot.Image.CameraNearPlane = captureSource.Camera.NearPlane;
			slot.Image.CameraFarPlane = captureSource.Camera.FarPlane;
			slot.Image.CaptureWidth = captureSource.Width;
			slot.Image.CaptureHeight = captureSource.Height;
			slot.Image.Resource = resource;
			const bool builtInOcclusion = resource == core::Name("occlusion") && viewSlot < PbrSlots.size() &&
										  source.Texture == PbrSlots[viewSlot].Occlusion;
			slot.Image.AmbientOcclusion = CapturedAmbientOcclusion(
				sourceCaptureFormat,
				builtInOcclusion,
				builtInOcclusion ? PbrSlots[viewSlot].OcclusionProvenance : AmbientOcclusionProvenance{}
			);
			slot.Image.DepthResource = depthResource;
			const bool builtInSecondSurface = resource == core::Name("second-surface-validity") &&
											  depthResource == core::Name("second-surface-depth") &&
											  viewSlot < PbrSlots.size() &&
											  source.Texture == PbrSlots[viewSlot].SecondSurfaceValidity &&
											  depth.Texture == PbrSlots[viewSlot].SecondSurfaceDepth;
			const bool builtInCameraMotion = resource == core::Name("camera-motion-vectors") &&
											 viewSlot < PbrSlots.size() &&
											 source.Texture == PbrSlots[viewSlot].CameraMotionVectors;
			slot.Image.Provenance = builtInSecondSurface ? SecondSurfaceProvenance(DepthFormat) : "";
			if (builtInCameraMotion && !PbrSlots[viewSlot].CameraMotionProduced) {
				slot.Image.Status = ResourceImageStatus::Unsupported;
				slot.Phase = ResourceImagePhase::Ready;
				continue;
			}
			if (builtInCameraMotion)
				slot.Image.PreviousCameraMotionFrame = PbrSlots[viewSlot].CameraMotionSourceFrame;
			slot.Image.NormalResource = normalResource;
			slot.Image.AmbientResponseResource = ambientResponseResource;
			slot.Image.LightingBaselineResource = lightingBaselineResource;
			slot.Image.DirectionalResponseResource = directionalResponseResource;
			slot.DirectionalResponseStride = 0;
			slot.DepthStride = slot.NormalStride = slot.AmbientResponseStride = slot.LightingBaselineStride =
				0;
			slot.Phase = ResourceImagePhase::Ready;
			// The resident cache keys only attachment presence and extent. An R8 SSAO
			// map could otherwise reuse a colour texture of the same size.
			if (request.Delivery == ResourceImageDelivery::Resident &&
				sourceCaptureFormat == ResourceImageFormat::R8_UNorm) {
				slot.Image.Status = ResourceImageStatus::Unsupported;
				continue;
			}
			bool valid = supportedSource &&
						 (request.Delivery != ResourceImageDelivery::Resident ||
						  (source.Width <= 512 && source.Height <= 512)) &&
						 withAmbientResponse == withLightingBaseline && (!withAmbient || withNormal) &&
						 (!withNormal || withDepth) && (!withDirectional || withAmbient);
			for (size_t plane = 0; plane < count; ++plane)
				valid = valid && planes[plane]->IsValid() && planes[plane]->Format == formats[plane] &&
						planes[plane]->Width == source.Width && planes[plane]->Height == source.Height;
			if (!valid) {
				const std::array names{
					resource,
					depthResource,
					normalResource,
					ambientResponseResource,
					lightingBaselineResource,
					directionalResponseResource
				};
				for (size_t plane = 0; plane < count; ++plane) {
					const auto &input = *planes[plane];
					if (input.IsValid() && input.Format == formats[plane] && input.Width == source.Width &&
						input.Height == source.Height)
						continue;
					ENGINE_WARN(
						"capture '{}' input '{}' unsupported: valid={} format={} extent={}x{}, expected "
						"format={} extent={}x{}",
						node.Text(),
						names[plane].Text(),
						input.IsValid(),
						int(input.Format),
						input.Width,
						input.Height,
						int(formats[plane]),
						source.Width,
						source.Height
					);
				}
				slot.Image.Status = ResourceImageStatus::Unsupported;
				continue;
			}
			if (request.Delivery == ResourceImageDelivery::Resident) {
				std::array<SDL_GPUTexture **, 6> residents{
					&slot.Resident,
					&slot.ResidentDepth,
					&slot.ResidentNormal,
					&slot.ResidentAmbientResponse,
					&slot.ResidentLightingBaseline,
					&slot.ResidentDirectionalResponse
				};
				if (!ReuseResidentImage(
						slot, source.Width, source.Height, withDepth, withNormal, withAmbient, withDirectional
					)) {
					SDL_GPUTextureCreateInfo info{};
					info.type = SDL_GPU_TEXTURETYPE_2D;
					info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
					info.width = source.Width;
					info.height = source.Height;
					info.layer_count_or_depth = info.num_levels = 1;
					info.sample_count = SDL_GPU_SAMPLECOUNT_1;
					for (size_t plane = 0; plane < count; ++plane) {
						info.format = formats[plane];
						*residents[plane] = gpu::CreateTexture(Device, &info);
						if (!*residents[plane]) {
							valid = false;
							break;
						}
					}
					if (!valid) {
						ReleaseResidentImage(slot);
						continue;
					}
				}
				auto *copy = SDL_BeginGPUCopyPass(command);
				if (!copy) {
					ReleaseResidentImage(slot);
					continue;
				}
				for (size_t plane = 0; plane < count; ++plane) {
					SDL_GPUTextureLocation from{};
					from.texture = planes[plane]->Texture;
					SDL_GPUTextureLocation to{};
					to.texture = *residents[plane];
					SDL_CopyGPUTextureToTexture(copy, &from, &to, source.Width, source.Height, 1, false);
				}
				SDL_EndGPUCopyPass(copy);
			} else {
				// Each plane has backend-local row and image alignment; owned results have tight rows.
				std::array<uint32_t, 6> strides{}, offsets{};
				size_t bytes = 0;
				bool transferFits = true;
				for (size_t plane = 0; plane < count; ++plane) {
					if (pixelBytes[plane] == 0 ||
						source.Width > (MAX_RESOURCE_IMAGE_STAGING_BYTES - 255) / pixelBytes[plane]) {
						transferFits = false;
						break;
					}
					const size_t stride = (size_t(source.Width) * pixelBytes[plane] + 255) / 256 * 256;
					if (bytes > MAX_RESOURCE_IMAGE_STAGING_BYTES - 511) {
						transferFits = false;
						break;
					}
					const size_t offset = (bytes + 511) / 512 * 512;
					if (source.Height == 0 ||
						stride > (MAX_RESOURCE_IMAGE_STAGING_BYTES - offset) / source.Height) {
						transferFits = false;
						break;
					}
					offsets[plane] = static_cast<uint32_t>(offset);
					strides[plane] = static_cast<uint32_t>(stride);
					bytes = offset + stride * source.Height;
				}
				if (!transferFits || bytes > std::numeric_limits<uint32_t>::max()) {
					slot.Image.Status = ResourceImageStatus::Unsupported;
					continue;
				}
				if (!EnsureResourceImageTransfer(slot, static_cast<uint32_t>(bytes))) continue;
				slot.Image.ReadbackDeviceStagingReservedCapacityBytes = slot.TransferBytes;
				const uint32_t timingSlot = BatchTimingSlot;
				CaptureTiming *capture = slot.Image.DataCaptureTimingId != 0
											 ? &CaptureTimings[slot.Image.DataCaptureTimingId]
											 : nullptr;
				if (capture != nullptr && timingSlot >= VulkanTimestamps::SLOTS &&
					capture->State != CaptureTimingState::Unavailable) {
					capture->State = CaptureTimingState::Unavailable;
					capture->Reason = "unavailable/no_capture_gpu_timestamp_slot";
				}
				const uint32_t opened =
					timingSlot < VulkanTimestamps::SLOTS && slot.Image.DataCaptureTimingId != 0
						? Timestamps.Mark(command)
						: VulkanTimestamps::MARKS;
				if (capture != nullptr && timingSlot < VulkanTimestamps::SLOTS &&
					opened >= VulkanTimestamps::MARKS && capture->State != CaptureTimingState::Unavailable) {
					capture->State = CaptureTimingState::Unavailable;
					capture->Reason = "unavailable/capture_timestamp_mark_exhausted";
				}
				auto *copy = SDL_BeginGPUCopyPass(command);
				if (!copy) {
					if (capture != nullptr && capture->State != CaptureTimingState::Unavailable) {
						capture->State = CaptureTimingState::Unavailable;
						capture->Reason = "unavailable/capture_gpu_copy_pass";
					}
					continue;
				}
				for (size_t plane = 0; plane < count; ++plane) {
					SDL_GPUTextureRegion region{};
					region.texture = planes[plane]->Texture;
					region.w = source.Width;
					region.h = source.Height;
					region.d = 1;
					SDL_GPUTextureTransferInfo destination{};
					destination.transfer_buffer = slot.Transfer;
					destination.offset = offsets[plane];
					destination.pixels_per_row = strides[plane] / pixelBytes[plane];
					destination.rows_per_layer = source.Height;
					SDL_DownloadFromGPUTexture(copy, &region, &destination);
				}
				SDL_EndGPUCopyPass(copy);
				if (opened < VulkanTimestamps::MARKS) {
					const uint32_t closed = Timestamps.Mark(command);
					if (closed < VulkanTimestamps::MARKS) {
						PendingCaptureTimings[timingSlot].push_back(
							{slot.Image.DataCaptureTimingId, opened, closed}
						);
						if (capture != nullptr && capture->State != CaptureTimingState::Unavailable)
							capture->State = CaptureTimingState::Pending;
					} else if (capture != nullptr && capture->State != CaptureTimingState::Unavailable) {
						capture->State = CaptureTimingState::Unavailable;
						capture->Reason = "unavailable/capture_timestamp_mark_exhausted";
					}
				}
				slot.TransferStride = strides[0];
				slot.DepthStride = strides[1];
				slot.DepthOffset = offsets[1];
				slot.NormalStride = strides[2];
				slot.NormalOffset = offsets[2];
				slot.AmbientResponseStride = strides[3];
				slot.AmbientResponseOffset = offsets[3];
				slot.LightingBaselineStride = strides[4];
				slot.LightingBaselineOffset = offsets[4];
				slot.DirectionalResponseStride = strides[5];
				slot.DirectionalResponseOffset = offsets[5];
			}
			slot.Image.Width = source.Width;
			slot.Image.Height = source.Height;
			slot.Image.RowStride = source.Width * sourceBytes;
			slot.Image.Format = sourceCaptureFormat;
			slot.Image.Status = ResourceImageStatus::Ok;
			slot.Phase = ResourceImagePhase::Recorded;
			size_t bytesPerPixel = 0;
			for (size_t plane = 0; plane < count; ++plane)
				bytesPerPixel += pixelBytes[plane];
			const double bytes = double(source.Width) * source.Height * bytesPerPixel;
			const bool resident = request.Delivery == ResourceImageDelivery::Resident;
			core::Metrics::Count(
				resident ? "render.resource_image.resident_copy_bytes"
						 : "render.resource_image.download_bytes",
				bytes
			);
			core::Metrics::Count(
				resident ? "render.resource_image.resident_copies" : "render.resource_image.downloads", count
			);
		}
	}

	void Renderer::Impl::CollectResourceImage(uint32_t index) {
		ResourceImageSlot &slot = GraphResources.Images[index];
		if (slot.Cancelled) {
			ReleaseResidentImage(slot);
			slot.Image = {};
			slot.Phase = ResourceImagePhase::Free;
			return;
		}
		ENGINE_PROFILE("resource image collect");
		slot.Phase = ResourceImagePhase::Ready;
		if (slot.Image.Request.Delivery == ResourceImageDelivery::Resident) {
			return;
		}
		if (slot.Image.Status != ResourceImageStatus::Ok) {
			slot.Image.Width = slot.Image.Height = slot.Image.RowStride = 0;
			return;
		}
		const auto readbackStart = std::chrono::steady_clock::now();
		const auto *mapped =
			static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(Device, slot.Transfer, false));
		if (mapped == nullptr) {
			slot.Image.Status = ResourceImageStatus::Failed;
			slot.Image.Width = slot.Image.Height = slot.Image.RowStride = 0;
			return;
		}
		const std::array<std::vector<std::byte> *, 6> planes{
			&slot.Image.Pixels,
			&slot.Image.Depth,
			&slot.Image.Normal,
			&slot.Image.AmbientResponse,
			&slot.Image.LightingBaseline,
			&slot.Image.DirectionalResponse
		};
		const std::array<uint32_t, 6> strides{
			slot.TransferStride,
			slot.DepthStride,
			slot.NormalStride,
			slot.AmbientResponseStride,
			slot.LightingBaselineStride,
			slot.DirectionalResponseStride
		};
		const std::array<uint32_t, 6> offsets{
			0,
			slot.DepthOffset,
			slot.NormalOffset,
			slot.AmbientResponseOffset,
			slot.LightingBaselineOffset,
			slot.DirectionalResponseOffset
		};
		const std::array<uint32_t, 6> pixelBytes{slot.Image.RowStride / slot.Image.Width, 4, 4, 16, 16, 16};
		bool copied = true;
		for (size_t plane = 0; plane < planes.size(); ++plane) {
			if (!strides[plane]) continue;
			auto &bytes = *planes[plane];
			const size_t rowBytes = size_t(slot.Image.Width) * pixelBytes[plane];
			bytes.resize(rowBytes * slot.Image.Height);
			for (uint32_t row = 0; row < slot.Image.Height; ++row)
				std::memcpy(
					bytes.data() + row * rowBytes,
					mapped + offsets[plane] + size_t(row) * strides[plane],
					rowBytes
				);
			if constexpr (std::endian::native == std::endian::big) {
				const size_t wordBytes = plane == 0 ? CaptureWordBytes(slot.Image.Format) : 4;
				if (wordBytes == 0) {
					copied = false;
					break;
				}
				for (size_t offset = 0; offset < bytes.size(); offset += wordBytes)
					std::reverse(bytes.begin() + offset, bytes.begin() + offset + wordBytes);
			}
		}
		SDL_UnmapGPUTransferBuffer(Device, slot.Transfer);
		slot.Image.ReadbackCpuNanoseconds =
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
									  std::chrono::steady_clock::now() - readbackStart
			)
									  .count());
		if (!copied) {
			slot.Image.Status = ResourceImageStatus::Failed;
			slot.Image.Width = slot.Image.Height = slot.Image.RowStride = 0;
			return;
		}
		slot.Image.ReadbackHostReservedCapacityBytes = 0;
		for (const std::vector<std::byte> *plane : planes)
			slot.Image.ReadbackHostReservedCapacityBytes += static_cast<uint64_t>(plane->capacity());
		slot.Image.Status = ResourceImageStatus::Ok;
		core::Metrics::Count(
			"render.resource_image.copied_bytes",
			double(
				slot.Image.Pixels.size() + slot.Image.Depth.size() + slot.Image.Normal.size() +
				slot.Image.AmbientResponse.size() + slot.Image.LightingBaseline.size() +
				slot.Image.DirectionalResponse.size()
			)
		);
	}
	bool Renderer::Impl::ReuseResidentImage(
		ResourceImageSlot &slot,
		uint32_t width,
		uint32_t height,
		bool depth,
		bool normal,
		bool ambient,
		bool directional
	) {
		for (auto &pair : GraphResources.ResidentImageCache) {
			if (!pair.Colour || pair.Width != width || pair.Height != height || bool(pair.Depth) != depth ||
				bool(pair.Normal) != normal || bool(pair.AmbientResponse) != ambient ||
				bool(pair.LightingBaseline) != ambient || bool(pair.DirectionalResponse) != directional)
				continue;
			// These textures no longer belong to an imported image. Subsequent copies
			// stay ordered after earlier sampling on the renderer's submission queue.
			slot.Resident = pair.Colour;
			slot.ResidentDepth = pair.Depth;
			slot.ResidentNormal = pair.Normal;
			slot.ResidentAmbientResponse = pair.AmbientResponse;
			slot.ResidentLightingBaseline = pair.LightingBaseline;
			slot.ResidentDirectionalResponse = pair.DirectionalResponse;
			PortalImportUsage.CachedTextureBytes -= size_t(width) * height *
													(directional ? 64
													 : ambient	 ? 48
													 : normal	 ? 16
													 : depth	 ? 12
																 : 8);
			pair = {};
			ReportPortalImportUsage();
			core::Metrics::Count("render.resource_image.resident_reuses", 1);
			return true;
		}
		return false;
	}
	void Renderer::Impl::ReleaseResidentImageCache() {
		for (auto &pair : GraphResources.ResidentImageCache) {
			gpu::ReleaseTexture(Device, pair.Colour);
			gpu::ReleaseTexture(Device, pair.Depth);
			gpu::ReleaseTexture(Device, pair.Normal);
			gpu::ReleaseTexture(Device, pair.AmbientResponse);
			gpu::ReleaseTexture(Device, pair.LightingBaseline);
			gpu::ReleaseTexture(Device, pair.DirectionalResponse);
			pair = {};
		}
		PortalImportUsage.CachedTextureBytes = 0;
		GraphResources.NextResidentCache = 0;
		ReportPortalImportUsage();
	}
	void Renderer::Impl::ReleaseResidentImage(ResourceImageSlot &slot) {
		gpu::ReleaseTexture(Device, slot.Resident);
		slot.Resident = nullptr;
		gpu::ReleaseTexture(Device, slot.ResidentDepth);
		slot.ResidentDepth = nullptr;
		gpu::ReleaseTexture(Device, slot.ResidentNormal);
		slot.ResidentNormal = nullptr;
		gpu::ReleaseTexture(Device, slot.ResidentAmbientResponse);
		slot.ResidentAmbientResponse = nullptr;
		gpu::ReleaseTexture(Device, slot.ResidentLightingBaseline);
		slot.ResidentLightingBaseline = nullptr;
		gpu::ReleaseTexture(Device, slot.ResidentDirectionalResponse);
		slot.ResidentDirectionalResponse = nullptr;
	}
}
