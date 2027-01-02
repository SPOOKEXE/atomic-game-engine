#include "TraceInputs.hpp"

#include "RendererState.hpp"
#include "pipeline/RefusedFeatures.hpp"

#include <engine/render/Renderer.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace engine::render {
	namespace {
		// Pixels a picture may have, sixteen bytes each in one buffer.
		constexpr uint64_t MOST_PIXELS = uint64_t(1) << 26;

		glm::vec3 Vector(const core::Vector3 &value) {
			return {value.X, value.Y, value.Z};
		}
		glm::vec4 Light(const core::Color3 &colour) {
			return {std::max(colour.R, 0.0f), std::max(colour.G, 0.0f), std::max(colour.B, 0.0f), 0.0f};
		}
	}

	bool DescribeTrace(const View &view, uint32_t width, uint32_t height, TraceUniforms &out) {
		if (width == 0 || height == 0 || uint64_t(width) * height > MOST_PIXELS) return false;
		const glm::vec3 right = Vector(view.CameraFrame.RightVector());
		const glm::vec3 up = Vector(view.CameraFrame.UpVector());
		const glm::vec3 look = Vector(view.CameraFrame.LookVector());
		const glm::mat4 projection =
			view.Projection
				? *view.Projection
				: scene::ResolveCamera(view.CameraFrame, view.Camera, float(width) / float(height))
					  .Projection;
		if (projection[0][0] == 0.0f || projection[1][1] == 0.0f) return false;
		// A point at depth one lands at `P00 x - P20`, so solve for `x`.
		const glm::vec2 half = 1.0f / glm::vec2(projection[0][0], projection[1][1]);
		const glm::vec2 middle = glm::vec2(projection[2][0], projection[2][1]) * half;
		out.Eye = glm::vec4(Vector(view.CameraFrame.Position), 1.0f);
		if (projection[2][3] == 0.0f) {
			// Parallel rays: `Right` and `Up` move where one starts, not where it goes.
			const glm::vec2 start = -glm::vec2(projection[3][0], projection[3][1]) * half;
			out.Eye += glm::vec4(right * start.x + up * start.y, 0.0f);
			out.Eye.w = 0.0f;
		}
		out.Right = glm::vec4(right * half.x, 0.0f);
		out.Up = glm::vec4(up * half.y, 0.0f);
		out.Forward = glm::vec4(look + right * middle.x + up * middle.y, 0.0f);

		const scene::WorldLighting &lighting = view.Lighting;
		const glm::vec3 towards = -Vector(lighting.Direction);
		const float length = glm::length(towards);
		if (length > 0.0f) {
			out.ToSun = glm::vec4(towards / length, 0.0f);
			out.Sun = Light(lighting.Direct);
		}
		const uint32_t refused = RefusedRenderFeatures(lighting.RenderFeatures, view.Camera.RenderFeatures);
		out.Values.w = (refused & scene::FeatureBit(scene::RenderFeature::Shadows)) != 0 ? 1.0f : 0.0f;
		out.Ambient = Light(lighting.Ambient);
		out.Place = PlaceRowsOf(lighting, view.CameraFrame.Position);
		out.Outdoor = Light(lighting.OutdoorAmbient) * out.Place.SkyHere();
		out.Size.x = width;
		out.Size.y = height;
		for (const glm::vec4 &value :
			 {out.Eye, out.Right, out.Up, out.Forward, out.ToSun, out.Sun, out.Ambient, out.Outdoor})
			if (!std::isfinite(glm::dot(value, value))) return false;
		return true;
	}

	void CountTraceLights(TraceUniforms &uniforms, const RayScene &scene, uint32_t bounces, uint32_t seed) {
		uniforms.Size.w = seed;
		uniforms.Counts = {0u, bounces, scene.LightCount, scene.EmitterCount};
		uniforms.Values.x = scene.EmitterPower;
		uniforms.Values.z = scene.GroundHead ? float(*scene.GroundHead + 1) : 0.0f;
	}

	// The sky and cloud passes keep a signature with each image they draw.
	uint64_t SkySignatureOf(
		const RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, SDL_GPUTexture *environment
	) {
		if (environment == nullptr) return 1;
		uint64_t signature = MixTrace(2, uint64_t(reinterpret_cast<uintptr_t>(environment)));
		for (const auto &held : state.Environments) {
			if (held.SkyTarget == environment)
				signature = MixTrace(signature, held.Sky.SignatureFor(command));
			if (held.CloudTarget == environment)
				signature = MixTrace(signature, held.Cloud.SignatureFor(command));
		}
		return signature;
	}

	bool LoadSkyShares(RendererAccess::Impl &state, RayTraceState &rays) {
		if (rays.SharesPipeline == nullptr)
			rays.SharesPipeline = state.LoadComputePipeline("ray-environment.comp", 1, 0, 0, 1, 64, 1);
		return rays.SharesPipeline != nullptr && rays.Sampler != nullptr;
	}

	void RecordSkyShares(
		RayTraceState &rays, SDL_GPUCommandBuffer *command, SDL_GPUTexture *sky, SDL_GPUBuffer *shares
	) {
		for (const uint32_t whole : {0u, 1u}) {
			SDL_GPUStorageBufferReadWriteBinding write{};
			write.buffer = shares;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &write, 1);
			SDL_BindGPUComputePipeline(pass, rays.SharesPipeline);
			const SDL_GPUTextureSamplerBinding image{sky, rays.Sampler};
			SDL_BindGPUComputeSamplers(pass, 0, &image, 1);
			const glm::uvec4 values(whole, 0u, 0u, 0u);
			SDL_PushGPUComputeUniformData(command, 0, &values, sizeof(values));
			SDL_DispatchGPUCompute(pass, 1, whole != 0 ? 1 : SKY_SHARES_DOWN, 1);
			SDL_EndGPUComputePass(pass);
		}
	}
}
