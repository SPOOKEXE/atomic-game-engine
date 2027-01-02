// LOD policy on containers: which row reaches a drawable, and what a view does
// with the hide distance it inherited.

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/InheritedLod.hpp>
#include <engine/scene/lod/NearRows.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.scene.inherited-lod")
TEST_DEPENDS("engine.scene.part")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	template <class T> T Read(const Store &store, Entity instance, const char *property) {
		T value{};
		REQUIRE(store.GetProperty(instance, Name(property), &value, sizeof(T)));
		return value;
	}

	Entity Make(Store &store, const char *className, const char *name, Entity parent) {
		const Entity instance = store.CreateInstance(Classes::Find(Name(className)), name);
		REQUIRE(instance != NULL_ENTITY);
		if (parent != NULL_ENTITY) REQUIRE(store.SetParent(instance, parent));
		return instance;
	}

	DrawInstance RowAt(float x, float hideDistance) {
		DrawInstance row;
		row.Frame.Position = Vector3{x, 0.0f, 0.0f};
		row.LodHideDistance = hideDistance;
		return row;
	}
}

TEST_CASE("a container's LOD rows reach descendants until a nearer row overrides", "[scene][lod]") {
	Store store("inherited_lod");
	RegisterSceneClasses();
	const Entity model = Make(store, "Model", "Statues", NULL_ENTITY);
	const Entity folder = Make(store, "Folder", "Row", model);
	const Entity far = Make(store, "MeshPart", "Far", folder);
	const Entity near = Make(store, "MeshPart", "Near", folder);

	REQUIRE(Write(store, model, "AutoLodEnabled", true));
	REQUIRE(Write(store, model, "AutoLod1Ratio", 0.4f));
	REQUIRE(Write(store, model, "Lod1Distance", 10.0f));
	REQUIRE(Write(store, folder, "LODHideDistance", 300.0f));
	REQUIRE(Write(store, model, "AutoLodImpostorDistance", 900.0f));
	// The holder's own artifact names describe its mesh and must not leak down.
	store.GetMutable<LODAuto>(model)->Meshes[0] = Name("model-only.auto-lod");

	const InheritedLod inherited = ResolveInheritedLod(store, far);
	REQUIRE(inherited.Automatic);
	CHECK(inherited.Automatic->Ratios[0] == 0.4f);
	CHECK_FALSE(inherited.Automatic->Meshes[0].IsValid());
	REQUIRE(inherited.Settings == store.Get<LODSettings>(model));
	REQUIRE(inherited.Hider == store.Get<LODHider>(folder));
	REQUIRE(inherited.Impostor == store.Get<LODImpostor>(model));

	REQUIRE(Write(store, near, "AutoLod1Ratio", 0.2f));
	REQUIRE(Write(store, near, "LODHideDistance", 50.0f));
	const InheritedLod own = ResolveInheritedLod(store, near);
	REQUIRE(own.Automatic);
	CHECK(own.Automatic->Ratios[0] == 0.2f);
	CHECK(own.Hider == store.Get<LODHider>(near));
	REQUIRE(Write(store, near, "AutoLodImpostorDistance", -3.0f));
	CHECK(ResolveInheritedLod(store, near).Impostor == store.Get<LODImpostor>(near));
	CHECK(own.Settings == store.Get<LODSettings>(model));

	std::vector<std::pair<Entity, float>> visited;
	EachAutomaticLod(store, [&](Entity entity, const Visual &, const LODAuto &policy) {
		visited.emplace_back(entity, policy.Ratios[0]);
	});
	CHECK(visited.size() == 2);
	for (const auto &[entity, ratio] : visited) {
		CHECK(ratio == (entity == near ? 0.2f : 0.4f));
	}
}

TEST_CASE("a walk over many instances finds what asking for each alone finds", "[scene][lod]") {
	std::mt19937 random(5);
	// A world with one type of row, with two and with all.
	for (const uint32_t types : {1u, 2u, 5u, 10u, 15u}) {
		Store store("lod_walk");
		RegisterSceneClasses();
		std::vector<Entity> made;
		for (uint32_t at = 0; at < 900; at++) {
			// Mostly under one of the last, so that it is deep, and with many children each.
			const Entity parent = at % 40 == 0
									  ? NULL_ENTITY
									  : made[made.size() - 1 - random() % std::min<size_t>(made.size(), 12)];
			made.push_back(Make(store, at % 4 == 0 ? "Model" : "Part", "at", parent));
			const float distance = static_cast<float>(at + 1);
			if ((types & 1u) != 0 && random() % 9 == 0) {
				LODAuto automatic;
				automatic.Meshes[0] = Name("own-mesh");
				store.Set(made.back(), automatic);
			}
			if ((types & 2u) != 0 && random() % 9 == 0) store.Set(made.back(), LODSettings{distance});
			if ((types & 4u) != 0 && random() % 9 == 0) store.Set(made.back(), LODHider{distance});
			if ((types & 8u) != 0 && random() % 9 == 0) store.Set(made.back(), LODImpostor{distance});
		}
		InheritedLodWalk walk(store);
		size_t inherited = 0;
		for (int round = 0; round < 2; round++) {
			for (const Entity entity : made) {
				const InheritedLod alone = ResolveInheritedLod(store, entity), found = walk.Resolve(entity);
				REQUIRE(found.Settings == alone.Settings);
				REQUIRE(found.Hider == alone.Hider);
				REQUIRE(found.Impostor == alone.Impostor);
				REQUIRE(found.Automatic.has_value() == alone.Automatic.has_value());
				if (alone.Automatic) {
					REQUIRE(std::ranges::equal(found.Automatic->Meshes, alone.Automatic->Meshes));
					inherited += alone.Automatic->Meshes[0].IsValid() ? 0 : 1;
				}
			}
			std::ranges::shuffle(made, random);
		}
		CHECK((inherited > 100) == ((types & 1u) != 0));
	}
}

