#include "interface/InterfaceKit.hpp"

#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/BuiltInShaders.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/ShaderBinary.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/render/interface/InterfaceMesh.hpp>
#include <engine/resources/Shaders.hpp>

#include <cstddef>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace engine::render {

	namespace {
		SDL_GPUShader *Load(
			SDL_GPUDevice *device,
			std::string_view name,
			SDL_GPUShaderStage stage,
			uint32_t samplers,
			uint32_t uniforms
		) {
			// Asked of the device rather than assumed, the same way
			// `Renderer::LoadShader` asks.
			const ShaderBinary binary = ShaderBinaryFor(device);

			const std::vector<uint8_t> code = BuiltInShaderCode(name);
			if (code.empty()) {
				return nullptr;
			}

			SDL_GPUShaderCreateInfo info{};
			info.code = code.data();
			info.code_size = code.size();
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.stage = stage;
			info.num_samplers = samplers;
			info.num_uniform_buffers = uniforms;

			SDL_GPUShader *shader = CreateDeviceShader(device, info);
			if (shader == nullptr) {
				ENGINE_ERROR("interface pass: SDL_CreateGPUShader({}): {}", name, SDL_GetError());
			}
			return shader;
		}
	}

	std::shared_ptr<InterfaceKit> InterfaceKit::Create(
		SDL_GPUDevice *device,
		SDL_GPUTextureFormat format,
		float pixelSize,
		std::shared_ptr<gui::FontPackage> fonts
	) {
		ENGINE_PROFILE_CAT("renderer.interface kit create", core::ProfileCategory::Interface);
		if (device == nullptr) return nullptr;
		auto kit = std::make_shared<InterfaceKit>();
		kit->Fonts = fonts != nullptr ? std::move(fonts) : std::make_shared<gui::FontPackage>();
		return kit->Open(device, format, pixelSize) ? kit : nullptr;
	}

	bool InterfaceKit::Open(SDL_GPUDevice *device, SDL_GPUTextureFormat format, float pixelSize) {
		Device = device;
		Format = format;
		Graphics.Open(device);

		// **The atlas first, because a pipeline with nothing to sample is a
		// pipeline that draws nothing.** A failure here is not fatal: the
		// interface still draws its rectangles and images, and the missing text
		// is visible as missing - `GlyphAtlas::Build` says why.
		Glyphs.Build(pixelSize);
		if (Blend(effects::ParticleBlend::Normal) == nullptr) {
			ENGINE_ERROR("interface pass: pipeline: {}", SDL_GetError());
			return false;
		}

		// **Linear, because an interface is drawn at fractional scales.** A
		// nearest sampler makes a glyph shimmer as a panel is dragged, which
		// reads as a font problem.
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;

		// Clamped, so a UV a rounding error pushed past the edge samples the
		// border rather than wrapping to the far side of the sheet - which
		// would draw an unrelated glyph.
		sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		Sampler = SDL_CreateGPUSampler(device, &sampler);

		// **A second sampler rather than a second pipeline**, which is what
		// makes `ResampleMode` cheap: filtering is sampler state and nothing
		// else about the draw changes, so the two differ by one bind. The
		// batcher splits on the mode for the same reason it splits on a texture.
		sampler.min_filter = SDL_GPU_FILTER_NEAREST;
		sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
		PixelSampler = SDL_CreateGPUSampler(device, &sampler);
		if (Sampler == nullptr || PixelSampler == nullptr) {
			ENGINE_ERROR("interface pass: sampler: {}", SDL_GetError());
			return false;
		}
		return !Glyphs.Ready() || UploadAtlas();
	}

	void InterfaceKit::Close() {
		if (Device == nullptr) return;
		Graphics.Close();
		gpu::ReleaseTexture(Device, AtlasTexture);
		for (const SentPage &page : ShapedPages)
			gpu::ReleaseTexture(Device, page.Texture);
		ShapedPages.clear();
		Shaped.Clear();
		for (SDL_GPUSampler *sampler : {PixelSampler, Sampler})
			if (sampler != nullptr) SDL_ReleaseGPUSampler(Device, sampler);
		AtlasTexture = nullptr;
		Sampler = PixelSampler = nullptr;
		Blends = {};
		Variants.clear();
		Device = nullptr;
	}

	// Uploaded once, before the first frame owns a command buffer. Keeping this
	// copy out of the frame's commands also makes the atlas there for every
	// recursive surface pass without relying on copy-to-render visibility within
	// one submission.
	bool InterfaceKit::UploadAtlas() {
		SDL_GPUTextureCreateInfo texture{};
		texture.type = SDL_GPU_TEXTURETYPE_2D;

		// **RGBA even though the source is coverage.** SDL backends do not
		// expose one portable swizzle for an R8 sample: Vulkan and Metal may
		// place the missing channels differently. Expanding once at startup
		// makes every sampled texel white with coverage in alpha, which lets
		// glyphs, flat rectangles and images share the exact same shader.
		texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		texture.width = Glyphs.Width();
		texture.height = Glyphs.Height();
		texture.layer_count_or_depth = 1;
		texture.num_levels = 1;
		AtlasTexture = gpu::CreateTexture(Device, &texture);
		if (AtlasTexture == nullptr) {
			// Text is missing and the rest draws, as when no typeface is found.
			ENGINE_ERROR("interface pass: atlas texture: {}", SDL_GetError());
			return true;
		}

		const std::vector<uint8_t> &coverage = Glyphs.Coverage();
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = static_cast<uint32_t>(coverage.size() * 4);
		SDL_GPUTransferBuffer *staging = gpu::CreateTransferBuffer(Device, &info);
		auto *pixels = staging != nullptr
						   ? static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(Device, staging, false))
						   : nullptr;
		bool uploaded = false;
		if (pixels != nullptr) {
			for (size_t index = 0; index < coverage.size(); index++) {
				pixels[index * 4 + 0] = 255;
				pixels[index * 4 + 1] = 255;
				pixels[index * 4 + 2] = 255;
				pixels[index * 4 + 3] = coverage[index];
			}
			SDL_UnmapGPUTransferBuffer(Device, staging);
			if (SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(Device)) {
				SubmissionRange timing(Device, commands, "gpu glyph upload");
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
				SDL_GPUTextureTransferInfo source{};
				source.transfer_buffer = staging;
				source.pixels_per_row = Glyphs.Width();
				source.rows_per_layer = Glyphs.Height();
				SDL_GPUTextureRegion region{};
				region.texture = AtlasTexture;
				region.w = Glyphs.Width();
				region.h = Glyphs.Height();
				region.d = 1;
				gpu::UploadTexture(copy, &source, &region, false, info.size, "glyph atlas");
				SDL_EndGPUCopyPass(copy);
				timing.End();
				uploaded = SDL_SubmitGPUCommandBuffer(commands);
			}
		}
		if (!uploaded) ENGINE_ERROR("interface pass: atlas upload: {}", SDL_GetError());
		gpu::ReleaseTransferBuffer(Device, staging);
		return uploaded;
	}

	ShapedGlyphAtlas &InterfaceKit::ShapedGlyphs() {
		if (const uint64_t signature = Fonts->Signature(); signature != ShapedFonts) {
			Shaped.Clear();
			ShapedFonts = signature;
		}
		return Shaped;
	}

	bool InterfaceKit::UploadShapedGlyphs(uint64_t &bytes) {
		const auto changed = [&](uint16_t page) {
			return page >= ShapedPages.size() || ShapedPages[page].Revision != Shaped.Revision(page);
		};
		std::vector<uint16_t> pages;
		for (uint16_t page = 0; page < Shaped.PageCount(); page++)
			if (changed(page)) pages.push_back(page);
		if (pages.empty()) return true;
		ENGINE_PROFILE_CAT("interface shaped glyph upload", core::ProfileCategory::Interface);
		ENGINE_DELTA("render.interface.glyphs.upload");
		SDL_GPUCommandBuffer *const commands = SDL_AcquireGPUCommandBuffer(Device);
		if (commands == nullptr) return false;
		SubmissionRange timing(Device, commands, "gpu glyph upload");
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(commands);
		bool sent = copy != nullptr;
		for (const uint16_t page : pages)
			sent = sent && SendShapedPage(copy, page, bytes);
		if (copy != nullptr) SDL_EndGPUCopyPass(copy);
		timing.End();
		if (!SDL_SubmitGPUCommandBuffer(commands) || !sent) {
			ENGINE_ERROR("interface pass: shaped glyphs: {}", SDL_GetError());
			// Sent again with the next mesh.
			for (SentPage &page : ShapedPages)
				page.Revision = 0;
			return false;
		}
		return true;
	}

	bool InterfaceKit::SendShapedPage(SDL_GPUCopyPass *copy, uint16_t page, uint64_t &bytes) {
		constexpr uint32_t EXTENT = ShapedGlyphAtlas::PAGE_EXTENT;
		if (page >= ShapedPages.size()) ShapedPages.resize(page + 1u);
		SentPage &sent = ShapedPages[page];
		if (sent.Texture == nullptr) {
			SDL_GPUTextureCreateInfo texture{};
			texture.type = SDL_GPU_TEXTURETYPE_2D;
			texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			texture.width = EXTENT;
			texture.height = EXTENT;
			texture.layer_count_or_depth = 1;
			texture.num_levels = 1;
			sent.Texture = gpu::CreateTexture(Device, &texture);
			if (sent.Texture == nullptr) return false;
		}
		// A letter that is new to a page is a row or two of it, and not its four megabytes.
		const ShapedGlyphAtlas::Rows rows = Shaped.WrittenSince(page, sent.Revision);
		const uint32_t height = rows.End - rows.First;
		if (height == 0) {
			sent.Revision = Shaped.Revision(page);
			return true;
		}
		const std::span<const uint8_t> coverage =
			std::span(Shaped.Coverage(page)).subspan(size_t(rows.First) * EXTENT, size_t(height) * EXTENT);
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = EXTENT * height * 4;
		SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(Device, &info);
		if (staging == nullptr) return false;
		auto *const pixels = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(Device, staging, false));
		if (pixels != nullptr) {
			for (size_t index = 0; index < coverage.size(); index++) {
				pixels[index * 4 + 0] = 255;
				pixels[index * 4 + 1] = 255;
				pixels[index * 4 + 2] = 255;
				pixels[index * 4 + 3] = coverage[index];
			}
			SDL_UnmapGPUTransferBuffer(Device, staging);
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = staging;
			source.pixels_per_row = EXTENT;
			source.rows_per_layer = height;
			SDL_GPUTextureRegion target{};
			target.texture = sent.Texture;
			target.y = rows.First;
			target.w = EXTENT;
			target.h = height;
			target.d = 1;
			gpu::UploadTexture(copy, &source, &target, false, info.size, "shaped glyph atlas");
			sent.Revision = Shaped.Revision(page);
			bytes += info.size;
		}
		// The device keeps it until the copy is done.
		gpu::ReleaseTransferBuffer(Device, staging);
		return pixels != nullptr;
	}

	const InterfacePipelines *InterfaceKit::Blend(effects::ParticleBlend blend) {
		InterfacePipelines &set = Blends[static_cast<size_t>(blend)];
		if (set.Screen == nullptr && Device != nullptr)
			(void)Build(Load(Device, "interface.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1), blend, set);
		return set.Screen != nullptr ? &set : nullptr;
	}

	std::shared_ptr<const InterfacePipelines> InterfaceKit::Variant(
		const assets::ContentHash &code, std::span<const uint32_t> spirv, std::string_view name
	) {
		if (Device == nullptr) return nullptr;
		if (auto known = Variants[code].lock()) return known;
		const ShaderBinary binary = ShaderBinaryFor(Device);

		// **The runtime translation `Renderer::Impl::AddShaderVariant` does,
		// for its own reason**: a `ShaderScript` does not exist when the
		// build stages MSL, so a Metal device gets nothing at all unless this
		// translates while the engine runs.
		const bool toMsl = binary.Form == resources::ShaderForm::Msl;
		std::string translated;
		if (toMsl) {
			msl::Translation result = msl::Translate(spirv);
			if (result.Failed) {
				ENGINE_ERROR("interface shader '{}' cannot be translated to MSL: {}", name, result.Error);
				return nullptr;
			}
			translated = std::move(result.Source);
		}

		SDL_GPUShaderCreateInfo info{};
		info.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
						  : reinterpret_cast<const Uint8 *>(spirv.data());
		info.code_size = toMsl ? translated.size() : spirv.size_bytes();
		info.entrypoint = binary.EntryPoint;
		info.format = binary.Format;
		info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		info.num_samplers = 1;
		info.num_uniform_buffers = 1;

		InterfacePipelines built;
		if (!Build(CreateDeviceShader(Device, info), effects::ParticleBlend::Normal, built)) {
			ENGINE_ERROR("interface shader '{}': {}", name, SDL_GetError());
			return nullptr;
		}
		// The set keeps the kit, so whoever holds it last can still release it.
		std::shared_ptr<const InterfacePipelines> set(
			new InterfacePipelines(built), [kit = shared_from_this()](const InterfacePipelines *gone) {
				kit->Release(*gone);
				delete gone;
			}
		);
		Variants[code] = set;
		return set;
	}

	bool InterfaceKit::Build(SDL_GPUShader *fragment, effects::ParticleBlend blend, InterfacePipelines &out) {
		if (fragment == nullptr) return false;
		SDL_GPUShader *vertex = Load(Device, "interface.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		SDL_GPUShader *spatialVertex =
			Load(Device, "interface_spatial.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
		if (vertex == nullptr || spatialVertex == nullptr) {
			for (SDL_GPUShader *shader : {fragment, vertex, spatialVertex})
				Graphics.ReleaseShader(shader);
			return false;
		}

		// The vertex layout, matching `InterfaceVertex` field for field. A
		// mismatch here is a shader reading a colour as a position, which draws
		// a spray of triangles across the screen rather than failing.
		SDL_GPUVertexBufferDescription buffer{};
		buffer.slot = 0;
		buffer.pitch = sizeof(InterfaceVertex);
		buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

		// **The colour is normalised bytes, so the shader reads 0..1 without a
		// divide.** A full-screen interface is tens of thousands of vertices, and
		// colour is the one attribute that loses nothing to eight bits.
		const SDL_GPUVertexAttribute attributes[]{
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(InterfaceVertex, X)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(InterfaceVertex, U)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(InterfaceVertex, R)},
			{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT, offsetof(InterfaceVertex, Inside)},
			{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(InterfaceVertex, ClipMinX)},
		};

		SDL_GPUColorTargetDescription target{};
		target.format = Format;
		SDL_GPUColorTargetBlendState &blending = target.blend_state;
		blending.enable_blend = true;
		blending.color_blend_op = SDL_GPU_BLENDOP_ADD;
		blending.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

		// **Straight alpha, not premultiplied**, which is the opposite of the
		// overlay pipeline beside it and is deliberate: `gui::DrawCommand`
		// carries a tint and a transparency as separate numbers, so the vertex
		// colour reaching this blend has never had alpha folded into it.
		// Premultiplying would mean doing it somewhere, and the only somewhere
		// is a per-vertex multiply on the CPU for no gain.
		blending.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
		blending.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		blending.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		blending.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		if (blend == effects::ParticleBlend::Additive) {
			blending.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		} else if (blend == effects::ParticleBlend::Multiply) {
			// The fragment has its alpha mixed in already, see `interface.frag`. What
			// is behind keeps its own cover.
			blending.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
			blending.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			blending.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
			blending.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		}

		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.vertex_input_state.vertex_buffer_descriptions = &buffer;
		info.vertex_input_state.num_vertex_buffers = 1;
		info.vertex_input_state.vertex_attributes = attributes;
		info.vertex_input_state.num_vertex_attributes = std::size(attributes);
		info.target_info.color_target_descriptions = &target;
		info.target_info.num_color_targets = 1;

		// **No depth and no culling.** The interface is drawn back to front in
		// the order the compile produced, so a depth test would hide a panel
		// behind a wall - and a quad wound the other way is invisible under
		// culling, which looks exactly like an element that failed to lay out.
		info.target_info.has_depth_stencil_target = false;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		// Side by side, as a new shader is waited for by the frame that shows it.
		std::vector<std::pair<TargetPipeline, SDL_GPUGraphicsPipeline **>> made;
		made.reserve(6);
		std::vector<TargetPipelines::Wanted> wanted;
		const auto create = [&](SDL_GPUGraphicsPipeline *&slot) {
			wanted.emplace_back(made.emplace_back(TargetPipeline{}, &slot).first, info);
		};
		InterfacePipelines set;
		create(set.Screen);

		info.vertex_shader = spatialVertex;
		// Spatial canvases share the world's oblique near plane rather than clamping to it.
		info.rasterizer_state.enable_depth_clip = true;
		info.target_info.has_depth_stencil_target = true;
		info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = false;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
		create(set.Spatial);
		info.depth_stencil_state.enable_depth_test = false;
		create(set.SpatialTop);

		const bool hdr = SDL_GPUTextureSupportsFormat(
			Device,
			SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			SDL_GPU_TEXTURETYPE_2D,
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER
		);
		if (hdr) {
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			create(set.HdrSpatialTop);
			info.depth_stencil_state.enable_depth_test = true;
			create(set.HdrSpatial);
			info.depth_stencil_state.enable_depth_write = true;
			create(set.HdrCapture);
		}
		{
			ENGINE_PROFILE_CAT("interface pipelines", core::ProfileCategory::Interface);
			(void)Graphics.CreateAll(
				std::move(wanted), ShaderBinaryFor(Device).Form == resources::ShaderForm::Msl
			);
		}
		for (const auto &[pipeline, slot] : made) {
			*slot = pipeline.Handle;
			if (pipeline.Handle != nullptr) Count(RenderCounter::InterfacePipelineCreates, 1);
		}
		for (SDL_GPUShader *shader : {fragment, vertex, spatialVertex})
			Graphics.ReleaseShader(shader);
		const bool whole = set.Screen != nullptr && set.Spatial != nullptr && set.SpatialTop != nullptr &&
						   (!hdr || (set.HdrSpatial != nullptr && set.HdrSpatialTop != nullptr &&
									 set.HdrCapture != nullptr));
		if (whole)
			out = set;
		else
			Release(set);
		return whole;
	}

	void InterfaceKit::Release(const InterfacePipelines &set) {
		if (Device == nullptr) return;
		for (SDL_GPUGraphicsPipeline *pipeline :
			 {set.Screen, set.Spatial, set.SpatialTop, set.HdrSpatial, set.HdrSpatialTop, set.HdrCapture}) {
			TargetPipeline owned{pipeline};
			Graphics.Release(owned);
		}
	}
}
