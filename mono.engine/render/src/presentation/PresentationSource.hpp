#pragma once

// One ECS source as seen by world and viewport presentation collectors.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/lod/InheritedLod.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <span>
#include <unordered_map>

namespace engine::render {
	namespace presentation_source_detail {
		template <class... Types> struct ComponentList {};

		template <class Left, class Right> struct Append;

		template <class... Left, class... Right>
		struct Append<ComponentList<Left...>, ComponentList<Right...>> {
			using Type = ComponentList<Left..., Right...>;
		};

		template <class Left, class Right> using AppendType = typename Append<Left, Right>::Type;
	}

	struct PresentationSource {
		enum class LocalTransparencyMode {
			Include,
			Ignore,
		};

		using WorldFields = presentation_source_detail::ComponentList<
			scene::Transform,
			scene::PreviousTransform,
			scene::Bounds,
			scene::Visual,
			scene::SurfaceAppearance,
			scene::Tags,
			scene::LocalTransparency>;
		using WorldFilters = presentation_source_detail::ComponentList<scene::Rendered>;
		using WorldDrawable = presentation_source_detail::AppendType<WorldFields, WorldFilters>;
		using RiggedWorldFields = presentation_source_detail::
			AppendType<WorldFields, presentation_source_detail::ComponentList<scene::CharacterLimb>>;
		using ViewportFields =
			presentation_source_detail::ComponentList<scene::Transform, scene::Bounds, scene::Visual>;
		using RenderStateFields = presentation_source_detail::ComponentList<
			scene::LODAuto,
			scene::LODCustom,
			scene::LODSettings,
			scene::LODHider,
			scene::LODImpostor,
			scene::RenderEffects>;

		template <class... Components>
		static bool HasAll(
			const ecs::Store &store,
			ecs::Entity entity,
			presentation_source_detail::ComponentList<Components...>
		) {
			return (store.Has<Components>(entity) && ...);
		}

		template <class... Components>
		static size_t
		CountMatching(ecs::Store &store, presentation_source_detail::ComponentList<Components...>) {
			return store.CountMatching<Components...>();
		}

		template <class... Fields, class... Required>
		static auto Query(
			ecs::Store &store,
			presentation_source_detail::ComponentList<Fields...>,
			presentation_source_detail::ComponentList<Required...>
		) {
			return store.Query<const Fields...>().template With<Required...>();
		}

		static bool IsWorldDrawable(const ecs::Store &store, ecs::Entity entity) {
			return HasAll(store, entity, WorldDrawable{});
		}

		static bool IsViewportDrawable(const ecs::Store &store, ecs::Entity entity) {
			return HasAll(store, entity, ViewportFields{});
		}

		static size_t CountWorldDrawables(ecs::Store &store) {
			return CountMatching(store, WorldDrawable{});
		}

		static auto QueryWorldDrawables(ecs::Store &store) {
			return Query(store, WorldFields{}, WorldFilters{});
		}

		static auto QueryRiggedWorldDrawables(ecs::Store &store) {
			return Query(store, RiggedWorldFields{}, WorldFilters{});
		}

		// Whether any entity carries a component ApplyOptionalRenderState reads.
		// With none present the apply leaves every row unchanged.
		template <class... Components>
		static bool AnyOf(ecs::Store &store, presentation_source_detail::ComponentList<Components...>) {
			return ((store.CountMatching<Components>() != 0) || ...);
		}

		static bool AnyRenderState(ecs::Store &store) {
			return AnyOf(store, RenderStateFields{});
		}

		// Replaces a row's LOD, hide and effect state. Automatic policy, distance
		// floors, the hide and the impostor distance come from the nearest self-or-ancestor row,
		// so this walks the hierarchy once per row: on a full rebuild, or for the
		// rows under an instance that moved.
		static void
		ApplyOptionalRenderState(const ecs::Store &store, ecs::Entity entity, scene::DrawInstance &instance) {
			ApplyRenderState(
				instance,
				scene::ResolveInheritedLod(store, entity),
				store.Get<scene::LODCustom>(entity),
				store.Get<scene::RenderEffects>(entity)
			);
		}

		// The same for every row of a list, which come mostly with others of their parent.
		static void ApplyOptionalRenderState(ecs::Store &store, std::span<scene::DrawInstance> rows) {
			scene::InheritedLodWalk walk(store);
			const bool customs = store.CountMatching<scene::LODCustom>() != 0;
			const bool effects = store.CountMatching<scene::RenderEffects>() != 0;
			for (scene::DrawInstance &row : rows) {
				const ecs::Entity entity(row.Source);
				ApplyRenderState(
					row,
					walk.Resolve(entity),
					customs ? store.Get<scene::LODCustom>(entity) : nullptr,
					effects ? store.Get<scene::RenderEffects>(entity) : nullptr
				);
			}
		}

		static void ApplyRenderState(
			scene::DrawInstance &instance,
			const scene::InheritedLod &inherited,
			const scene::LODCustom *custom,
			const scene::RenderEffects *effects
		) {
			scene::ResetDrawRenderState(instance);
			scene::ApplyDrawRenderState(
				instance,
				inherited.Automatic ? &*inherited.Automatic : nullptr,
				custom,
				inherited.Settings,
				effects
			);
			scene::ApplyDrawHider(instance, inherited.Hider);
			scene::ApplyDrawImpostor(instance, inherited.Impostor);
		}

		// Records the parent of `entity` and of each ancestor whose parent changed,
		// stopping at the first one already recorded with the same parent.
		static void RecordLodAncestry(
			const ecs::Store &store, ecs::Entity entity, std::unordered_map<uint64_t, uint64_t> &parents
		) {
			for (ecs::Entity at = entity; at != ecs::NULL_ENTITY;) {
				const ecs::Entity parent = store.ParentOf(at);
				const auto [recorded, inserted] = parents.try_emplace(at.Id, parent.Id);
				if (!inserted) {
					if (recorded->second == parent.Id) return;
					recorded->second = parent.Id;
				}
				at = parent;
			}
		}

		// Builds the shared geometry row from already resolved query columns.
		static scene::DrawInstance MakeDrawInstance(
			const core::CFrame &frame,
			const scene::Bounds &bounds,
			const scene::Visual &visual,
			const scene::SurfaceAppearance *appearance,
			const scene::Tags *tags,
			ecs::Entity entity,
			const scene::LocalTransparency *local,
			const scene::CharacterLimb *limb
		) {
			return scene::MakeDrawInstance(frame, bounds, visual, appearance, tags, entity.Id, local, limb);
		}

		static scene::DrawInstance MakeDrawInstance(
			const ecs::Store &store,
			ecs::Entity entity,
			const core::CFrame &frame,
			LocalTransparencyMode transparencyMode = LocalTransparencyMode::Include
		) {
			const auto *bounds = store.Get<scene::Bounds>(entity);
			const auto *visual = store.Get<scene::Visual>(entity);
			if (bounds == nullptr || visual == nullptr) {
				return {};
			}

			scene::DrawInstance instance = MakeDrawInstance(
				frame,
				*bounds,
				*visual,
				store.Get<scene::SurfaceAppearance>(entity),
				store.Get<scene::Tags>(entity),
				entity,
				transparencyMode == LocalTransparencyMode::Include
					? store.Get<scene::LocalTransparency>(entity)
					: nullptr,
				store.Get<scene::CharacterLimb>(entity)
			);
			ApplyOptionalRenderState(store, entity, instance);
			return instance;
		}
	};
}