TEST_CASE("AutoLodEnabled and LODHideDistance own their row's presence", "[scene][lod]") {
	Store store("lod_presence");
	RegisterSceneClasses();
	const Entity folder = Make(store, "Folder", "Props", NULL_ENTITY);

	for (const char *className : {"Folder", "Model", "Part", "MeshPart"}) {
		for (const auto &property : Classes::Describe(Classes::Find(Name(className))).Properties) {
			if (property.Name == Name("AutoLodEnabled") || property.Name == Name("LODHideDistance")) {
				INFO(className << "." << property.Spelling);
				CHECK(property.PropertiesTag == Name("LOD"));
			}
		}
	}

	CHECK_FALSE(Read<bool>(store, folder, "AutoLodEnabled"));
	REQUIRE(Write(store, folder, "AutoLodEnabled", true));
	REQUIRE(store.Get<LODAuto>(folder) != nullptr);
	CHECK(Read<bool>(store, folder, "AutoLodEnabled"));
	REQUIRE(Write(store, folder, "AutoLodEnabled", false));
	CHECK(store.Get<LODAuto>(folder) == nullptr);

	REQUIRE(Write(store, folder, "LODHideDistance", 80.0f));
	REQUIRE(store.Get<LODHider>(folder) != nullptr);
	CHECK(Read<float>(store, folder, "LODHideDistance") == 80.0f);
	REQUIRE(Write(store, folder, "LODHideDistance", -5.0f));
	CHECK(store.Get<LODHider>(folder) == nullptr);

	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == 0.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", 400.0f));
	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == 400.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", -7.0f));
	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == -1.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", 0.0f));
	CHECK(store.Get<LODImpostor>(folder) == nullptr);
}

TEST_CASE("only automatic rows and rows with a distance end in an impostor", "[scene][lod]") {
	DrawInstance row;
	CHECK_FALSE(MayEndInImpostor(row));
	row.LodStrategyMode = LodStrategy::Decimated;
	CHECK(MayEndInImpostor(row));
	LODImpostor distance{-1.0f};
	ApplyDrawImpostor(row, &distance);
	CHECK_FALSE(MayEndInImpostor(row));
	row.LodStrategyMode = LodStrategy::Authored;
	ApplyDrawImpostor(row, nullptr);
	CHECK_FALSE(MayEndInImpostor(row));
	distance.Distance = 250.0f;
	ApplyDrawImpostor(row, &distance);
	CHECK(MayEndInImpostor(row));
}

TEST_CASE("HideByDistance drops rows past their distance from the view eye", "[scene][lod]") {
	const std::vector<DrawInstance> rows{
		RowAt(5.0f, 0.0f),
		RowAt(400.0f, 300.0f),
		RowAt(40.0f, 300.0f),
		RowAt(300.0f, 300.0f),
	};
	REQUIRE(AnyLodHider(rows));
	CHECK_FALSE(AnyLodHider(std::span(rows).first(1)));

	const std::vector<uint32_t> marked{1, 2};
	std::vector<DrawInstance> out;
	std::vector<uint32_t> retained;
	HideByDistance(rows, Vector3{}, out, marked, &retained);
	// The edge hides, as the LOD distance floors switch at their edge.
	REQUIRE(out.size() == 2);
	CHECK(out[0].Frame.Position.X == 5.0f);
	CHECK(out[1].Frame.Position.X == 40.0f);
	CHECK(retained == std::vector<uint32_t>{1});

	// Moving the eye is what moves the decision; the rows do not change.
	HideByDistance(rows, Vector3{400.0f, 0.0f, 0.0f}, out);
	REQUIRE(out.size() == 3);
	CHECK(out[1].Frame.Position.X == 400.0f);
}

