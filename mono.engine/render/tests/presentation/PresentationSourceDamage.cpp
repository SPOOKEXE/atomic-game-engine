#include "presentation/PresentationSourceDamageTable.hpp"
#include "presentation/PresentationSourceOrder.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <tuple>
#include <type_traits>
#include <vector>

TEST_SUITE_ID("engine.render.presentationsourcedamage")
TEST_DEPENDS("engine.scene.services")

namespace {
	using namespace engine;
	using namespace render::presentation_source_damage_detail;

	template <class Descriptor> void CheckSource(Descriptor source, size_t index) {
		using Component = typename Descriptor::ComponentType;
		DYNAMIC_SECTION("source descriptor " << index) {
			ecs::Store store("presentation-source-damage");
			const ecs::Entity workspace = scene::InstallServices(store);
			const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
			REQUIRE(part != ecs::NULL_ENTITY);
			if constexpr (std::is_same_v<Component, scene::Rendered>) {
				REQUIRE_FALSE(store.Has<Component>(part));
			} else {
				store.Remove<Component>(part);
				REQUIRE_FALSE(store.Has<Component>(part));
			}

			render::DrawList draw;
			const auto collect = [&] {
				render::PresentationSourceDamage damage;
				source.Collect(store, draw, [](ecs::Entity) { return true; }, damage);
				return damage;
			};
			const auto checkEpoch = [&] {
				const auto &seen = draw.Revisions.*Descriptor::RevisionMember;
				CHECK(seen.Writes == store.ComponentChangeVersion<Component>());
				CHECK(seen.Membership == store.ComponentMembershipVersion<Component>());
			};
			const auto first = collect();
			CHECK_FALSE(first.Full);
			CHECK_FALSE(first.Pose);
			checkEpoch();
			draw.SourcesReady = true;

			if constexpr (std::is_same_v<Component, scene::Rendered>) {
				REQUIRE(store.SetParent(part, workspace));
				REQUIRE(scene::SyncRendered(store) == 1);
			} else {
				store.Set(part, Component{});
			}
			REQUIRE(store.Has<Component>(part));
			const auto added = collect();
			// Whether the one that joined is drawn is asked of the journal later on.
			constexpr bool named = Descriptor::Change == ChangePolicy::ChangedRows;
			CHECK(added.Full == !named);
			constexpr bool below = Descriptor::Damage == DamageClass::Below;
			CHECK(added.Joined == (named && !below));
			CHECK(added.Inherited == below);
			checkEpoch();
			store.ClearChanges();
			const auto steadyAfterAdd = collect();
			CHECK_FALSE(steadyAfterAdd.Full);
			CHECK_FALSE(steadyAfterAdd.Pose);

			if constexpr (std::is_same_v<Component, scene::Rendered>) {
				// Rendered is derived by SyncRendered. Its mark is never authored or
				// written as a reported value change between presentation passes.
				REQUIRE(scene::SyncRendered(store) == 1);
				const auto steadyDerived = collect();
				CHECK_FALSE(steadyDerived.Full);
				CHECK_FALSE(steadyDerived.Pose);
				store.DestroyInstance(part);
			} else {
				store.Set(part, Component{});
				const auto changed = collect();
				CHECK_FALSE(changed.Full);
				CHECK(changed.Inherited == (Descriptor::Damage == DamageClass::Below));
				CHECK(changed.Pose == (Descriptor::Damage == DamageClass::Pose));
				CHECK(changed.Rows.size() == (Descriptor::Damage == DamageClass::Rows ? 1 : 0));
				checkEpoch();
				store.ClearChanges();
				const auto steadyAfterChange = collect();
				CHECK_FALSE(steadyAfterChange.Full);
				CHECK_FALSE(steadyAfterChange.Pose);
				CHECK_FALSE(steadyAfterChange.RowsWritten);
				store.Remove<Component>(part);
			}
			CHECK_FALSE(store.Has<Component>(part));
			const auto removed = collect();
			CHECK(removed.Full == !named);
			CHECK(removed.Joined == (named && !below));
			CHECK(removed.Inherited == below);
			checkEpoch();
			store.ClearChanges();
			const auto steadyAfterRemove = collect();
			CHECK_FALSE(steadyAfterRemove.Full);
			CHECK_FALSE(steadyAfterRemove.Pose);
		}
	}

