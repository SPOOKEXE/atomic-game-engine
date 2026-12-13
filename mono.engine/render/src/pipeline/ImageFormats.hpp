#pragma once

// What a pass may assume of an image whose width an author chose.
//
// A document sets a precision on an output, so a pass cannot compare a texture
// with the one format the engine's own documents use. It asks whether the format
// holds what the pass reads or writes: light, a distance, a mask. Whether the
// width is one the writer's readers can take is settled before a frame, by
// `graph::CheckPrecision`.

#include <engine/graph/RenderGraph.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>

namespace engine::render {

	// Linear light with no ceiling.
	constexpr bool HoldsLight(SDL_GPUTextureFormat format) {
		return format == SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT ||
			   format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ||
			   format == SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
	}

	// The same question of a graph's own format.
	constexpr bool HoldsLight(graph::ResourceFormat format) {
		return format == graph::ResourceFormat::RG11B10F || format == graph::ResourceFormat::RGBA16F ||
			   format == graph::ResourceFormat::RGBA32F;
	}

	// Light whose fourth channel is a value of its own, such as an occlusion term
	// or coverage.
	constexpr bool HoldsLightAndAlpha(SDL_GPUTextureFormat format) {
		return HoldsLight(format) && format != SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
	}

	// A distance in world units.
	constexpr bool HoldsDistance(SDL_GPUTextureFormat format) {
		return format == SDL_GPU_TEXTUREFORMAT_R16_FLOAT || format == SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
	}

	// One value from zero to one.
	constexpr bool HoldsMask(SDL_GPUTextureFormat format) {
		return HoldsDistance(format) || format == SDL_GPU_TEXTUREFORMAT_R8_UNORM ||
			   format == SDL_GPU_TEXTUREFORMAT_R8_SNORM || format == SDL_GPU_TEXTUREFORMAT_R16_UNORM ||
			   format == SDL_GPU_TEXTUREFORMAT_R16_SNORM;
	}

	// Two signed values of any size.
	constexpr bool HoldsMotion(SDL_GPUTextureFormat format) {
		return format == SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT || format == SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
	}

	// Four values from zero to one: a base colour, an encoded normal or a material.
	constexpr bool HoldsSurface(SDL_GPUTextureFormat format) {
		switch (format) {
		case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
		case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
		case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM:
		case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM:
		case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM:
		case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_SNORM:
			return true;
		default:
			return HoldsLightAndAlpha(format);
		}
	}

	// A depth attachment.
	constexpr bool HoldsDepth(SDL_GPUTextureFormat format) {
		switch (format) {
		case SDL_GPU_TEXTUREFORMAT_D16_UNORM:
		case SDL_GPU_TEXTUREFORMAT_D24_UNORM:
		case SDL_GPU_TEXTUREFORMAT_D32_FLOAT:
		case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
		case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
			return true;
		default:
			return false;
		}
	}

	// Whether sampling fills one channel, so a preview spreads it over three
	// instead of showing red.
	constexpr bool HoldsOneChannel(SDL_GPUTextureFormat format) {
		return HoldsMask(format) || HoldsDepth(format);
	}

	// The formats of the images the renderer makes for a view itself, which a
	// graph names by the node that writes them. These values are what the engine's
	// own documents resolve to; an installed graph replaces each one it writes.
	struct ViewImageFormats {
		SDL_GPUTextureFormat Albedo = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
		SDL_GPUTextureFormat Normal = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
		SDL_GPUTextureFormat Material = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		SDL_GPUTextureFormat Emissive = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUTextureFormat MeshUv = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
		SDL_GPUTextureFormat ObjectIds = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		SDL_GPUTextureFormat SemanticIds = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		SDL_GPUTextureFormat PartIds = SDL_GPU_TEXTUREFORMAT_R32_UINT;
		SDL_GPUTextureFormat LinearDepth = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		SDL_GPUTextureFormat FirstSurfaceValidity = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		SDL_GPUTextureFormat CameraMotion = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
		SDL_GPUTextureFormat SecondSurfaceDepth = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		SDL_GPUTextureFormat SecondSurfaceValidity = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		// What `ssao` writes when it traces fewer pixels than its readers want, and
		// what those readers sample.
		SDL_GPUTextureFormat OcclusionTrace = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		SDL_GPUTextureFormat Occlusion = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		SDL_GPUTextureFormat Lit = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUTextureFormat SkyLit = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		// The scene's depth buffer, the sun's shadow map and the local lights' atlas.
		SDL_GPUTextureFormat Depth = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		SDL_GPUTextureFormat Shadow = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		SDL_GPUTextureFormat LocalShadows = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		// Every capture of a mirror or a portal, at any depth.
		SDL_GPUTextureFormat Surface = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

		bool operator==(const ViewImageFormats &) const = default;
	};

	// The colour attachments of the geometry pass, in attachment order.
	constexpr std::array<SDL_GPUTextureFormat, 8> GBufferTargets(const ViewImageFormats &formats) {
		return {
			formats.Albedo,
			formats.Normal,
			formats.Material,
			formats.Emissive,
			formats.ObjectIds,
			formats.SemanticIds,
			formats.PartIds,
			formats.MeshUv,
		};
	}
}
