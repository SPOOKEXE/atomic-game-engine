#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>
#include <string>

TEST_SUITE_ID("engine.scene.portaltransfer")

using namespace engine::scene;
using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;

TEST_CASE(
	"portal body copy preserves the actual renamed rig and maps pose and both velocities",
	"[scene][portal-transfer]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "same display name", false, 12345);
	REQUIRE(SetPlayerLocale(source, player, "fr-CA"));
	const auto character = LoadCharacter(source, player);
	const Character rig = *source.Get<Character>(character);
	source.SetInstanceName(rig.Root, "custom root");
	source.SetInstanceName(rig.Humanoid, "custom steering");
	source.GetMutable<Humanoid>(rig.Humanoid)->Health = 37;
	source.GetMutable<Humanoid>(rig.Humanoid)->MoveDirection = {1, 0, 0};
	source.Set(rig.Root, Motion{{3, 4, 5}, {1, 2, 3}});
	source.Set(rig.Root, BodyIdentity{{0x1234, 0x5678}, 9});
	const CFrame before = source.Get<Transform>(rig.Root)->Frame;
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalBody(source, player, body, failure);
	INFO(failure);
	REQUIRE(captured);
	engine::core::ByteWriter writer;
	REQUIRE(WritePortalBody(writer, body));
	engine::core::ByteReader reader(writer.Bytes());
	PortalBodyCopy decoded;
	REQUIRE(ReadPortalBody(reader, decoded));
	REQUIRE(reader.AtEnd());
	const PortalTransform through{CFrame::LookAt({20, 30, 40}, {21, 30, 40}), {}, 2};
	REQUIRE(MapPortalBody(decoded, through, failure));
	PortalBodyArrival arrived;
	const bool admitted = AdmitPortalBody(destination, decoded, arrived, failure);
	INFO(failure);
	REQUIRE(admitted);
	REQUIRE(destination.InstanceNameOf(arrived.Root).Text() == "custom root");
	REQUIRE(destination.InstanceNameOf(arrived.Humanoid).Text() == "custom steering");
	REQUIRE(destination.Get<Humanoid>(arrived.Humanoid)->Health == 37);
	REQUIRE(destination.Get<Humanoid>(arrived.Humanoid)->RootPart == arrived.Root);
	REQUIRE(PlayerOf(destination, arrived.Character) == arrived.Player);
	REQUIRE(CharacterOf(destination, arrived.Player) == arrived.Character);
	// The destination's possession granted a fresh lease; none crossed.
	REQUIRE(DriverOf(destination, arrived.Humanoid) == DriverKind::Player);
	REQUIRE(NetworkOwnerOf(destination, arrived.Root) == arrived.Player);
	REQUIRE(
		(destination.Get<Transform>(arrived.Root)->Frame.Position - through.Place(before).Position)
			.Magnitude() < 1e-5f
	);
	REQUIRE((destination.Get<Motion>(arrived.Root)->Linear - through.Carry({3, 4, 5})).Magnitude() < 1e-5f);
	REQUIRE((destination.Get<Motion>(arrived.Root)->Angular - through.Rotate({1, 2, 3})).Magnitude() < 1e-5f);
	REQUIRE(destination.Get<PlayerIdentity>(arrived.Player)->UserId == 12345);
	REQUIRE(destination.Get<PlayerLocale>(arrived.Player)->LocaleId == "fr-CA");
	REQUIRE(destination.Get<BodyIdentity>(arrived.Root)->Key == BodyKey{0x1234, 0x5678});
	REQUIRE(destination.Get<BodyIdentity>(arrived.Root)->Generation == 9);
	REQUIRE(source.Get<Humanoid>(rig.Humanoid)->Health == 37);

	// A sender is untrusted: a locale that is not a canonical tag is no locale.
	source.Set(player, PlayerLocale{"../etc"});
	REQUIRE_FALSE(CapturePortalBody(source, player, body, failure));
	REQUIRE(failure.find("scene.PlayerLocale") != std::string::npos);

	for (size_t size = 0; size < writer.Size(); ++size) {
		engine::core::ByteReader truncated(writer.Bytes().first(size));
		PortalBodyCopy untouched;
		untouched.Player = "sentinel";
		REQUIRE_FALSE(ReadPortalBody(truncated, untouched));
		REQUIRE(untouched.Player == "sentinel");
	}
}

