#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

namespace engine::render {
	namespace {
		// The five targets a bake writes; see `SURFACE_BAKE`.
		constexpr size_t BAKE_TARGETS = 5;
	}

	std::optional<ShaderBuild> Renderer::Impl::DescribeBake(
		BakeVariant &variant, const core::Name &name, std::span<const uint32_t> spirv
	) {
		if (!VariantsReady || BakeVertexShader == nullptr || spirv.empty()) return {};
		if (Binary.Form == resources::ShaderForm::Msl) {
			ENGINE_ERROR("bake '{}': bakes need SPIR-V", name.Text());
			return {};
		}
		variant.CodeHash = assets::Hasher::Of(std::as_bytes(spirv));
		variant.ArraySlots = MaterialArraySlots(spirv);
		ShaderBuild made(Device, Binary, "bake '" + std::string(name.Text()) + "'");
		const size_t fragment = made.AddProgram({.Words = spirv, .Slots = SURFACE_FRAGMENT_SLOTS});
		const size_t vertex = made.AddProgram({.Shader = BakeVertexShader, .Shared = true});
		std::array<SDL_GPUColorTargetDescription, BAKE_TARGETS> targets{};
		for (auto &target : targets)
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo pipeline = VariantOpaqueInfo;
		pipeline.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		pipeline.depth_stencil_state = SDL_GPUDepthStencilState{};
		pipeline.target_info.has_depth_stencil_target = false;
		pipeline.target_info.color_target_descriptions = targets.data();
		pipeline.target_info.num_color_targets = static_cast<Uint32>(targets.size());
		made.AddPipeline(variant.Pipeline, pipeline, vertex, fragment);
		return made;
	}

	bool Renderer::Impl::InstallBake(uint64_t key, const BakeVariant &variant, ShaderBuild &build) {
		if (!build.Take(Graphics)) return false;
		BakeVariant &held = BakePipelines[key];
		Graphics.Release(held.Pipeline);
		held = variant;
		return true;
	}

	bool Renderer::Impl::AddBakeVariant(
		const core::Name &name, core::Name owner, std::span<const uint32_t> spirv
	) {
		const uint64_t key = ShaderVariantKey(name, owner);
		if (const auto held = BakePipelines.find(key);
			held != BakePipelines.end() && held->second.Pipeline != nullptr &&
			held->second.CodeHash == assets::Hasher::Of(std::as_bytes(spirv)))
			return true;
		BakeVariant variant;
		auto build = DescribeBake(variant, name, spirv);
		if (!build) return false;
		ShaderBuild::RunAll(std::array{&*build});
		return InstallBake(key, variant, *build);
	}

