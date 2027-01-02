// Which properties of a part reach the picture, and how much of the draw list each of them costs.
//
// Every writable property of the part classes is written once in one world. One that is not in the
// table below must not reach the draw list at all, so a property of physics needs no line here, and one
// that shows fails until it has one.

#include "presentation/PresentationSource.hpp"
#include "presentation/PresentationSourceDamage.hpp"
#include "presentation/PresentationSourceOrder.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Invariants.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.propertydamage")
TEST_DEPENDS("engine.render.presentationsourcedamage")

namespace {
	using namespace engine;

	enum class Cost {
		Nothing,
		// The places of all rows are read again.
		Pose,
		// The written row is made again.
		Row,
		// Every row is made again.
		Everything,
	};

	struct Costly {
		Cost Most;
		std::vector<std::string_view> Properties;
	};
	const Costly TABLE[] = {
		{Cost::Pose, {"CFrame", "Position", "Orientation"}},
		{Cost::Row,
		 {"Size",
		  "Shape",
		  "MeshId",
		  "Color",
		  "Transparency",
		  "CastShadow",
		  "RenderFeatureEnableMask",
		  "RenderFeatureDisableMask",
		  "AlphaCutoff",
		  "AlphaMode",
		  "SurfaceColor",
		  "EmissiveTint",
		  "EmissiveStrength",
		  "ResampleMode",
		  "MaterialTexture0",
		  "MaterialTexture1",
		  // Only an editor asks. It is a member of `Visual`, whose rows are drawn.
		  "Locked",
		  // The part joins the list or leaves it.
		  "Visible",
		  // Whatever stands below the part takes these over, so its rows are made again too.
		  "ComputeEffectNode",
		  "PostProcessEffectNode",
		  "LODHideDistance",
		  "Lod1Distance",
		  "Lod2Distance",
		  "Lod3Distance",
		  "Lod1MeshId",
		  "Lod2MeshId",
		  "Lod3MeshId",
		  "Lod1Ratio",
		  "Lod2Ratio",
		  "Lod3Ratio",
		  "LodTargetQuadArea",
		  "LodBillboardTexture",
		  "AutoLodEnabled",
		  "AutoLodStrategy",
		  "AutoLodLevels",
		  "AutoLod1Ratio",
		  "AutoLod2Ratio",
		  "AutoLod3Ratio",
		  "AutoLodTargetQuadArea",
		  "AutoLodImpostorDistance",
		  "AutoLod1MeshId",
		  "AutoLod2MeshId",
		  "AutoLod3MeshId",
		  "AutoLodBillboardTexture",
		  "CustomLodLevels",
		  "CustomLod1Ratio",
		  "CustomLod2Ratio",
		  "CustomLod3Ratio",
		  "CustomLodTargetQuadArea",
		  "CustomLod1MeshId",
		  "CustomLod2MeshId",
		  "CustomLod3MeshId",
		  "CustomLodBillboardTexture"}},
	};
}

TEST_CASE("a property reaches the draw list only when it shows", "[render][presentation][properties]") {
	scene::RegisterSceneClasses();
	ecs::Store store("property-damage");
	const ecs::Entity workspace = scene::InstallServices(store);
	// The first distance of a world has all of its rows made again, as nobody has kept which
	// part stands below which. This part has one from the start.
	const ecs::Entity hider = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(hider, workspace));
	store.Set(hider, scene::LODHider{40.0f});
	std::set<std::string_view> met;
	for (const char *kind : {"Part", "MeshPart"}) {
		const ecs::ClassId owner = ecs::Classes::Find(core::Name(kind));
		REQUIRE(owner.IsValid());
		for (const ecs::PropertyDescriptor &property : ecs::Classes::Describe(owner).Properties) {
			if (!property.Writable || property.Set == nullptr || property.Name == core::Name("Parent") ||
				property.Type == ecs::PropertyType::String)
				continue;
			INFO(kind << "." << property.Name.Text());
			const ecs::Entity part = store.CreateInstance(owner, "Part");
			REQUIRE(store.SetParent(part, workspace));
			scene::SyncRendered(store);

			render::DrawList draw;
			draw.Instances.emplace_back();
			draw.Instances.back().Source = part.Id;
			draw.Instances.emplace_back();
			draw.Instances.back().Source = hider.Id;
			render::FinalizePresentationSourceRows(store, draw, true);
			const auto collect = [&] {
				return render::CollectPresentationSourceDamage(
					store, draw, render::PresentationSource::CountWorldDrawables(store), 0, 0
				);
			};
			(void)collect();
			// The first look has everything built, which is done here.
			render::FinalizePresentationSourceRows(store, draw, true);
			(void)collect();
			store.ClearChanges();

			std::vector<std::byte> held(property.Size);
			if (property.Get(store, part, held.data()) && ecs::AnotherValue(property, held) &&
				property.Set(store, part, held.data())) {
				scene::SyncRendered(store);
				const render::PresentationSourceDamage damage = collect();
				const Cost cost = damage.Full										? Cost::Everything
								  : !damage.Rows.empty() || !damage.Members.empty() ? Cost::Row
								  : damage.Pose										? Cost::Pose
																					: Cost::Nothing;
				Cost wanted = Cost::Nothing;
				for (const Costly &row : TABLE)
					if (std::ranges::find(row.Properties, property.Name.Text()) != row.Properties.end()) {
						wanted = row.Most;
						met.insert(property.Name.Text());
					}
				CHECK(static_cast<int>(cost) == static_cast<int>(wanted));

				// The value it holds now, again.
				store.ClearChanges();
				REQUIRE(property.Get(store, part, held.data()));
				REQUIRE(property.Set(store, part, held.data()));
				const render::PresentationSourceDamage again = collect();
				CHECK_FALSE(again.Full);
				CHECK_FALSE(again.Joined);
				CHECK_FALSE(again.Pose);
				CHECK_FALSE(again.RowsWritten);
				CHECK_FALSE(again.Inherited);
				CHECK(again.Members.empty());
			}
			store.DestroyInstance(part);
			store.ClearChanges();
		}
	}
	for (const Costly &row : TABLE)
		for (const std::string_view name : row.Properties) {
			INFO(name);
			CHECK(met.contains(name));
		}
}