TEST_CASE(
	"portal body refuses unsupported or external rig state without touching the source",
	"[scene][portal-transfer]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source");
	InstallServices(source);
	const auto player = AddPlayer(source, "player");
	const auto model = LoadCharacter(source, player);
	const Character rig = *source.Get<Character>(model);
	PortalBodyCopy body;
	std::string failure;
	source.Set(rig.Root, Camera{});
	REQUIRE_FALSE(CapturePortalBody(source, player, body, failure));
	REQUIRE(failure.find("scene.Camera") != std::string::npos);
	REQUIRE(source.Alive(rig.Root));
	const engine::ecs::ComponentId retained[]{engine::ecs::Components::Assigned<Camera>()};
	REQUIRE(CapturePortalBody(source, player, body, failure, retained));
	REQUIRE(source.Has<Camera>(rig.Root));
	for (const auto &node : body.Nodes)
		for (const auto &component : node.Components)
			CHECK(component.Type != "scene.Camera");
	source.Remove<Camera>(rig.Root);
	source.GetMutable<Humanoid>(rig.Humanoid)->RootPart = WorkspaceOf(source);
	REQUIRE_FALSE(CapturePortalBody(source, player, body, failure));
	REQUIRE(failure.find("scene.Humanoid") != std::string::npos);
	REQUIRE(source.Alive(rig.Root));
}

TEST_CASE(
	"portal body rejects missing class state and inconsistent roles before admission",
	"[scene][portal-transfer]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "player");
	LoadCharacter(source, player);
	PortalBodyCopy original;
	std::string failure;
	REQUIRE(CapturePortalBody(source, player, original, failure));
	const auto reject = [&](const PortalBodyCopy &body) {
		PortalBodyArrival arrived;
		REQUIRE_FALSE(ValidatePortalBody(body, failure));
		REQUIRE_FALSE(AdmitPortalBody(destination, body, arrived, failure));
		REQUIRE(PlayerCount(destination) == 0);
	};
	{
		auto body = original;
		body.Root = body.Player;
		reject(body);
	}
	{
		auto body = original;
		for (auto &node : body.Nodes)
			if (node.Key == body.Humanoid) node.Components.clear();
		reject(body);
	}
	{
		auto body = original;
		for (auto &node : body.Nodes)
			if (node.Key == body.Character) {
				for (auto &component : node.Components)
					if (component.Type == "scene.Character") component.References[0] = body.Player;
			}
		reject(body);
	}
	{
		const auto names = engine::core::Name::Count();
		auto body = original;
		body.Nodes[0].Class = "rejected.portal.class.never.interned";
		reject(body);
		REQUIRE(engine::core::Name::Count() == names);
	}
}

