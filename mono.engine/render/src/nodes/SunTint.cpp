// See `SunTint.hpp`.

#include "SunTint.hpp"

#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "bodies/BodyField.hpp"
#include "groups/InstanceGroups.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace engine::render {
	namespace {
		// The depth of a texel without a clear thing, past any receiver's.
		constexpr float NOTHING = 2.0f;

		// `Tint` in sun-tint.frag.
		struct PlaceUniforms {
			// Dot with a homogeneous place gives metres from the sun's plane.
			glm::vec4 Metres{};
			// The same metres of the middle of the thing at a texel: a x + b y + c. w how far from
			// it the thing reaches.
			glm::vec4 Middle{};
			// x how much of the map's depth a metre is.
			glm::vec4 Depth{};
		};

		// Metres are counted from the plane through the thing's middle that lies across its
		// thinnest way for the light, so that what the blend adds up stays as small as the way.
		glm::vec4 MiddleOf(const scene::DrawInstance &row, const glm::dmat4 &back, double perMetre) {
			const glm::dvec3 right(back[0]), up(back[1]), from(back[3]);
			const glm::dvec3 along = glm::dvec3(back[2]) * perMetre;
			const glm::dvec3 place(row.Frame.Position.X, row.Frame.Position.Y, row.Frame.Position.Z);
			const core::Vector3 axes[] = {row.Frame.RightVector(), row.Frame.UpVector(), row.Frame.ZVector()};
			const float halves[] = {row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z};
			glm::dvec3 across = along;
			double reach = std::numeric_limits<double>::infinity();
			for (int axis = 0; axis < 3; ++axis) {
				const glm::dvec3 normal(axes[axis].X, axes[axis].Y, axes[axis].Z);
				const double way =
					std::abs(double(halves[axis])) / std::max(std::abs(glm::dot(normal, along)), 1e-6);
				if (way >= reach) continue;
				reach = way;
				across = normal;
			}
			const double facing = glm::dot(across, along);
			// The texel's clip place, from the middle of the first one.
			const double step = 2.0 / SHADOW_RESOLUTION;
			const double x = -glm::dot(across, right) / facing, y = -glm::dot(across, up) / facing;
			const double rest = glm::dot(across, place - from) / facing;
			// A skin or a deformer may reach past the box.
			return {float(x * step), float(-y * step), float(rest - x + y), float(2.0 * reach + 0.01)};
		}

		bool Casts(const scene::DrawInstance &row) {
			return row.CastShadow && 1.0f - row.Transparency > 0.0f;
		}
	}

	SunTint::~SunTint() {
		if (Map != nullptr) gpu::ReleaseTexture(Device, Map);
	}

	bool SunTint::Ensure(RendererAccess::Impl &state) {
		// A pane nearer to the sun than the map begins still colours what is in it. The least of
		// alpha is the one nearest the sun: nothing before it is tinted.
		if (!Look.Ensure(state, "sun-tint.frag", false)) return false;
		if (std::exchange(Tried, true)) return Map != nullptr;
		Device = state.Device;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = ClearLook::FORMAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = info.height = SHADOW_RESOLUTION;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		Map = gpu::CreateTexture(Device, &info);
		if (Map == nullptr) ENGINE_ERROR("sun tint image: {}", SDL_GetError());
		return Map != nullptr;
	}

	bool SunTint::Record(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		uint32_t first,
		uint32_t count,
		SDL_GPUTexture *shadow,
		const glm::mat4 &light,
		uint32_t &draws
	) {
		Casters.clear();
		const glm::vec3 row{light[0][2], light[1][2], light[2][2]};
		const float perMetre = glm::length(row);
		const float across = glm::length(glm::vec3{light[0][0], light[1][0], light[2][0]});
		if (shadow == nullptr || !(perMetre > 0.0f) || !(across > 0.0f)) return false;
		if (KnownStamp != state.LastSlotStamp || KnownFirst != first || KnownCount != count ||
			KnownStamp == 0) {
			Known.clear();
			for (uint32_t slot = first; slot < first + count && slot < state.SceneOrder.size(); ++slot) {
				const scene::DrawInstance &caster = state.SceneInstances[state.SceneOrder[slot]];
				if (!Casts(caster)) continue;
				const core::Vector3 &place = caster.Frame.Position;
				Known.push_back({{place.X, place.Y, place.Z}, caster.HalfExtent.Magnitude(), slot});
			}
			KnownStamp = state.LastSlotStamp;
			KnownFirst = first;
			KnownCount = count;
		}
		for (const Clear &clear : Known) {
			const glm::vec4 at = light * glm::vec4{clear.Place, 1.0f};
			const float reach = 1.0f + clear.Reach * across;
			if (!(std::abs(at.x) <= reach && std::abs(at.y) <= reach)) continue;
			// The device alone knows where the things of some slots are.
			if (state.SlotMesh[clear.Slot] == nullptr || StandsForMany(state, clear.Slot)) continue;
			Casters.push_back({clear.Slot, &state.SceneInstances[state.SceneOrder[clear.Slot]]});
		}
		if (Casters.empty() || !Ensure(state)) return false;

		ENGINE_PROFILE_CAT("sun tint", core::ProfileCategory::Render);
		SDL_GPUColorTargetInfo target{};
		target.texture = Map;
		target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, NOTHING};
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		const auto frame = ShadowCasterUniforms::OfMap(light);
		SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
		const SDL_GPUTextureSamplerBinding stops{shadow, state.ShadowSampler};
		SDL_BindGPUFragmentSamplers(pass, 1, &stops, 1);

		const glm::dmat4 back = glm::inverse(glm::dmat4(light));
		PlaceUniforms place;
		place.Metres = glm::vec4{row, light[3][2]} / perMetre;
		place.Depth.x = perMetre;
		const auto put = [&](const ClearLook::Thing &caster) {
			place.Middle = MiddleOf(*caster.Row, back, perMetre);
			SDL_PushGPUFragmentUniformData(command, 1, &place, sizeof(place));
		};
		Look.Draw(state, command, pass, Casters, true, put, draws);
		SDL_EndGPURenderPass(pass);
		return true;
	}
}
