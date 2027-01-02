#include "../streaming/Births.hpp"
#include "CharacterDressing.hpp"
#include "IntentLease.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Color3;
		using core::Vector3;

		// One joint of the R6 rig: its parent's palette slot and where its pivot
		// sits in the parent joint's frame. Slots follow `R6_BONE_NAMES`.
		struct BoneDesc {
			uint16_t Parent;
			Vector3 Rest;
		};

		// Root at the root part's centre, the torso joint at the torso's centre,
		// then the neck, shoulders and hips at the faces the R6 limbs meet.
		// In the root's frame: neck (0, 1.5), shoulders (+-1, 1), hips (+-0.5, -0.5).
		constexpr std::array<BoneDesc, 7> BONES{{
			{NO_JOINT, {0.0f, 0.0f, 0.0f}},
			{0, {0.0f, 0.5f, 0.0f}},
			{1, {0.0f, 1.0f, 0.0f}},
			{1, {-1.0f, 0.5f, 0.0f}},
			{1, {1.0f, 0.5f, 0.0f}},
			{1, {-0.5f, -1.0f, 0.0f}},
			{1, {0.5f, -1.0f, 0.0f}},
		}};
		static_assert(BONES.size() == std::size(R6_BONE_NAMES));

		// One limb of the rig: what it is called, how big it is, which bone it
		// follows, where it sits in that bone's frame, and which of the three
		// colours it takes.
		//
		// **A table rather than six blocks of code**, because every number here
		// has to add up to `CHARACTER_HEIGHT` and a reader has to be able to
		// check that by looking. Each offset plus its bone's pivot is the limb's
		// centre in the root's frame, given in the trailing comment.
		enum class Palette : uint8_t { Skin, Shirt, Trousers };

		struct LimbDesc {
			std::string_view Name;
			Vector3 Size;
			uint16_t Bone;
			Vector3 Offset;
			Palette Colour;
		};

		// Feet at -2.5, head crown at +2.5. Legs 2 tall, torso 2, head 1.
		constexpr std::array<LimbDesc, 6> LIMBS{{
			{"Head", {1.5f, 1.0f, 1.5f}, 2, {0.0f, 0.5f, 0.0f}, Palette::Skin},			  // (0, 2)
			{"Torso", {2.0f, 2.0f, 1.0f}, 1, {0.0f, 0.0f, 0.0f}, Palette::Shirt},		  // (0, 0.5)
			{"Left Arm", {1.0f, 2.0f, 1.0f}, 3, {-0.5f, -0.5f, 0.0f}, Palette::Skin},	  // (-1.5, 0.5)
			{RIGHT_ARM_NAME, {1.0f, 2.0f, 1.0f}, 4, {0.5f, -0.5f, 0.0f}, Palette::Skin},  // (1.5, 0.5)
			{"Left Leg", {1.0f, 2.0f, 1.0f}, 5, {0.0f, -1.0f, 0.0f}, Palette::Trousers},  // (-0.5, -1.5)
			{"Right Leg", {1.0f, 2.0f, 1.0f}, 6, {0.0f, -1.0f, 0.0f}, Palette::Trousers}, // (0.5, -1.5)
		}};

		// Where a hand holds things: the bottom face of an arm, in the arm's frame.
		constexpr Vector3 GRIP_OFFSET{0.0f, -1.0f, 0.0f};

		// Gives `root` the R6 skeleton and returns its bones in palette order.
		std::array<ecs::Entity, BONES.size()> BuildSkeleton(ecs::Store &store, ecs::Entity root) {
			std::array<ecs::Entity, BONES.size()> bones{};
			std::array<CFrame, BONES.size()> rested{};
			for (uint16_t slot = 0; slot < BONES.size(); ++slot) {
				const BoneDesc &joint = BONES[slot];
				const bool top = joint.Parent == NO_JOINT;
				rested[slot] = (top ? CFrame() : rested[joint.Parent]) * CFrame(joint.Rest);
				bones[slot] = store.CreateInstance(BoneClass(), R6_BONE_NAMES[slot]);
				store.SetParent(bones[slot], top ? root : bones[joint.Parent]);
				Bone bone;
				bone.Rest = CFrame(joint.Rest);
				bone.InverseBind = rested[slot].Inverse();
				bone.Joint = slot;
				bone.ParentJoint = joint.Parent;
				store.Set(bones[slot], bone);
			}
			Skeleton skeleton;
			skeleton.Rig = core::Name(R6_RIG_NAME);
			skeleton.JointCount = static_cast<uint16_t>(BONES.size());
			store.Set(root, skeleton);
			return bones;
		}

		Color3 ColourOf(const CharacterDesc &desc, Palette which) {
			switch (which) {
			case Palette::Skin:
				return desc.SkinColour;
			case Palette::Shirt:
				return desc.TorsoColour;
			case Palette::Trousers:
				return desc.LegColour;
			}
			return desc.SkinColour;
		}

		// Takes a limb out of the broad phase entirely.
		//
		// **Both masks cleared, rather than `Collider::Trigger`.** A trigger is
		// still a pair the solver considers and still produces an event per
		// frame per limb per contact - five limbs standing inside their own root
		// would report thirty overlaps a tick that nothing reads. An empty layer
		// is never a candidate, which is the ECS-native form of the same wish.
		void MakeIntangible(ecs::Store &store, ecs::Entity part) {
			Collider *collider = store.GetMutableImmediate<Collider>(part);
			if (collider == nullptr) {
				return;
			}
			collider->Layer = spatial::LayerMask::None();
			collider->Mask = spatial::LayerMask::None();
		}

		// Finds the humanoid steering a model and the part physics moves for it.
		//
		// **Both arrangements this engine allows, resolved in one place.** A
		// character rig puts the humanoid beside the parts and names one of them;
		// a scripted NPC puts the humanoid on the part itself. The character
		// step branches on `Humanoid::RootPart` for exactly this, and the whole
		// point of resolving it here is that they never have
		// to guess again - `BindRig` writes the field back.
		bool
		ResolveRig(const ecs::Store &store, ecs::Entity model, ecs::Entity &root, ecs::Entity &humanoid) {
			humanoid = store.Has<Humanoid>(model)
						   ? model
						   : store.FindFirstChildWhichIsA(model, HumanoidClass(), true);

			const Humanoid *steering = humanoid == ecs::NULL_ENTITY ? nullptr : store.Get<Humanoid>(humanoid);
			if (steering == nullptr) {
				return false;
			}

			// **The humanoid's own answer first**, so a rig that already knows
			// its body keeps it - a model with two parts one of which happens to
			// be called `HumanoidRootPart` should not overrule the field.
			root = steering->RootPart;
			if (root == ecs::NULL_ENTITY || !store.Alive(root)) {
				root = store.FindFirstChild(model, "HumanoidRootPart", true);
			}

			// **The model itself is the last resort and a legitimate one.** A
			// scripted character is often one part with a humanoid on it, and
			// refusing that would make the simple case the unsupported one.
			if (root == ecs::NULL_ENTITY && store.Has<Transform>(model)) {
				root = model;
			}

			return root != ecs::NULL_ENTITY;
		}

		// Resolves a model's rig and writes it back: the `Character` row, the
		// humanoid's `RootPart`, and on the authority the root's body identity.
		// A humanoid that *is* the body keeps a null `RootPart` - that is how
		// the character step spells "the row itself".
		bool BindRig(ecs::Store &store, ecs::Entity model) {
			ecs::Entity root = ecs::NULL_ENTITY;
			ecs::Entity humanoid = ecs::NULL_ENTITY;
			if (!store.Alive(model) || !ResolveRig(store, model, root, humanoid)) {
				return false;
			}
			if (!store.AdoptOnly()) {
				BodyIdentity identity;
				if (!EnsureBodyIdentity(store, root, identity)) return false;
			}
			if (Humanoid *steering = store.GetMutableImmediate<Humanoid>(humanoid); steering != nullptr) {
				steering->RootPart = root == humanoid ? ecs::NULL_ENTITY : root;
			}
			const Character *held = store.Get<Character>(model);
			if (held == nullptr || held->Root != root || held->Humanoid != humanoid) {
				store.Set(model, Character{root, humanoid});
			}
			return true;
		}

		// Where `model` sits in a roster, or `MAXIMUM_ROSTER_CHARACTERS`.
		uint32_t RosterIndex(const PlayerCharacters &held, ecs::Entity model) {
			for (uint32_t index = 0; index < held.Count && index < MAXIMUM_ROSTER_CHARACTERS; index++) {
				if (held.Roster[index] == model) return index;
			}
			return MAXIMUM_ROSTER_CHARACTERS;
		}

		bool IsLivePlayer(const ecs::Store &store, ecs::Entity player) {
			return store.Alive(player) && store.IsA(player, PlayerClass());
		}

		// Writes down that a player's possession or roster changed.
		//
		// **One place, because the roster functions are the one door.** Every
		// path that adds, removes or possesses a character goes through them, so
		// recording here is recording once.
		//
		void AppendChange(CharacterChanges &changes, const CharacterChange &change) {
			changes.Log.push_back(change);
			changes.NextSequence++;
			if (changes.Log.size() > CharacterChanges::MAXIMUM_LOG) changes.Log.erase(changes.Log.begin());
		}

		void RecordCharacterChange(
			ecs::Store &store, ecs::Entity player, ecs::Entity model, CharacterChangeKind kind
		) {
			CharacterChanges changes;
			if (const CharacterChanges *held = store.Resource<CharacterChanges>()) {
				changes = *held;
			}
			AppendChange(changes, {player, model, kind, {}});
			store.SetResource(changes);
		}

		// Compares every player's adopted row with what the last read saw, logs
		// the differences and returns whether `changes` moved.
		//
		// A character whose model has not arrived yet, or has gone, counts as
		// none, so the arrival is reported on the tick a handler can read it.
		bool NoteAdoptedCharacters(ecs::Store &store, CharacterChanges &changes) {
			bool moved = std::erase_if(changes.Known, [&](const CharacterChanges::Seen &seen) {
							 return !store.Alive(seen.Player);
						 }) > 0;
			store.Each<const PlayerCharacters>([&](ecs::Entity player, const PlayerCharacters &row) {
				PlayerCharacters held = row;
				if (held.Active != ecs::NULL_ENTITY &&
					(!store.Alive(held.Active) || world::IsArriving(store, held.Active)))
					held.Active = ecs::NULL_ENTITY;

				const auto seen = std::ranges::find(changes.Known, player, &CharacterChanges::Seen::Player);
				if (seen == changes.Known.end()) {
					changes.Known.push_back({player, held});
					moved = true;
					return;
				}
				const PlayerCharacters before = seen->Held;
				const bool roster =
					before.Count != held.Count || !std::ranges::equal(before.Roster, held.Roster);
				if (!roster && before.Active == held.Active) return;

				seen->Held = held;
				moved = true;
				if (roster) AppendChange(changes, {player, held.Active, CharacterChangeKind::Roster, {}});
				if (before.Active == held.Active) return;
				// A destroyed body already fired from the store's removal hook.
				if (before.Active != ecs::NULL_ENTITY && store.Alive(before.Active)) {
					AppendChange(changes, {player, before.Active, CharacterChangeKind::Removing, {}});
				}
				if (held.Active != ecs::NULL_ENTITY) {
					AppendChange(changes, {player, held.Active, CharacterChangeKind::Added, {}});
				}
			});
			return moved;
		}

		// How many ticks a delay in seconds is.
		//
		// **`DebrisQueue`'s conversion, and it is the same one for the same
		// reason**: a deadline computed once from the fixed tick delta lands on
		// the same tick on a fast machine and a slow one, where a float
		// accumulated per tick drifts. At least one, so a respawn is never
		// instant in a way a script cannot see.
		uint64_t TicksFor(float seconds, float delta) {
			if (seconds <= 0.0f || delta <= 0.0f) {
				return 1;
			}
			const double ticks = std::ceil(static_cast<double>(seconds) / static_cast<double>(delta));
			return ticks < 1.0 ? 1 : static_cast<uint64_t>(ticks);
		}

		// Whether one instance is somewhere a character may be put.
		//
		// **Two answers, and the second is a bridge rather than a fallback.**
		// `SpawnLocation` is a class from v0.15 and was a *name* before it - the
		// deliberate stop `Characters.hpp` recorded - so every scene already
		// written builds its pad as a `Part` called `SpawnLocation` and must
		// keep working with nothing edited. A part still wearing the name is
		// read as a spawn with the class's defaults, which are neutral and
		// enabled.
		//
		// **Not the shape `scene/AGENTS.md` refuses.** That rule is about
		// *fixtures* - a service found by name is one a script can rename out of
		// existence - and a spawn pad is content an author names on purpose.
		// Here the name is a documented second door into one class, not a lookup
		// somebody forgot to convert.
		bool IsSpawn(const ecs::Store &store, ecs::Entity instance) {
			static const core::Name legacy("SpawnLocation");
			return store.IsA(instance, SpawnLocationClass()) || store.InstanceNameOf(instance) == legacy;
		}

		// Takes `player`'s lease off a body they no longer possess.
		//
		// Revoking writes neutral intent, so a character released mid-stride
		// stops rather than walking on with the last direction its player held.
		// The committed `MoveDirection` is zeroed too, so the body reads as
		// stopped before the next step runs.
		void StopCharacter(ecs::Store &store, ecs::Entity model, ecs::Entity player) {
			const Character *rig = model == ecs::NULL_ENTITY ? nullptr : store.Get<Character>(model);
			if (rig == nullptr) {
				return;
			}

			RevokePlayerDriver(store, rig->Humanoid, player);
			if (Humanoid *humanoid = store.GetMutableImmediate<Humanoid>(rig->Humanoid);
				humanoid != nullptr) {
				humanoid->MoveDirection = Vector3{};
			}
		}

		// The preset `LoadCharacter` dresses a player's body in:
		// `StarterPlayer.CharacterOutfit`, or `Default` when that names nothing.
		const OutfitPreset &StarterOutfit(const ecs::Store &store) {
			const ecs::Entity starterPlayer =
				ServiceOf(store, ecs::Classes::Find(core::Name("StarterPlayer")));
			const CharacterOutfit *chosen = store.Get<CharacterOutfit>(starterPlayer);
			if (chosen != nullptr && chosen->Preset.IsValid()) {
				if (const OutfitPreset *preset = FindOutfit(chosen->Preset.Text())) return *preset;
				ENGINE_WARN_EVERY(
					5.0,
					"StarterPlayer.CharacterOutfit names no preset '{}'; using Default",
					chosen->Preset.Text()
				);
			}
			return *FindOutfit(DEFAULT_OUTFIT);
		}

		// Whether the body a player is standing in has run out of life.
		//
		// **A model with no `Humanoid` row is alive**, which is the only reading
		// that does not invent a policy: `SetPlayerCharacter` refuses a model
		// with no humanoid in it, so the case left here is a rig whose humanoid
		// was destroyed under it - and `LinkPlayerCharacters` releases that
		// player on the same tick. Calling it dead would respawn somebody the
		// other pass is about to release anyway, a respawn earlier.
		bool CharacterIsDead(const ecs::Store &store, ecs::Entity model) {
			const Character *rig = model == ecs::NULL_ENTITY ? nullptr : store.Get<Character>(model);
			if (rig == nullptr) {
				return false;
			}

			const Humanoid *humanoid = store.Get<Humanoid>(rig->Humanoid);
			return humanoid != nullptr && IsDead(*humanoid);
		}
	}

	bool TakeDamage(ecs::Store &store, ecs::Entity humanoid, float amount) {
		// **Refused in a replica, and this is the authority decision written
		// where it can be enforced.** A client holds a copy of every
		// `scene.Humanoid` in the world, so a client allowed to subtract from one
		// is a client deciding who died - and the value it wrote would survive
		// exactly until the next delta, which presents as "my damage works
		// sometimes" rather than as a refusal. `ecs::Store::SetProperty` makes
		// the same refusal for the script door and says the same thing; this is
		// one rule with two doors, not two rules.
		if (store.AdoptOnly()) {
			return false;
		}

		Humanoid *steering = store.GetMutableImmediate<Humanoid>(humanoid);
		if (steering == nullptr) {
			return false;
		}

		// **Already dead takes nothing, which is what makes a death happen
		// once.** Two hits landing in one tick otherwise each read zero as a
		// fresh death, and anything hanging off the transition - a kill counter,
		// a `GetPropertyChangedSignal("Health")` handler - would run twice for
		// one body.
		if (IsDead(*steering) || !(amount > 0.0f)) {
			return false;
		}

		steering->Health -= amount;
		ClampHealth(*steering);
		if (!IsDead(*steering)) {
			return false;
		}

		// **The committed walk goes with the life.** The default state policy
		// holds a dead humanoid still, so this changes no motion - what it
		// stops is a corpse replicating a `MoveDirection` its owner was
		// holding, which is a body that looks like it is still trying to walk.
		steering->MoveDirection = Vector3{};
		ConsumeJump(store, humanoid);
		return true;
	}

	ecs::Entity MakeCharacter(ecs::Store &store, const CharacterDesc &desc) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		// Checked before anything is built, so a misspelt preset makes nothing.
		const OutfitPreset *outfit = desc.Outfit.empty() ? nullptr : FindOutfit(desc.Outfit);
		if (!desc.Outfit.empty() && outfit == nullptr) {
			return ecs::NULL_ENTITY;
		}

		// **`Frame` is the feet and the root is the centre.** The conversion
		// happens here and nowhere else - `CharacterDesc::Frame` says why the
		// argument is the feet, and a second place that added half a height is
		// the place the two would disagree.
		CFrame feet = desc.Frame;
		// On a round body it stands along the up of its place, however the pad lies.
		if (const WorldGravity world = WorldGravityOf(store); world.Round())
			feet = StoodUpright(feet, world.UpAt(feet.Position));
		const CFrame centre = feet * CFrame(Vector3{0.0f, CHARACTER_HEIGHT * 0.5f, 0.0f});

		const ecs::Entity model = store.CreateInstance(ModelClass(), desc.Name);
		if (model == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}
		store.SetParent(model, workspace);
		store.Set(model, Transform{centre});

		// The whole character as one upright capsule. The part's `Size` is the
		// capsule's bounds, for selection and Studio handles; `Collider::Extent`
		// is the capsule itself (radius in X, half segment in Y), which every
		// reader derives the feet and head from. Kinematic: the bound
		// controller's step moves it (`CharacterRoot`), and the solver sees a
		// body that pushes and is not pushed.
		PartDesc rootDesc;
		rootDesc.Frame = centre;
		rootDesc.Size = Vector3{2.0f * R6_CAPSULE_RADIUS, CHARACTER_HEIGHT, 2.0f * R6_CAPSULE_RADIUS};
		rootDesc.Shape = ShapeKind::Capsule;
		rootDesc.Simulated = true;

		const ecs::Entity root = MakePart(store, rootDesc);
		BodyIdentity identity;
		if (root == ecs::NULL_ENTITY || !EnsureBodyIdentity(store, root, identity)) {
			if (root != ecs::NULL_ENTITY) store.DestroyInstance(root);
			store.DestroyInstance(model);
			return ecs::NULL_ENTITY;
		}
		if (Collider *collider = store.GetMutableImmediate<Collider>(root)) {
			collider->Extent = Vector3{R6_CAPSULE_RADIUS, R6_CAPSULE_HALF_SEGMENT, R6_CAPSULE_RADIUS};
		}
		if (RigidBody *body = store.GetMutableImmediate<RigidBody>(root)) {
			body->Kind = BodyKind::Kinematic;
		}
		store.Set(root, CharacterRoot{});
		store.SetInstanceName(root, "HumanoidRootPart");
		store.SetParent(root, model);

		// **Invisible, because the six visible parts are the character.** A
		// seventh box the size of all of them would be a coffin around it.
		if (Visual *visual = store.GetMutableImmediate<Visual>(root)) {
			visual->Visible = false;
		}

		const std::array<ecs::Entity, BONES.size()> bones = BuildSkeleton(store, root);

		for (const LimbDesc &limb : LIMBS) {
			const CharacterLimb row{root, bones[limb.Bone], CFrame(limb.Offset), 0};
			PartDesc part;
			part.Frame = centre * CharacterLimbFrame(store, row);
			part.Size = limb.Size;

			// **Not simulated, so they carry no `Motion`.** They are placed by
			// `PoseCharacters` and integrating them would be the solver fighting
			// that pass every tick.
			//
			// `PartDesc::Simulated` already defaults false, so this assignment
			// is redundant and kept anyway: the reason is worth having at the
			// site, and a limb that silently became dynamic because a default
			// moved is a character that falls apart.
			part.Simulated = false;

			const ecs::Entity entity = MakePart(store, part);
			store.SetInstanceName(entity, limb.Name);
			store.SetParent(entity, model);

			if (Visual *visual = store.GetMutableImmediate<Visual>(entity)) {
				visual->Tint = ColourOf(desc, limb.Colour);
			}

			MakeIntangible(store, entity);
			store.Set(entity, row);

			const bool left = limb.Name == "Left Arm";
			if (left || limb.Name == RIGHT_ARM_NAME) {
				const ecs::Entity grip =
					store.CreateInstance(AttachmentClass(), left ? LEFT_GRIP_NAME : RIGHT_GRIP_NAME);
				store.SetParent(grip, entity);
				store.Set(grip, Attachment{CFrame(GRIP_OFFSET), {}});
			}
		}

		// The model follows the root like everything else does - see
		// `CharacterLimb` for why it is a row here rather than a case in the
		// pass.
		store.Set(model, CharacterLimb{root, ecs::NULL_ENTITY, CFrame(), 0});

		// **A sibling of the parts, which is Roblox's arrangement and the one
		// `Part.cpp` registered the class for.** A humanoid on the root part
		// would make `character.Humanoid` a lie.
		const ecs::Entity humanoid = store.CreateInstance(HumanoidClass(), "Humanoid");
		store.SetParent(humanoid, model);

		Humanoid steering;

		// **What makes the humanoid steer a part it is not on.** `Humanoid::
		// RootPart` carries the argument; without it the character step would
		// look for a collider on the humanoid instance, which has no place in
		// the world at all.
		steering.RootPart = root;
		ClampHealth(steering);
		store.Set(humanoid, steering);

		// Roblox's place for it, under the humanoid. `Rig` names the root
		// because the skeleton is beside the humanoid rather than above it.
		const ecs::Entity animator = store.CreateInstance(AnimatorClass(), "Animator");
		store.SetParent(animator, humanoid);
		Animator driver;
		driver.Rig = root;
		store.Set(animator, driver);

		store.Set(model, Character{root, humanoid});

		// After the `Character` row, which is what the accessory is matched
		// against.
		if (outfit != nullptr) {
			DressCharacter(store, model, *outfit);
		}
		return model;
	}

	ecs::Entity LoadCharacter(ecs::Store &store, ecs::Entity player, const CFrame &frame) {
		if (!store.Alive(player) || !store.IsA(player, PlayerClass())) {
			return ecs::NULL_ENTITY;
		}

		RemoveCharacter(store, player);

		CharacterDesc desc;
		desc.Frame = frame;
		desc.Outfit = StarterOutfit(store).Name;

		// **Named after the player**, so `workspace:FindFirstChild(player.Name)`
		// is the lookup a game script already knows how to write.
		const core::Name name = store.InstanceNameOf(player);
		const std::string label = name.IsValid() ? std::string(name.Text()) : std::string("Character");
		desc.Name = label;

		const ecs::Entity model = MakeCharacter(store, desc);
		if (model == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		// **Through the same door a script uses**: the roster entry, the lease
		// and the ownership grant are one transaction, and a second copy of it
		// here is the copy that would drift. A full roster refuses, and the body
		// it would have been goes with the refusal.
		if (!SetPlayerCharacter(store, player, model)) {
			store.DestroyInstance(model);
			return ecs::NULL_ENTITY;
		}

		// **Steps four and five of the spawn, and they are here rather than in
		// the possession transaction on purpose.** A script possessing a body it
		// already has is not a spawn, and must not empty a `Backpack`.
		const ecs::Entity starterPlayer = ServiceOf(store, ecs::Classes::Find(core::Name("StarterPlayer")));
		(void)CloneChildrenInto(
			store,
			ServiceUnder(store, starterPlayer, ecs::Classes::Find(core::Name("StarterCharacterScripts"))),
			model
		);

		const ecs::Entity backpack = store.FindFirstChild(player, BACKPACK_NAME);
		(void)ClearChildren(store, backpack);
		(void)CloneChildrenInto(store, store.FindFirstChild(player, STARTER_GEAR_NAME), backpack);

		// **The camera is not aimed here.** The client's `CameraController`
		// follows the local player's active character every frame, which also
		// covers a character arriving over the wire, where nothing spawns it.
		return model;
	}

	ecs::Entity LoadCharacter(ecs::Store &store, ecs::Entity player) {
		// **The player is passed, which is what makes a team decide where you
		// appear.** Without it a side is a coloured label - the exact objection
		// `docs/DEFERRED.md` D00119 held `Player.Team` back for.
		if (LeaveForBirth(store, player)) return ecs::NULL_ENTITY;
		const ecs::Entity model = LoadCharacter(store, player, FindSpawn(store, player));
		WasBorn(store, player, model);
		return model;
	}

	void NoteCharacterAdded(ecs::Store &store, ecs::Entity player, ecs::Entity model) {
		RecordCharacterChange(store, player, model, CharacterChangeKind::Added);
	}

	bool RemoveCharacter(ecs::Store &store, ecs::Entity player) {
		const ecs::Entity model = CharacterOf(store, player);
		if (model == ecs::NULL_ENTITY) {
			return false;
		}

		// **Stopped, then destroyed, then released.** `Player.CharacterRemoving`
		// rides `Store::OnDescendantRemoving` and asks whether the model leaving
		// is a player's active character, so the destroy has to happen while it
		// still is - releasing first fired the signal for nobody.
		StopCharacter(store, model, player);

		// **The model, which takes its children with it.** Destroying the root
		// alone would leave five limbs following an entity that is not alive.
		store.DestroyInstance(model);

		(void)RemoveRosterCharacter(store, player, model);
		return true;
	}

	bool AddRosterCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model) {
		if (store.AdoptOnly() || !IsLivePlayer(store, player) || !store.Alive(model)) {
			return false;
		}

		PlayerCharacters held;
		if (const PlayerCharacters *row = store.Get<PlayerCharacters>(player)) held = *row;
		if (RosterIndex(held, model) != MAXIMUM_ROSTER_CHARACTERS) {
			return true;
		}

		// Every check before any write, so a refusal leaves nothing behind.
		const ecs::Entity keeper = PlayerOf(store, model);
		if (keeper != ecs::NULL_ENTITY && keeper != player) {
			return false;
		}
		uint32_t live = 0;
		for (uint32_t index = 0; index < held.Count; index++) {
			if (store.Alive(held.Roster[index])) live++;
		}
		ecs::Entity root = ecs::NULL_ENTITY;
		ecs::Entity humanoid = ecs::NULL_ENTITY;
		if (live >= MAXIMUM_ROSTER_CHARACTERS || !ResolveRig(store, model, root, humanoid)) {
			return false;
		}

		// A full roster of which some are dead makes room by dropping the dead,
		// which `LinkPlayerCharacters` would do on the next tick anyway.
		if (held.Count >= MAXIMUM_ROSTER_CHARACTERS) {
			PlayerCharacters kept = held;
			kept.Count = 0;
			for (uint32_t index = 0; index < held.Count; index++) {
				if (store.Alive(held.Roster[index])) kept.Roster[kept.Count++] = held.Roster[index];
			}
			for (uint32_t index = kept.Count; index < MAXIMUM_ROSTER_CHARACTERS; index++) {
				kept.Roster[index] = ecs::NULL_ENTITY;
			}
			held = kept;
		}

		if (!BindRig(store, model)) {
			return false;
		}
		held.Roster[held.Count++] = model;
		store.Set(player, held);
		store.Set(model, RosterMember{});
		RecordCharacterChange(store, player, model, CharacterChangeKind::Roster);
		return true;
	}

	bool RemoveRosterCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model) {
		if (store.AdoptOnly() || model == ecs::NULL_ENTITY) {
			return false;
		}
		const PlayerCharacters *row = store.Get<PlayerCharacters>(player);
		if (row == nullptr || RosterIndex(*row, model) == MAXIMUM_ROSTER_CHARACTERS) {
			return false;
		}

		// Removing the active one deactivates and picks no replacement.
		if (row->Active == model) {
			(void)SetActiveCharacter(store, player, ecs::NULL_ENTITY);
		}

		PlayerCharacters held = *store.Get<PlayerCharacters>(player);
		const uint32_t at = RosterIndex(held, model);
		for (uint32_t index = at; index + 1 < held.Count; index++) {
			held.Roster[index] = held.Roster[index + 1];
		}
		held.Count--;
		held.Roster[held.Count] = ecs::NULL_ENTITY;
		store.Set(player, held);

		// The body stays and is the server's again. A dead one has nothing to
		// untag.
		if (store.Alive(model)) {
			store.Remove<RosterMember>(model);
			if (const Character *rig = store.Get<Character>(model)) {
				(void)SetNetworkOwner(store, rig->Root, ecs::NULL_ENTITY);
			}
		}
		RecordCharacterChange(store, player, model, CharacterChangeKind::Roster);
		return true;
	}

	bool SetActiveCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model) {
		if (store.AdoptOnly() || !IsLivePlayer(store, player)) {
			return false;
		}

		PlayerCharacters held;
		if (const PlayerCharacters *row = store.Get<PlayerCharacters>(player)) held = *row;

		// 1. Validate: a live roster entry with a rig, or nothing.
		const Character *rig = nullptr;
		if (model != ecs::NULL_ENTITY) {
			if (!store.Alive(model) || RosterIndex(held, model) == MAXIMUM_ROSTER_CHARACTERS) {
				return false;
			}
			if (!BindRig(store, model)) {
				return false;
			}
			rig = store.Get<Character>(model);
		}

		const ecs::Entity previous = held.Active;
		if (previous == model) {
			// Possessing the active one again changes nothing, but a lease lost
			// on the way (a body admitted from another world arrives without
			// one) is granted back.
			if (rig != nullptr && PlayerDriverOf(store, rig->Humanoid, player) == 0) {
				GrantPlayerDriver(store, rig->Humanoid, player);
			}
			return true;
		}

		// 2. Revoke the old lease, which writes neutral intent.
		const bool previousAlive = previous != ecs::NULL_ENTITY && store.Alive(previous);
		if (previousAlive) {
			StopCharacter(store, previous, player);
		}

		// 3. The relation and its revision.
		held.Active = model;
		held.Revision++;
		store.Set(player, held);

		// Removal before arrival, so a handler sees the order it happened in.
		// Only a body that is still there is reported: a destroyed one already
		// fired `CharacterRemoving` from the store's removal hook.
		if (previousAlive) {
			RecordCharacterChange(store, player, previous, CharacterChangeKind::Removing);
		}

		// 4. The new lease, and the body is the player's to simulate.
		if (model != ecs::NULL_ENTITY) {
			const Character placed = *store.Get<Character>(model);
			GrantPlayerDriver(store, placed.Humanoid, player);
			(void)SetNetworkOwner(store, placed.Root, player);
			RecordCharacterChange(store, player, model, CharacterChangeKind::Added);
		}
		return true;
	}

	bool SetPlayerCharacter(ecs::Store &store, ecs::Entity player, ecs::Entity model) {
		if (model == ecs::NULL_ENTITY) {
			return SetActiveCharacter(store, player, ecs::NULL_ENTITY);
		}
		const PlayerCharacters *row = store.Get<PlayerCharacters>(player);
		const bool kept = row != nullptr && RosterIndex(*row, model) != MAXIMUM_ROSTER_CHARACTERS;
		if (!kept && !AddRosterCharacter(store, player, model)) {
			return false;
		}
		return SetActiveCharacter(store, player, model);
	}

	std::vector<ecs::Entity> RosterOf(const ecs::Store &store, ecs::Entity player) {
		std::vector<ecs::Entity> roster;
		if (const PlayerCharacters *held = store.Get<PlayerCharacters>(player)) {
			for (uint32_t index = 0; index < held->Count && index < MAXIMUM_ROSTER_CHARACTERS; index++) {
				if (store.Alive(held->Roster[index])) roster.push_back(held->Roster[index]);
			}
		}
		return roster;
	}

	uint32_t PossessionRevisionOf(const ecs::Store &store, ecs::Entity player) {
		const PlayerCharacters *held = store.Get<PlayerCharacters>(player);
		return held == nullptr ? 0 : held->Revision;
	}

	uint64_t CharacterChangeCursor(const ecs::Store &store) {
		const CharacterChanges *changes = store.Resource<CharacterChanges>();
		return changes == nullptr ? 1 : changes->NextSequence;
	}

	void TakeCharacterChanges(ecs::Store &store, uint64_t &cursor, std::vector<CharacterChange> &out) {
		out.clear();

		if (store.AdoptOnly()) {
			CharacterChanges changes;
			if (const CharacterChanges *held = store.Resource<CharacterChanges>()) changes = *held;
			if (NoteAdoptedCharacters(store, changes)) store.SetResource(changes);
		}

		const CharacterChanges *changes = store.Resource<CharacterChanges>();
		if (changes == nullptr) return;
		const uint64_t oldest = changes->NextSequence - changes->Log.size();
		if (cursor > changes->NextSequence) cursor = oldest;
		const auto unread = static_cast<std::ptrdiff_t>(std::max(cursor, oldest) - oldest);
		out.assign(changes->Log.begin() + unread, changes->Log.end());
		cursor = changes->NextSequence;
	}

	size_t UpdateRespawns(ecs::Store &store, std::vector<ecs::Entity> &spawned) {
		spawned.clear();

		const ecs::Entity players = PlayersOf(store);
		if (players == ecs::NULL_ENTITY) {
			return 0;
		}

		const PlayersServiceComponent *settings = store.Get<PlayersServiceComponent>(players);

		// **A `Players` with no settings row admits and auto-loads.** That is a
		// service somebody built by hand rather than through `InstallServices`,
		// and refusing to respawn in it would be inventing a policy out of a
		// missing component.
		const bool autoLoads = settings == nullptr || settings->CharacterAutoLoads;

		const uint64_t tick = store.Time().Tick;
		const float delta = store.Time().Delta;
		const ecs::ClassId playerClass = PlayerClass();

		// **Gathered before anything is written**, for `LinkPlayerCharacters`'
		// reason: adding or removing `PlayerRespawn` is an archetype move, and
		// an archetype move under a walk of the children is the walk
		// invalidating itself. All three lists are empty on a settled world.
		std::vector<ecs::Entity> clearing;
		std::vector<std::pair<ecs::Entity, uint64_t>> scheduling;
		std::vector<ecs::Entity> loading;
		std::vector<ecs::Entity> leaving;
		std::vector<ecs::Entity> lost;

		store.EachChild(players, [&](ecs::Entity player) {
			if (!store.IsA(player, playerClass) || IsGhost(store, player)) {
				return;
			}
			if (const auto *birth = store.Get<ShardBirth>(player)) {
				if (IsBornHere(store, player)) {
					loading.push_back(player);
					return;
				}
				if (birth->At == ShardBirth::Stage::Wanted) {
					// Asked for by a script while they still had one.
					if (CharacterOf(store, player) != ecs::NULL_ENTITY) leaving.push_back(player);
					return;
				}
				// A script took it away before it stood anywhere.
				if (CharacterOf(store, player) == ecs::NULL_ENTITY) lost.push_back(player);
			}

			// **A live body is not enough any more - it has to be a *living*
			// one.** This was `CharacterOf(...) != NULL_ENTITY` until v0.15,
			// which measured the delay from the tick a player was seen with no
			// model. Roblox measures it from the tick the humanoid reached zero
			// and leaves the body standing meanwhile, so the corpse has to fall
			// on the waiting side of this branch or the clock never starts.
			const ecs::Entity body = CharacterOf(store, player);
			if (body != ecs::NULL_ENTITY && !CharacterIsDead(store, body)) {
				if (store.Has<PlayerRespawn>(player)) {
					clearing.push_back(player);
				}
				return;
			}

			if (!autoLoads) {
				return;
			}

			const PlayerRespawn *waiting = store.Get<PlayerRespawn>(player);
			if (waiting == nullptr) {
				const PlayerIdentity *identity = store.Get<PlayerIdentity>(player);
				const float seconds = identity != nullptr ? identity->RespawnTime : 5.0f;
				scheduling.emplace_back(player, tick + TicksFor(seconds, delta));
				return;
			}

			if (tick >= waiting->DueTick) {
				loading.push_back(player);
			}
		});

		for (const ecs::Entity player : clearing) {
			store.Remove<PlayerRespawn>(player);
		}
		for (const ecs::Entity player : leaving) {
			(void)LeaveForBirth(store, player);
		}
		for (const ecs::Entity player : lost) {
			EndBirth(store, player);
		}
		for (const auto &[player, due] : scheduling) {
			store.Set(player, PlayerRespawn{due});
		}

		size_t made = 0;
		for (const ecs::Entity player : loading) {
			// **The deadline goes first, so a spawn that cannot happen is
			// retried on the next tick rather than immediately and for ever.** A
			// world with no `Workspace` is the case: `LoadCharacter` answers
			// null, and without this the player would be handed a fresh deadline
			// on the very next pass and try again a respawn later, which is the
			// behaviour a game would want anyway.
			if (LeaveForBirth(store, player)) continue;
			store.Remove<PlayerRespawn>(player);

			if (LoadCharacter(store, player) == ecs::NULL_ENTITY) {
				// The deadline was already cleared, so this retries next tick
				// and goes on doing so. A world with no `Workspace` never spawns
				// anybody and says nothing about it.
				ENGINE_WARN_EVERY(5.0, "cannot load a character for player entity {}; retrying", player.Id);
				continue;
			}
			spawned.push_back(player);
			made++;
		}

		return made;
	}

	size_t ReclaimOrphanedCharacters(ecs::Store &store) {
		// A replica waits for the authority's delete.
		if (store.AdoptOnly()) {
			return 0;
		}

		// Every model some live roster holds, gathered once rather than a roster
		// scan per character.
		std::vector<ecs::Entity> kept;
		store.Each<const PlayerCharacters>([&](ecs::Entity, const PlayerCharacters &held) {
			for (uint32_t index = 0; index < held.Count && index < MAXIMUM_ROSTER_CHARACTERS; index++) {
				kept.push_back(held.Roster[index]);
			}
		});

		// **Gathered before anything is destroyed**: `DestroyInstance` removes
		// rows, and doing that under an `Each` is the iteration invalidating
		// itself. Empty on a settled world.
		std::vector<ecs::Entity> orphaned;
		store.Each<const Character>([&](ecs::Entity model, const Character &) {
			if (store.Has<RosterMember>(model) && std::find(kept.begin(), kept.end(), model) == kept.end()) {
				orphaned.push_back(model);
			}
		});

		size_t removed = 0;
		for (const ecs::Entity model : orphaned) {
			if (!store.Alive(model)) {
				continue;
			}
			store.DestroyInstance(model);
			removed++;
		}

		return removed;
	}

	size_t LinkPlayerCharacters(ecs::Store &store) {
		// **Gathered before anything is written**: pruning and rebinding add
		// and remove components, and an archetype move under an `Each` is the
		// iteration invalidating itself. Empty on a settled world.
		const bool authority = !store.AdoptOnly();
		std::vector<std::pair<ecs::Entity, ecs::Entity>> dead;
		std::vector<ecs::Entity> unbound;

		store.Each<const PlayerCharacters>([&](ecs::Entity player, const PlayerCharacters &held) {
			if (authority) {
				for (uint32_t index = 0; index < held.Count && index < MAXIMUM_ROSTER_CHARACTERS; index++) {
					if (!store.Alive(held.Roster[index])) dead.emplace_back(player, held.Roster[index]);
				}
			}
			if (held.Active == ecs::NULL_ENTITY || !store.Alive(held.Active)) {
				return;
			}
			const Character *rig = store.Get<Character>(held.Active);
			if (rig == nullptr || !store.Alive(rig->Humanoid)) {
				unbound.push_back(player);
			}
		});

		size_t linked = 0;
		for (const auto &[player, model] : dead) {
			if (RemoveRosterCharacter(store, player, model)) linked++;
		}
		for (const ecs::Entity player : unbound) {
			const ecs::Entity model = CharacterOf(store, player);
			if (BindRig(store, model)) {
				linked++;
				continue;
			}
			// **A model that cannot be a character is released.** A player stuck
			// possessing a model nothing can drive would retry it every tick.
			if (authority) {
				(void)SetActiveCharacter(store, player, ecs::NULL_ENTITY);
				linked++;
			}
		}
		return linked;
	}

	ecs::Entity CharacterOf(const ecs::Store &store, ecs::Entity player) {
		const PlayerCharacters *held = store.Get<PlayerCharacters>(player);
		if (held == nullptr || !store.Alive(held->Active)) {
			return ecs::NULL_ENTITY;
		}
		return held->Active;
	}

	namespace {
		// Metres to the middle of an edited region of round ground. Flat ground is sent as it
		// comes, all of it.
		float
		DistanceToRegion(const ecs::Store &store, const TerrainRegion &region, const core::Vector3 &from) {
			if (!PlanetsOf(store).Any()) return std::numeric_limits<float>::infinity();
			const double side =
				double(TERRAIN_REGION) * TERRAIN_BRICK * SmoothTerrainSettings(store).VoxelSize;
			const world::WorldPoint at = world::WorldPointOf(store, from);
			return float(std::hypot(
				(region.X + 0.5) * side - at.X, (region.Y + 0.5) * side - at.Y, (region.Z + 0.5) * side - at.Z
			));
		}
	}

	float DistanceFromPlayer(const ecs::Store &store, ecs::Entity player, ecs::Entity entity) {
		const auto *transform = store.Get<Transform>(entity);
		const auto *ground = transform == nullptr ? store.Get<TerrainRegion>(entity) : nullptr;
		if (transform == nullptr && ground == nullptr) return std::numeric_limits<float>::infinity();
		core::Vector3 focus = core::Vector3::Zero;
		if (const auto *rig = store.Get<Character>(CharacterOf(store, player)))
			if (const auto *root = store.Get<Transform>(rig->Root)) focus = root->Frame.Position;
		if (ground != nullptr) return DistanceToRegion(store, *ground, focus);
		return (transform->Frame.Position - focus).Magnitude();
	}

	ecs::Entity PlayerOf(const ecs::Store &store, ecs::Entity character) {
		if (character == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}
		// Read-only: the walk visits roster rows and writes nothing, the same
		// shape `ServiceOf` uses to scan through a const store.
		ecs::Entity keeper = ecs::NULL_ENTITY;
		auto &walk = const_cast<ecs::Store &>(store);
		walk.Each<const PlayerCharacters>([&](ecs::Entity player, const PlayerCharacters &held) {
			if (keeper == ecs::NULL_ENTITY && RosterIndex(held, character) != MAXIMUM_ROSTER_CHARACTERS) {
				keeper = player;
			}
		});
		return keeper;
	}

	ecs::Entity HumanoidOfCharacter(const ecs::Store &store, ecs::Entity model) {
		if (!store.Alive(model)) {
			return ecs::NULL_ENTITY;
		}
		if (const Character *rig = store.Get<Character>(model);
			rig != nullptr && store.Alive(rig->Humanoid)) {
			return rig->Humanoid;
		}
		ecs::Entity root = ecs::NULL_ENTITY;
		ecs::Entity humanoid = ecs::NULL_ENTITY;
		return ResolveRig(store, model, root, humanoid) ? humanoid : ecs::NULL_ENTITY;
	}

	ecs::Entity PossessorOf(const ecs::Store &store, ecs::Entity character) {
		const ecs::Entity keeper = PlayerOf(store, character);
		return keeper != ecs::NULL_ENTITY && CharacterOf(store, keeper) == character ? keeper
																					 : ecs::NULL_ENTITY;
	}

	CFrame FindSpawn(const ecs::Store &store) {
		return FindSpawn(store, ecs::NULL_ENTITY);
	}

	namespace {
		// The top of the highest solid part over a character's footprint at the
		// world origin, or the origin when nothing solid is there.
		//
		// Bounds rather than a ray, because `physics` is above this module, and
		// the same world box the broad phase uses. The footprint is the root
		// capsule's width rather than a point, because a point can fall between
		// the blocks of a lattice, as it does in the Cube demo, and leave the
		// body standing inside them. A trigger is not solid, so a pickup zone
		// over the origin does not lift anybody onto nothing.
		CFrame AboveOrigin(const ecs::Store &store, ecs::Entity workspace) {
			bool found = false;
			float top = 0.0f;
			store.EachDescendant(workspace, [&](ecs::Entity candidate) {
				const Collider *collider = store.Get<Collider>(candidate);
				const Transform *placement = store.Get<Transform>(candidate);
				const Bounds *bounds = store.Get<Bounds>(candidate);
				if (collider == nullptr || collider->Trigger || placement == nullptr || bounds == nullptr) {
					return;
				}
				const core::AABB box = core::OrientedBoxBounds(placement->Frame, bounds->HalfExtent);
				if (box.Minimum.X > R6_CAPSULE_RADIUS || box.Maximum.X < -R6_CAPSULE_RADIUS ||
					box.Minimum.Z > R6_CAPSULE_RADIUS || box.Maximum.Z < -R6_CAPSULE_RADIUS) {
					return;
				}
				if (!found || box.Maximum.Y > top) {
					top = box.Maximum.Y;
					found = true;
				}
			});
			return CFrame(Vector3{0.0f, top, 0.0f});
		}

		// **The top face, so a character stands on the pad rather than in it.**
		// A spawn with no `Bounds` is a bare point in space and is taken as it
		// is, which is what an `Attachment` used as a spawn would be. Nothing for
		// a pad with no placement.
		std::optional<CFrame> TopOfSpawn(const ecs::Store &store, ecs::Entity spawn) {
			const Transform *placement = store.Get<Transform>(spawn);
			if (placement == nullptr) return std::nullopt;
			const Bounds *bounds = store.Get<Bounds>(spawn);
			const float lift = bounds == nullptr ? 0.0f : bounds->HalfExtent.Y;
			return placement->Frame * CFrame(Vector3{0.0f, lift, 0.0f});
		}

		// Which rule lets somebody stand on a pad, the strongest last.
		enum class SpawnRule : uint8_t { None, Neutral, Team, Forced };

		// **A forced pad comes before team matching**: it is the scene saying
		// "here", see `SpawnLocation::Forced`. **A pad the player's own side owns
		// beats one anybody may use, and a neutral pad takes anybody, including
		// somebody on a side**, which is Roblox's rule: `Neutral` is what a lobby is.
		SpawnRule RuleOf(bool forced, bool neutral, const Color3 &colour, const Team *side) {
			if (forced) return SpawnRule::Forced;
			if (side != nullptr && SameTeamColour(colour, side->Colour)) return SpawnRule::Team;
			return neutral ? SpawnRule::Neutral : SpawnRule::None;
		}

		SpawnRule RuleOf(const ecs::Store &store, ecs::Entity spawn, const Team *side) {
			const SpawnLocation *pad = store.Get<SpawnLocation>(spawn);
			// **A plain `Part` still named `SpawnLocation` has no row here, and it is
			// read as an enabled, neutral spawn.** That is the whole of the bridge:
			// `FindSpawn` was a name lookup until v0.15 and every scene in
			// `mono.engine/examples` builds its pad with `block("SpawnLocation", ...)`,
			// so a null row means "the defaults this class would have had" rather than
			// "not a spawn".
			if (pad == nullptr) return SpawnRule::Neutral;
			// Checked first, so turning a forced one off gives the ordinary rules back.
			if (!pad->Enabled) return SpawnRule::None;
			return RuleOf(pad->Forced, pad->Neutral, pad->TeamColour, side);
		}

		// Every spawn under Workspace, in no order. The two columns that say so are read
		// from end to end: a player without a character asks for its spawn several times
		// a second, and to walk the tree takes milliseconds in a world of some thousand parts.
		std::vector<ecs::Entity> SpawnsIn(const ecs::Store &store, ecs::Entity workspace) {
			static const core::Name legacy("SpawnLocation");
			std::vector<ecs::Entity> spawns;
			// `Each` is not const, and this one only reads.
			auto &walk = const_cast<ecs::Store &>(store);
			walk.Each<const ecs::InstanceClass>([&](ecs::Entity entity, const ecs::InstanceClass &made) {
				if (ecs::Classes::IsA(made.Class, SpawnLocationClass())) spawns.push_back(entity);
			});
			walk.Each<const ecs::InstanceName>([&](ecs::Entity entity, const ecs::InstanceName &name) {
				if (name.Value == legacy && !store.IsA(entity, SpawnLocationClass()))
					spawns.push_back(entity);
			});
			std::erase_if(spawns, [&](ecs::Entity spawn) {
				return spawn == workspace || !store.IsDescendantOf(spawn, workspace);
			});
			return spawns;
		}

		// The one of these that a walk of the tree below `root`, parents first, meets first.
		ecs::Entity
		FirstInTree(const ecs::Store &store, ecs::Entity root, std::span<const ecs::Entity> among) {
			if (among.size() < 2) return among.empty() ? ecs::NULL_ENTITY : among.front();
			std::unordered_set<uint64_t> way;
			for (ecs::Entity at : among)
				for (; at != root && at != ecs::NULL_ENTITY && way.insert(at.Id).second;)
					at = store.ParentOf(at);
			const ecs::Hierarchy *node = store.Get<ecs::Hierarchy>(root);
			for (ecs::Entity next = node == nullptr ? ecs::NULL_ENTITY : node->FirstChild;
				 next != ecs::NULL_ENTITY;) {
				node = store.Get<ecs::Hierarchy>(next);
				if (!way.contains(next.Id)) {
					next = node == nullptr ? ecs::NULL_ENTITY : node->NextSibling;
					continue;
				}
				if (std::ranges::find(among, next) != among.end()) return next;
				next = node == nullptr ? ecs::NULL_ENTITY : node->FirstChild;
			}
			return among.front();
		}

		// The pad of another shard, or of a cell that is stored, that the whole world
		// would choose before `here`, or null.
		const ShardSpawn *SpawnElsewhere(
			const ecs::Store &store, const WorldShard &shard, ecs::Entity player, ecs::Entity here
		) {
			const Team *side = store.Get<Team>(TeamOf(store, player));
			SpawnRule best = here == ecs::NULL_ENTITY ? SpawnRule::None : RuleOf(store, here, side);
			// One a script made comes after all that were loaded.
			const auto known = std::ranges::find(shard.Pads, here, &ShardSpawn::Pad);
			auto before = here == ecs::NULL_ENTITY ? shard.Pads.end() : known;
			const ShardSpawn *chosen = nullptr;
			for (auto pad = shard.Pads.begin(); pad != shard.Pads.end(); ++pad) {
				if (store.Alive(pad->Pad)) continue;
				const SpawnRule rule = RuleOf(pad->Forced, pad->Neutral, pad->TeamColour, side);
				if (rule < best || rule == SpawnRule::None || (rule == best && pad >= before)) continue;
				// One of a cell that runs here is not alive because somebody destroyed it.
				if (pad->Cell && shard.Table.OwnerOf(*pad->Cell).Shard == shard.Shard) {
					const auto *cells = store.Resource<CellActivities>();
					const CellActivity *cell = cells == nullptr ? nullptr : cells->Find(*pad->Cell);
					if (cell == nullptr || cell->Ring != CellRing::Stored) continue;
				}
				best = rule;
				before = pad;
				chosen = &*pad;
			}
			return chosen;
		}
	}

	ecs::Entity SpawnFor(const ecs::Store &store, ecs::Entity player) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) {
			return ecs::NULL_ENTITY;
		}

		const Team *side = store.Get<Team>(TeamOf(store, player));

		// Roblox picks at random among everything a player is allowed on; this
		// picks the first of the best kind, in tree order, because a spawn point
		// chosen by a random draw is a respawn that does not replay - the same
		// rule `UpdateRespawns` keeps about its deadline.
		SpawnRule best = SpawnRule::None;
		std::vector<ecs::Entity> equal;
		for (const ecs::Entity candidate : SpawnsIn(store, workspace)) {
			const SpawnRule rule = RuleOf(store, candidate, side);
			if (rule == SpawnRule::None || rule < best) continue;
			if (rule > best) equal.clear();
			best = rule;
			equal.push_back(candidate);
		}
		const ecs::Entity spawn = FirstInTree(store, workspace, equal);

		if (spawn != ecs::NULL_ENTITY) {
			// Which of the three rules won is what answers "why did I spawn over
			// there", and it is decided over the whole tree with nothing recorded.
			ENGINE_DEBUG(
				"spawn {} chosen by the {} rule",
				spawn.Id,
				best == SpawnRule::Forced ? "forced"
				: best == SpawnRule::Team ? "own-team"
										  : "neutral"
			);
		}
		return spawn;
	}

	CFrame FindSpawn(const ecs::Store &store, ecs::Entity player) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) {
			return {};
		}

		const ecs::Entity spawn = SpawnFor(store, player);
		if (const auto *shard = store.Resource<WorldShard>()) {
			if (const ShardSpawn *there = SpawnElsewhere(store, *shard, player, spawn)) return there->Top;
			if (spawn == ecs::NULL_ENTITY) return shard->Spawn;
		}
		if (spawn == ecs::NULL_ENTITY) {
			// **On top of whatever stands over the origin, not inside it.** A
			// scene with no pad, such as a physics demo, often has geometry
			// there, and a character put at (0,0,0) starts inside it.
			// Rate-limited: a world with no pads at all spawns everybody here,
			// and a respawn wave would otherwise be one line per player.
			ENGINE_WARN_EVERY(
				5.0, "no enabled spawn found for a player; spawning on the highest part over the world origin"
			);
			return AboveOrigin(store, workspace);
		}

		const std::optional<CFrame> top = TopOfSpawn(store, spawn);
		if (!top.has_value()) {
			ENGINE_WARN(
				"the chosen spawn has no Transform; spawning on the highest part over the world origin"
			);
			return AboveOrigin(store, workspace);
		}
		return *top;
	}

	std::vector<ShardSpawn> ShardSpawnsOf(const ecs::Store &store) {
		std::vector<ShardSpawn> pads;
		store.EachDescendant(WorkspaceOf(store), [&](ecs::Entity candidate) {
			if (pads.size() == MAXIMUM_SHARD_SPAWNS || !IsSpawn(store, candidate)) return;
			const SpawnLocation *row = store.Get<SpawnLocation>(candidate);
			const std::optional<CFrame> top = TopOfSpawn(store, candidate);
			if (!top || (row != nullptr && !row->Enabled)) return;
			const SpawnLocation settings = row == nullptr ? SpawnLocation{} : *row;
			ShardSpawn pad{candidate, *top, settings.TeamColour, settings.Neutral, settings.Forced};
			if (const auto *member = store.Get<CellMember>(CellRootOf(store, candidate)))
				pad.Cell = member->Home;
			pads.push_back(pad);
		});
		return pads;
	}

	std::optional<CFrame> FindSpawnNamed(const ecs::Store &store, std::string_view name) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (name.empty() || workspace == ecs::NULL_ENTITY) return std::nullopt;
		std::optional<CFrame> found;
		store.EachDescendant(workspace, [&](ecs::Entity candidate) {
			if (found.has_value() || !IsSpawn(store, candidate) ||
				store.InstanceNameOf(candidate).Text() != name)
				return;
			const SpawnLocation *pad = store.Get<SpawnLocation>(candidate);
			if (pad == nullptr || pad->Enabled) found = TopOfSpawn(store, candidate);
		});
		return found;
	}

	namespace {
		// Limbs per worker: one component lookup and a frame product each.
		constexpr size_t LIMB_POSE_GRAIN = 1024;

		// One bone of the character a worker is posing: its `Rest * Transform`
		// and its parent, or a marker that the entity is no bone.
		struct ChainLink {
			ecs::Entity Entity;
			ecs::Entity Parent;
			CFrame Local;
			bool IsBone = false;
		};

		// A worker's bones of the last character it posed in one pass. A
		// character's limbs sit in adjacent rows, so most share every bone of
		// their chain with the limb before. Bones do not change during a pass.
		struct ChainMemo {
			uint64_t Pass = 0;
			ecs::Entity Root;
			std::vector<ChainLink> Links;
		};

		// Past this many bones a rig is posed without the memo, whose search
		// is linear.
		constexpr size_t CHAIN_MEMO_LINKS = 64;

		std::atomic<uint64_t> PosePasses{0};

		bool SameBits(const CFrame &one, const CFrame &other) {
			return std::memcmp(&one, &other, sizeof(CFrame)) == 0;
		}

		// `CharacterLimbFrame` with each bone's `Rest * Transform` and parent
		// looked up once per character instead of once per limb. The products
		// associate exactly as there, so the frames are the same bits.
		CFrame
		MemoLimbFrame(const ecs::Store &store, const CharacterLimb &limb, ChainMemo &memo, uint64_t pass) {
			if (memo.Pass != pass || memo.Root != limb.Root) {
				memo.Pass = pass;
				memo.Root = limb.Root;
				memo.Links.clear();
			}
			CFrame frame = limb.Offset;
			for (ecs::Entity walk = limb.Bone; walk != ecs::NULL_ENTITY;) {
				const ChainLink *link = nullptr;
				for (const ChainLink &known : memo.Links) {
					if (known.Entity == walk) {
						link = &known;
						break;
					}
				}
				if (link == nullptr) {
					const Bone *bone = store.Get<Bone>(walk);
					if (memo.Links.size() >= CHAIN_MEMO_LINKS) {
						if (bone == nullptr) break;
						frame = bone->Rest * bone->Transform * frame;
						walk = store.ParentOf(walk);
						continue;
					}
					memo.Links.push_back(
						bone == nullptr
							? ChainLink{walk, ecs::NULL_ENTITY, CFrame{}, false}
							: ChainLink{walk, store.ParentOf(walk), bone->Rest * bone->Transform, true}
					);
					link = &memo.Links.back();
				}
				if (!link->IsBone) break;
				frame = link->Local * frame;
				walk = link->Parent;
			}
			return frame;
		}
	}

	CFrame CharacterLimbFrame(const ecs::Store &store, const CharacterLimb &limb) {
		// Up the bone chain until the skeleton's holder, which is the root.
		CFrame frame = limb.Offset;
		for (ecs::Entity walk = limb.Bone; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
			const Bone *bone = store.Get<Bone>(walk);
			if (bone == nullptr) break;
			frame = bone->Rest * bone->Transform * frame;
		}
		return frame;
	}

	size_t PoseCharacters(ecs::Store &store) {
		// **Before the walk, because it decides what the walk will find.** A
		// tool equipped this tick has a handle that is not yet a limb, and one
		// dropped this tick has a handle that still is; running this afterwards
		// would place every held tool one frame behind its own arm. See the
		// declaration for why it is here rather than in a system of its own.
		(void)UpdateToolGrips(store);
		(void)UpdateAccessoryAttachments(store);
		store.SetResource(TicksSincePose{});

		// Each limb writes only its own Transform and reads its root's and its
		// bones', and neither a root nor a bone is a limb, so limbs pose on workers.
		std::atomic<size_t> placed{0}, moved{0};
		const bool counts = core::DeltaProfile::IsEnabled();
		const ecs::Store &reader = store;
		const uint64_t pass = PosePasses.fetch_add(1, std::memory_order_relaxed) + 1;
		// A rig in storage is not shown, so its limbs are not posed; one in a
		// ViewportFrame is.
		store.Query<const CharacterLimb, Transform>().Without<Unpresented>().EachParallel(
			[&](ecs::Entity, const CharacterLimb &limb, Transform &placement) {
				const Transform *root = reader.Get<Transform>(limb.Root);
				if (root == nullptr) {
					// A dead root is a character being torn down. Left where it is
					// - see the header for why that beats the origin.
					return;
				}

				thread_local ChainMemo memo;
				const CFrame posed = root->Frame * MemoLimbFrame(reader, limb, memo, pass);
				if (counts && !SameBits(posed, placement.Frame))
					moved.fetch_add(1, std::memory_order_relaxed);
				placement.Frame = posed;
				placed.fetch_add(1, std::memory_order_relaxed);
			},
			LIMB_POSE_GRAIN
		);

		const size_t limbs = placed.load(std::memory_order_relaxed);
		if (limbs != 0) ENGINE_DELTA_ROWS("scene.characters.limbs.pose", limbs, moved.load());
		core::FrameGraph::Count("limbs posed", core::ProfileCategory::Bones, static_cast<double>(limbs));
		return limbs;
	}

	void CapturePreviousLimbs(ecs::Store &store) {
		// On the first tick after a pose the limbs are where their roots are. Later ones
		// cost as much as a pose, so they are the only ones that look.
		TicksSincePose *const since = store.ResourceMutable<TicksSincePose>();
		const bool behind = since != nullptr && since->Count++ > 0;
		if (!behind) {
			store.Query<const CharacterLimb, const Transform, PreviousTransform>().EachParallel(
				[](ecs::Entity,
				   const CharacterLimb &,
				   const Transform &placement,
				   PreviousTransform &previous) { previous.Frame = placement.Frame; }
			);
			return;
		}

		// Limbs write only their own row, and read the row of a root, which is no limb.
		const ecs::Store &reader = store;
		const uint64_t pass = PosePasses.fetch_add(1, std::memory_order_relaxed) + 1;
		const auto stood = [](const CFrame &one, const CFrame &other) {
			return one.Position == other.Position && one.QuaternionX == other.QuaternionX &&
				   one.QuaternionY == other.QuaternionY && one.QuaternionZ == other.QuaternionZ &&
				   one.QuaternionW == other.QuaternionW;
		};
		store.EachParallel<const CharacterLimb, const Transform, PreviousTransform>(
			[&](ecs::Entity entity,
				const CharacterLimb &limb,
				const Transform &placement,
				PreviousTransform &previous) {
				previous.Frame = placement.Frame;
				const Transform *root = reader.Get<Transform>(limb.Root);
				const PreviousTransform *before = reader.Get<PreviousTransform>(limb.Root);
				if (root == nullptr || before == nullptr || stood(root->Frame, before->Frame) ||
					reader.Has<Unpresented>(entity))
					return;
				thread_local ChainMemo memo;
				previous.Frame = root->Frame * MemoLimbFrame(reader, limb, memo, pass);
			},
			LIMB_POSE_GRAIN
		);
	}

	ecs::ClassId ModelClass() {
		static const ecs::ClassId model = (EnsureClassTree(), ecs::Classes::Find(core::Name("Model")));
		return model;
	}
}
