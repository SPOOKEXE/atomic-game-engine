#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "interface/InterfaceKit.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/Primitives.hpp"
#include "resources/SentBytes.hpp"
#include "resources/ShaderAdmission.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/gui/Video.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {

	std::optional<InterfaceGroupTarget> InterfaceGroupTargetFor(
		const core::Rect &bounds,
		const core::Rect &clip,
		const core::Vector2 &canvas,
		const core::Vector2 &targetPixels
	) {
		const auto finite = [](float value) { return std::isfinite(value); };
		if (!finite(bounds.Min.X) || !finite(bounds.Min.Y) || !finite(bounds.Max.X) ||
			!finite(bounds.Max.Y) || !finite(clip.Min.X) || !finite(clip.Min.Y) || !finite(clip.Max.X) ||
			!finite(clip.Max.Y) || !finite(canvas.X) || !finite(canvas.Y) || !finite(targetPixels.X) ||
			!finite(targetPixels.Y) || canvas.X <= 0.0f || canvas.Y <= 0.0f || targetPixels.X <= 0.0f ||
			targetPixels.Y <= 0.0f) {
			return std::nullopt;
		}

		const core::Rect clipped{
			{
				std::max({bounds.Min.X, clip.Min.X, 0.0f}),
				std::max({bounds.Min.Y, clip.Min.Y, 0.0f}),
			},
			{
				std::min({bounds.Max.X, clip.Max.X, canvas.X}),
				std::min({bounds.Max.Y, clip.Max.Y, canvas.Y}),
			},
		};
		const core::Vector2 extent = clipped.Max - clipped.Min;
		if (extent.X <= 0.0f || extent.Y <= 0.0f) return std::nullopt;

		const float width = std::ceil(extent.X * targetPixels.X / canvas.X);
		const float height = std::ceil(extent.Y * targetPixels.Y / canvas.Y);
		if (!finite(width) || !finite(height) || width <= 0.0f || height <= 0.0f ||
			width > MAXIMUM_INTERFACE_GROUP_TARGET_EDGE || height > MAXIMUM_INTERFACE_GROUP_TARGET_EDGE) {
			return std::nullopt;
		}
		return InterfaceGroupTarget{clipped, static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
	}

	namespace {
		struct FragmentUniforms {
			float Clip[4]{};
			float MaskBounds[MAXIMUM_INTERFACE_MASKS][4]{};
			float MaskData[MAXIMUM_INTERFACE_MASKS][4]{};
			float MaskCount[4]{};
		};

		FragmentUniforms FragmentUniformsFor(const InterfaceBatch &batch) {
			FragmentUniforms uniforms{};
			uniforms.Clip[0] = batch.Clip.Min.X;
			uniforms.Clip[1] = batch.Clip.Min.Y;
			uniforms.Clip[2] = batch.Clip.Max.X;
			uniforms.Clip[3] = batch.Clip.Max.Y;
			uniforms.MaskCount[0] = static_cast<float>(batch.MaskCount);
			uniforms.MaskCount[1] = 1.0f;
			for (size_t index = 0; index < batch.MaskCount; index++) {
				const InterfaceMask &mask = batch.Masks[index];
				uniforms.MaskBounds[index][0] = mask.Bounds.Min.X;
				uniforms.MaskBounds[index][1] = mask.Bounds.Min.Y;
				uniforms.MaskBounds[index][2] = mask.Bounds.Max.X;
				uniforms.MaskBounds[index][3] = mask.Bounds.Max.Y;
				uniforms.MaskData[index][0] = mask.CornerRadius;
			}
			return uniforms;
		}

		FragmentUniforms FragmentUniformsFor(const core::Rect &clip) {
			InterfaceBatch batch;
			batch.Clip = clip;
			return FragmentUniformsFor(batch);
		}
	}

	InterfacePass::~InterfacePass() {
		Shutdown();
	}

	bool InterfacePass::Initialise(void *device, uint32_t swapchainFormat, float pixelSize) {
		OwnKit = Initialise(
			InterfaceKit::Create(
				static_cast<SDL_GPUDevice *>(device),
				static_cast<SDL_GPUTextureFormat>(swapchainFormat),
				pixelSize
			)
		);
		return OwnKit;
	}

	bool InterfacePass::Initialise(std::shared_ptr<InterfaceKit> kit) {
		ENGINE_PROFILE_CAT("renderer.interface initialise", core::ProfileCategory::Interface);
		Shutdown();
		if (kit == nullptr || kit->Device == nullptr) return false;
		Kit = std::move(kit);
		SentVertices = std::make_shared<SentBytes>();
		SentIndices = std::make_shared<SentBytes>();
		ScreenFormat = PassFormat = Kit->Format;
		if (Kit->Fonts->Faces().empty()) *Kit->Fonts = Fonts;
		return true;
	}

	SDL_GPUDevice *InterfacePass::Gpu() const {
		return Kit != nullptr ? Kit->Device : nullptr;
	}

	const InterfacePipelines &InterfacePass::Pipelines(effects::ParticleBlend blend) const {
		static constexpr InterfacePipelines NONE;
		const InterfacePipelines *const set = Kit != nullptr ? Kit->Blend(blend) : nullptr;
		return set != nullptr ? *set : NONE;
	}

	void InterfacePass::ReleaseBuffers(SDL_GPUDevice *gpu) {
		// Released in the reverse of the order they were made, which is what the
		// device expects and what keeps a validation layer quiet.
		if (TransferBuffer != nullptr) {
			gpu::ReleaseTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(TransferBuffer));
		}
		if (IndexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(IndexBuffer));
		}
		if (VertexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(VertexBuffer));
		}
		ReleaseParticleBuffers(gpu);
		if (CompositeTransferBuffer != nullptr) {
			gpu::ReleaseTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(CompositeTransferBuffer));
		}
		if (CompositeIndexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(CompositeIndexBuffer));
		}
		if (CompositeVertexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(CompositeVertexBuffer));
		}
		for (const GroupLayer &layer : GroupLayers) {
			if (layer.Target != nullptr)
				gpu::ReleaseTexture(gpu, static_cast<SDL_GPUTexture *>(layer.Target));
		}
		for (const SpareGroupTarget &spare : SpareGroupTargets) {
			gpu::ReleaseTexture(gpu, static_cast<SDL_GPUTexture *>(spare.Target));
		}
	}

	void InterfacePass::Shutdown() {
		// Null when the renderer has closed first. What this pass made went with the
		// device then, so its handles are only forgotten.
		SDL_GPUDevice *const gpu = Gpu();
		if (Kit == nullptr) return;

		if (gpu != nullptr) ReleaseBuffers(gpu);
		GroupLayers.clear();
		SpareGroupTargets.clear();
		GroupFrame = 0;
		Targets.Clear();
		PendingTargetWrites.clear();
		DirectTargetRanges.clear();
		ShaderVariants.clear();
		ContentOwner = {};

		TransferBuffer = nullptr;
		CompositeTransferBuffer = nullptr;
		CompositeIndexBuffer = nullptr;
		CompositeVertexBuffer = nullptr;
		IndexBuffer = nullptr;
		VertexBuffer = nullptr;
		if (SentVertices) SentVertices->Forget();
		if (SentIndices) SentIndices->Forget();
		HeldPages.clear();
		MeshFonts = 0;
		Particles = {};
		ParticleDraws.clear();
		ParticleVertices.clear();
		ParticleVertexBuffer = nullptr;
		ParticleIndexBuffer = nullptr;
		ParticleTransferBuffer = nullptr;
		ParticleCapacity = 0;
		ScreenFormat = PassFormat = 0;
		OwnKit = false;

		VertexCapacity = 0;
		IndexCapacity = 0;
		TransferCapacity = 0;
		CompositeCanvas = {};
		SignatureValid = false;
		MeshDirty = true;
		LastUploadBytes = 0;
		Uploads = 0;
		Reuses = 0;
		// Last, because a shader variant is released through it.
		Kit.reset();
	}

	void InterfacePass::Submit(
		const gui::DrawList &list,
		const core::Vector2 &canvas,
		const core::Vector2 &targetPixels,
		ecs::Store &store
	) {
		Pending = list;
		RunsKnown = ImagesListed = false;
		SignatureValid = false;
		MeshDirty = true;
		PendingDamage.clear();
		PendingDamageValid = false;
		Canvas = canvas;
		TargetPixels = targetPixels;
		(void)PlaceCanvases(store);
	}

	void InterfacePass::Submit(
		const gui::DrawList &list,
		const core::Vector2 &canvas,
		const core::Vector2 &targetPixels,
		ecs::Store &store,
		uint64_t signature,
		bool damageValid,
		std::span<const gui::Compiled::DamageRegion> damage
	) {
		SubmitCommands(list, canvas, targetPixels, signature);
		PendingDamage.assign(damage.begin(), damage.end());
		PendingDamageValid = damageValid;
		(void)PlaceCanvases(store);
	}

	bool InterfacePass::PlaceCanvases(ecs::Store &store) {
		// Still signs under a still camera are not copied again. Rows can also leave without a write
		// to a canvas, which the layout counts.
		const ecs::ComponentId canvases = ecs::Components::Of<gui::SpatialCanvas>();
		const CanvasStamp now{
			store.Identity(), store.LayoutRevision(), store.ComponentMutationVersion(canvases)
		};
		if (TakenCanvases == now && !store.ComponentMutationEscaped(canvases)) return false;
		TakenCanvases = now;
		// Written over what was held, which shows whether a collector came, went or moved. A
		// camera that flies only moves the canvases.
		size_t count = 0;
		bool same = true;
		store.Each<const gui::SpatialCanvas>([&](ecs::Entity collector, const gui::SpatialCanvas &spatial) {
			if (count == SpatialCollectors.size()) SpatialCollectors.emplace_back();
			SpatialCollector &held = SpatialCollectors[count++];
			same = same && held.Collector == collector;
			held = SpatialCollector{collector, spatial};
		});
		if (same && count == SpatialCollectors.size()) return true;
		SpatialCollectors.resize(count);
		RunsKnown = PlacesKnown = false;
		return true;
	}

	std::span<const InterfacePass::BatchRun> InterfacePass::Runs() {
		if (RunsKnown) return BatchRuns;
		if (!PlacesKnown) {
			CanvasPlaces.clear();
			CanvasPlaces.reserve(SpatialCollectors.size());
			for (size_t at = 0; at < SpatialCollectors.size(); ++at)
				CanvasPlaces.try_emplace(SpatialCollectors[at].Collector, static_cast<uint32_t>(at));
			PlacesKnown = true;
		}
		BatchRuns.clear();
		const std::vector<InterfaceBatch> &batches = Mesh.Batches();
		// The transforms are in paint order too, so the next one wanted is mostly the next one.
		size_t next = 0;
		for (size_t at = 0; at < batches.size(); ++at) {
			const InterfaceBatch &batch = batches[at];
			if (at > 0 && batches[at - 1].Collector == batch.Collector) {
				BatchRun &run = BatchRuns.back();
				run.End = static_cast<uint32_t>(at + 1);
				run.Clip = core::Rect{
					{std::min(run.Clip.Min.X, batch.Clip.Min.X), std::min(run.Clip.Min.Y, batch.Clip.Min.Y)},
					{std::max(run.Clip.Max.X, batch.Clip.Max.X), std::max(run.Clip.Max.Y, batch.Clip.Max.Y)},
				};
				continue;
			}
			BatchRun run;
			run.First = static_cast<uint32_t>(at);
			run.End = static_cast<uint32_t>(at + 1);
			run.Clip = batch.Clip;
			if (const auto place = CanvasPlaces.find(batch.Collector); place != CanvasPlaces.end())
				run.Canvas = place->second;
			const std::vector<gui::CollectorTransform> &transforms = Pending.Transforms;
			if (next >= transforms.size() || transforms[next].Collector != batch.Collector)
				next = static_cast<size_t>(
					std::ranges::find(transforms, batch.Collector, &gui::CollectorTransform::Collector) -
					transforms.begin()
				);
			if (next < transforms.size())
				run.Transform = static_cast<uint32_t>(next++);
			else
				next = 0;
			BatchRuns.push_back(run);
		}
		RunsKnown = true;
		return BatchRuns;
	}

	void InterfacePass::Submit(
		const WorldCameraFrame &frame, const core::Vector2 &canvas, const core::Vector2 &targetPixels
	) {
		SubmitCommands(frame.SpatialCommands, canvas, targetPixels, frame.Compiled.Signature());
		PendingDamage.clear();
		PendingDamageValid = false;
		if (!std::ranges::equal(
				SpatialCollectors,
				frame.SpatialCollectors,
				{},
				&SpatialCollector::Collector,
				&SpatialCollector::Collector
			))
			RunsKnown = PlacesKnown = false;
		SpatialCollectors = frame.SpatialCollectors;
		TakenCanvases = {};
		Particles = frame.InterfaceParticles;
	}

	void InterfacePass::SubmitParticles(const effects::InterfaceParticleFrame &particles) {
		Particles = particles;
	}

	void InterfacePass::SubmitCommands(
		const gui::DrawList &list,
		const core::Vector2 &canvas,
		const core::Vector2 &targetPixels,
		uint64_t signature
	) {
		if (!SignatureValid || PendingSignature != signature) {
			Pending = list;
			RunsKnown = ImagesListed = false;
			PendingSignature = signature;
			SignatureValid = true;
			MeshDirty = true;
		}
		Canvas = canvas;
		TargetPixels = targetPixels;
	}

	bool InterfacePass::AddShaderVariant(
		const core::Name &name, std::span<const uint32_t> spirv, core::Name owner
	) {
		if (!name.IsValid() || spirv.empty() || Gpu() == nullptr) {
			return false;
		}

		// The fragment samples one image and reads the collector-space clip block.
		// SDL's pushed uniform data still needs a declared shader buffer slot.
		constexpr ShaderSlots SLOTS{.Samplers = 1, .Uniforms = 1};
		if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Fragment, SLOTS)) {
			ENGINE_ERROR("interface shader '{}': {}", name.Text(), *refused);
			return false;
		}

		ShaderVariant variant;
		variant.CodeHash = variant.AttemptHash = assets::Hasher::Of(std::as_bytes(spirv));
		variant.Pipelines = Kit->Variant(variant.CodeHash, spirv, name.Text());
		if (variant.Pipelines == nullptr) return false;
		ShaderVariants[ShaderKey(name, owner)] = std::move(variant);
		return true;
	}

	bool InterfacePass::DropShaderVariant(const core::Name &name, core::Name owner) {
		const auto found = ShaderVariants.find(ShaderKey(name, owner));
		if (found == ShaderVariants.end()) {
			return false;
		}
		const bool held = found->second.Pipelines != nullptr;
		ShaderVariants.erase(found);
		return held;
	}

	bool InterfacePass::HasShaderVariant(core::Name name, core::Name owner) const {
		const auto found = ShaderVariants.find(ShaderKey(name, owner));
		return name.IsValid() && found != ShaderVariants.end() && found->second.Pipelines != nullptr;
	}

	size_t InterfacePass::RefreshShaders(
		std::span<const core::Name> demanded, const ShaderLibrary &library, core::Name owner
	) {
		if (Gpu() == nullptr) return 0;
		size_t changed = 0;
		for (auto entry = ShaderVariants.begin(); entry != ShaderVariants.end();) {
			const auto key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			const auto name = core::Name::FromId(static_cast<uint32_t>(key));
			const auto *module = library.Find(name, owner);
			if (std::find(demanded.begin(), demanded.end(), name) != demanded.end() && module != nullptr &&
				!module->CodeHash.IsZero())
				continue;
			changed += HasShaderVariant(name, owner);
			DropShaderVariant(name, owner);
		}
		for (const auto name : demanded) {
			const auto *module = library.Find(name, owner);
			if (module == nullptr || module->CodeHash.IsZero()) continue;
			const auto key = ShaderKey(name, owner);
			const auto found = ShaderVariants.find(key);
			if (found != ShaderVariants.end() && found->second.CodeHash == module->CodeHash) {
				found->second.AttemptHash = module->CodeHash;
				continue;
			}
			if (found != ShaderVariants.end() && found->second.AttemptHash == module->CodeHash) continue;
			changed += AddShaderVariant(name, module->SpirV, owner);
			// Remember refusals too, without discarding the previous accepted pipeline.
			ShaderVariants[key].AttemptHash = module->CodeHash;
		}
		return changed;
	}

	size_t InterfacePass::DropContentOwner(core::Name owner) {
		if (!owner.IsValid()) return 0;
		size_t removed = 0;
		for (auto entry = ShaderVariants.begin(); entry != ShaderVariants.end();) {
			const auto key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			removed += DropShaderVariant(core::Name::FromId(static_cast<uint32_t>(key)), owner);
		}
		return removed;
	}

	void InterfacePass::SetFontPackage(gui::FontPackage package) {
		Fonts = std::move(package);
		if (Kit != nullptr) *Kit->Fonts = Fonts;
	}

	const gui::FontPackage *InterfacePass::FontPackageForCompile() const {
		const gui::FontPackage &package = Kit != nullptr ? *Kit->Fonts : Fonts;
		return package.Faces().empty() ? nullptr : &package;
	}

	bool InterfacePass::HoldShapedPages() {
		const ShapedGlyphAtlas &shaped = Kit->ShapedGlyphs();
		if (Kit->Fonts->Signature() != MeshFonts) return false;
		for (const HeldPage &held : HeldPages)
			if (shaped.Tenancy(held.Page) != held.Tenancy) return false;
		for (const HeldPage &held : HeldPages)
			Kit->ShapedGlyphs().Touch(held.Page, Kit->Frame);
		return true;
	}

	bool InterfacePass::EnsureCompositeGeometry(void *commandBuffer) {
		if (CompositeVertexBuffer != nullptr && CompositeIndexBuffer != nullptr &&
			CompositeCanvas == Canvas) {
			return true;
		}
		if (commandBuffer == nullptr || Gpu() == nullptr || Canvas.X <= 0.0f || Canvas.Y <= 0.0f) {
			return false;
		}
		SDL_GPUDevice *const gpu = Gpu();
		if (CompositeTransferBuffer != nullptr) {
			gpu::ReleaseTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(CompositeTransferBuffer));
			CompositeTransferBuffer = nullptr;
		}
		if (CompositeIndexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(CompositeIndexBuffer));
			CompositeIndexBuffer = nullptr;
		}
		if (CompositeVertexBuffer != nullptr) {
			gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(CompositeVertexBuffer));
			CompositeVertexBuffer = nullptr;
		}

		const InterfaceVertex vertices[4]{
			{0.0f, 0.0f, 0.0f, 0.0f},
			{1.0f, 0.0f, 1.0f, 0.0f},
			{1.0f, 1.0f, 1.0f, 1.0f},
			{0.0f, 1.0f, 0.0f, 1.0f},
		};
		const uint16_t indices[6]{0, 1, 2, 0, 2, 3};
		SDL_GPUBufferCreateInfo vertexInfo{};
		vertexInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
		vertexInfo.size = sizeof(vertices);
		CompositeVertexBuffer = gpu::CreateBuffer(gpu, &vertexInfo);
		SDL_GPUBufferCreateInfo indexInfo{};
		indexInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
		indexInfo.size = sizeof(indices);
		CompositeIndexBuffer = gpu::CreateBuffer(gpu, &indexInfo);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = sizeof(vertices) + sizeof(indices);
		CompositeTransferBuffer = gpu::CreateTransferBuffer(gpu, &transferInfo);
		if (CompositeVertexBuffer == nullptr || CompositeIndexBuffer == nullptr ||
			CompositeTransferBuffer == nullptr) {
			return false;
		}
		void *mapped = SDL_MapGPUTransferBuffer(
			gpu, static_cast<SDL_GPUTransferBuffer *>(CompositeTransferBuffer), true
		);
		if (mapped == nullptr) return false;
		std::memcpy(mapped, vertices, sizeof(vertices));
		std::memcpy(static_cast<uint8_t *>(mapped) + sizeof(vertices), indices, sizeof(indices));
		SDL_UnmapGPUTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(CompositeTransferBuffer));
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(static_cast<SDL_GPUCommandBuffer *>(commandBuffer));
		if (copy == nullptr) return false;
		SDL_GPUTransferBufferLocation source{};
		source.transfer_buffer = static_cast<SDL_GPUTransferBuffer *>(CompositeTransferBuffer);
		SDL_GPUBufferRegion target{};
		target.buffer = static_cast<SDL_GPUBuffer *>(CompositeVertexBuffer);
		target.size = sizeof(vertices);
		gpu::UploadBuffer(copy, &source, &target, true, "interface composite");
		source.offset = sizeof(vertices);
		target.buffer = static_cast<SDL_GPUBuffer *>(CompositeIndexBuffer);
		target.size = sizeof(indices);
		gpu::UploadBuffer(copy, &source, &target, true, "interface composite");
		SDL_EndGPUCopyPass(copy);
		CompositeCanvas = Canvas;
		LastUploadBytes += sizeof(vertices) + sizeof(indices);
		return true;
	}

	bool InterfacePass::Prepare(void *commandBuffer) {
		LastPreparation = OverlayRecordStatus::Failed;
		EmptyPrepared = false;
		LastUploadBytes = 0;
		LastParticleBytes = 0;
		if (Gpu() == nullptr || commandBuffer == nullptr) {
			return false;
		}

		SDL_GPUDevice *const gpu = Gpu();

		if (!ImagesListed) {
			ResolvedImages.clear();
			for (const gui::DrawCommand &draw : Pending.Commands) {
				const bool image = draw.Kind == gui::DrawKind::Image && draw.Image.IsValid();
				const bool viewport = draw.Kind == gui::DrawKind::Viewport;
				if (!image && !viewport) continue;
				const ecs::Entity source = viewport ? draw.Source : ecs::NULL_ENTITY;
				if (std::ranges::none_of(ResolvedImages, [&](const ResolvedImage &entry) {
						return entry.Viewport == source && (viewport || entry.Name == draw.Image);
					}))
					ResolvedImages.push_back({draw.Image, source, {}});
			}
			ImagesListed = true;
			MeshDirty = true;
		}
		const auto sameGeometry = [](const InterfaceImage &left, const InterfaceImage &right) {
			return left.Cell.Scale == right.Cell.Scale && left.Cell.OffsetU == right.Cell.OffsetU &&
				   left.Cell.OffsetV == right.Cell.OffsetV && left.UVMax == right.UVMax &&
				   left.Width == right.Width && left.Height == right.Height;
		};
		for (ResolvedImage &entry : ResolvedImages) {
			const InterfaceImage now = entry.Viewport != ecs::NULL_ENTITY
										   ? (Viewports ? Viewports(entry.Viewport) : InterfaceImage{})
										   : (Images ? Images(entry.Name) : InterfaceImage{});
			if (!sameGeometry(entry.Value, now)) MeshDirty = true;
			entry.Value = now;
		}

		const bool sized =
			TargetPixels.X > 0.0f && TargetPixels.Y > 0.0f && Canvas.X > 0.0f && Canvas.Y > 0.0f;
		const float density = sized ? std::min(TargetPixels.X / Canvas.X, TargetPixels.Y / Canvas.Y) : 1.0f;
		if (density != MeshDensity) {
			MeshDensity = density;
			MeshDirty = true;
		}

		if (!HoldShapedPages()) MeshDirty = true;

		if (!MeshDirty && (Mesh.Indices().empty() || (VertexBuffer != nullptr && IndexBuffer != nullptr))) {
			Reuses++;
			const bool drawable = PrepareParticles(commandBuffer) || !Mesh.Indices().empty();
			EmptyPrepared = !drawable;
			const bool ready =
				drawable && PrepareGroups(commandBuffer) && PrepareRetainedTargets(commandBuffer);
			if (ready || EmptyPrepared) LastPreparation = OverlayRecordStatus::Complete;
			return ready;
		}

		const auto information = [](const InterfaceImage &image) {
			return InterfaceImageInfo{
				core::Vector2{
					static_cast<float>(image.Width) * image.Cell.Scale,
					static_cast<float>(image.Height) * image.Cell.Scale,
				},
				image.Cell,
				image.UVMax,
			};
		};
		ENGINE_DELTA("render.interface.mesh.build");
		// Nobody else counts on the glyphs of the mesh this one replaces.
		if (OwnKit) ++Kit->Frame;
		Mesh.Build(
			Pending,
			Kit->Glyphs,
			[&](const core::Name &name) {
				const auto found = std::find_if(
					ResolvedImages.begin(), ResolvedImages.end(), [&](const ResolvedImage &entry) {
						return entry.Viewport == ecs::NULL_ENTITY && entry.Name == name;
					}
				);
				if (found == ResolvedImages.end()) {
					return InterfaceImageInfo{};
				}
				return information(found->Value);
			},
			[&](ecs::Entity viewport) {
				const auto found = std::find_if(
					ResolvedImages.begin(), ResolvedImages.end(), [&](const ResolvedImage &entry) {
						return entry.Viewport == viewport;
					}
				);
				return found != ResolvedImages.end() ? information(found->Value) : InterfaceImageInfo{};
			},
			&Kit->ShapedGlyphs(),
			FontPackageForCompile(),
			Kit->Frame,
			MeshDensity
		);
		MeshFonts = Kit->Fonts->Signature();
		RunsKnown = false;
		BatchContents.clear();
		HeldPages.clear();
		for (const InterfaceBatch &batch : Mesh.Batches()) {
			if (batch.ShapedPage == UINT16_MAX ||
				std::ranges::find(HeldPages, batch.ShapedPage, &HeldPage::Page) != HeldPages.end())
				continue;
			HeldPages.push_back({batch.ShapedPage, Kit->ShapedGlyphs().Tenancy(batch.ShapedPage)});
		}
		if (!Kit->UploadShapedGlyphs(LastUploadBytes)) return false;
		Recorded = Mesh.Batches().size();

		const auto vertices = static_cast<uint32_t>(Mesh.Vertices().size());
		const auto indices = static_cast<uint32_t>(Mesh.Indices().size());
		const bool particles = PrepareParticles(commandBuffer);
		if (vertices == 0 || indices == 0) {
			MeshDirty = false;
			EmptyPrepared = !particles;
			const bool ready =
				particles && PrepareGroups(commandBuffer) && PrepareRetainedTargets(commandBuffer);
			if (ready || EmptyPrepared) LastPreparation = OverlayRecordStatus::Complete;
			return ready;
		}

		const uint32_t vertexBytes = vertices * sizeof(InterfaceVertex);
		const uint32_t indexBytes = indices * sizeof(uint32_t);

		// **Grown and never shrunk.** An interface that opened a large panel
		// once and closed it would otherwise reallocate on the frame it opened
		// again - and a buffer reallocation mid-frame is a stall the panel gets
		// blamed for.
		const auto grow =
			[&](void *&buffer, uint32_t &capacity, uint32_t bytes, SDL_GPUBufferUsageFlags usage) {
				if (buffer != nullptr && capacity >= bytes) return false;
				if (buffer != nullptr) gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(buffer));
				SDL_GPUBufferCreateInfo info{};
				info.usage = usage;
				info.size = bytes;
				buffer = gpu::CreateBuffer(gpu, &info);
				capacity = buffer != nullptr ? bytes : 0;
				return true;
			};
		if (grow(VertexBuffer, VertexCapacity, vertexBytes, SDL_GPU_BUFFERUSAGE_VERTEX))
			SentVertices->Forget();
		if (grow(IndexBuffer, IndexCapacity, indexBytes, SDL_GPU_BUFFERUSAGE_INDEX)) SentIndices->Forget();
		if (VertexBuffer == nullptr || IndexBuffer == nullptr) return false;

		// One word that changes makes the whole mesh again, and nearly all of it comes out as
		// it was. Only what did not goes to the device, all of it in one copy.
		struct Part {
			void *Buffer;
			std::span<const std::byte> Bytes;
			std::span<const SentBytes::Range> Changed;
			std::string_view Label;
		};
		const std::span<const std::byte> vertexData = std::as_bytes(std::span(Mesh.Vertices()));
		const std::span<const std::byte> indexData = std::as_bytes(std::span(Mesh.Indices()));
		const std::array parts{
			Part{VertexBuffer, vertexData, SentVertices->Change(vertexData), "interface vertices"},
			Part{IndexBuffer, indexData, SentIndices->Change(indexData), "interface indices"},
		};
		uint32_t total = 0;
		for (const Part &part : parts)
			for (const SentBytes::Range &range : part.Changed)
				total += range.Size;
		// In bytes: those held against what the device has, and those sent.
		ENGINE_DELTA_ROWS("render.interface.mesh.compare", vertexBytes + indexBytes, total);
		if (total > 0) {
			const auto fail = [&] {
				SentVertices->Forget();
				SentIndices->Forget();
				return false;
			};
			if (TransferBuffer == nullptr || TransferCapacity < total) {
				if (TransferBuffer != nullptr)
					gpu::ReleaseTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(TransferBuffer));
				SDL_GPUTransferBufferCreateInfo info{};
				info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
				info.size = total;
				TransferBuffer = gpu::CreateTransferBuffer(gpu, &info);
				TransferCapacity = TransferBuffer != nullptr ? total : 0;
			}
			if (TransferBuffer == nullptr) return fail();
			auto *staging = static_cast<SDL_GPUTransferBuffer *>(TransferBuffer);

			// **Cycled, because this buffer was written last frame and may still be
			// in flight.** Without it the copy would overwrite bytes a queued frame
			// has not read yet, which draws last frame's interface at this frame's
			// positions - a tearing that only appears under load.
			auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(gpu, staging, true));
			if (mapped == nullptr) return fail();
			for (const Part &part : parts)
				for (const SentBytes::Range &range : part.Changed)
					mapped = std::ranges::copy(part.Bytes.subspan(range.Offset, range.Size), mapped).out;
			SDL_UnmapGPUTransferBuffer(gpu, staging);

			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(static_cast<SDL_GPUCommandBuffer *>(commandBuffer));
			SDL_GPUTransferBufferLocation from{staging, 0};
			for (const Part &part : parts)
				for (const SentBytes::Range &range : part.Changed) {
					const SDL_GPUBufferRegion to{
						static_cast<SDL_GPUBuffer *>(part.Buffer), range.Offset, range.Size
					};
					// Only what is sent whole may take another buffer: the rest of this one stays.
					gpu::UploadBuffer(copy, &from, &to, range.Size == part.Bytes.size(), part.Label);
					from.offset += range.Size;
				}
			SDL_EndGPUCopyPass(copy);
		}
		MeshDirty = false;
		LastUploadBytes += total;
		Uploads++;
		const bool ready = PrepareGroups(commandBuffer) && PrepareRetainedTargets(commandBuffer);
		if (ready) LastPreparation = OverlayRecordStatus::Complete;
		return ready;
	}

	void InterfacePass::ReleaseParticleBuffers(SDL_GPUDevice *gpu) {
		if (ParticleTransferBuffer != nullptr)
			gpu::ReleaseTransferBuffer(gpu, static_cast<SDL_GPUTransferBuffer *>(ParticleTransferBuffer));
		for (void *buffer : {ParticleIndexBuffer, ParticleVertexBuffer})
			if (buffer != nullptr) gpu::ReleaseBuffer(gpu, static_cast<SDL_GPUBuffer *>(buffer));
		ParticleTransferBuffer = ParticleIndexBuffer = ParticleVertexBuffer = nullptr;
		ParticleCapacity = 0;
	}

	bool InterfacePass::PrepareParticles(void *commandBuffer) {
		ParticleDraws.clear();
		ParticleVertices.clear();
		if (Particles.Runs.empty()) return false;
		ENGINE_PROFILE_CAT("interface particles", core::ProfileCategory::Interface);
		ENGINE_DELTA("render.interface.particles.build");

		RunsByEmitter.clear();
		for (const effects::InterfaceParticleRun &run : Particles.Runs)
			RunsByEmitter.push_back({run.Emitter.Id, &run});
		std::ranges::sort(RunsByEmitter, {}, &EmitterRun::Emitter);

		const std::vector<InterfaceBatch> &batches = Mesh.Batches();
		for (size_t index = 0; index < batches.size(); index++) {
			const InterfaceBatch &batch = batches[index];
			if (batch.Particles == ecs::NULL_ENTITY) continue;
			const auto found =
				std::ranges::lower_bound(RunsByEmitter, batch.Particles.Id, {}, &EmitterRun::Emitter);
			if (found == RunsByEmitter.end() || found->Emitter != batch.Particles.Id) continue;
			const effects::InterfaceParticleRun *const run = found->Run;
			// One whose texture is missing or still loading waits for it, as a
			// picture does. A flash of plain squares would be the worse of the two.
			InterfaceImage image;
			if (run->Texture.IsValid()) {
				image = Images ? Images(run->Texture) : InterfaceImage{};
				if (image.Texture == nullptr) continue;
			}
			// A value that is no mode stops here.
			const effects::ParticleBlend blend =
				run->Blend <= effects::ParticleBlend::Multiply ? run->Blend : effects::ParticleBlend::Normal;
			if (Pipelines(blend).Screen == nullptr) {
				ENGINE_WARN_EVERY(5.0, "interface particles: pipeline: {}", SDL_GetError());
				continue;
			}

			ParticleDraw draw;
			draw.Batch = index;
			draw.FirstIndex = static_cast<uint32_t>(ParticleVertices.size() / 4 * 6);
			draw.Texture = image.Texture;
			draw.SampledSRGB = image.SampledSRGB;
			draw.Blend = blend;
			const bool square = image.Texture == nullptr && !run->Soft;
			if (image.Texture == nullptr) draw.Shape = square ? ParticleDraw::SQUARE : ParticleDraw::DOT;
			AppendParticleQuads(
				std::span(Particles.Particles).subspan(run->First, run->Count),
				run->Side,
				image.Cell,
				image.UVMax,
				square,
				batch,
				ParticleVertices
			);
			draw.IndexCount = static_cast<uint32_t>(ParticleVertices.size() / 4 * 6) - draw.FirstIndex;
			if (draw.IndexCount > 0) ParticleDraws.push_back(draw);
		}
		if (ParticleDraws.empty()) return false;
		if (UploadParticles(commandBuffer)) return true;
		ParticleDraws.clear();
		return false;
	}

	bool InterfacePass::UploadParticles(void *commandBuffer) {
		SDL_GPUDevice *const gpu = Gpu();
		const auto quads = static_cast<uint32_t>(ParticleVertices.size() / 4);
		const auto vertexBytes = static_cast<uint32_t>(ParticleVertices.size() * sizeof(InterfaceVertex));
		// Every quad has the same six indices, so they go up only when the buffers grow.
		const bool grown = ParticleCapacity < quads;
		if (grown) {
			ReleaseParticleBuffers(gpu);
			ParticleCapacity = std::bit_ceil(std::max(quads, 256u));
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
			info.size = ParticleCapacity * 4 * sizeof(InterfaceVertex);
			ParticleVertexBuffer = gpu::CreateBuffer(gpu, &info);
			info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
			info.size = ParticleCapacity * 6 * sizeof(uint32_t);
			ParticleIndexBuffer = gpu::CreateBuffer(gpu, &info);
			SDL_GPUTransferBufferCreateInfo staging{};
			staging.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			staging.size = ParticleCapacity * (4 * sizeof(InterfaceVertex) + 6 * sizeof(uint32_t));
			ParticleTransferBuffer = gpu::CreateTransferBuffer(gpu, &staging);
			if (ParticleVertexBuffer == nullptr || ParticleIndexBuffer == nullptr ||
				ParticleTransferBuffer == nullptr) {
				ReleaseParticleBuffers(gpu);
				return false;
			}
		}

		auto *staging = static_cast<SDL_GPUTransferBuffer *>(ParticleTransferBuffer);
		auto *mapped = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(gpu, staging, true));
		if (mapped == nullptr) {
			// The indices are not up yet either, so the next frame starts over.
			ReleaseParticleBuffers(gpu);
			return false;
		}
		std::memcpy(mapped, ParticleVertices.data(), vertexBytes);
		const uint32_t indexBytes = grown ? ParticleCapacity * 6 * sizeof(uint32_t) : 0;
		if (grown) {
			auto *indices = reinterpret_cast<uint32_t *>(mapped + vertexBytes);
			for (uint32_t quad = 0; quad < ParticleCapacity; quad++)
				for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
					*indices++ = quad * 4 + corner;
		}
		SDL_UnmapGPUTransferBuffer(gpu, staging);

		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(static_cast<SDL_GPUCommandBuffer *>(commandBuffer));
		SDL_GPUTransferBufferLocation from{};
		from.transfer_buffer = staging;
		SDL_GPUBufferRegion to{};
		to.buffer = static_cast<SDL_GPUBuffer *>(ParticleVertexBuffer);
		to.size = vertexBytes;
		gpu::UploadBuffer(copy, &from, &to, true, "interface particles");
		if (grown) {
			from.offset = vertexBytes;
			to.buffer = static_cast<SDL_GPUBuffer *>(ParticleIndexBuffer);
			to.size = indexBytes;
			gpu::UploadBuffer(copy, &from, &to, true, "interface particles");
		}
		SDL_EndGPUCopyPass(copy);
		LastParticleBytes = vertexBytes + indexBytes;
		return true;
	}

	const InterfacePass::ParticleDraw *InterfacePass::ParticlesOf(size_t batch) const {
		const auto found = std::lower_bound(
			ParticleDraws.begin(), ParticleDraws.end(), batch, [](const ParticleDraw &draw, size_t wanted) {
				return draw.Batch < wanted;
			}
		);
		return found != ParticleDraws.end() && found->Batch == batch ? &*found : nullptr;
	}

	void InterfacePass::BindGeometry(void *renderPass, void *vertices, void *indices) {
		auto *pass = static_cast<SDL_GPURenderPass *>(renderPass);
		const SDL_GPUBufferBinding vertex{static_cast<SDL_GPUBuffer *>(vertices), 0};
		SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
		const SDL_GPUBufferBinding index{static_cast<SDL_GPUBuffer *>(indices), 0};
		SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
	}

	OverlayRecordStatus InterfacePass::PreparationStatus() const {
		return typeid(*this) == typeid(InterfacePass) ? LastPreparation : OverlayRecordStatus::Unknown;
	}

	OverlayRecordStatus InterfacePass::LayerAvailability(OverlayLayer) const {
		return typeid(*this) == typeid(InterfacePass) ? OverlayRecordStatus::Complete
													  : OverlayRecordStatus::Unknown;
	}

	OverlayLayerContent InterfacePass::LayerContent(OverlayLayer layer) const {
		if (typeid(*this) != typeid(InterfacePass)) return OverlayLayerContent::Unknown;
		bool present = false;
		// Looked for once for each collector, and in order: a town has thousands of both.
		std::vector<uint64_t> placed;
		placed.reserve(SpatialCollectors.size());
		for (const SpatialCollector &entry : SpatialCollectors)
			placed.push_back(entry.Collector.Id);
		std::ranges::sort(placed);
		bool haveCollector = false;
		bool spatial = false;
		ecs::Entity lastCollector;
		for (const gui::DrawCommand &command : Pending.Commands) {
			if (!haveCollector || command.Collector != lastCollector) {
				spatial = std::ranges::binary_search(placed, command.Collector.Id);
				lastCollector = command.Collector;
				haveCollector = true;
			}
			if (spatial != command.Spatial) return OverlayLayerContent::Invalid;
			if (spatial == (layer == OverlayLayer::Spatial)) present = true;
		}
		return present ? OverlayLayerContent::Present : OverlayLayerContent::Empty;
	}

	bool InterfacePass::PreparedEmpty() const {
		return typeid(*this) == typeid(InterfacePass) && EmptyPrepared;
	}

	void InterfacePass::RecordScreenRange(
		void *commandBuffer,
		void *renderPass,
		size_t firstCommand,
		size_t commandCount,
		const core::Rect *damage,
		const core::Rect *targetBounds,
		const core::Vector2 *targetPixels
	) {
		auto *command = static_cast<SDL_GPUCommandBuffer *>(commandBuffer);
		auto *pass = static_cast<SDL_GPURenderPass *>(renderPass);
		if (command == nullptr || pass == nullptr || Gpu() == nullptr) {
			if (ScreenCheck) *ScreenCheck = false;
			return;
		}
		if (Mesh.Batches().empty()) return;
		if (!Mesh.Indices().empty() && (VertexBuffer == nullptr || IndexBuffer == nullptr)) {
			if (ScreenCheck) *ScreenCheck = false;
			return;
		}

		SDL_GPUGraphicsPipeline *const defaultPipeline = Pipelines().Screen;
		BindScreen(pass, defaultPipeline);
		SDL_GPUGraphicsPipeline *boundPipeline = defaultPipeline;
		void *boundVertices = nullptr;

		SDL_GPUTexture *const atlas = Kit->AtlasTexture;
		const auto targetFormat = Kit->Format;
		// Screen tint and blending use encoded values on UNORM attachments. Other
		// target formats retain their existing hardware transfer or HDR semantics.
		const bool encodedTarget = targetFormat == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_B5G5R5A1_UNORM ||
								   targetFormat == SDL_GPU_TEXTUREFORMAT_B4G4R4A4_UNORM;

		// **Rebound per batch only when it changes.** A bind is cheap and a
		// redundant one is not free; tracking the last one is four lines against
		// a bind per quad. The sampler is part of the same binding, so a change
		// of filtering counts as a change of texture for this purpose.
		SDL_GPUTexture *bound = nullptr;
		SDL_GPUSampler *boundSampler = nullptr;

		const core::Rect localBounds = targetBounds != nullptr ? *targetBounds : core::Rect{};
		const core::Vector2 localCanvas =
			targetBounds != nullptr ? localBounds.Max - localBounds.Min : Canvas;
		const core::Vector2 localPixels = targetPixels != nullptr ? *targetPixels : TargetPixels;
		const size_t endCommand = firstCommand + commandCount;
		const std::vector<InterfaceBatch> &batches = Mesh.Batches();
		const std::span<const BatchRun> runs = Runs();
		const auto byCommand = [](const InterfaceBatch &batch) { return batch.FirstCommand; };
		const auto begin = std::ranges::lower_bound(batches, firstCommand, {}, byCommand);
		const auto end = std::ranges::lower_bound(begin, batches.end(), endCommand, {}, byCommand);
		size_t run = 0;
		for (auto at = begin; at != end; ++at) {
			const InterfaceBatch &batch = *at;
			const auto batchIndex = static_cast<size_t>(at - batches.begin());
			if (at == begin)
				run = RunOf(runs, batchIndex);
			else if (batchIndex >= runs[run].End)
				++run;
			if (runs[run].Canvas != BatchRun::NONE) continue;
			const ParticleDraw *particles = nullptr;
			if (batch.Particles != ecs::NULL_ENTITY) {
				particles = ParticlesOf(batchIndex);
				if (particles == nullptr) continue;
			}
			const gui::CollectorTransform *const transform =
				runs[run].Transform != BatchRun::NONE ? &Pending.Transforms[runs[run].Transform] : nullptr;
			const core::Vector2 origin = targetBounds != nullptr ? -localBounds.Min
										 : transform != nullptr	 ? transform->Origin
																 : core::Vector2::Zero;
			const core::Vector2 scale = targetBounds == nullptr && transform != nullptr
											? transform->Scale
											: core::Vector2{1.0f, 1.0f};

			// Screen collectors use their logical canvas while world collectors
			// retain the display canvas submitted by the client. A shared list can
			// contain both, and a single canvas would scale one of those spaces
			// incorrectly when the interface scale differs from one.
			const float canvas[6] = {
				localCanvas.X > 0.0f ? localCanvas.X : 1.0f,
				localCanvas.Y > 0.0f ? localCanvas.Y : 1.0f,
				origin.X,
				origin.Y,
				scale.X,
				scale.Y,
			};
			SDL_PushGPUVertexUniformData(command, 0, canvas, sizeof(canvas));

			// **Bound per batch only when it changes**, `bound`'s own reason
			// applied to a pipeline instead of a texture. A batch naming no
			// shader - the ordinary case - or one whose variant has not
			// built yet draws with the pass's own shader rather than
			// nothing: the same "keep the last frame's" the codebase reaches
			// for whenever a resolve can fail.
			SDL_GPUGraphicsPipeline *wanted = defaultPipeline;
			if (batch.Shader.IsValid()) {
				const auto found = ShaderVariants.find(ShaderKey(batch.Shader, ContentOwner));
				if (found != ShaderVariants.end()) {
					wanted = found->second.Pipelines != nullptr ? found->second.Pipelines->Screen : nullptr;
				}
			}
			if (particles != nullptr) {
				wanted = Pipelines(particles->Blend).Screen;
			}
			if (wanted == nullptr) {
				if (ScreenCheck) *ScreenCheck = false;
				continue;
			}
			if (wanted != boundPipeline) {
				BindScreen(pass, wanted);
				boundPipeline = wanted;
			}

			SDL_GPUTexture *texture = atlas;
			bool sampledSRGB = false;
			if (SDL_GPUTexture *const shaped = Kit->ShapedPage(batch.ShapedPage); shaped != nullptr) {
				texture = shaped;
			}

			if (particles != nullptr && particles->Texture != nullptr) {
				texture = static_cast<SDL_GPUTexture *>(particles->Texture);
				sampledSRGB = particles->SampledSRGB;
			}
			if (batch.Image.IsValid() || batch.Viewport != ecs::NULL_ENTITY) {
				const auto found = std::find_if(
					ResolvedImages.begin(), ResolvedImages.end(), [&](const ResolvedImage &entry) {
						return batch.Viewport != ecs::NULL_ENTITY
								   ? entry.Viewport == batch.Viewport
								   : entry.Viewport == ecs::NULL_ENTITY && entry.Name == batch.Image;
					}
				);
				if (found != ResolvedImages.end() && found->Value.Texture != nullptr) {
					texture = static_cast<SDL_GPUTexture *>(found->Value.Texture);
					sampledSRGB = found->Value.SampledSRGB;
				} else {
					// A picture that is missing or still loading shows the
					// element's background. The atlas would draw its glyphs.
					continue;
				}
			}

			if (texture == nullptr) {
				if (ScreenCheck) *ScreenCheck = false;
				continue;
			}

			SDL_GPUSampler *const sampler =
				batch.Resample == gui::ResampleMode::Pixelated ? Kit->PixelSampler : Kit->Sampler;
			if (texture != bound || sampler != boundSampler) {
				SDL_GPUTextureSamplerBinding binding{};
				binding.texture = texture;
				binding.sampler = sampler;
				SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
				bound = texture;
				boundSampler = sampler;
			}

			FragmentUniforms uniforms = FragmentUniformsFor(batch);
			if (particles != nullptr) particles->Mark(uniforms.MaskData[0]);
			uniforms.MaskCount[2] = encodedTarget && sampledSRGB ? 1.0f : 0.0f;
			SDL_PushGPUFragmentUniformData(
				static_cast<SDL_GPUCommandBuffer *>(commandBuffer), 0, &uniforms, sizeof(uniforms)
			);

			// **The scissor is in device pixels and `Clip` is in canvas units.**
			// `ScissorFor` carries why those are not the same number and what
			// clipping the interface to a fraction of the panel looked like.
			core::Rect clippedCanvas = batch.Clip;
			if (damage != nullptr) {
				clippedCanvas.Min.X = std::max(clippedCanvas.Min.X, damage->Min.X);
				clippedCanvas.Min.Y = std::max(clippedCanvas.Min.Y, damage->Min.Y);
				clippedCanvas.Max.X = std::min(clippedCanvas.Max.X, damage->Max.X);
				clippedCanvas.Max.Y = std::min(clippedCanvas.Max.Y, damage->Max.Y);
			}
			const core::Rect presentationClip{
				origin + clippedCanvas.Min * scale,
				origin + clippedCanvas.Max * scale,
			};
			const InterfaceScissor clipped = ScissorFor(presentationClip, localCanvas, localPixels);
			if (clipped.Empty()) {
				continue;
			}

			const SDL_Rect scissor{clipped.X, clipped.Y, clipped.Width, clipped.Height};
			SDL_SetGPUScissor(pass, &scissor);

			void *vertices = particles != nullptr ? ParticleVertexBuffer : VertexBuffer;
			if (boundVertices != vertices) {
				BindGeometry(pass, vertices, particles != nullptr ? ParticleIndexBuffer : IndexBuffer);
				boundVertices = vertices;
			}
			SDL_DrawGPUIndexedPrimitives(
				pass,
				particles != nullptr ? particles->IndexCount : batch.IndexCount,
				1,
				particles != nullptr ? particles->FirstIndex : batch.FirstIndex,
				0,
				0
			);
		}
	}

	void InterfacePass::RecordComposite(
		void *commandBuffer,
		void *renderPass,
		void *texture,
		const core::Rect &bounds,
		float opacity,
		const core::Rect *targetBounds,
		const core::Vector2 *targetPixels
	) {
		auto *command = static_cast<SDL_GPUCommandBuffer *>(commandBuffer);
		auto *pass = static_cast<SDL_GPURenderPass *>(renderPass);
		if (command == nullptr || pass == nullptr || texture == nullptr || Gpu() == nullptr ||
			CompositeVertexBuffer == nullptr || CompositeIndexBuffer == nullptr) {
			if (ScreenCheck) *ScreenCheck = false;
			return;
		}
		BindScreen(pass, Pipelines().Screen);
		SDL_GPUBufferBinding vertex{};
		vertex.buffer = static_cast<SDL_GPUBuffer *>(CompositeVertexBuffer);
		SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
		SDL_GPUBufferBinding index{};
		index.buffer = static_cast<SDL_GPUBuffer *>(CompositeIndexBuffer);
		// The composite quad keeps its own six 16-bit indices.
		SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_16BIT);
		const core::Vector2 extent = bounds.Max - bounds.Min;
		if (extent.X <= 0.0f || extent.Y <= 0.0f) return;
		const core::Rect destination = targetBounds != nullptr ? *targetBounds : core::Rect{};
		const core::Vector2 destinationExtent =
			targetBounds != nullptr ? destination.Max - destination.Min : Canvas;
		const core::Vector2 destinationPixels = targetPixels != nullptr ? *targetPixels : TargetPixels;
		const core::Vector2 origin = targetBounds != nullptr ? bounds.Min - destination.Min : bounds.Min;
		const float canvas[6]{
			destinationExtent.X, destinationExtent.Y, origin.X, origin.Y, extent.X, extent.Y
		};
		SDL_PushGPUVertexUniformData(command, 0, canvas, sizeof(canvas));
		FragmentUniforms uniforms = FragmentUniformsFor({{0.0f, 0.0f}, {1.0f, 1.0f}});
		uniforms.MaskCount[1] = std::clamp(opacity, 0.0f, 1.0f);
		uniforms.MaskCount[3] = 1.0f;
		SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_GPUTextureSamplerBinding binding{};
		binding.texture = static_cast<SDL_GPUTexture *>(texture);
		binding.sampler = Kit->Sampler;
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		const core::Rect localBounds{origin, origin + extent};
		const InterfaceScissor whole = ScissorFor(localBounds, destinationExtent, destinationPixels);
		if (whole.Empty()) return;
		const SDL_Rect scissor{whole.X, whole.Y, whole.Width, whole.Height};
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUIndexedPrimitives(pass, 6, 1, 0, 0, 0);
	}

	void InterfacePass::RecordGroupRange(
		void *commandBuffer,
		void *renderPass,
		size_t firstCommand,
		size_t endCommand,
		size_t parent,
		const core::Rect *targetBounds,
		const core::Vector2 *targetPixels
	) {
		size_t cursor = firstCommand;
		for (size_t index = 0; index < GroupLayers.size(); index++) {
			const GroupLayer &child = GroupLayers[index];
			if (child.Parent != parent || child.First < cursor || child.End > endCommand) continue;
			RecordScreenRange(
				commandBuffer, renderPass, cursor, child.First - cursor, nullptr, targetBounds, targetPixels
			);
			if (child.Target != nullptr) {
				RecordComposite(
					commandBuffer,
					renderPass,
					child.Target,
					child.Bounds,
					child.Opacity,
					targetBounds,
					targetPixels
				);
			} else {
				if (child.Opacity < 1.0f) {
					if (ScreenCheck) *ScreenCheck = false;
					// The source range remains the only visible fallback when its
					// transient target could not be made. A direct batch cannot apply
					// one opacity after its children blended, so report the deliberate
					// degradation instead of pretending this is isolated composition.
					ENGINE_WARN_EVERY(
						5.0, "interface CanvasGroup target unavailable; drawing unisolated children"
					);
				}
				RecordGroupRange(
					commandBuffer, renderPass, child.First, child.End, index, targetBounds, targetPixels
				);
			}
			cursor = child.End;
		}
		RecordScreenRange(
			commandBuffer, renderPass, cursor, endCommand - cursor, nullptr, targetBounds, targetPixels
		);
	}

	bool InterfacePass::PrepareGroups(void *commandBuffer) {
		ENGINE_PROFILE_CAT("interface groups", core::ProfileCategory::Interface);
		constexpr size_t maximumGroups = 8;
		constexpr uint64_t maximumBytes = 64ull * 1024 * 1024;
		SDL_GPUDevice *const gpu = Gpu();
		// Last frame's group targets are parked as spares; each group below takes
		// one of its size back, and its render pass cycles it, so a target still
		// read by a frame in flight is not overwritten.
		GroupFrame++;
		for (const GroupLayer &layer : GroupLayers) {
			if (layer.Target == nullptr) continue;
			SpareGroupTargets.push_back(
				SpareGroupTarget{
					layer.Target,
					static_cast<uint32_t>(layer.Pixels.X),
					static_cast<uint32_t>(layer.Pixels.Y),
					static_cast<uint32_t>(Kit->Format),
					GroupFrame,
				}
			);
		}
		GroupLayers.clear();
		std::erase_if(SpareGroupTargets, [&](const SpareGroupTarget &spare) {
			if (spare.Parked + SPARE_GROUP_FRAMES >= GroupFrame) return false;
			gpu::ReleaseTexture(gpu, static_cast<SDL_GPUTexture *>(spare.Target));
			return true;
		});
		if (Pending.Operations.empty() || Canvas.X <= 0.0f || Canvas.Y <= 0.0f) return true;
		// Groups retain their source commands when the shared composite geometry
		// cannot be prepared. Returning success lets Record use that direct path
		// rather than making a transient allocation failure erase the interface.
		if (!EnsureCompositeGeometry(commandBuffer)) return true;

		std::vector<size_t> stack;
		// How deep in a group that shows nothing. The mesh has nothing of it, so it needs no image.
		size_t hidden = 0;
		for (const gui::DrawOperation &operation : Pending.Operations) {
			const bool begins = operation.Kind == gui::DrawOperationKind::BeginGroup;
			if (begins && (hidden > 0 || operation.Transparency >= 1.0f)) {
				++hidden;
				continue;
			}
			if (operation.Kind == gui::DrawOperationKind::EndGroup && hidden > 0) {
				--hidden;
				continue;
			}
			if (begins) {
				if (stack.size() >= maximumGroups) {
					ENGINE_WARN_EVERY(
						5.0, "interface group nesting exceeds {}; group was refused", maximumGroups
					);
					stack.push_back(SIZE_MAX);
					continue;
				}
				const core::Rect bounds{
					{
						std::max(operation.Bounds.Min.X, operation.Clip.Min.X),
						std::max(operation.Bounds.Min.Y, operation.Clip.Min.Y),
					},
					{
						std::min(operation.Bounds.Max.X, operation.Clip.Max.X),
						std::min(operation.Bounds.Max.Y, operation.Clip.Max.Y),
					},
				};
				size_t parent = SIZE_MAX;
				for (auto ancestor = stack.rbegin(); ancestor != stack.rend(); ++ancestor) {
					if (*ancestor != SIZE_MAX) {
						parent = *ancestor;
						break;
					}
				}
				GroupLayers.push_back(
					{operation.Command,
					 operation.Command,
					 parent,
					 bounds,
					 {},
					 1.0f - std::clamp(operation.Transparency, 0.0f, 1.0f),
					 nullptr}
				);
				stack.push_back(GroupLayers.size() - 1);
				continue;
			}
			if (operation.Kind != gui::DrawOperationKind::EndGroup || stack.empty()) continue;
			const size_t index = stack.back();
			stack.pop_back();
			if (index == SIZE_MAX || operation.Command <= GroupLayers[index].First ||
				operation.Command > Pending.Commands.size()) {
				continue;
			}
			GroupLayers[index].End = operation.Command;
		}

		uint64_t usedBytes = 0;
		for (size_t reverse = GroupLayers.size(); reverse > 0; reverse--) {
			GroupLayer &group = GroupLayers[reverse - 1];
			if (group.End <= group.First) continue;
			const auto targetRegion =
				InterfaceGroupTargetFor(group.Bounds, {{0.0f, 0.0f}, Canvas}, Canvas, TargetPixels);
			if (!targetRegion.has_value()) continue;
			group.Bounds = targetRegion->Bounds;
			const uint32_t width = targetRegion->Width;
			const uint32_t height = targetRegion->Height;
			const uint64_t bytes = SDL_CalculateGPUTextureFormatSize(Kit->Format, width, height, 1);
			if (width == 0 || height == 0 || bytes > maximumBytes || usedBytes > maximumBytes - bytes) {
				ENGINE_WARN_EVERY(
					5.0, "interface canvas groups exceed the {} byte transient limit", maximumBytes
				);
				continue;
			}
			SDL_GPUTexture *target = nullptr;
			// The most recently parked spare first: it is the likeliest match.
			for (size_t at = SpareGroupTargets.size(); at-- > 0;) {
				const SpareGroupTarget &spare = SpareGroupTargets[at];
				if (spare.Width != width || spare.Height != height ||
					spare.Format != static_cast<uint32_t>(Kit->Format)) {
					continue;
				}
				target = static_cast<SDL_GPUTexture *>(spare.Target);
				SpareGroupTargets[at] = SpareGroupTargets.back();
				SpareGroupTargets.pop_back();
				break;
			}
			if (target == nullptr) {
				SDL_GPUTextureCreateInfo texture{};
				texture.type = SDL_GPU_TEXTURETYPE_2D;
				texture.format = Kit->Format;
				texture.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
				texture.width = width;
				texture.height = height;
				texture.layer_count_or_depth = 1;
				texture.num_levels = 1;
				target = gpu::CreateTexture(gpu, &texture);
			}
			if (target == nullptr) continue;
			SDL_GPUColorTargetInfo colour{};
			colour.texture = target;
			colour.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
			colour.load_op = SDL_GPU_LOADOP_CLEAR;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			colour.cycle = true;
			auto *pass = SDL_BeginGPURenderPass(
				static_cast<SDL_GPUCommandBuffer *>(commandBuffer), &colour, 1, nullptr
			);
			if (pass == nullptr) {
				gpu::ReleaseTexture(gpu, target);
				continue;
			}
			group.Pixels = {static_cast<float>(width), static_cast<float>(height)};
			group.Target = target;
			RecordGroupRange(
				commandBuffer, pass, group.First, group.End, reverse - 1, &group.Bounds, &group.Pixels
			);
			SDL_EndGPURenderPass(pass);
			usedBytes += bytes;
		}
		return true;
	}

	bool InterfacePass::PrepareRetainedTargets(void *commandBuffer) {
		DirectTargetRanges.clear();
		if (!GroupLayers.empty()) {
			// `Record` selects RecordGroupRange whenever a CanvasGroup is present.
			// Preparing collector targets here would write images that this frame
			// cannot composite, then incorrectly advance their retained baselines in
			// CompleteFrame. The group path owns the full screen composition.
			return true;
		}
		if (Pending.CollectorRanges.empty()) return true;
		const uint32_t width = static_cast<uint32_t>(std::max(TargetPixels.X, Canvas.X));
		const uint32_t height = static_cast<uint32_t>(std::max(TargetPixels.Y, Canvas.Y));
		if (!EnsureCompositeGeometry(commandBuffer)) {
			// A retained target may already be ready from an earlier frame. Without
			// composite geometry `RecordComposite` cannot submit it, so force the
			// source batches through the direct path instead of dropping that UI.
			for (const gui::CollectorRange &range : Pending.CollectorRanges) {
				if (range.Spatial || range.Count == 0) continue;
				DirectTargetRanges.push_back(
					InterfaceTargetKey{range.Collector, 0, width, height, range.First, range.Count, false}
				);
			}
			return true;
		}
		if (Gpu() == nullptr || Canvas.X <= 0.0f || Canvas.Y <= 0.0f) return false;
		SDL_GPUDevice *const gpu = Gpu();
		if (width == 0 || height == 0 ||
			!SDL_GPUTextureSupportsFormat(
				gpu,
				Kit->Format,
				SDL_GPU_TEXTURETYPE_2D,
				SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER
			)) {
			// A target capability miss degrades to the direct screen path. The
			// source batches remain valid and an older target, if any, stays usable.
			return true;
		}
		const auto dynamicRange = [&](const gui::CollectorRange &range) {
			const size_t end = std::min(range.First + range.Count, Pending.Commands.size());
			return std::any_of(
				Pending.Commands.begin() + std::min(range.First, Pending.Commands.size()),
				Pending.Commands.begin() + end,
				[](const gui::DrawCommand &command) {
					return command.Kind == gui::DrawKind::Image || command.Kind == gui::DrawKind::Viewport ||
						   command.Kind == gui::DrawKind::Particles;
				}
			);
		};
		for (const gui::CollectorRange &range : Pending.CollectorRanges) {
			if (range.Spatial || range.Count == 0) continue;
			const InterfaceTargetKey key{range.Collector, 0, width, height, range.First, range.Count, false};
			// Content texture revisions are resolved at render time and are not in
			// the compiled UI signature. Keep those ranges direct until the image
			// resolver exposes a stable revision for a retained key.
			if (dynamicRange(range)) {
				DirectTargetRanges.push_back(key);
				continue;
			}
			const InterfaceTargetPlan plan =
				Targets.Begin(key, PendingSignature, PendingDamageValid, PendingDamage);
			if (plan.Work == InterfaceTargetWork::Skip) continue;
			void *target = Targets.Target(key);
			if (target == nullptr) {
				SDL_GPUTextureCreateInfo texture{};
				texture.type = SDL_GPU_TEXTURETYPE_2D;
				texture.format = Kit->Format;
				texture.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
				texture.width = width;
				texture.height = height;
				texture.layer_count_or_depth = 1;
				texture.num_levels = 1;
				target = gpu::CreateTexture(gpu, &texture);
				const uint64_t bytes = SDL_CalculateGPUTextureFormatSize(texture.format, width, height, 1);
				if (target == nullptr || !Targets.Attach(key, target, bytes, [kit = Kit](void *resource) {
						if (kit->Device != nullptr)
							gpu::ReleaseTexture(kit->Device, static_cast<SDL_GPUTexture *>(resource));
					})) {
					continue;
				}
			}
			SDL_GPUColorTargetInfo colour{};
			colour.texture = static_cast<SDL_GPUTexture *>(target);
			colour.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
			// Alpha blending cannot remove pixels left by a deleted command. Keep
			// the compiler's partial plan pending, but repaint this bounded target
			// from a clear baseline until the backend has a damage-rect clear path.
			colour.load_op = SDL_GPU_LOADOP_CLEAR;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			colour.cycle = true;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(
				static_cast<SDL_GPUCommandBuffer *>(commandBuffer), &colour, 1, nullptr
			);
			if (pass == nullptr) {
				DirectTargetRanges.push_back(key);
				continue;
			}
			// Scissored against the retained target's own pixels, which are
			// the canvas's when the panel is smaller than it (an emulated phone
			// fitted into a panel); the panel's would clip away all but its
			// top-left corner.
			const core::Vector2 retainedPixels{static_cast<float>(width), static_cast<float>(height)};
			RecordScreenRange(
				commandBuffer, pass, range.First, range.Count, nullptr, nullptr, &retainedPixels
			);
			SDL_EndGPURenderPass(pass);
			PendingTargetWrites.push_back(key);
		}
		return true;
	}

	void InterfacePass::CompleteFrame(bool submitted) {
		for (const InterfaceTargetKey &key : PendingTargetWrites) {
			Targets.Complete(key, submitted);
		}
		PendingTargetWrites.clear();
		if (submitted || SentVertices == nullptr) return;
		// What was to be copied never was.
		SentVertices->Forget();
		SentIndices->Forget();
		MeshDirty = true;
	}

	bool InterfacePass::DrawScreenInto(uint32_t format) {
		ScreenFormat = format;
		return true;
	}

	void InterfacePass::BindScreen(void *renderPass, void *pipeline) {
		Kit->Graphics.Bind(
			static_cast<SDL_GPURenderPass *>(renderPass),
			{static_cast<SDL_GPUGraphicsPipeline *>(pipeline), PackTargetFormats(Kit->Format)},
			PackTargetFormats(static_cast<SDL_GPUTextureFormat>(PassFormat))
		);
	}

	void InterfacePass::Record(void *commandBuffer, void *renderPass) {
		if (commandBuffer == nullptr || renderPass == nullptr || Gpu() == nullptr) return;
		PassFormat = ScreenFormat;
		struct RestoreFormat {
			InterfacePass &Pass;
			~RestoreFormat() {
				Pass.PassFormat = Pass.Kit->Format;
			}
		} restoreFormat{*this};
		if (ScreenCheck) *ScreenCheck = true;
		if (EmptyPrepared) return;
		if (!GroupLayers.empty()) {
			RecordGroupRange(
				commandBuffer, renderPass, 0, Pending.Commands.size(), SIZE_MAX, nullptr, nullptr
			);
			return;
		}
		const uint32_t width = static_cast<uint32_t>(std::max(TargetPixels.X, Canvas.X));
		const uint32_t height = static_cast<uint32_t>(std::max(TargetPixels.Y, Canvas.Y));
		// PrepareRetainedTargets appends direct keys while traversing these same
		// paint-ordered, nonempty screen ranges, so one cursor replaces per-range scans.
		size_t directRange = 0;
		for (const gui::CollectorRange &range : Pending.CollectorRanges) {
			if (range.Spatial || range.Count == 0) continue;
			const InterfaceTargetKey key{range.Collector, 0, width, height, range.First, range.Count, false};
			const bool forceDirect =
				directRange < DirectTargetRanges.size() && DirectTargetRanges[directRange] == key;
			if (forceDirect) directRange++;
			void *target = forceDirect ? nullptr : Targets.ReadyTarget(key);
			if (target != nullptr) {
				RecordComposite(commandBuffer, renderPass, target, {{0.0f, 0.0f}, Canvas});
			} else {
				RecordScreenRange(commandBuffer, renderPass, range.First, range.Count, nullptr);
			}
		}
		if (Pending.CollectorRanges.empty()) {
			RecordScreenRange(commandBuffer, renderPass, 0, Pending.Commands.size(), nullptr);
		}
	}

	OverlayRecordStatus InterfacePass::RecordChecked(void *commandBuffer, void *renderPass) {
		bool complete = false;
		struct RestoreCheck {
			bool *&Slot;
			bool *Previous;
			~RestoreCheck() {
				Slot = Previous;
			}
		} restore{ScreenCheck, ScreenCheck};
		ScreenCheck = &complete;
		Record(commandBuffer, renderPass);
		if (typeid(*this) != typeid(InterfacePass)) return OverlayRecordStatus::Unknown;
		return complete ? OverlayRecordStatus::Complete : OverlayRecordStatus::Failed;
	}

	uint32_t InterfacePass::RecordWorld(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target
	) {
		return RecordWorldRange(capture, alwaysOnTop, target, 0, Mesh.Batches().size(), false, WorldCheck);
	}

	OverlayRecordStatus InterfacePass::RecordWorldChecked(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target, uint32_t &draws
	) {
		bool complete = false;
		struct RestoreCheck {
			bool *&Slot;
			bool *Previous;
			~RestoreCheck() {
				Slot = Previous;
			}
		} restore{WorldCheck, WorldCheck};
		WorldCheck = &complete;
		draws = RecordWorld(capture, alwaysOnTop, target);
		if (typeid(*this) != typeid(InterfacePass)) return OverlayRecordStatus::Unknown;
		return complete ? OverlayRecordStatus::Complete : OverlayRecordStatus::Failed;
	}

	bool InterfacePass::SupportsWorldLayers() const {
		return Pipelines().HdrCapture != nullptr;
	}
	bool InterfacePass::HasWorldOverlay() const {
		return std::any_of(SpatialCollectors.begin(), SpatialCollectors.end(), [](const auto &placed) {
			return placed.Canvas.Visible && placed.Canvas.AlwaysOnTop;
		});
	}

	uint64_t InterfacePass::ContentOf(size_t batch) {
		if (BatchContents.size() != Mesh.Batches().size()) BatchContents.assign(Mesh.Batches().size(), 0);
		uint64_t &content = BatchContents[batch];
		if (content != 0) return content;
		const InterfaceBatch &drawn = Mesh.Batches()[batch];
		const auto fold = [&](uint64_t word) { content = scene::MixSignature(content, word); };
		const auto foldBytes = [&](std::span<const std::byte> bytes) {
			for (size_t at = 0; at < bytes.size(); at += sizeof(uint64_t)) {
				uint64_t word = 0;
				std::memcpy(&word, bytes.data() + at, std::min(sizeof(word), bytes.size() - at));
				fold(word);
			}
		};
		fold(drawn.Image.Id());
		fold(drawn.Shader.Id());
		fold(static_cast<uint64_t>(drawn.Resample));
		fold(drawn.ShapedPage);
		// A page that was given to other glyphs has another tenancy.
		if (const auto held = std::ranges::find(HeldPages, drawn.ShapedPage, &HeldPage::Page);
			held != HeldPages.end())
			fold(held->Tenancy);
		const FragmentUniforms uniforms = FragmentUniformsFor(drawn);
		foldBytes(std::as_bytes(std::span(&uniforms, 1)));
		// By the vertices the indices name: where they are in the buffers is not seen.
		const auto indices = std::span(Mesh.Indices()).subspan(drawn.FirstIndex, drawn.IndexCount);
		fold(indices.size());
		if (!indices.empty()) {
			const auto [low, high] = std::ranges::minmax(indices);
			for (const uint32_t index : indices)
				fold(index - low);
			foldBytes(std::as_bytes(std::span(Mesh.Vertices()).subspan(low, high - low + 1)));
		}
		return content = scene::NonzeroSignature(content);
	}

	struct InterfacePass::Looker {
		explicit Looker(const InterfaceSight &sight, const std::optional<InterfaceAround> &around = {})
			: ViewProjection(sight.ViewProjection), Camera(sight.Camera),
			  Viewer(scene::ViewerOf(Camera, ViewProjection * Camera.ToMatrix())), Around(around),
			  Height(static_cast<float>(sight.Height)) {
			if (Around) Viewer.Zoom = Around->Zoom;
			Afar = Viewer.Afar();
		}

		glm::mat4 ViewProjection;
		core::CFrame Camera;
		scene::Viewer Viewer, Afar;
		std::optional<InterfaceAround> Around;
		float Height;
	};

	std::optional<uint64_t> InterfacePass::WorldContent(const InterfaceSight *sight) {
		if (SpatialCollectors.empty() || Mesh.Batches().empty()) return 0;
		const std::optional<Looker> from = sight != nullptr ? std::optional<Looker>(*sight) : std::nullopt;
		uint64_t content = 0;
		const auto fold = [&](uint64_t word) { content = scene::MixSignature(content, word); };
		const auto number = [&](float value) { fold(std::bit_cast<uint32_t>(value)); };
		const auto pair = [&](const core::Vector2 &value) {
			number(value.X);
			number(value.Y);
		};
		for (const BatchRun &run : Runs()) {
			if (run.Canvas == BatchRun::NONE) continue;
			const gui::SpatialCanvas &canvas = SpatialCollectors[run.Canvas].Canvas;
			if (!canvas.Visible || (from && !InSight(run, *from))) continue;
			// Not how far the eye is, which each picture measures from its own.
			for (const core::Vector2 &size : {canvas.Size, canvas.BillboardStuds, canvas.BillboardPixels})
				pair(size);
			for (const core::Vector3 &at : {canvas.Origin, canvas.AxisX, canvas.AxisY, canvas.Normal}) {
				number(at.X);
				number(at.Y);
				number(at.Z);
			}
			for (const float value : {canvas.LightInfluence, canvas.Brightness, canvas.MaxDistance})
				number(value);
			fold(uint64_t(canvas.Kind) * 2 + uint64_t(canvas.AlwaysOnTop));
			if (run.Transform != BatchRun::NONE) {
				pair(Pending.Transforms[run.Transform].Origin);
				pair(Pending.Transforms[run.Transform].Scale);
			}
			for (uint32_t batch = run.First; batch < run.End; ++batch) {
				const InterfaceBatch &drawn = Mesh.Batches()[batch];
				if (drawn.Viewport != ecs::NULL_ENTITY) return std::nullopt;
				if (drawn.Particles != ecs::NULL_ENTITY) {
					if (ParticlesOf(batch) != nullptr) return std::nullopt;
					continue;
				}
				fold(ContentOf(batch));
				if (drawn.Image.IsValid()) {
					const auto image = std::ranges::find_if(ResolvedImages, [&](const ResolvedImage &entry) {
						return entry.Viewport == ecs::NULL_ENTITY && entry.Name == drawn.Image;
					});
					fold(
						image != ResolvedImages.end() ? reinterpret_cast<uintptr_t>(image->Value.Texture) : 0
					);
				}
				if (drawn.Shader.IsValid()) {
					const auto shader = ShaderVariants.find(ShaderKey(drawn.Shader, ContentOwner));
					if (shader != ShaderVariants.end())
						fold(reinterpret_cast<uintptr_t>(shader->second.Pipelines.get()));
				}
			}
		}
		if (content == 0) return 0;
		// A billboard sized in pixels is a share of the canvas it was laid out for.
		number(Canvas.Y);
		return scene::NonzeroSignature(content);
	}

	uint64_t InterfacePass::CameraPictures(const InterfaceSight *sight) {
		if (SpatialCollectors.empty()) return 0;
		const std::optional<Looker> from = sight != nullptr ? std::optional<Looker>(*sight) : std::nullopt;
		uint64_t shown = 0;
		for (const BatchRun &run : Runs()) {
			if (run.Canvas == BatchRun::NONE || !SpatialCollectors[run.Canvas].Canvas.Visible) continue;
			uint64_t marks = 0;
			for (uint32_t batch = run.First; batch < run.End; ++batch)
				if (const core::Name &image = Mesh.Batches()[batch].Image;
					image.IsValid() && scene::IsRenderCameraContent(image.Text()))
					marks |= CameraPictureMark(image);
			if ((marks & ~shown) != 0 && (!from || InSight(run, *from))) shown |= marks;
		}
		return shown;
	}

	std::optional<SpatialQuad>
	InterfacePass::QuadOf(const gui::SpatialCanvas &canvas, const Looker &from) const {
		if (!canvas.Visible || canvas.Size.X <= 0.0f || canvas.Size.Y <= 0.0f) return std::nullopt;
		const float before = from.Around ? from.Around->Before : 0.0f;
		const float distance =
			((from.Afar.Position - canvas.Origin).Magnitude() + before) * from.Afar.DistanceScale();
		if (canvas.MaxDistance > 0.0f && distance > canvas.MaxDistance) return std::nullopt;
		const core::Vector3 toCamera = from.Viewer.Position - canvas.Origin;
		if (canvas.Kind == gui::SpatialCanvasKind::Surface) {
			if (!CanvasFacesViewer(canvas.Normal, toCamera)) return std::nullopt;
			return SpatialQuad{canvas.Origin, canvas.AxisX, canvas.AxisY, canvas.Normal};
		}
		// **The billboard's quad, worked out where a test can reach it.** `tests/Primitives.cpp`
		// holds that it is centred on its anchor, and that its normal is *not* the cross product
		// of its axes.
		const float canvasHeight = Canvas.Y > 0.0f ? Canvas.Y : from.Height;
		if (from.Around) {
			const float away = toCamera.Magnitude();
			if (away < 1.0e-3f) return std::nullopt;
			const core::Vector3 ahead = toCamera * (-1.0f / away);
			core::Vector3 right = ahead.Cross(from.Around->Up);
			// Straight overhead no way is up, and any will do.
			if (right.MagnitudeSquared() < 1.0e-6f) right = ahead.Cross(from.Camera.LookVector());
			if (right.MagnitudeSquared() < 1.0e-6f) right = from.Camera.RightVector();
			right = right.Unit();
			return BillboardQuad(
				canvas.Origin,
				right,
				right.Cross(ahead),
				toCamera,
				canvas.BillboardStuds,
				canvas.BillboardPixels,
				canvasHeight * 0.5f * from.Around->Zoom / away,
				ahead * -1.0f
			);
		}
		return BillboardQuad(
			canvas.Origin,
			from.Camera.RightVector(),
			from.Camera.UpVector(),
			toCamera,
			canvas.BillboardStuds,
			canvas.BillboardPixels,
			CanvasPixelsPerStud(from.ViewProjection, canvas.Origin, from.Camera.UpVector(), canvasHeight),
			from.Camera.LookVector() * -1.0f
		);
	}

	bool InterfacePass::InSight(const BatchRun &run, const Looker &from) const {
		const gui::SpatialCanvas &canvas = SpatialCollectors[run.Canvas].Canvas;
		const std::optional<SpatialQuad> quad = QuadOf(canvas, from);
		if (!quad) return false;
		const gui::CollectorTransform placed =
			run.Transform != BatchRun::NONE ? Pending.Transforms[run.Transform] : gui::CollectorTransform{};
		const core::Vector2 size{std::max(canvas.Size.X, 1.0f), std::max(canvas.Size.Y, 1.0f)};
		const auto along = [&](const core::Vector2 &at) {
			return core::Vector2{
				(placed.Origin.X + at.X * placed.Scale.X) / size.X,
				(placed.Origin.Y + at.Y * placed.Scale.Y) / size.Y
			};
		};
		const core::Vector2 low = along(run.Clip.Min), high = along(run.Clip.Max);
		return MayBeSeen(
			from.ViewProjection,
			quad->Origin + quad->AxisX * low.X + quad->AxisY * low.Y,
			quad->AxisX * (high.X - low.X),
			quad->AxisY * (high.Y - low.Y)
		);
	}

	size_t InterfacePass::RunOf(std::span<const BatchRun> runs, size_t batch) {
		return static_cast<size_t>(
				   std::ranges::upper_bound(runs, batch, {}, &BatchRun::First) - runs.begin()
			   ) -
			   1;
	}

	uint32_t InterfacePass::RecordWorldBatch(const WorldInterfaceCapture &capture, size_t batch) {
		return RecordWorldRange(capture, false, WorldColourTarget::Hdr, batch, 1, true);
	}

	uint32_t InterfacePass::RecordWorldRange(
		const WorldInterfaceCapture &capture,
		bool alwaysOnTop,
		WorldColourTarget target,
		size_t firstBatch,
		size_t batchCount,
		bool captureDepth,
		bool *complete
	) {
		if (complete) *complete = true;
		auto *command = static_cast<SDL_GPUCommandBuffer *>(capture.Command);
		auto *pass = static_cast<SDL_GPURenderPass *>(capture.Pass);
		const glm::mat4 &viewProjection = capture.ViewProjection;
		const core::Color3 &ambient = capture.Ambient;
		const core::Vector3 &sun = capture.Sun;
		const uint32_t height = capture.Height;
		const InterfacePipelines &plain = Pipelines();
		if (SpatialCollectors.empty() || Mesh.Batches().empty()) return 0;
		if (command == nullptr || pass == nullptr ||
			(target == WorldColourTarget::Hdr ? plain.HdrSpatial : plain.Spatial) == nullptr ||
			(!Mesh.Indices().empty() && (VertexBuffer == nullptr || IndexBuffer == nullptr))) {
			if (complete) *complete = false;
			return 0;
		}
		const TargetFormats builtFormats = PackTargetFormats(
			target == WorldColourTarget::Hdr ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : Kit->Format,
			SDL_GPU_TEXTUREFORMAT_D32_FLOAT
		);
		const TargetFormats formats = capture.Formats != 0 ? capture.Formats : builtFormats;
		void *boundVertices = nullptr;

		// The capture's own rectangle: a cell of a shared atlas page must not
		// spill into its neighbours.
		const SDL_Rect whole{
			static_cast<int>(capture.OriginX),
			static_cast<int>(capture.OriginY),
			static_cast<int>(capture.Width),
			static_cast<int>(capture.Height)
		};
		SDL_SetGPUScissor(pass, &whole);

		SDL_GPUTexture *const atlas = Kit->AtlasTexture;
		SDL_GPUTexture *bound = nullptr;
		SDL_GPUSampler *boundSampler = nullptr;
		void *boundPipeline = nullptr;
		uint32_t drawn = 0;

		const auto &batches = Mesh.Batches();
		if (firstBatch >= batches.size()) return 0;
		const auto tiny =
			graph::SmallestSeen::Of(viewProjection, static_cast<float>(height), graph::SMALLEST_PIXELS);
		const auto endBatch = firstBatch + std::min(batchCount, batches.size() - firstBatch);
		const PassClip clip = PassClip::OfScene(viewProjection);
		const Looker from({viewProjection, capture.Camera, height}, capture.Around);
		const std::span<const BatchRun> runs = Runs();
		for (size_t next = RunOf(runs, firstBatch); next < runs.size() && runs[next].First < endBatch;
			 ++next) {
			const BatchRun &run = runs[next];
			if (run.Canvas == BatchRun::NONE) continue;
			const gui::SpatialCanvas &spatial = SpatialCollectors[run.Canvas].Canvas;
			if (spatial.AlwaysOnTop != alwaysOnTop) continue;
			const gui::CollectorTransform *const transform =
				run.Transform != BatchRun::NONE ? &Pending.Transforms[run.Transform] : nullptr;
			const core::Vector2 transformOrigin =
				transform != nullptr ? transform->Origin : core::Vector2::Zero;
			const core::Vector2 transformScale =
				transform != nullptr ? transform->Scale : core::Vector2{1.0f, 1.0f};
			const bool billboard = spatial.Kind == gui::SpatialCanvasKind::Billboard;
			if (billboard ? capture.OnlySurfaces : capture.Images != nullptr) continue;
			std::optional<SpatialQuad> quad;
			float opacity = 1.0f;
			if (capture.Images) {
				if (!spatial.Visible) continue;
				// One sized in pixels may be of any size there.
				const bool inPixels = spatial.BillboardPixels.X > 0.0f || spatial.BillboardPixels.Y > 0.0f;
				const std::optional<BillboardImage> image = capture.Images(
					spatial.Origin,
					inPixels ? std::numeric_limits<float>::infinity()
							 : spatial.BillboardStuds.Magnitude() * 0.5f
				);
				if (!image) continue;
				gui::SpatialCanvas shown = spatial;
				shown.Origin = image->Origin;
				quad = QuadOf(shown, from);
				if (quad) {
					const SDL_GPUViewport flat{
						float(whole.x),
						float(whole.y),
						float(whole.w),
						float(whole.h),
						image->Depth,
						image->Depth
					};
					SDL_SetGPUViewport(pass, &flat);
					quad->Origin = quad->Origin + (quad->AxisX + quad->AxisY) * (0.5f - 0.5f * image->Scale);
					quad->AxisX = quad->AxisX * image->Scale;
					quad->AxisY = quad->AxisY * image->Scale;
					const float perStud = CanvasPixelsPerStud(
						viewProjection, image->Origin, from.Camera.UpVector(), float(height)
					);
					opacity = ShrunkSignOpacity(quad->AxisY.Magnitude() * perStud, spatial.Size.Y);
					if (opacity <= 0.0f) continue;
				}
			} else {
				quad = QuadOf(spatial, from);
			}
			if (!quad) continue;
			const auto &[origin, axisX, axisY, normal] = *quad;
			// Nothing is drawn outside the clip. Placed as interface_spatial.vert does.
			const core::Vector2 size{std::max(spatial.Size.X, 1.0f), std::max(spatial.Size.Y, 1.0f)};
			const auto along = [&](const core::Vector2 &at) {
				return core::Vector2{
					(transformOrigin.X + at.X * transformScale.X) / size.X,
					(transformOrigin.Y + at.Y * transformScale.Y) / size.Y
				};
			};
			// Nor is what looks smaller than a pixel, unless it is bright enough to glow.
			const bool glows = spatial.Brightness * (1.0f - spatial.LightInfluence) > 1.0f;
			const auto shows = [&](const core::Rect &area) {
				const core::Vector2 low = along(area.Min), high = along(area.Max);
				const core::Vector3 corner = origin + axisX * low.X + axisY * low.Y;
				const core::Vector3 across = axisX * (high.X - low.X), down = axisY * (high.Y - low.Y);
				if (!MayBeSeen(viewProjection, corner, across, down)) return false;
				if (glows) return true;
				const core::Vector3 reach{
					std::abs(across.X) + std::abs(down.X),
					std::abs(across.Y) + std::abs(down.Y),
					std::abs(across.Z) + std::abs(down.Z)
				};
				const core::Vector3 middle = corner + across * 0.5f + down * 0.5f;
				const core::AABB box{middle - reach * 0.5f, middle + reach * 0.5f};
				// Of the whole sign: whether nothing in it, wherever it lies, is large enough.
				return &area == &run.Clip ? !tiny.LeavesOutAll(box, reach.Magnitude()) : !tiny.LeavesOut(box);
			};
			// Most signs of a town are out of the picture, with all that is on them.
			const bool several = run.End - run.First > 1;
			if (several && !shows(run.Clip)) continue;
			if (capture.Takes &&
				!capture.Takes(origin + axisX * 0.5f + axisY * 0.5f, (axisX + axisY).Magnitude() * 0.5f))
				continue;

			const core::Vector3 light =
				sun.MagnitudeSquared() > 0.0f ? sun.Unit() * -1.0f : core::Vector3::YAxis;
			const float direct = std::max(normal.Dot(light), 0.0f);
			const float bounce = std::max(normal.Y, 0.0f) * 0.15f;
			const float influence = std::clamp(spatial.LightInfluence, 0.0f, 1.0f);
			const float fullbright = spatial.Brightness * (1.0f - influence);
			const float scene = influence * (direct + bounce);
			const glm::vec4 lit{
				fullbright + influence * ambient.R + scene,
				fullbright + influence * ambient.G + scene,
				fullbright + influence * ambient.B + scene,
				1.0f,
			};

			struct SpatialUniforms {
				PassClip ViewProjection;
				glm::vec4 Origin;
				glm::vec4 AxisX;
				glm::vec4 AxisY;
				glm::vec4 Tint;
				glm::vec4 Canvas;
				glm::vec4 Transform;
			};

			SpatialUniforms uniforms{
				clip,
				glm::vec4{origin.X, origin.Y, origin.Z, 1.0f},
				glm::vec4{axisX.X, axisX.Y, axisX.Z, 0.0f},
				glm::vec4{axisY.X, axisY.Y, axisY.Z, 0.0f},
				lit,
				glm::vec4{spatial.Size.X, spatial.Size.Y, 0.0f, 0.0f},
				glm::vec4{transformOrigin.X, transformOrigin.Y, transformScale.X, transformScale.Y},
			};
			// What places and lights the sign goes up once, as the draws on it share it. A filter has a
			// tint of its own.
			enum class Pushed : uint8_t { Nothing, Lit, Filter } pushed = Pushed::Nothing;

			const size_t last = std::min<size_t>(run.End, endBatch);
			for (size_t batchIndex = std::max<size_t>(run.First, firstBatch); batchIndex < last;
				 ++batchIndex) {
				const InterfaceBatch &batch = batches[batchIndex];
				const ParticleDraw *particles = nullptr;
				if (batch.Particles != ecs::NULL_ENTITY) {
					particles = ParticlesOf(batchIndex);
					if (particles == nullptr) continue;
				}
				if (!shows(batch.Clip)) continue;

				const InterfacePipelines *set = particles != nullptr ? &Pipelines(particles->Blend) : &plain;
				if (batch.Shader.IsValid()) {
					const auto shader = ShaderVariants.find(ShaderKey(batch.Shader, ContentOwner));
					if (shader != ShaderVariants.end()) set = shader->second.Pipelines.get();
				}
				SDL_GPUGraphicsPipeline *const wantedPipeline =
					set == nullptr ? nullptr
					: captureDepth ||
							(capture.Images && !spatial.AlwaysOnTop && target == WorldColourTarget::Hdr)
						? set->HdrCapture
					: target == WorldColourTarget::Hdr
						? (spatial.AlwaysOnTop ? set->HdrSpatialTop : set->HdrSpatial)
						: (spatial.AlwaysOnTop ? set->SpatialTop : set->Spatial);
				if (wantedPipeline == nullptr) {
					if (complete) *complete = false;
					continue;
				}
				if (boundPipeline != wantedPipeline) {
					Kit->Graphics.Bind(pass, {wantedPipeline, builtFormats}, formats);
					boundPipeline = wantedPipeline;
				}

				// Multiply is a filter over a picture that is lit already, and lighting the
				// filter too would make white darken.
				const bool filter =
					particles != nullptr && particles->Blend == effects::ParticleBlend::Multiply;
				if (const Pushed wanted = filter ? Pushed::Filter : Pushed::Lit; pushed != wanted) {
					uniforms.Tint = filter ? glm::vec4{1.0f} : lit;
					SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
					pushed = wanted;
				}

				SDL_GPUTexture *texture = atlas;
				if (SDL_GPUTexture *const shaped = Kit->ShapedPage(batch.ShapedPage); shaped != nullptr) {
					texture = shaped;
				}
				if (particles != nullptr && particles->Texture != nullptr) {
					texture = static_cast<SDL_GPUTexture *>(particles->Texture);
				}
				if (batch.Image.IsValid() || batch.Viewport != ecs::NULL_ENTITY) {
					const auto found = std::find_if(
						ResolvedImages.begin(), ResolvedImages.end(), [&](const ResolvedImage &entry) {
							return batch.Viewport != ecs::NULL_ENTITY
									   ? entry.Viewport == batch.Viewport
									   : entry.Viewport == ecs::NULL_ENTITY && entry.Name == batch.Image;
						}
					);
					if (found != ResolvedImages.end() && found->Value.Texture != nullptr) {
						texture = static_cast<SDL_GPUTexture *>(found->Value.Texture);
					} else {
						continue;
					}
				}

				if (texture == nullptr) {
					if (complete) *complete = false;
					continue;
				}
				SDL_GPUSampler *const sampler =
					batch.Resample == gui::ResampleMode::Pixelated ? Kit->PixelSampler : Kit->Sampler;
				if (texture != bound || sampler != boundSampler) {
					const SDL_GPUTextureSamplerBinding binding{texture, sampler};
					SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
					bound = texture;
					boundSampler = sampler;
				}

				FragmentUniforms fragmentUniforms = FragmentUniformsFor(batch);
				if (particles != nullptr) particles->Mark(fragmentUniforms.MaskData[0]);
				fragmentUniforms.MaskCount[1] *= opacity;
				SDL_PushGPUFragmentUniformData(command, 0, &fragmentUniforms, sizeof(fragmentUniforms));
				void *vertices = particles != nullptr ? ParticleVertexBuffer : VertexBuffer;
				if (boundVertices != vertices) {
					BindGeometry(pass, vertices, particles != nullptr ? ParticleIndexBuffer : IndexBuffer);
					boundVertices = vertices;
				}
				SDL_DrawGPUIndexedPrimitives(
					pass,
					particles != nullptr ? particles->IndexCount : batch.IndexCount,
					1,
					particles != nullptr ? particles->FirstIndex : batch.FirstIndex,
					0,
					0
				);
				drawn++;
			}
		}

		if (capture.Images) {
			const SDL_GPUViewport deep{float(whole.x), float(whole.y), float(whole.w), float(whole.h), 0, 1};
			SDL_SetGPUViewport(pass, &deep);
		}
		return drawn;
	}
}