TEST_CASE(
	"portal object copy preserves authored shape and subtree through a scaled seam",
	"[scene][portal-transfer][portal-object]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto object =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "cargo");
	source.SetParent(object, WorkspaceOf(source));
	source.Set(object, Transform{CFrame::LookAt({1, 2, 3}, {2, 2, 3})});
	source.Set(object, PreviousTransform{CFrame({1, 2, 30})});
	source.Set(object, Motion{{3, 4, 5}, {1, 2, 3}});
	source.Set(object, Simulated{});
	source.Set(
		object,
		AuthoredAffordance{engine::core::Name("cargo/carry"), AuthoredAffordanceKind::Interactable, true, {}}
	);
	Collider collider;
	collider.Shape = ShapeKind::Sphere;
	collider.Extent = {2, 0, 0};
	source.Set(object, collider);
	const auto child =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "contents");
	source.SetParent(child, object);
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalObject(source, object, body, failure);
	INFO(failure);
	REQUIRE(captured);
	REQUIRE(body.Kind == PortalBodyKind::Object);
	REQUIRE(body.Player.empty());
	const PortalTransform seam{CFrame::LookAt({20, 30, 40}, {21, 30, 40}), {}, 2};
	REQUIRE(MapPortalBody(body, seam, failure));
	engine::core::ByteWriter writer;
	REQUIRE(WritePortalBody(writer, body));
	engine::core::ByteReader reader(writer.Bytes());
	PortalBodyCopy decoded;
	REQUIRE(ReadPortalBody(reader, decoded));
	REQUIRE(reader.AtEnd());
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, decoded, arrival, failure));
	REQUIRE(arrival.Player == engine::ecs::NULL_ENTITY);
	REQUIRE(arrival.Humanoid == engine::ecs::NULL_ENTITY);
	REQUIRE(destination.InstanceNameOf(arrival.Root).Text() == "cargo");
	REQUIRE(destination.Get<Collider>(arrival.Root)->Shape == ShapeKind::Sphere);
	const auto *affordance = destination.Get<AuthoredAffordance>(arrival.Root);
	REQUIRE(affordance != nullptr);
	REQUIRE(affordance->Id.Text() == "cargo/carry");
	REQUIRE(affordance->Kind == AuthoredAffordanceKind::Interactable);
	REQUIRE(affordance->Enabled);
	REQUIRE(
		destination.Get<PreviousTransform>(arrival.Root)->Frame.Position ==
		destination.Get<Transform>(arrival.Root)->Frame.Position
	);
	REQUIRE(destination.Get<Collider>(arrival.Root)->Extent.X == Approx(4));
	REQUIRE((destination.Get<Motion>(arrival.Root)->Linear - seam.Carry({3, 4, 5})).Magnitude() < 1e-5f);
	REQUIRE((destination.Get<Motion>(arrival.Root)->Angular - seam.Rotate({1, 2, 3})).Magnitude() < 1e-5f);
	REQUIRE(
		(destination.Get<Transform>(arrival.Root)->Frame.Position - seam.Point({1, 2, 3})).Magnitude() < 1e-5f
	);
	int children = 0;
	destination.EachChild(arrival.Root, [&](engine::ecs::Entity entity) {
		REQUIRE(destination.InstanceNameOf(entity).Text() == "contents");
		++children;
	});
	REQUIRE(children == 1);
	REQUIRE(PlayerCount(destination) == 0);
}

TEST_CASE(
	"portal object rejects external ownership and independently moving child bodies",
	"[scene][portal-transfer][portal-object]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source");
	InstallServices(source);
	const auto object =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "cargo");
	source.Set(object, Motion{{1, 2, 3}, {}});
	source.Set(object, Simulated{});
	PortalBodyCopy body;
	std::string failure;
	SECTION("external player owner") {
		const auto player = AddPlayer(source, "owner");
		source.Set(object, NetworkOwner{player});
		REQUIRE_FALSE(CapturePortalObject(source, object, body, failure));
		REQUIRE(failure.find("scene.NetworkOwner") != std::string::npos);
	}
	SECTION("compound assembly requires explicit support") {
		const auto child =
			source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "second body");
		source.SetParent(child, object);
		source.Set(child, Motion{});
		REQUIRE_FALSE(CapturePortalObject(source, object, body, failure));
	}
	REQUIRE(source.Get<Motion>(object)->Linear == Vector3{1, 2, 3});
	REQUIRE(source.Has<Simulated>(object));
}

TEST_CASE(
	"portal rig retains owned text values without interning their contents", "[scene][portal-transfer]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "player");
	LoadCharacter(source, player);
	const auto text =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("StringValue")), "state");
	source.SetParent(text, player);
	const std::string value("owned\0value", 11);
	source.Set(text, TextContent{value});
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalBody(source, player, body, failure);
	INFO(failure);
	REQUIRE(captured);
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, body, arrival, failure));
	bool found = false;
	destination.EachChild(arrival.Player, [&](engine::ecs::Entity child) {
		if (const auto *content = destination.Get<TextContent>(child)) {
			REQUIRE(content->Value == value);
			found = true;
		}
	});
	REQUIRE(found);
}