	template <class Descriptor> void CheckChangedRowsReadOnly(Descriptor source, size_t index) {
		if constexpr (Descriptor::Change == ChangePolicy::ChangedRows) {
			using Component = typename Descriptor::ComponentType;
			for (const bool relevant : {true, false}) {
				DYNAMIC_SECTION("read-only source descriptor " << index << " relevant " << relevant) {
					ecs::Store store("presentation-source-read-only");
					const ecs::Entity written = store.Create();
					REQUIRE(written != ecs::NULL_ENTITY);
					store.Set(written, Component{});

					render::DrawList draw;
					render::PresentationSourceDamage baseline;
					source.Collect(store, draw, [](ecs::Entity) { return true; }, baseline);
					CHECK_FALSE(baseline.Full);
					CHECK_FALSE(baseline.Pose);
					draw.SourcesReady = true;
					store.ClearChanges();
					store.Set(written, Component{});
					const auto componentId = ecs::Components::Of<Component>();
					REQUIRE_FALSE(store.ComponentMutationEscaped(componentId));
					size_t visited = 0;
					render::PresentationSourceDamage damage;
					source.Collect(
						store,
						draw,
						[&](ecs::Entity entity) {
							++visited;
							CHECK(entity == written);
							return relevant;
						},
						damage
					);
					// Who stands below one that was written is looked for later on.
					CHECK(visited == (Descriptor::Damage == DamageClass::Below ? 0 : 1));
					CHECK_FALSE(damage.Full);
					CHECK(damage.Pose == (relevant && Descriptor::Damage == DamageClass::Pose));
					CHECK(
						damage.Rows.size() == (relevant && Descriptor::Damage == DamageClass::Rows ? 1 : 0)
					);
					CHECK_FALSE(store.ComponentMutationEscaped(componentId));
				}
			}
		}
	}

	template <class Descriptor> void SeedRevision(engine::ecs::Store &store, engine::render::DrawList &draw) {
		using Component = typename Descriptor::ComponentType;
		store.Observe<Component>();
		auto &revision = draw.Revisions.*Descriptor::RevisionMember;
		revision.Writes = store.ComponentChangeVersion<Component>();
		revision.Membership = store.ComponentMembershipVersion<Component>();
	}
}

TEST_CASE(
	"changed-row presentation sources inspect relevant and irrelevant writes without mutable escape",
	"[render][presentation][damage]"
) {
	engine::scene::RegisterSceneClasses();
	size_t index = 0;
	std::apply(
		[&](const auto &...source) { (CheckChangedRowsReadOnly(source, index++), ...); },
		engine::render::presentation_source_damage_detail::SOURCE_TABLE
	);
}

TEST_CASE(
	"every presentation source descriptor tracks membership writes and a steady second frame",
	"[render][presentation][damage]"
) {
	engine::scene::RegisterSceneClasses();
	size_t index = 0;
	std::apply(
		[&](const auto &...source) { (CheckSource(source, index++), ...); },
		engine::render::presentation_source_damage_detail::SOURCE_TABLE
	);
	CHECK(index == 19);
	constexpr auto revisions = std::apply(
		[](const auto &...source) {
			return std::array{std::remove_cvref_t<decltype(source)>::RevisionMember...};
		},
		engine::render::presentation_source_damage_detail::SOURCE_TABLE
	);
	for (size_t left = 0; left < revisions.size(); ++left)
		for (size_t right = left + 1; right < revisions.size(); ++right)
			CHECK(revisions[left] != revisions[right]);
}