	void Renderer::Impl::RunSurfaceBakes(std::span<const View> views) {
		for (const View &view : views) {
			for (SurfaceBake bake : view.Bakes) {
				// A bake names no owner of its own; the view's content is its.
				if (!bake.Owner.IsValid()) bake.Owner = view.ContentOwner;
				const uint64_t key = (uint64_t(bake.Owner.Id()) << 32) | bake.Output.Id();
				const auto variant = BakePipelines.find(ShaderVariantKey(bake.Shader, bake.Owner));
				if (variant == BakePipelines.end() || variant->second.Pipeline == nullptr) continue;
				const BakedFrom from{bake.Revision, variant->second.CodeHash};
				const auto done = BakedRevisions.find(key);
				if (done != BakedRevisions.end() && done->second == from) continue;
				if (!Meshes.Has(bake.Mesh, bake.Owner)) continue;
				const MeshEntry &mesh = Meshes.Resolve(bake.Mesh, bake.Owner);
				// The bake reads the full vertex format; a packed mesh is drawn live.
				if (mesh.Packed || mesh.Whole.IndexCount == 0) continue;
				ENGINE_PROFILE_CAT("surface bake", core::ProfileCategory::Render);
				ENGINE_DELTA("render.surfaces.bake");

				// Its textures, resolved as a draw would; an array slot reads a layer set.
				const auto material = [&](const core::Name &name, bool array) -> SDL_GPUTexture * {
					if (!name.IsValid()) return nullptr;
					if (scene::IsStyleText(name.Text())) return array ? nullptr : StrandsOf(name).Texture;
					if (array)
						return scene::IsLayerSet(name.Text())
								   ? LayeredTexture(name, bake.Owner, [&](core::Name) { return bake.Owner; })
								   : nullptr;
					return scene::IsLayerSet(name.Text()) ? nullptr : Textures.Find(name, bake.Owner);
				};
				const uint8_t arrays = variant->second.ArraySlots;
				SDL_GPUTexture *material0 = material(bake.MaterialTexture0, (arrays & 1u) != 0);
				SDL_GPUTexture *material1 = material(bake.MaterialTexture1, (arrays & 2u) != 0);
				// A named texture that is not resident yet waits for the next frame.
				if ((bake.MaterialTexture0.IsValid() && material0 == nullptr) ||
					(bake.MaterialTexture1.IsValid() && material1 == nullptr))
					continue;

				const uint32_t size = std::clamp(bake.Size, 16u, 4096u);
				std::array<SDL_GPUTexture *, BAKE_TARGETS> outputs{};
				for (auto &output : outputs) {
					SDL_GPUTextureCreateInfo info{};
					info.type = SDL_GPU_TEXTURETYPE_2D;
					info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
					info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
					info.width = info.height = size;
					info.layer_count_or_depth = 1;
					info.num_levels = 1;
					info.sample_count = SDL_GPU_SAMPLECOUNT_1;
					output = gpu::CreateTexture(Device, &info);
				}
				SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
				if (command == nullptr ||
					std::find(outputs.begin(), outputs.end(), nullptr) != outputs.end()) {
					for (auto *output : outputs)
						if (output != nullptr) gpu::ReleaseTexture(Device, output);
					if (command != nullptr) SDL_CancelGPUCommandBuffer(command);
					continue;
				}
				SubmissionRange timing(Device, command, "gpu surface bake");
				std::array<SDL_GPUColorTargetInfo, BAKE_TARGETS> colour{};
				for (size_t index = 0; index < colour.size(); ++index) {
					colour[index].texture = outputs[index];
					colour[index].load_op = SDL_GPU_LOADOP_CLEAR;
					colour[index].store_op = SDL_GPU_STOREOP_STORE;
				}
				SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(
					command, colour.data(), static_cast<Uint32>(colour.size()), nullptr
				);
				SDL_BindGPUGraphicsPipeline(pass, variant->second.Pipeline);
				BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indices{Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);

				std::array<SDL_GPUTextureSamplerBinding, SURFACE_FRAGMENT_SAMPLERS> samplers{};
				for (auto &binding : samplers)
					binding = {FallbackTexture, Textures.Sampler()};
				const auto standIn = [&](uint8_t bit) {
					SDL_GPUTexture *array = (arrays & bit) != 0 ? EnsureFallbackArrayTexture() : nullptr;
					return array != nullptr ? array : FallbackTexture;
				};
				samplers[11].texture = material0 != nullptr ? material0 : standIn(1);
				samplers[12].texture = material1 != nullptr ? material1 : standIn(2);
				// A baked wet layer reads no state: the `SurfaceWetness` slot is an array.
				if (SDL_GPUTexture *array = EnsureFallbackArrayTexture()) samplers[13].texture = array;
				SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));
				SDL_BindGPUFragmentStorageBuffers(pass, 0, &NoCrowns, 1);

				LightingUniforms uniforms{};
				std::memcpy(uniforms.Parameters, bake.Parameters.data(), sizeof(uniforms.Parameters));
				uniforms.ParameterState = glm::vec4{
					static_cast<float>(bake.ParameterMask),
					material0 != nullptr ? 1.0f : 0.0f,
					material1 != nullptr ? 1.0f : 0.0f,
					0.0f
				};
				uniforms.MaterialExtra.z = 1.0f;
				SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
				const LightUniforms lights{};
				SDL_PushGPUFragmentUniformData(command, 1, &lights, sizeof(lights));
				const BeamUniforms beams{};
				SDL_PushGPUFragmentUniformData(command, 2, &beams, sizeof(beams));
				const auto draw = [&](const MeshRange &range) {
					if (range.IndexCount > 0)
						SDL_DrawGPUIndexedPrimitives(
							pass, range.IndexCount, 1, range.FirstIndex, range.VertexOffset, 0
						);
				};
				if (mesh.DrawnWhole())
					draw(mesh.Whole);
				else
					for (const MeshRange &range : mesh.Runs)
						draw(range);
				SDL_EndGPURenderPass(pass);
				timing.End();
				SDL_SubmitGPUCommandBuffer(command);

				// Published under the output's names, replacing an earlier bake.
				for (size_t index = 0; index < outputs.size(); ++index) {
					const core::Name name(std::string(bake.Output.Text()) + "/" + std::to_string(index));
					SDL_GPUTexture *retired = nullptr;
					const size_t bytes = size_t(size) * size * 8;
					const bool placed = Textures.Peek(name, bake.Owner) != nullptr
											? Textures.ReplaceAdopt(
												  name,
												  outputs[index],
												  size,
												  size,
												  bytes,
												  bake.Owner,
												  retired,
												  assets::TextureFormat::RGBA16_FLOAT
											  )
											: Textures.Adopt(
												  name,
												  outputs[index],
												  size,
												  size,
												  bytes,
												  bake.Owner,
												  assets::TextureFormat::RGBA16_FLOAT
											  );
					if (!placed) gpu::ReleaseTexture(Device, outputs[index]);
					// SDL keeps a released texture alive until the GPU is done with it.
					if (retired != nullptr) gpu::ReleaseTexture(Device, retired);
				}
				BakedRevisions[key] = from;
				Count(RenderCounter::SurfaceBakes, 1);
			}
		}
	}
}