TEST_CASE(
	"portal rig copies active animation state and owned external clip definitions",
	"[scene][portal-transfer][portal-animation]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "animated");
	const auto character = LoadCharacter(source, player);
	const auto rig = *source.Get<Character>(character);
	// The character's own R6 skeleton and animator, under a rig name of its own.
	Skeleton renamed = *source.Get<Skeleton>(rig.Root);
	renamed.Rig = engine::core::Name("transfer.rig");
	source.Set(rig.Root, renamed);
	const auto animator = AnimatorFor(source, rig.Root);
	REQUIRE(animator != engine::ecs::NULL_ENTITY);
	const auto clip =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Animation")), "shared clip");
	const auto buffer = source.CreateInstance(
		engine::ecs::Classes::Find(engine::core::Name("AnimationBuffer")), "shared buffer"
	);
	source.SetParent(clip, WorkspaceOf(source));
	source.SetParent(buffer, WorkspaceOf(source));
	AnimationBuffer content;
	content.Data = {std::byte{1}, std::byte{2}, std::byte{3}};
	content.Revision = 17;
	source.Set(buffer, content);
	source.Set(clip, AnimationClip{{}, engine::core::Name("transfer.rig"), buffer});
	const auto track =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("AnimationTrack")), "playing");
	source.SetParent(track, animator);
	AnimationTrack playing;
	playing.Clip = clip;
	playing.TimePosition = 2.25f;
	playing.Speed = .75f;
	playing.Weight = .4f;
	playing.WeightTarget = .8f;
	playing.FadeTime = .3f;
	playing.Priority = AnimationPriority::Action;
	playing.Playing = true;
	playing.Looped = true;
	source.Set(track, playing);
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalBody(source, player, body, failure);
	INFO(failure);
	REQUIRE(captured);
	REQUIRE(MapPortalBody(body, {CFrame({20, 30, 40}), {}, 2}, failure));
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, body, arrival, failure));
	const auto arrivedAnimator = AnimatorFor(destination, arrival.Root);
	REQUIRE(arrivedAnimator != engine::ecs::NULL_ENTITY);
	REQUIRE(RigFor(destination, arrivedAnimator) == arrival.Root);
	bool found = false;
	destination.EachDescendant(arrivedAnimator, [&](engine::ecs::Entity entity) {
		const auto *state = destination.Get<AnimationTrack>(entity);
		if (!state) return;
		CHECK(state->TimePosition == playing.TimePosition);
		CHECK(state->Speed == playing.Speed);
		CHECK(state->Weight == playing.Weight);
		CHECK(state->WeightTarget == playing.WeightTarget);
		CHECK(state->FadeTime == playing.FadeTime);
		CHECK(state->Priority == playing.Priority);
		CHECK(state->Playing);
		CHECK(state->Looped);
		const auto *definition = destination.Get<AnimationClip>(state->Clip);
		REQUIRE(definition != nullptr);
		REQUIRE(definition->Rig == engine::core::Name("transfer.rig"));
		const auto *copied = destination.Get<AnimationBuffer>(definition->Buffer);
		REQUIRE(copied != nullptr);
		CHECK(copied->Data == content.Data);
		CHECK(copied->Revision == 17);
		found = true;
	});
	REQUIRE(found);
	for (const auto type : {"scene.Animator", "scene.AnimationTrack", "scene.AnimationClip"}) {
		auto malformed = body;
		for (auto &node : malformed.Nodes)
			for (auto &component : node.Components)
				if (component.Type == type) component.References[0] = body.Player;
		CHECK_FALSE(ValidatePortalBody(malformed, failure));
	}
	const auto originalBody = body.Root;
	source.GetMutable<AnimationBuffer>(buffer)->Data.resize(MAXIMUM_PORTAL_ANIMATION_BYTES + 1);
	REQUIRE_FALSE(CapturePortalBody(source, player, body, failure));
	CHECK(body.Root == originalBody);
	source.GetMutable<AnimationBuffer>(buffer)->Data.resize(MAXIMUM_PORTAL_ANIMATION_BYTES);
	REQUIRE(CapturePortalBody(source, player, body, failure));
	engine::core::ByteWriter bounded;
	REQUIRE(WritePortalBody(bounded, body));
	engine::core::ByteReader boundedReader(bounded.Bytes());
	PortalBodyCopy decoded;
	REQUIRE(ReadPortalBody(boundedReader, decoded));
	REQUIRE(boundedReader.AtEnd());
	source.Set(buffer, content);
	source.DestroyInstance(player);
	source.DestroyInstance(character);
	REQUIRE(source.Alive(clip));
	REQUIRE(source.Alive(buffer));
	CHECK(source.Get<AnimationBuffer>(buffer)->Data == content.Data);
}

