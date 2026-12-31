#pragma once

// Private descriptor list shared by the source collector and its contract test.

#include "presentation/PresentationSource.hpp"
#include "presentation/PresentationSourceDamage.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <tuple>

namespace engine::render {
	namespace presentation_source_damage_detail {
		using ecs::Entity;
		using ecs::Store;

		enum class DamageClass {
			Pose,
			// The look of the written rows alone.
			Rows,
			// The look of everything below what was written.
			Below,
		};

		enum class ChangePolicy {
			ChangedRows,
			RevisionOnly,
		};

		using RevisionSlot = DrawList::SourceRevision DrawList::SourceRevisions::*;

		// Each entry binds a component to its retained epoch and the cheapest
		// damage signal that is sufficient for that source.
		template <class Component, RevisionSlot Revision, DamageClass Class, ChangePolicy Policy>
		struct Source {
			using ComponentType = Component;
			static constexpr DamageClass Damage = Class;
			static constexpr ChangePolicy Change = Policy;
			static constexpr RevisionSlot RevisionMember = Revision;
			template <class Relevant>
			void Collect(
				Store &store, DrawList &drawList, Relevant &&relevant, PresentationSourceDamage &damage
			) const {
				store.Observe<Component>();
				DrawList::SourceRevision &seen = drawList.Revisions.*Revision;
				const uint64_t writes = store.ComponentChangeVersion<Component>();
				const uint64_t membership = store.ComponentMembershipVersion<Component>();

				if (!drawList.SourcesReady) {
					seen = DrawList::SourceRevision{writes, membership};
					return;
				}

				if (membership != seen.Membership) {
					seen.Membership = membership;
					if constexpr (Class == DamageClass::Below) {
						damage.Inherited = true;
					} else if constexpr (Policy == ChangePolicy::ChangedRows) {
						damage.Joined = true;
					} else {
						seen.Writes = writes;
						damage.Full = true;
						return;
					}
				}
				if constexpr (Class == DamageClass::Below) {
					damage.Inherited |= writes != seen.Writes;
					seen.Writes = writes;
				} else if constexpr (Class == DamageClass::Rows) {
					if (writes == seen.Writes) return;
					damage.RowsWritten = true;
					damage.RowsCleared |= store.ComponentClearedChangeVersion<Component>() > seen.Writes;
					seen.Writes = writes;
					store.EachChanged<const Component>([&](Entity entity, const Component &) {
						if (relevant(entity)) damage.Rows.push_back(entity);
					});
					return;
				} else {
					bool changed = false;

					if constexpr (Policy == ChangePolicy::ChangedRows) {
						if (writes == seen.Writes) {
							return;
						}
						// Cleared records can include visible writes even when today's
						// changed set contains only irrelevant rows.
						changed = store.ComponentClearedChangeVersion<Component>() > seen.Writes;
						seen.Writes = writes;
						// One that is drawn is enough. A row that lost the component since
						// changed its membership, which is told above.
						changed =
							changed || std::ranges::any_of(store.ChangedEntitiesOf<Component>(), relevant);
					} else {
						changed = writes != seen.Writes;
						seen.Writes = writes;
					}

					damage.Pose |= changed;
				}
			}
		};

		// Component type, epoch slot, and damage class live together here. Adding
		// a source cannot silently omit its invalidation check from the collector.
		// A `Model` or `Folder` holding a LOD or hider row is not drawable itself, yet its
		// rows reach every descendant.
		constexpr auto SOURCE_TABLE = std::tuple{
			Source<
				scene::Transform,
				&DrawList::SourceRevisions::Transform,
				DamageClass::Pose,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::PreviousTransform,
				&DrawList::SourceRevisions::PreviousTransform,
				DamageClass::Pose,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::Bounds,
				&DrawList::SourceRevisions::Bounds,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::Visual,
				&DrawList::SourceRevisions::Visual,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::SurfaceAppearance,
				&DrawList::SourceRevisions::SurfaceAppearance,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::Tags,
				&DrawList::SourceRevisions::Tags,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LocalTransparency,
				&DrawList::SourceRevisions::LocalTransparency,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LocalReveal,
				&DrawList::SourceRevisions::LocalReveal,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::PlacementCut,
				&DrawList::SourceRevisions::PlacementCut,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::CharacterLimb,
				&DrawList::SourceRevisions::CharacterLimb,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::Skeleton,
				&DrawList::SourceRevisions::Skeleton,
				DamageClass::Pose,
				ChangePolicy::RevisionOnly>{},
			Source<
				scene::Bone,
				&DrawList::SourceRevisions::Bone,
				DamageClass::Pose,
				ChangePolicy::RevisionOnly>{},
			Source<
				scene::Rendered,
				&DrawList::SourceRevisions::Rendered,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LODAuto,
				&DrawList::SourceRevisions::LODAuto,
				DamageClass::Below,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LODCustom,
				&DrawList::SourceRevisions::LODCustom,
				DamageClass::Below,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LODSettings,
				&DrawList::SourceRevisions::LODSettings,
				DamageClass::Below,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LODHider,
				&DrawList::SourceRevisions::LODHider,
				DamageClass::Below,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::LODImpostor,
				&DrawList::SourceRevisions::LODImpostor,
				DamageClass::Below,
				ChangePolicy::ChangedRows>{},
			Source<
				scene::RenderEffects,
				&DrawList::SourceRevisions::RenderEffects,
				DamageClass::Rows,
				ChangePolicy::ChangedRows>{},
		};
	}

}
