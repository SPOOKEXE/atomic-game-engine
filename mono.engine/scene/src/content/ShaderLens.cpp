#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>

#include <algorithm>
#include <array>

namespace engine::scene {

	namespace {
		// Lenses compose first and light fields last, so a glow is never warped.
		bool Earlier(const ShaderLensState &left, const ShaderLensState &right) {
			const bool leftGlows = left.Shader == LightFieldShader();
			const bool rightGlows = right.Shader == LightFieldShader();
			if (leftGlows != rightGlows) {
				return rightGlows;
			}
			if (left.Priority != right.Priority) {
				return left.Priority < right.Priority;
			}
			if (left.Shader != right.Shader) {
				return left.Shader.Id() < right.Shader.Id();
			}
			return left.EntityId < right.EntityId;
		}
	}

	namespace {
		// Inserts one record into the ordered, bounded snapshot. Ordered low to
		// high so rendering composes earlier entries first; when the budget is
		// full the earliest entry is the one a later candidate replaces.
		void Insert(std::span<ShaderLensState> out, size_t &count, const ShaderLensState &state) {
			if (out.empty()) {
				return;
			}
			if (count == out.size()) {
				if (!Earlier(out.front(), state)) {
					return;
				}
				for (size_t index = 1; index < count; index++) {
					out[index - 1] = out[index];
				}
				count--;
			}

			size_t insert = 0;
			while (insert < count && Earlier(out[insert], state)) {
				insert++;
			}
			for (size_t index = count; index > insert; index--) {
				out[index] = out[index - 1];
			}
			out[insert] = state;
			count++;
		}
	}

	size_t ResolveShaderLenses(const ecs::Store &store, std::span<ShaderLensState> out) {
		size_t count = 0;
		auto &mutableStore = const_cast<ecs::Store &>(store);
		// A lens in storage bends nothing; see WorldMembership.hpp.
		mutableStore.Query<const ShaderLens, const Transform>().Without<OutsideWorld>().Each(
			[&](ecs::Entity entity, const ShaderLens &lens, const Transform &transform) {
				if (!lens.Enabled || !lens.Shader.IsValid() || !(lens.Radius > 0.0f)) {
					return;
				}

				ShaderLensState state{
					.Frame = transform.Frame,
					.Shader = lens.Shader,
					.EntityId = entity.Id,
					.Radius = lens.Radius,
					.InnerRadius = std::clamp(lens.InnerRadius, 0.0f, lens.Radius),
					.Falloff = std::clamp(lens.Falloff, 0.0f, 1.0f),
					.Strength = std::max(lens.Strength, 0.0f),
					.Spin = lens.Spin,
					.Priority = lens.Priority,
					.Shape = lens.Shape,
				};
				Insert(out, count, state);
			}
		);
		mutableStore.Each<const LightEmitter>([&](ecs::Entity entity, const LightEmitter &emitter) {
			ShaderLensState state;
			if (ResolveLightEmitter(store, entity, emitter, state)) {
				Insert(out, count, state);
			}
		});
		return count;
	}

	size_t DemandedLensShaders(const ecs::Store &store, std::vector<core::Name> &out) {
		out.clear();
		auto &mutableStore = const_cast<ecs::Store &>(store);
		// Lenses and emitters in storage are never drawn, so they demand no
		// shader compile.
		mutableStore.Query<const ShaderLens>().Without<OutsideWorld>().Each([&](ecs::Entity,
																				const ShaderLens &lens) {
			if (lens.Enabled && lens.Shader.IsValid()) {
				out.push_back(lens.Shader);
			}
		});
		bool glows = false;
		mutableStore.Query<const LightEmitter>().Without<OutsideWorld>().Each(
			[&](ecs::Entity, const LightEmitter &emitter) { glows = glows || emitter.Enabled; }
		);
		if (glows) {
			out.push_back(LightFieldShader());
		}
		std::sort(out.begin(), out.end(), [](const core::Name &left, const core::Name &right) {
			return left.Id() < right.Id();
		});
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out.size();
	}

	namespace {
		constexpr std::array<std::string_view, 2> BUILT_IN_LENSES{"gravitational-lens", "light-field"};
	}

	std::span<const std::string_view> BuiltInLensShaderNames() {
		return BUILT_IN_LENSES;
	}

	bool IsBuiltInLensShader(std::string_view name) {
		return std::find(BUILT_IN_LENSES.begin(), BUILT_IN_LENSES.end(), name) != BUILT_IN_LENSES.end();
	}
}