TEST_CASE(
	"presentation damage uses the rebuilt drawable index until source membership changes",
	"[render][presentation][damage]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("presentation-source-index");
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity visible = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(visible != ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(visible, workspace));
	scene::SyncRendered(store);
	REQUIRE(store.Has<scene::Rendered>(visible));
	const ecs::Entity unparented = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(unparented != ecs::NULL_ENTITY);

	render::DrawList draw;
	draw.Instances.emplace_back();
	draw.Instances.back().Source = visible.Id;
	draw.Instances.back().Transparency = 1.0f;
	// The first look has everything built, and from then on it is known who joins.
	CHECK(render::CollectPresentationSourceDamage(store, draw, 0, 0, 0).Full);
	render::FinalizePresentationSourceRows(store, draw, true);
	CHECK(draw.Instances.empty());
	REQUIRE(draw.DrawableSourcesReady);
	REQUIRE(draw.DrawableSourceIds == std::vector<uint64_t>{visible.Id});

	std::apply(
		[&](const auto &...source) {
			(SeedRevision<std::remove_cvref_t<decltype(source)>>(store, draw), ...);
		},
		SOURCE_TABLE
	);
	draw.SourceEntityCount = render::PresentationSource::CountWorldDrawables(store);
	draw.SkeletonCount = store.CountMatching<scene::Skeleton>();
	draw.BoneCount = draw.SkeletonCount == 0 ? 0 : store.CountMatching<scene::Bone>();
	draw.SourcesReady = true;
	store.ClearChanges();

	store.Set<scene::Transform>(visible, scene::Transform{});
	const auto visiblePose = render::CollectPresentationSourceDamage(
		store, draw, draw.SourceEntityCount, draw.SkeletonCount, draw.BoneCount
	);
	CHECK(visiblePose.Pose);
	CHECK_FALSE(visiblePose.Full);
	store.ClearChanges();

	store.Set<scene::Transform>(unparented, scene::Transform{});
	const auto unrelatedPose = render::CollectPresentationSourceDamage(
		store, draw, draw.SourceEntityCount, draw.SkeletonCount, draw.BoneCount
	);
	CHECK_FALSE(unrelatedPose.Pose);
	CHECK_FALSE(unrelatedPose.Full);
	store.ClearChanges();

	const ecs::Entity added = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(added != ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(added, workspace));
	scene::SyncRendered(store);
	REQUIRE(store.Has<scene::Rendered>(added));
	const auto addition = render::CollectPresentationSourceDamage(
		store,
		draw,
		render::PresentationSource::CountWorldDrawables(store),
		draw.SkeletonCount,
		draw.BoneCount
	);
	CHECK_FALSE(addition.Full);
	CHECK(addition.Members == std::vector{added});
	CHECK(draw.DrawableSourcesReady);

	draw.Instances.clear();
	draw.Instances.resize(2);
	draw.Instances[0].Source = visible.Id;
	draw.Instances[1].Source = added.Id;
	render::FinalizePresentationSourceRows(store, draw, false);
	REQUIRE(draw.DrawableSourcesReady);
	std::vector<uint64_t> expectedSources{visible.Id, added.Id};
	std::sort(expectedSources.begin(), expectedSources.end());
	CHECK(draw.DrawableSourceIds == expectedSources);

	REQUIRE(store.SetParent(added, ecs::NULL_ENTITY));
	scene::SyncRendered(store);
	CHECK_FALSE(store.Has<scene::Rendered>(added));
	const auto removal = render::CollectPresentationSourceDamage(
		store,
		draw,
		render::PresentationSource::CountWorldDrawables(store),
		draw.SkeletonCount,
		draw.BoneCount
	);
	CHECK_FALSE(removal.Full);
	CHECK(removal.Members == std::vector{added});
	CHECK(draw.DrawableSourcesReady);
}