TEST_CASE("kept near rows are the rows that hiding by distance leaves", "[scene][lod]") {
	std::mt19937 random(20261231);
	const auto coin = [&random](uint32_t sides) { return random() % sides; };
	uint32_t count = 400;
	// By what they are, whatever their places.
	const auto sorted = [](std::span<const DrawInstance> rows) {
		std::vector<DrawInstance> all(rows.begin(), rows.end());
		std::ranges::sort(all, {}, &DrawInstance::Source);
		return SignatureOf(all);
	};
	// Two lists that take turns, as a client writes each new one into another buffer.
	std::vector<DrawInstance> lists[2];
	uint64_t source = 1;
	const auto add = [&](std::vector<DrawInstance> &rows) {
		rows.push_back(RowAt(float(coin(1000)), rows.size() % 3 == 0 ? 0.0f : 100.0f + float(coin(400))));
		rows.back().Source = source++;
	};
	for (uint32_t row = 0; row < count; row++)
		add(lists[0]);
	lists[1] = lists[0];

	NearRows near;
	uint64_t promise = 100;
	Vector3 eye;
	std::vector<DrawInstance> expected, shadow;
	std::vector<uint32_t> marked, retained, carried;
	uint64_t last = 0;
	std::set<uint64_t> given;
	size_t kept = 0, followed = 0, crossed = 0, made = 0;
	for (int step = 0; step < 600; step++) {
		std::vector<DrawInstance> &rows = lists[step % 2];
		rows = lists[(step + 1) % 2];
		std::vector<uint32_t> written;
		const uint64_t from = promise;
		if (coin(2) == 0) {
			for (uint32_t turn = coin(6) + 1; turn > 0; turn--) {
				const uint32_t row = coin(count);
				written.push_back(row);
				rows[row].Tint.R += 0.125f;
				if (coin(20) == 0) rows[row].Frame.Position.X = float(coin(1000));
				if (coin(80) == 0) rows[row].LodHideDistance = coin(2) == 0 ? 0.0f : 250.0f;
			}
			// Some go, and the last ones stand in their places, or some come behind all.
			for (uint32_t turn = coin(4); turn > 0; turn--) {
				if (step % 6 < 3) {
					const uint32_t row = coin(uint32_t(rows.size()));
					rows[row] = rows.back();
					rows.pop_back();
					written.push_back(row);
				} else {
					written.push_back(uint32_t(rows.size()));
					add(rows);
				}
			}
			count = uint32_t(rows.size());
			promise++;
		}
		// An eye that rests, creeps or leaps.
		if (coin(3) == 0) eye.X += coin(8) == 0 ? 90.0f : 0.05f;
		const float scale = step < 400 ? 1.0f : 0.5f;
		const bool tells = coin(10) != 0;
		const uint64_t now =
			near.Read(rows, promise, eye, scale, tells ? from : 0, tells ? written : std::vector<uint32_t>{});

		marked.clear();
		for (uint32_t row = coin(9); row < count; row += 1 + coin(9))
			marked.push_back(row);
		HideByDistance(rows, eye, expected, marked, &retained, scale);
		near.Carry(marked, carried);
		REQUIRE(std::ranges::is_sorted(carried));
		REQUIRE(carried.size() == retained.size());
		std::vector<DrawInstance> left, right;
		for (size_t at = 0; at < carried.size(); at++) {
			left.push_back(near.Rows()[carried[at]]);
			right.push_back(expected[retained[at]]);
		}
		REQUIRE(sorted(left) == sorted(right));
		REQUIRE(near.Rows().size() == expected.size());
		REQUIRE(sorted(near.Rows()) == sorted(expected));

		// What the promises say is true of the rows: the same ones, or the same but for some.
		REQUIRE(now != 0);
		if (now == last) {
			kept++;
			REQUIRE(SignatureOf(shadow) == SignatureOf(near.Rows()));
		} else if (near.From() != 0) {
			followed++;
			REQUIRE(near.From() == last);
			REQUIRE(given.insert(now).second);
			REQUIRE(near.Had() == shadow.size());
			if (near.Replaced())
				crossed++;
			else
				for (const uint32_t row : near.Written())
					REQUIRE(shadow[row].Source == near.Rows()[row].Source);
			shadow.resize(near.Rows().size());
			for (const uint32_t row : near.Written())
				if (row < shadow.size()) shadow[row] = near.Rows()[row];
			REQUIRE(SignatureOf(shadow) == SignatureOf(near.Rows()));
		} else {
			made++;
			REQUIRE(given.insert(now).second);
		}
		shadow.assign(near.Rows().begin(), near.Rows().end());
		last = now;
	}
	CHECK(kept > 100);
	CHECK(followed > 250);
	CHECK(crossed > 100);
	CHECK(made > 20);

	// Without a promise nothing is kept, and none is given on.
	CHECK(near.Read(lists[0], 0, eye) == 0);
	CHECK(near.Read(lists[0], 0, eye) == 0);
	CHECK(near.From() == 0);
	near.Clear();
	CHECK(near.Rows().empty());
	CHECK(given.insert(near.Read(lists[0], 100, eye)).second);
}