TEST_CASE(
	"portal rig retains an equipped tool and scales the grip with its limb",
	"[scene][portal-transfer][portal-animation]"
) {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "equipped");
	const auto character = LoadCharacter(source, player);
	const auto tool = source.CreateInstance(ToolClass(), "carried tool");
	source.Set(tool, Tool{CFrame({.2f, .3f, .4f})});
	const auto handle =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Handle");
	source.SetParent(handle, tool);
	REQUIRE(EquipTool(source, character, tool));
	const auto original = *source.Get<CharacterLimb>(handle);
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalBody(source, player, body, failure);
	INFO(failure);
	REQUIRE(captured);
	REQUIRE(MapPortalBody(body, {CFrame({10, 20, 30}), {}, 2}, failure));
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, body, arrival, failure));
	const auto equipped = EquippedTool(destination, arrival.Character);
	REQUIRE(equipped != engine::ecs::NULL_ENTITY);
	CHECK(destination.Get<Tool>(equipped)->Grip.Position == Vector3{.4f, .6f, .8f});
	const auto *limb = destination.Get<CharacterLimb>(ToolHandle(destination, equipped));
	REQUIRE(limb != nullptr);
	CHECK(limb->Root == arrival.Root);
	CHECK(limb->Offset.Position == original.Offset.Position * 2);
}

TEST_CASE("portal body carries authored attachment frames", "[scene][portal-transfer][accessory]") {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "player");
	const auto character = LoadCharacter(source, player);
	const auto root = source.Get<Character>(character)->Root;
	const auto attachment =
		source.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Attachment")));
	REQUIRE(source.SetParent(attachment, root));
	source.Set(attachment, Attachment{CFrame({1, 2, 3}), CFrame({99, 99, 99})});
	PortalBodyCopy body;
	std::string failure;
	const bool captured = CapturePortalBody(source, player, body, failure);
	INFO(failure);
	REQUIRE(captured);
	const PortalTransform through{CFrame({10, 20, 30}), {}, 2};
	REQUIRE(MapPortalBody(body, through, failure));
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, body, arrival, failure));
	const auto copied = destination.FindFirstChildWhichIsA(
		arrival.Root, engine::ecs::Classes::Find(engine::core::Name("Attachment"))
	);
	REQUIRE(copied != engine::ecs::NULL_ENTITY);
	REQUIRE(destination.Get<Attachment>(copied)->Frame.Position == Vector3(2, 4, 6));
	REQUIRE(
		destination.Get<Attachment>(copied)->WorldFrame.Position ==
		(destination.Get<Transform>(arrival.Root)->Frame * CFrame({2, 4, 6})).Position
	);
}

TEST_CASE("a portal body arrives with health inside its ceiling", "[scene][portal-transfer]") {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto player = AddPlayer(source, "overfull", false, 7);
	const Character rig = *source.Get<Character>(LoadCharacter(source, player));
	source.GetMutable<Humanoid>(rig.Humanoid)->Health = 500;
	PortalBodyCopy body;
	std::string failure;
	REQUIRE(CapturePortalBody(source, player, body, failure));
	engine::core::ByteWriter writer;
	REQUIRE(WritePortalBody(writer, body));
	engine::core::ByteReader reader(writer.Bytes());
	PortalBodyCopy decoded;
	REQUIRE(ReadPortalBody(reader, decoded));
	REQUIRE(MapPortalBody(decoded, PortalTransform{}, failure));
	PortalBodyArrival arrived;
	const bool admitted = AdmitPortalBody(destination, decoded, arrived, failure);
	INFO(failure);
	REQUIRE(admitted);
	CHECK(destination.Get<Humanoid>(arrived.Humanoid)->Health == 100);
}

namespace {
	// A game's own row, as a game would register it.
	struct PortalCoins {
		int32_t Coins = 0;
		float Heat = 0.0f;
	};
	bool CoolEnough(const void *value) {
		return static_cast<const PortalCoins *>(value)->Heat < 100.0f;
	}
}

TEST_CASE(
	"tags, attributes and a game's own rows cross with a body, and what may not is refused before it moves",
	"[scene][portal-transfer]"
) {
	using engine::core::Name;
	RegisterSceneClasses();
	static const engine::ecs::ComponentId coins =
		engine::ecs::Components::Register<PortalCoins>("test.PortalCoins");
	engine::ecs::Store source("source"), destination("destination"), full("full");
	for (engine::ecs::Store *store : {&source, &destination, &full})
		InstallServices(*store);
	const auto crate = source.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "crate");
	REQUIRE(source.SetParent(crate, WorkspaceOf(source)));
	REQUIRE(AddTag(source, crate, Name("Loot")));
	REQUIRE(AddTag(source, crate, Name("Heavy")));
	// The destination numbers its tags its own way.
	(void)RegisterTag(destination, Name("Other"));
	engine::ecs::AttributeValue owner;
	owner.Type = engine::ecs::PropertyType::String;
	owner.String = "ana";
	engine::ecs::AttributeValue count;
	count.Type = engine::ecs::PropertyType::Int32;
	count.Int32 = 3;
	REQUIRE(engine::ecs::SetAttribute(source, crate, Name("Owner"), owner));
	REQUIRE(engine::ecs::SetAttribute(source, crate, Name("Count"), count));
	source.Set(crate, PortalCoins{7, 20.0f});

	// A row nobody said may travel stops the copy.
	PortalBodyCopy body;
	std::string failure;
	REQUIRE_FALSE(CapturePortalObject(source, crate, body, failure));
	CHECK(failure.find("test.PortalCoins") != std::string::npos);
	static const bool registered = RegisterPortalComponent(coins, {CoolEnough});
	CHECK(registered);
	CHECK_FALSE(RegisterPortalComponent(coins));
	CHECK_FALSE(RegisterPortalComponent(engine::ecs::Components::Assigned<Transform>()));
	CHECK_FALSE(RegisterPortalComponent(engine::ecs::Components::Assigned<CellMember>()));

	const bool captured = CapturePortalObject(source, crate, body, failure);
	INFO(failure);
	REQUIRE(captured);
	engine::core::ByteWriter writer;
	REQUIRE(WritePortalBody(writer, body));
	engine::core::ByteReader reader(writer.Bytes());
	PortalBodyCopy decoded;
	REQUIRE(ReadPortalBody(reader, decoded));
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(destination, decoded, arrival, failure));
	CHECK(HasTag(destination, arrival.Root, Name("Loot")));
	CHECK(HasTag(destination, arrival.Root, Name("Heavy")));
	CHECK_FALSE(HasTag(destination, arrival.Root, Name("Other")));
	engine::ecs::AttributeValue read;
	REQUIRE(engine::ecs::GetAttribute(destination, arrival.Root, Name("Owner"), read));
	CHECK(read.String == "ana");
	REQUIRE(engine::ecs::GetAttribute(destination, arrival.Root, Name("Count"), read));
	CHECK(read.Int32 == 3);
	REQUIRE(destination.Get<PortalCoins>(arrival.Root) != nullptr);
	CHECK(destination.Get<PortalCoins>(arrival.Root)->Coins == 7);

	// A value the game refuses stops the copy too.
	source.Set(crate, PortalCoins{7, 500.0f});
	REQUIRE_FALSE(CapturePortalObject(source, crate, body, failure));
	CHECK(failure.find("test.PortalCoins") != std::string::npos);

	// A world with no room for another tag refuses the body and keeps none of it.
	const auto tagged = full.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "tagged");
	REQUIRE(full.SetParent(tagged, WorkspaceOf(full)));
	for (size_t tag = 0; tag < engine::scene::TagTable::MAXIMUM; tag++)
		REQUIRE(AddTag(full, tagged, Name("t" + std::to_string(tag))));
	CHECK_FALSE(AdmitPortalBody(full, decoded, arrival, failure));
	CHECK(full.FindFirstChild(WorkspaceOf(full), "crate") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("a moved body keeps the look of a Material that stays behind", "[scene][portal-transfer]") {
	RegisterSceneClasses();
	engine::ecs::Store source("source"), destination("destination");
	InstallServices(source);
	InstallServices(destination);
	const auto storageOf = [](engine::ecs::Store &store) {
		return ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("ReplicatedStorage")));
	};
	const auto brick = source.CreateInstance(MaterialClass(), "Brick");
	source.GetMutable<MaterialRef>(brick)->ColourMap = engine::core::Name("brick");
	source.GetMutable<MaterialRef>(brick)->Thickness = 4.0f;
	source.SetParent(brick, storageOf(source));
	const auto crate = [&](const char *name) {
		const auto part = source.CreateInstance(PartClass(), name);
		source.SetParent(part, WorkspaceOf(source));
		const auto lid = source.CreateInstance(PartClass(), "Lid");
		source.SetParent(lid, part);
		source.Remove<Motion>(lid);
		source.Remove<Simulated>(lid);
		source.Set(part, MaterialBinding{brick});
		source.Set(lid, MaterialBinding{brick});
		return part;
	};
	const auto move = [](engine::ecs::Store &from, engine::ecs::Entity part, engine::ecs::Store &to) {
		PortalBodyCopy body, decoded;
		PortalBodyArrival arrived;
		std::string failure;
		const bool captured = CapturePortalObject(from, part, body, failure);
		INFO(failure);
		REQUIRE(captured);
		engine::core::ByteWriter writer;
		REQUIRE(WritePortalBody(writer, body));
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(ReadPortalBody(reader, decoded));
		const bool admitted = AdmitPortalBody(to, decoded, arrived, failure);
		INFO(failure);
		REQUIRE(admitted);
		return arrived.Root;
	};
	const auto first = move(source, crate("First"), destination);
	const auto worn = MaterialOf(destination, first);
	REQUIRE(worn != engine::ecs::NULL_ENTITY);
	CHECK(destination.ParentOf(worn) == storageOf(destination));
	CHECK(MaterialOf(destination, destination.FindFirstChild(first, "Lid")) == worn);
	CHECK(ResolvedAppearance(destination, first).ColourMap == engine::core::Name("brick"));
	CHECK(ResolvedAppearance(destination, first).Thickness == 4.0f);

	// The next one wears the same, and going home finds the original.
	const auto second = move(source, crate("Second"), destination);
	CHECK(MaterialOf(destination, second) == worn);
	CHECK(destination.CountMatching<MaterialRef>() == 1);
	CHECK(MaterialOf(source, move(destination, second, source)) == brick);
	CHECK(source.CountMatching<MaterialRef>() == 1);

	// One that has since been changed here is another Material.
	destination.GetMutable<MaterialRef>(worn)->ColourMap = engine::core::Name("tile");
	const auto third = move(source, crate("Third"), destination);
	CHECK(MaterialOf(destination, third) != worn);
	CHECK(ResolvedAppearance(destination, third).ColourMap == engine::core::Name("brick"));
	CHECK(destination.CountMatching<MaterialRef>() == 2);

	// A Fur arrives as a Fur.
	const auto soft = crate("Soft");
	const auto coat = source.CreateInstance(FurClass(), "Brick");
	source.SetParent(coat, storageOf(source));
	source.Set(soft, MaterialBinding{coat});
	source.Set(source.FindFirstChild(soft, "Lid"), MaterialBinding{coat});
	const auto furred = MaterialOf(destination, move(source, soft, destination));
	CHECK(destination.IsA(furred, FurClass()));
	CHECK(destination.CountMatching<MaterialRef>() == 3);
	destination.DestroyInstance(furred);

	// A binding to a Material that has gone crosses as none, and one held by the
	// body itself moves with it.
	const auto own = crate("Own");
	const auto gone = source.CreateInstance(MaterialClass(), "Gone");
	source.Set(source.FindFirstChild(own, "Lid"), MaterialBinding{gone});
	source.DestroyInstance(gone);
	const auto held = source.CreateInstance(MaterialClass(), "Held");
	source.SetParent(held, own);
	source.Set(own, MaterialBinding{held});
	const auto fourth = move(source, own, destination);
	CHECK(destination.ParentOf(MaterialOf(destination, fourth)) == fourth);
	CHECK(MaterialOf(destination, destination.FindFirstChild(fourth, "Lid")) == engine::ecs::NULL_ENTITY);
}
