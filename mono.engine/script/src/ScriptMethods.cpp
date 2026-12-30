// The instance methods that are written once and installed by both VMs.
//
// **Nine to begin with, and they were the nine JavaScript did not have.** The
// layer's first act was closing a real gap rather than churning code that works:
// `LuauInstances.cpp` held thirty methods and `JsSurface.cpp` twenty-one, and the
// pivot pair, the three tag calls and the four attribute calls were reachable
// from Luau and absent from JavaScript - while `mono.tools/bindings` declared
// every one of them in the TypeScript surface an author writes against.
//
// **The migration is finished, and the last twenty crossed at v0.18.** There is
// no per-VM instance method table any longer: `LuauInstances.cpp` keeps the property
// surface, the signal branches and `Instance.new`, and `JsSurface.cpp` keeps
// their JavaScript twins, and neither holds a method. Three of the twenty were
// not a straight lift, and each is answered here rather than skipped -
//
//   - **`Destroy` and `ClearAllChildren`** mutate the tree under a walk and
//     release the VM's own refs while doing it. What crosses is an entity and a
//     request to forget it, which is `ScriptCall::Forget`; the *walk* is shared,
//     so a grandchild's connections can no longer outlive the row they watched
//     in one language and not the other.
//   - **`GetPropertyChangedSignal`** refused a non-scriptable name in Luau and
//     accepted one in JavaScript, because the Luau half went through a finder
//     that honoured `PropertyDescriptor::Scriptable` and the JavaScript half
//     compared `Name` and ignored it. One reader settles it, JavaScript gets the
//     stricter answer, and that is a behaviour change rather than a lift.
//   - **`SetNetworkOwner`** takes an optional instance, and the two refused
//     differently: `CheckInstance` raised for a non-instance where `JsEntityOf`
//     answered a null entity, so the JavaScript half carried a hand-written
//     guard. `IsNil` and `AsInstance` are the two questions it was really
//     asking, and asking them in that order is what makes one body correct in
//     both.
//
// **`WaitForChild` is the thirty-seventh and the only one that suspends.**
// Every other row answers from the store on the tick it was called; this one
// registers in `ChildWaiters` and hands the script back at the barrier, either
// with the child that arrived or with nothing once its deadline has passed. What
// that cost the interface is two members - a table accessor and `AwaitChild` -
// and what it cost the *surface* is Roblox's no-timeout form, which is refused
// here rather than approximated. The method's own comment carries that decision.
//
// **Nothing in this file names a VM, and that is the point.** A method reads its
// arguments through `ScriptCall`, calls the same `scene::` and `ecs::` functions
// a C++ system would, and answers through one `Return`. Whether the argument was
// a Luau userdata or a QuickJS object is the adapter's business.
//
// **`GuiMethods.cpp` holds the rest of the table**, and the split is by what a
// method has to reach rather than by size: the four there are the ones that name
// `engine::gui` or drive a `TweenTable`, and keeping them apart is what lets this
// file's include list stay the class tree and the store.
//
// @tier L9 · shared

#include "AnimationMethods.hpp"
#include "BodyFieldMethods.hpp"
#include "BoneControllerMethods.hpp"
#include "CharacterMethods.hpp"
#include "ClothMethods.hpp"
#include "FoliageMethods.hpp"
#include "GltfCodec.hpp"
#include "GravityMethods.hpp"
#include "ImageGraphReadback.hpp"
#include "InstanceGroupMethods.hpp"
#include "MeshDeformMethods.hpp"
#include "MeshTrackerMethods.hpp"
#include "MotionMethods.hpp"
#include "ShardCalls.hpp"
#include "SoundMethods.hpp"
#include "StreamingMethods.hpp"
#include "TerrainMethods.hpp"
#include "TerrainWorkMethods.hpp"
#include "ToolMethods.hpp"
#include "VehicleMethods.hpp"
#include "WaterMethods.hpp"
#include "WeatherMethods.hpp"
#include "WetnessMethods.hpp"

#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/FindName.hpp>
#include <engine/core/math/Streams.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Services.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/scene/Awake.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/LocalizationService.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/script/Tasks.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/script/WebSockets.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::AttributeValue;
		using ecs::Entity;

		bool ClientExecution(const ScriptCall &call) {
			return call.Role().Client && !call.Role().Server;
		}

		Entity ScriptReadSubject(ScriptCall &call) {
			return InstanceForScriptRead(call.World(), call.Subject(), ClientExecution(call));
		}

		void RequireOwnedMutation(ScriptCall &call, Entity instance) {
			if (!ClientExecution(call) && !call.World().AdoptOnly() &&
				ecs::IsClientLocalInstance(call.World(), instance))
				call.Raise("server scripts cannot change client-local instances");
			if ((ClientExecution(call) || call.World().AdoptOnly()) &&
				!(ecs::Store::IsPredicted(instance) && ecs::IsClientLocalInstance(call.World(), instance))) {
				call.Raise("client scripts may only change their own local instances");
			}
		}

		// Stamps belong to the process that made them and change no replicated row, so
		// any script that can see a decal may add to its stamps or take them away.
		void RequireStampable(ScriptCall &call) {
			if (ScriptReadSubject(call) != call.Subject())
				call.Raise("this script cannot see that ProjectedDecal");
		}

		void RequireOwnedSubtree(ScriptCall &call, Entity instance) {
			RequireOwnedMutation(call, instance);
			call.World().EachDescendant(instance, [&](Entity child) { RequireOwnedMutation(call, child); });
		}

		void RequireOwnedPlacements(ScriptCall &call, std::span<const Entity> instances) {
			auto &store = call.World();
			if (ClientExecution(call) || store.AdoptOnly()) {
				for (const Entity instance : instances)
					RequireOwnedSubtree(call, instance);
				return;
			}
			if (!ecs::HasClientLocalInstances(store)) return;

			// No callbacks or locality writes occur during validation. Consecutive roots
			// can share exact-class and parent proofs until this call finishes checking.
			ecs::ClassId previousClass;
			bool classLocal = false;
			Entity previousParent = ecs::NULL_ENTITY;
			bool parentLocal = false;
			// A server store holds few `ClientLocal` rows (a camera, say), so
			// they are listed once and compared by id rather than probed per
			// part; many fall back to the probe.
			constexpr size_t LISTED_MARKS = 16;
			const size_t markedCount = store.CountMatching<ecs::ClientLocal>();
			std::array<Entity, LISTED_MARKS> marked{};
			size_t listed = 0;
			if (markedCount <= LISTED_MARKS)
				store.Each<const ecs::ClientLocal>([&](Entity entity, const ecs::ClientLocal &) {
					if (listed < LISTED_MARKS) marked[listed++] = entity;
				});
			const auto isMarked = [&](Entity instance) {
				if (markedCount > LISTED_MARKS) return store.Has<ecs::ClientLocal>(instance);
				return std::find(marked.begin(), marked.begin() + listed, instance) !=
					   marked.begin() + listed;
			};
			for (const Entity instance : instances) {
				bool local = isMarked(instance);
				if (!local) {
					const ecs::ClassId current = store.ClassOf(instance);
					if (current != previousClass) {
						previousClass = current;
						classLocal = ecs::Classes::Describe(current).RuntimeLocal;
					}
					local = classLocal;
				}
				const auto *hierarchy = local ? nullptr : store.Get<ecs::Hierarchy>(instance);
				if (!local) {
					const Entity parent = hierarchy == nullptr ? ecs::NULL_ENTITY : hierarchy->Parent;
					if (parent != previousParent) {
						previousParent = parent;
						// This root is nonlocal itself; probing it retains the original depth bound.
						parentLocal = ecs::IsClientLocalInstance(store, instance);
					}
					local = parentLocal;
				}
				if (local) call.Raise("server scripts cannot change client-local instances");
				if (hierarchy != nullptr && hierarchy->FirstChild != ecs::NULL_ENTITY) {
					store.EachDescendant(instance, [&](Entity child) { RequireOwnedMutation(call, child); });
				}
			}
		}

		// --- the pivot pair --------------------------------------------------
		//
		// **Roblox's pair, and the whole reason it is a pair.** A `Transform`
		// says where the *centre* of something is; almost nothing an author
		// places is placed by its centre - a door turns on its hinge, a lid sits
		// on its rim, a character stands on the ground under its feet.
		// `PivotOffset` is where the handle is and these two are how it is used.
		//
		// **Methods rather than a `Pivot` property**, which is Roblox's shape and
		// is right for a reason of its own: `GetPivot` is *derived* from two
		// fields and `PivotTo` writes a third thing entirely, so a read-write
		// property would look like storage and behave like a computation.

		// `instance:GetPivot()`
		//
		// **Not refused for a non-`PVInstance`**, matching every other method
		// here: `scene::PivotOf` answers the identity for something with no
		// placement, which is what a script asking a `Folder` for its pivot
		// should get rather than an error mid-frame.
		void GetPivot(ScriptCall &call) {
			call.ReturnCFrame(scene::PivotOf(call.World(), call.Subject()));
		}

		// `instance:PivotTo(target)`
		void PivotTo(ScriptCall &call) {
			RequireOwnedSubtree(call, call.Subject());
			const core::CFrame target = call.AsCFrame(0);

			// The answer is dropped on purpose: Roblox's `PivotTo` returns
			// nothing, and an instance with no placement to move is the same
			// "did nothing" a `Folder` would be.
			(void)scene::PivotTo(call.World(), call.Subject(), target);
		}

		// `workspace:BulkMoveTo(parts, placements)`
		//
		// **Roblox's `WorldRoot:BulkMoveTo`**, and it is here for the reason
		// `scene::BulkMoveTo` gives: a per-part `CFrame` write crosses the
		// language boundary once per part, and the boundary is most of the cost.
		// `ScriptableProperty` alone is a string compare against every property
		// the class has, per write.
		//
		// **The subject is not checked and carries nothing.** Roblox puts this
		// on `WorldRoot` because that is where a spatial API belongs there; here
		// every part is named in the argument, so there is no world to infer and
		// nothing for a `Workspace` to add. Accepting any subject means a script
		// written against Roblox works unchanged, which is the direction this
		// surface is allowed to differ in.
		//
		// **A length mismatch raises rather than moving the shorter list.**
		// `scene::BulkMoveTo` takes the shorter of the two because a C++ caller
		// with two spans has already decided what it means; a script that built
		// two tables of different lengths has made a mistake, and moving half
		// the parts hides it until somebody notices the other half never left.
		void BulkMoveTo(ScriptCall &call) {
			const PlacementBatch batch = call.ReadPlacements(0);
			RequireOwnedPlacements(call, batch.Instances);
			if (!batch.LengthsMatch) {
				call.Raise("BulkMoveTo needs as many placements as parts");
			}

			// The count is dropped: a list naming something with no placement is
			// the same "did nothing" `PivotTo` above allows for a `Folder`, and
			// Roblox's returns nothing either.
			(void)scene::BulkMoveTo(call.World(), batch.Instances, batch.Frames);
		}

		// `workspace:BulkPivotTo(parts, targets)`
		//
		// `BulkMoveTo` for handles. **Not a Roblox method**, which is worth
		// saying: Roblox has `BulkMoveTo` and no bulk pivot, so a script written
		// here that uses this will not run there. It exists because the engine's
		// own single-instance pair is `CFrame =` *and* `PivotTo`, and offering a
		// batch for one of them would push every author of a model - the case a
		// pivot is for - back onto the per-instance path this exists to get off.
		void BulkPivotTo(ScriptCall &call) {
			const PlacementBatch batch = call.ReadPlacements(0);
			for (const Entity instance : batch.Instances)
				RequireOwnedSubtree(call, instance);
			if (!batch.LengthsMatch) {
				call.Raise("BulkPivotTo needs as many targets as parts");
			}

			(void)scene::BulkPivotTo(call.World(), batch.Instances, batch.Frames);
		}

		// `instance:Equals(other)`
		//
		// **Roblox has no such method and this engine needs one, which is the
		// rare case where the two surfaces differ because a *language* does.**
		// Luau compares two instance userdata with `==` and gets the right answer
		// from the metatable. JavaScript has no operator overloading and `===` on
		// two objects is identity - and `MakeJsInstance` builds a fresh object
		// per call, so two handles to one part are never `===`. A JavaScript
		// script had no way at all to ask whether two handles name the same
		// instance.
		//
		// **The house convention already answers this**, which is why the name is
		// not invented here: `Vector3`, `Color3`, `Vector2`, `Signal` and
		// `EnumItem` all carry an `Equals` for exactly the same reason.
		// `Instance` was the one that did not, and `JsBindings.hpp`'s header
		// lists `a.Equals(b)` among the differences that *are* the language.
		//
		// Neutral rather than JavaScript-only, because a method that exists in
		// one language is the drift this layer was built to end - and on the Luau
		// side it is simply a second, longer spelling of `==`.
		void Equals(ScriptCall &call) {
			call.ReturnBoolean(call.Subject() == call.AsInstance(0));
		}

		// --- the players ------------------------------------------------------
		//
		// **On `Instance` like everything else here, and declared on `Players` and
		// `Player` in the binding file.** That is this engine's existing shape
		// rather than a new decision - `GetPlayers` has always been an instance
		// method that happens to be useful on one instance - and the type
		// declarations are where an author is told which one to call it on.
		//
		// **Written once, which is the whole point of the layer they are the
		// first new members of.** Before it these would have been two functions
		// each, in two files, in two calling conventions, and the pair would have
		// drifted the way the previous nine did.

		// `Players:GetPlayers()`
		//
		// **The `Player` children of the receiver, which on `Players` is the
		// answer Roblox gives and on anything else is an empty list.** Filtered
		// rather than returning every child, because `Players` is an ordinary
		// container: a `Folder` somebody parented there is not a player, and a
		// list that included it is a list every caller has to re-filter.
		//
		// **Neutral since v0.17, and it was the last twin in the pair this layer
		// exists to end.** It was a `lua_CFunction` in `LuauInstances.cpp` and a
		// `JSCFunction` in `JsSurface.cpp` - two walks of one container, in two
		// calling conventions, which is exactly the drift `ScriptCall.hpp`
		// opens by describing.
		void GetPlayers(ScriptCall &call) {
			const ecs::Store &store = call.World();
			const ecs::ClassId player = scene::PlayerClass();

			std::vector<ecs::Entity> players;
			store.EachChild(call.Subject(), [&](ecs::Entity child) {
				if (store.IsA(child, player)) {
					players.push_back(child);
				}
			});

			call.ReturnInstances(players);
		}

		// `Players:GetPlayerByUserId(userId)`
		//
		// **Nil for a number nobody holds**, which is Roblox's answer: a game
		// asking about somebody who has already left wants `if player then`
		// rather than an error, and that is the same shape
		// `GetPlayerFromCharacter` beside it answers with.
		void GetPlayerByUserId(ScriptCall &call) {
			call.ReturnInstance(scene::PlayerByUserId(call.World(), static_cast<int64_t>(call.AsNumber(0))));
		}

		// `Players:GetPlayerFromCharacter(model)`
		//
		// **The player whose roster keeps the model**, which is `scene::PlayerOf`
		// and the one record of who keeps what. An idle roster entry answers its
		// player too.
		void GetPlayerFromCharacter(ScriptCall &call) {
			// **Nil for an NPC, which is Roblox's answer too.** A game asking
			// "whose is this" about a wandering monster wants nil rather than an
			// error - `if player then` is how the question is written.
			call.ReturnInstance(scene::PlayerOf(call.World(), call.AsInstance(0)));
		}

		// `Player:LoadCharacter()`
		//
		// **Roblox's, and it destroys the old body first** - `scene::LoadCharacter`
		// carries that rule and this is the binding it never had. A game could
		// spawn a player only by whatever its host happened to do at admission; a
		// script had no way to respawn anybody.
		//
		// **Where it spawns is `scene::FindSpawn`'s business**, which is a part
		// named `SpawnLocation` if the world has one and the origin otherwise.
		// Roblox takes no argument here either.
		void LoadCharacter(ScriptCall &call) {
			// **The model is returned, where Roblox returns nothing.** A script
			// that has just made a body almost always wants it - the alternative
			// is reading `player.Character` on the next line and hoping the
			// assignment has landed - and a caller ignoring the answer reads
			// exactly as Roblox's does.
			//
			// Null in a split world when another shard has the player or makes the
			// character. It comes some ticks later, and `CharacterAdded` says so.
			if (AskForCharacter(call.World(), call.Subject())) return call.ReturnInstance(ecs::NULL_ENTITY);
			const Entity character = scene::LoadCharacter(call.World(), call.Subject());
			if (character != ecs::NULL_ENTITY) {
				(void)ResetPlayerGui(call.World(), call.Subject());
				const auto *local = call.World().Resource<scene::LocalPlayer>();
				if (local != nullptr && local->Instance == call.Subject())
					(void)gui::RefreshPlayerGuiProjection(call.World(), call.Subject(), character);
			}
			call.ReturnInstance(character);
		}

		// `instance:CutTo(frame)`: a camera, a part or a model is there at once, and is not
		// drawn on the way. Says whether it could be placed.
		void CutTo(ScriptCall &call) {
			if (call.World().Has<scene::Camera>(call.Subject())) {
				RequireOwnedMutation(call, call.Subject());
				call.ReturnBoolean(scene::CutCamera(call.World(), call.Subject(), call.AsCFrame(0)));
				return;
			}
			RequireOwnedMutation(call, call.Subject());
			// Also what hangs on it from outside: a weld gives no right to a part.
			for (const Entity held : scene::HeldTogether(call.World(), call.Subject()))
				RequireOwnedMutation(call, held);
			call.ReturnBoolean(scene::CutTo(call.World(), call.Subject(), call.AsCFrame(0)));
		}

		// `renderCamera:Render()`: asks for one picture, drawn before the next frame.
		void RenderCameraOnce(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!scene::RequestCameraRender(call.World(), call.Subject()))
				call.Raise("Render needs a RenderCamera");
		}

		// `camera:ViewportPointToRay(x, y, depth?)`: the unit ray from the eye
		// through one pixel, starting `depth` metres out. Pixels are
		// `GetMouseLocation`'s, so a pointer maps straight into the world.
		//
		// `ScreenPointToRay` is not here: it subtracts the GUI inset, which is a
		// fact about the host's `gui::Screen` that this layer cannot name.
		void ViewportPointToRay(ScriptCall &call) {
			scene::CameraViewport viewport;
			if (!scene::ResolveCameraViewport(call.World(), call.Subject(), viewport)) {
				call.Raise("ViewportPointToRay needs a Camera");
			}
			const double depth = call.Arguments() > 2 && !call.IsNil(2) ? call.AsNumber(2) : 0.0;
			call.ReturnRay(
				scene::ViewportPointToRay(
					viewport,
					core::Vector2{static_cast<float>(call.AsNumber(0)), static_cast<float>(call.AsNumber(1))},
					static_cast<float>(depth)
				)
			);
		}

		// Humanoid:AddAccessory uses the same authority and matching rules as C++.
		void AddAccessory(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireOwnedSubtree(call, call.AsInstance(0));
			const auto &store = call.World();
			const Entity character = store.ParentOf(call.Subject());
			const auto *rig = store.Get<scene::Character>(character);
			const Entity accessory = call.AsInstance(0);
			call.ReturnBoolean(
				rig && rig->Humanoid == call.Subject() &&
				scene::EquipAccessory(call.World(), character, accessory)
			);
		}

		// --- the tags ---------------------------------------------------------
		//
		// **Roblox puts these on `CollectionService` and they are methods here**,
		// which is the one place this binding departs from that vocabulary
		// deliberately. A service would need a world to be found through, and the
		// thing being tagged is already in hand; `scene::AddTag` takes the store
		// and the entity and there is nothing a service would add but a lookup.
		//
		// `AddTag` answers `false` when the world's tag table is full - see
		// `TagTable::MAXIMUM` - rather than raising, because a scene that has run
		// out of tags is a scene mistake and not a script one, and a script that
		// wanted to know can read the answer.

		// `instance:AddTag(name)`
		void AddTag(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			call.ReturnBoolean(scene::AddTag(call.World(), call.Subject(), Name(call.AsString(0))));
		}

		// `instance:RemoveTag(name)`
		void RemoveTag(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			call.ReturnBoolean(scene::RemoveTag(call.World(), call.Subject(), call.AsKnownName(0)));
		}

		// `instance:HasTag(name)`
		void HasTag(ScriptCall &call) {
			call.ReturnBoolean(scene::HasTag(call.World(), ScriptReadSubject(call), call.AsKnownName(0)));
		}

		// `instance:GetTags()` - every tag this instance carries, sorted.
		//
		// **Roblox has this on `Instance` and this engine only had it on the
		// service.** `CollectionService:GetTags(instance)` answered the same
		// question and `AddTag`, `RemoveTag` and `HasTag` were already on both,
		// so the instance surface was three quarters of a pair - which is the
		// shape a script copied from a Roblox place trips over.
		//
		// Empty for an instance never tagged and for a world nothing has
		// tagged. Both are "this instance carries nothing", which is what was
		// asked.
		void GetTags(ScriptCall &call) {
			const ecs::Store &store = call.World();
			const scene::Tags *tags = store.Get<scene::Tags>(ScriptReadSubject(call));
			const scene::TagTable *table = store.Resource<scene::TagTable>();
			if (tags == nullptr || table == nullptr) {
				call.ReturnStrings({});
				return;
			}

			// `Describe` hands them back in bit order, which is registration
			// order; sorting is what makes the answer independent of which
			// script ran first - the same rule `CollectionService:GetTags` keeps.
			std::vector<Name> names = table->Describe(tags->Mask);
			std::sort(names.begin(), names.end(), [](const Name &left, const Name &right) {
				return left.Text() < right.Text();
			});

			std::vector<std::string_view> spellings;
			spellings.reserve(names.size());
			for (const Name &name : names) {
				spellings.push_back(name.Text());
			}

			call.ReturnStrings(spellings);
		}

		Name ImageGraphArgumentName(ScriptCall &call, size_t index) {
			const auto text = call.AsString(index);
			if (!scene::ImageGraphTokenValid(text))
				call.Raise("image graph names must be bounded portable tokens");
			return Name(text);
		}
		void RequireImageGraph(ScriptCall &call) {
			if (call.World().Get<scene::ImageGraph>(call.Subject()) == nullptr)
				call.Raise("method needs an ImageGraph");
		}
		void ImageGraphSetInput(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireImageGraph(call);
			const Name name = ImageGraphArgumentName(call, 0);
			const uint32_t revision = call.World().Get<scene::ImageGraph>(call.Subject())->Revision;
			bool accepted = false;
			if (call.IsNil(1))
				accepted = scene::ResetImageGraphInput(call.World(), call.Subject(), name);
			else {
				AttributeValue value;
				call.ReadAttribute(1, value);
				scene::ImageGraphInput input;
				input.Name = name;
				switch (value.Type) {
				case ecs::PropertyType::Bool:
					input.Kind = scene::ImageGraphInputKind::Boolean;
					input.Boolean = value.Bool;
					break;
				case ecs::PropertyType::Int32:
					input.Number = value.Int32;
					break;
				case ecs::PropertyType::Int64:
					input.Number = static_cast<double>(value.Int64);
					break;
				case ecs::PropertyType::Float:
					input.Number = value.Float;
					break;
				case ecs::PropertyType::Double:
					input.Number = value.Double;
					break;
				case ecs::PropertyType::Color3: {
					input.Kind = scene::ImageGraphInputKind::Colour;
					const std::array channels{value.Color3.R, value.Color3.G, value.Color3.B};
					for (size_t channel = 0; channel < channels.size(); ++channel) {
						const double channelValue = channels[channel];
						if (!std::isfinite(channelValue) || channelValue < 0 || channelValue > 1)
							call.Raise("image graph colours must be finite and within 0..1");
						input.Colour[channel] = static_cast<uint8_t>(std::lround(channelValue * 255));
					}
					break;
				}
				case ecs::PropertyType::String:
					input.Kind = scene::ImageGraphInputKind::String;
					input.String = std::move(value.String);
					break;
				default:
					call.Raise("image graph inputs accept number, boolean, Color3 or string");
				}
				accepted = scene::SetImageGraphInput(call.World(), call.Subject(), input);
			}
			if (!accepted) call.Raise("image graph input write refused");
			if (call.World().Get<scene::ImageGraph>(call.Subject())->Revision != revision)
				call.Changes().Record(call.Subject(), Name("Inputs"));
		}
		void ImageGraphGetInput(ScriptCall &call) {
			RequireImageGraph(call);
			scene::ImageGraphInput input;
			if (!scene::GetImageGraphInput(
					call.World(), call.Subject(), ImageGraphArgumentName(call, 0), input
				)) {
				call.ReturnNil();
				return;
			}
			AttributeValue value;
			switch (input.Kind) {
			case scene::ImageGraphInputKind::Number:
				value.Type = ecs::PropertyType::Double;
				value.Double = input.Number;
				break;
			case scene::ImageGraphInputKind::Boolean:
				value.Type = ecs::PropertyType::Bool;
				value.Bool = input.Boolean;
				break;
			case scene::ImageGraphInputKind::Colour:
				value.Type = ecs::PropertyType::Color3;
				value.Color3 = core::Color3::FromLinear(
					input.Colour[0] / 255.0f, input.Colour[1] / 255.0f, input.Colour[2] / 255.0f
				);
				break;
			case scene::ImageGraphInputKind::String:
				value.Type = ecs::PropertyType::String;
				value.String = input.String;
				break;
			}
			call.ReturnAttribute(value);
		}
		// `graph:SetGraphDocument(json)`: admits a graph authored at runtime with the same
		// reader and checks as cooked content, then stores it in place of `Graph`. Nil
		// clears it. No cook or publish step; local editable images and meshes are allowed.
		void ImageGraphSetDocument(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireImageGraph(call);
			const std::string document = call.IsNil(0) ? std::string() : call.AsString(0);
			if (!document.empty()) {
				imagegraph::Document admitted;
				imagegraph::Diagnostic diagnostic;
				if (!imagegraph::AdmitRuntimeDocument(document, admitted, diagnostic)) {
					const std::string message = "image graph document refused: " +
												(diagnostic.Node.empty() ? "" : diagnostic.Node + ": ") +
												diagnostic.Message;
					call.Raise(message.c_str());
				}
			}
			const uint32_t revision = call.World().Get<scene::ImageGraph>(call.Subject())->Revision;
			if (!scene::SetImageGraphDocument(call.World(), call.Subject(), document))
				call.Raise("image graph document write refused");
			if (call.World().Get<scene::ImageGraph>(call.Subject())->Revision != revision)
				call.Changes().Record(call.Subject(), Name("GraphDocument"));
		}
		// `imageGraph:ClearCache()`: hosts drop every cached image of this graph and
		// evaluate it again from scratch on their next scan.
		void ImageGraphClearCache(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireImageGraph(call);
			if (!scene::ClearImageGraphCache(call.World(), call.Subject()))
				call.Raise("image graph cache clear refused");
		}
		void ImageGraphGetDocument(ScriptCall &call) {
			RequireImageGraph(call);
			call.ReturnString(call.World().Get<scene::ImageGraph>(call.Subject())->Document);
		}
		void ImageGraphGetImage(ScriptCall &call) {
			RequireImageGraph(call);
			const auto output = call.IsNil(0) ? Name{} : ImageGraphArgumentName(call, 0);
			const auto image = scene::ImageGraphContentName(call.World(), call.Subject(), output);
			if (!image.IsValid())
				call.Raise(
					"image graph has no asset or document, an invalid output or a duplicate instance key"
				);
			call.ReturnString(image.Text());
		}

		// `graph:ReadImage(output?)` and `editableImage:ReadImage()`: the texels as a buffer,
		// or nil when the graph cannot be evaluated here. A graph's bytes follow its output
		// format (RGBA8, R16F or RGBA16F, little-endian, top row first) from the CPU
		// evaluator, so two runs give the same bytes. Synchronous: it costs the whole bake.
		void ReadImage(ScriptCall &call) {
			if (call.World().Get<scene::EditableImage>(call.Subject()) != nullptr) {
				call.ReturnBytes(scene::EditableImageToBuffer(call.World(), call.Subject()));
				return;
			}
			RequireImageGraph(call);
			const std::string output =
				call.IsNil(0) ? std::string() : std::string(ImageGraphArgumentName(call, 0).Text());
			imagegraph::Image image;
			imagegraph::Diagnostic diagnostic;
			if (!ReadImageGraph(call.World(), call.Subject(), output, image, diagnostic)) {
				call.ReturnNil();
				return;
			}
			call.ReturnBytes(image.Pixels);
		}

		// One slot value from a `{ [1001] = contentId }` table; empty clears.
		Name ComposeTiles(ScriptCall &call, const ScriptValue &table, const std::string &method) {
			if (table.Tag != ValueTag::Map && !(table.Tag == ValueTag::Array && table.Items.empty()))
				call.Raise((method + " takes a table of tile numbers to content ids").c_str());
			std::vector<scene::UdimTile> tiles;
			for (const auto &[key, value] : table.Entries) {
				uint32_t tile = 0;
				const auto parsed = std::from_chars(key.data(), key.data() + key.size(), tile);
				if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() ||
					tile < scene::UDIM_FIRST_TILE || tile > scene::UDIM_LAST_TILE ||
					value.Tag != ValueTag::String || value.Text.empty())
					call.Raise((method + " needs tiles 1001 to 1100 mapped to content ids").c_str());
				tiles.push_back({static_cast<uint16_t>(tile), Name(value.Text)});
			}
			const std::string composed = scene::ComposeTileSet(tiles);
			if (!tiles.empty() && composed.empty())
				call.Raise((method + " refused a content id holding '|'").c_str());
			return Name(composed);
		}

		// `material:SetTileTextures(slot, { [1001] = contentId, ... })`: writes a UDIM set
		// into one texture slot (`ColorMap`, `NormalMap`, ...) as the slot's value, so it
		// replicates and saves like a single name. Nil or an empty table clears the slot.
		void SetTileTextures(ScriptCall &call) {
			static constexpr std::array<std::string_view, 11> SLOTS{
				"ColorMap",
				"NormalMap",
				"RoughnessMap",
				"MetalnessMap",
				"OcclusionMap",
				"HeightMap",
				"EmissiveMap",
				"PackedPbrMap",
				"ScatterMap",
				"MaterialTexture0",
				"MaterialTexture1"
			};
			if (call.World().Get<scene::MaterialRef>(call.Subject()) == nullptr)
				call.Raise(
					"SetTileTextures needs a Material: a part has no texture slots, so call it on the "
					"Material the part wears"
				);
			const std::string slot = call.AsString(0);
			if (std::find(SLOTS.begin(), SLOTS.end(), slot) == SLOTS.end())
				call.Raise("SetTileTextures needs a texture slot such as ColorMap or NormalMap");
			const ecs::PropertyDescriptor *property = ScriptableProperty(call.World(), call.Subject(), slot);
			if (property == nullptr || !property->Writable || property->Type != ecs::PropertyType::Name)
				call.Raise(("SetTileTextures cannot write " + slot).c_str());
			Name value;
			if (!call.IsNil(1)) {
				ScriptValue table;
				CodecStatus why{};
				if (!call.ReadValue(1, table, why))
					call.Raise("SetTileTextures takes a table of tile numbers to content ids");
				value = ComposeTiles(call, table, "SetTileTextures");
			}
			if (!WriteInstanceProperty(
					call.World(), call.Subject(), *property, &value, sizeof(value), ClientExecution(call)
				))
				call.Raise("SetTileTextures could not write the slot");
		}

		using LayoutHeld = std::shared_ptr<const scene::MaterialLayout>;

		// What the shader of that name declares. Raises when the world has none.
		LayoutHeld LayoutNamed(ScriptCall &call, const Name &shader) {
			LayoutHeld layout = scene::ShaderLayoutOf(call.World(), shader);
			if (layout == nullptr)
				call.Raise(("no ShaderScript named '" + std::string(shader.Text()) + "'").c_str());
			return layout;
		}

		// The part a material method is about, and the layout of the shader its
		// `Material` and layers give it.
		std::pair<ecs::Entity, LayoutHeld> MaterialSubject(ScriptCall &call) {
			ecs::Store &world = call.World();
			const ecs::Entity part = call.Subject();
			if (world.Get<scene::SurfaceAppearance>(part) == nullptr)
				call.Raise("a material value needs a part or a Material");
			const Name shader = scene::MaterialShaderOf(world, scene::MaterialOf(world, part));
			// The base's own values come first in a layer stack, at the same floats,
			// so they resolve even before the stack is composed.
			const Name effective = world.Get<scene::SurfaceAppearance>(part)->Shader;
			const bool layered = effective.Text().starts_with("layers/");
			if (!shader.IsValid() && !layered) call.Raise("the part has no Material with a Shader");
			LayoutHeld own = shader.IsValid() ? LayoutNamed(call, shader) : nullptr;
			if (!layered) return {part, std::move(own)};
			const LayoutHeld stack = scene::ShaderLayoutOf(world, effective);
			scene::MaterialLayout both = own != nullptr ? *own : scene::MaterialLayout{};
			if (stack != nullptr) {
				for (const auto &parameter : stack->Parameters)
					if (both.Find(parameter.Name) == nullptr) both.Parameters.push_back(parameter);
				for (size_t slot = both.Textures.size(); slot < stack->Textures.size(); ++slot)
					both.Textures.push_back(stack->Textures[slot]);
			}
			return {part, std::make_shared<const scene::MaterialLayout>(std::move(both))};
		}

		// Writes one property of `part` the way a script's own assignment would.
		void WriteMaterialProperty(
			ScriptCall &call, ecs::Entity part, std::string_view name, const void *value, size_t size
		) {
			const ecs::PropertyDescriptor *property = ScriptableProperty(call.World(), part, name);
			if (property == nullptr ||
				!WriteInstanceProperty(call.World(), part, *property, value, size, ClientExecution(call)))
				call.Raise("the part refused the material value");
		}

		// The numbers a script value carries, or zero of them.
		size_t MaterialValueOf(const ecs::AttributeValue &value, std::array<float, 4> &out) {
			switch (value.Type) {
			case ecs::PropertyType::Int32:
				out[0] = static_cast<float>(value.Int32);
				return 1;
			case ecs::PropertyType::Int64:
				out[0] = static_cast<float>(value.Int64);
				return 1;
			case ecs::PropertyType::Float:
				out[0] = value.Float;
				return 1;
			case ecs::PropertyType::Double:
				out[0] = static_cast<float>(value.Double);
				return 1;
			case ecs::PropertyType::Bool:
				out[0] = value.Bool ? 1.0f : 0.0f;
				return 1;
			case ecs::PropertyType::Vector2:
				out = {value.Vector2.X, value.Vector2.Y};
				return 2;
			case ecs::PropertyType::Vector3:
				out = {value.Vector3.X, value.Vector3.Y, value.Vector3.Z};
				return 3;
			case ecs::PropertyType::Color3:
				out = {value.Color3.R, value.Color3.G, value.Color3.B};
				return 3;
			case ecs::PropertyType::Rect:
				out = {value.Rect.Min.X, value.Rect.Min.Y, value.Rect.Max.X, value.Rect.Max.Y};
				return 4;
			default:
				return 0;
			}
		}

		// The numbers argument 1 holds for `parameter`, or none to clear it.
		size_t ReadMaterialValue(
			ScriptCall &call, const scene::MaterialParameter &parameter, std::array<float, 4> &values
		) {
			if (call.IsNil(1)) return 0;
			ecs::AttributeValue value;
			call.ReadAttribute(1, value);
			const size_t count = MaterialValueOf(value, values);
			if (count != parameter.Components)
				call.Raise(("'" + parameter.Name + "' takes " + std::to_string(parameter.Components) +
							" number(s)")
							   .c_str());
			return count;
		}

		// The layout of the shader the `Material` a method is called on draws with.
		LayoutHeld MaterialOwnLayout(ScriptCall &call) {
			const Name shader = scene::MaterialShaderOf(call.World(), call.Subject());
			if (!shader.IsValid()) call.Raise("the Material has no Shader");
			return LayoutNamed(call, shader);
		}

		// Puts the call's value into `values` and writes them all as `property` of
		// `target`. Values that stand already are left alone, since telling a shader
		// what it knows is most of what a script does each tick.
		void WriteMaterialParameter(
			ScriptCall &call,
			ecs::Entity target,
			std::string_view property,
			const scene::MaterialLayout &layout,
			const std::string &name,
			std::span<const float, scene::MAX_MATERIAL_FLOATS> values,
			uint16_t mask
		) {
			const scene::MaterialParameter *parameter = layout.Find(name);
			if (parameter == nullptr) call.Raise(("the shader declares no parameter '" + name + "'").c_str());
			std::array<float, 4> value{};
			const size_t count = ReadMaterialValue(call, *parameter, value);
			scene::SurfaceAppearance held;
			std::ranges::copy(values, std::begin(held.MaterialParameters));
			held.MaterialParameterMask = mask;
			scene::SetMaterialParameter(held, *parameter, value.data(), count);
			if (held.MaterialParameterMask == mask && std::ranges::equal(values, held.MaterialParameters))
				return;
			const std::string encoded = scene::FormatMaterialParameters(held);
			WriteMaterialProperty(call, target, property, &encoded, sizeof(encoded));
		}

		// `part:SetMaterialParameter(name, value)`: one value its shader declared with
		// `#pragma parameter`. Nil goes back to the shader's default. On a
		// `Material` it sets the material's value, which the part's own overrides, and
		// on a `RenderPass` the pass's.
		void SetMaterialParameter(ScriptCall &call) {
			const std::string name = call.AsString(0);
			if (const auto *pass = call.World().Get<scene::RenderPass>(call.Subject())) {
				const LayoutHeld layout = scene::ShaderLayoutOf(call.World(), pass->Shader);
				if (layout == nullptr) call.Raise("the pass names no ShaderScript");
				WriteMaterialParameter(
					call,
					call.Subject(),
					"Parameters",
					*layout,
					name,
					std::span(pass->Parameters),
					pass->ParameterMask
				);
				return;
			}
			if (const auto *material = call.World().Get<scene::MaterialRef>(call.Subject())) {
				const LayoutHeld layout = MaterialOwnLayout(call);
				WriteMaterialParameter(
					call,
					call.Subject(),
					"Parameters",
					*layout,
					name,
					std::span(material->Parameters),
					material->ParameterMask
				);
				return;
			}
			const auto [part, layout] = MaterialSubject(call);
			const auto *appearance = call.World().Get<scene::SurfaceAppearance>(part);
			WriteMaterialParameter(
				call,
				part,
				"MaterialParameters",
				*layout,
				name,
				std::span(appearance->MaterialParameters),
				appearance->MaterialParameterMask
			);
		}

		// `part:SetMaterialTexture(name, content)`: a texture its shader declared with
		// `#pragma texture`, as one content id or a `{ [1001] = id }` UDIM set, or for
		// a `#pragma texture name[N]` array a list of up to N ids. On a
		// `Material` it sets the material's texture, which the part's own overrides.
		void SetMaterialTexture(ScriptCall &call) {
			const std::string name = call.AsString(0);
			const auto *material = call.World().Get<scene::MaterialRef>(call.Subject());
			// A Material holds its own textures; a part, the ones over them.
			const auto [part, layout] = material != nullptr
											? std::pair(call.Subject(), MaterialOwnLayout(call))
											: MaterialSubject(call);
			const int slot = layout->FindTexture(name);
			if (slot < 0) call.Raise(("the shader declares no texture '" + name + "'").c_str());
			Name content;
			if (!call.IsNil(1)) {
				ScriptValue value;
				CodecStatus why{};
				if (!call.ReadValue(1, value, why))
					call.Raise("SetMaterialTexture takes a content id or tiles");
				const uint32_t layers = static_cast<size_t>(slot) < layout->TextureLayers.size()
											? layout->TextureLayers[slot]
											: 0;
				if (layers > 0) {
					// An array takes its layers in order: one id or a list of them.
					std::vector<Name> named;
					if (value.Tag == ValueTag::String) {
						named.emplace_back(value.Text);
					} else if (value.Tag == ValueTag::Array) {
						for (const auto &item : value.Items) {
							if (item.Tag != ValueTag::String || item.Text.empty())
								call.Raise("SetMaterialTexture takes a list of content ids for an array");
							named.emplace_back(item.Text);
						}
					} else {
						call.Raise("SetMaterialTexture takes a list of content ids for an array");
					}
					if (named.size() > layers)
						call.Raise(("'" + name + "' holds " + std::to_string(layers) + " layer(s)").c_str());
					const std::string composed = scene::ComposeLayerSet(named);
					if (composed.empty()) call.Raise("SetMaterialTexture refused a content id holding '|'");
					content = Name(composed);
				} else if (value.Tag == ValueTag::String) {
					content = Name(value.Text);
				} else {
					content = ComposeTiles(call, value, "SetMaterialTexture");
				}
			}
			WriteMaterialProperty(
				call, part, slot == 0 ? "MaterialTexture0" : "MaterialTexture1", &content, sizeof(content)
			);
		}

		// --- the attributes ----------------------------------------------------
		//
		// **The same marshalling as a property and deliberately so.** An
		// attribute and a property are one question - what can userland hold -
		// asked at run time and at declaration time. What differs is that an
		// attribute has no descriptor, so the *type* comes from the script value
		// itself on the way in and from the stored value on the way out, which is
		// why `ScriptCall` carries an `AttributeValue` rather than a byte buffer
		// and a `PropertyType`.

		// Scratch for one attribute call. An `AttributeValue` carries every
		// field, the two sequences among them, so building one per call cost
		// more than the read it carried; neither method below re-enters a VM
		// while it holds this, and each sets or checks `Type` before use.
		AttributeValue &AttributeScratch() {
			thread_local AttributeValue scratch;
			return scratch;
		}

		// `instance:GetAttribute(name)`
		void GetAttribute(ScriptCall &call) {
			const Name name = call.AsKnownName(0);

			AttributeValue &value = AttributeScratch();
			if (!ReadScriptAttribute(call.World(), ScriptReadSubject(call), name, value)) {
				// **Nil for an attribute nobody set**, which is Roblox's answer
				// and the only one a script can act on: an error would make
				// `if part:GetAttribute("Health") then` a crash rather than a
				// test.
				call.ReturnNil();
				return;
			}

			// An `Opaque` value lands as nil through the same door - see
			// `ScriptCall::ReturnAttribute`.
			call.ReturnAttribute(value);
		}

		// `instance:SetAttribute(name, value)`
		//
		// **Omitting the value removes**, which is `SetAttribute(name, nil)` in
		// both languages and the only spelling that takes an attribute back -
		// `ecs::SetAttribute` carries the argument for why removal is not a
		// method of its own.
		void SetAttribute(ScriptCall &call) {
			// Each side has its own attributes on `game`.
			if (call.Subject() != DATA_MODEL) RequireOwnedMutation(call, call.Subject());
			const Name name = call.AsName(0);

			// An `Opaque` value is what `ecs::SetAttribute` reads as remove, and
			// leaving it in place is how a missing argument says it.
			AttributeValue &value = AttributeScratch();
			value.Type = ecs::PropertyType::Opaque;
			if (!call.IsNil(1)) {
				call.ReadAttribute(1, value);
				if (value.Type == ecs::PropertyType::Opaque) {
					call.Raise(
						("SetAttribute: '" + std::string(name.Text()) + "' cannot hold that type").c_str()
					);
				}
			}

			if (!WriteScriptAttribute(call.World(), call.Subject(), name, value)) {
				call.Raise(("could not set attribute '" + std::string(name.Text()) + "'").c_str());
			}

			// **Queued rather than fired**, so an attribute signals on the same
			// barrier a property does and with the same dedup -
			// `ChangeQueue::Record` carries the argument. Each language's pump is
			// what turns this into `.Changed` and into whatever
			// `GetAttributeChangedSignal` connected.
			call.Changes().Record(call.Subject(), name);
		}

		// `instance:GetAttributes()` - every attribute, as a map.
		//
		// Roblox's name and Roblox's shape: a map from name to value rather than
		// an array, because that is what a caller iterates.
		void GetAttributes(ScriptCall &call) {
			// Collected before anything is returned, because the adapter builds
			// the whole map at once - a two-call "open then add" protocol would
			// be state a method body could get wrong, and this is the surface
			// nobody should be able to get wrong twice.
			std::vector<std::pair<Name, AttributeValue>> found;
			for (const Name &name : ScriptAttributeNames(call.World(), ScriptReadSubject(call))) {
				AttributeValue value;
				if (!ReadScriptAttribute(call.World(), ScriptReadSubject(call), name, value)) {
					continue;
				}
				found.emplace_back(name, std::move(value));
			}

			call.ReturnAttributes(found);
		}

		// `instance:GetAttributeChangedSignal(name)`
		void GetAttributeChangedSignal(ScriptCall &call) {
			// **The property-changed signal, keyed by the attribute's name.**
			// `SignalKind::PropertyChanged` already filters by a `core::Name`, and
			// an attribute name and a property name live in the same registry - so
			// a second signal kind would be a second table to fan out from for a
			// filter that already exists.
			//
			// The cost is that an attribute sharing a name with a property fires
			// both listeners. That is a collision an author can see and avoid, and
			// the alternative is a parallel signal path for a case nobody has hit.
			const Name name = call.AsName(0);
			// A replicated value reaches the attribute table without a script
			// write on this VM, so the queue polls its revision as well.
			call.Changes().WatchAttribute(call.World(), call.Subject(), ScriptReadSubject(call), name);
			call.ReturnSignal(SignalKind::PropertyChanged, name);
		}

		// --- the tree ---------------------------------------------------------
		//
		// **Every one of these is a call `Store` already had and a script could
		// not spell**, and every one of them was written twice until v0.18.
		// Nothing new happens in the storage; what is new is that one body
		// answers both languages, so `FindFirstChild("Humanoid", true)` cannot
		// mean two things again.

		// The class an argument names, or an invalid id.
		//
		// **Not raised for, matching `IsA`'s rule below**: a script naming a
		// class this game does not register is asking a question with a correct
		// answer, and every lookup below answers it with "nothing found".
		ecs::ClassId ClassArgument(ScriptCall &call, size_t index) {
			return ecs::Classes::Find(call.AsKnownName(index));
		}

		// `instance:IsA(className)`
		void IsA(ScriptCall &call) {
			if (call.Subject() == DATA_MODEL) {
				call.ReturnBoolean(DataModelIsA(call.AsString(0)));
				return;
			}
			const ecs::ClassId wanted = ClassArgument(call, 0);
			if (!wanted.IsValid()) {
				// False rather than an error, matching Roblox - see
				// `ClassArgument`.
				call.ReturnBoolean(false);
				return;
			}
			call.ReturnBoolean(ecs::Classes::IsA(call.World().ClassOf(ScriptReadSubject(call)), wanted));
		}

		// `instance:Destroy()`
		void Destroy(ScriptCall &call) {
			// Cleanup code destroys a container and then what it held.
			if (!call.World().Alive(call.Subject())) return;
			RequireOwnedSubtree(call, call.Subject());
			const Entity instance = call.Subject();

			// **The signal table is told before the storage is**, and it is told
			// about the whole subtree. `DestroyInstance` takes every descendant,
			// so a connection anywhere under here would otherwise outlive the row
			// it watched: the ref is never given up, so the closure and
			// everything it captured stay alive for the rest of the world's life.
			call.Forget(instance);

			// **Authored, so a fixture refuses.** A script destroying
			// `Lighting` turns every `game:GetService` in the place into a
			// runtime error a long way from the delete that caused it, and
			// `scene::ServiceComponent::Fixture` has said so since v0.7 with
			// nothing reading it.
			if (!call.World().DestroyAuthored(instance)) {
				// **The connections are already given up and that is correct.**
				// `Forget` releases what a script had attached to this instance,
				// and a refused destroy leaves the instance rather than the
				// handlers - which is the same state a script would be in after
				// disconnecting them itself. Re-attaching them would mean the
				// signal table remembering what it had, which is a second
				// record of something the VM owns.
				return;
			}
		}

		// `instance:ClearAllChildren()`
		void ClearAllChildren(ScriptCall &call) {
			RequireOwnedSubtree(call, call.Subject());
			ecs::Store &store = call.World();

			// Collected first. `DestroyInstance` unlinks from the sibling list
			// the walk is standing in, so destroying inside `EachChild` would
			// visit whatever moved into the slot - or nothing.
			std::vector<Entity> children;
			store.EachChild(call.Subject(), [&](Entity child) { children.push_back(child); });

			for (const Entity child : children) {
				// The child's whole subtree, because that is what destroying it
				// takes - forgetting only the child leaves every grandchild's
				// connections pointing at rows that no longer exist.
				call.Forget(child);
				store.DestroyInstance(child);
			}
		}

		// `instance:Clone()`
		//
		// Nil for something unclonable, matching Roblox, and a script can test
		// for it - `ReturnInstance` is what turns a null entity into each
		// language's own nothing.
		void Clone(ScriptCall &call) {
			call.ReturnInstance(CloneScriptInstance(call.World(), call.Subject(), ClientExecution(call)));
		}

		// `instance:GetChildren()`
		void GetChildren(ScriptCall &call) {
			const ecs::Store &store = call.World();

			std::vector<Entity> children;
			EachInstanceChild(
				store, call.Subject(), [&](Entity child) { children.push_back(child); }, ClientExecution(call)
			);

			call.ReturnInstances(children);
		}

		// `instance:GetDescendants()`
		//
		// Depth first, children before grandchildren, which is Roblox's order
		// and the one a script writing a recursive walk by hand would produce.
		void GetDescendants(ScriptCall &call) {
			std::vector<Entity> found;
			EachInstanceDescendant(
				call.World(),
				call.Subject(),
				[&](Entity descendant) { found.push_back(descendant); },
				ClientExecution(call)
			);

			call.ReturnInstances(found);
		}

		// `instance:FindFirstChild(name, recursive)`
		//
		// **The second argument, which both halves used to read and ignore.** A
		// script calling `FindFirstChild("Humanoid", true)` got the non-recursive
		// answer - nil for anything not a direct child - and nothing said so.
		void FindFirstChild(ScriptCall &call) {
			call.ReturnInstance(FindInstanceChild(
				call.World(),
				call.Subject(),
				call.AsString(0),
				call.OptionalBoolean(1, false),
				ClientExecution(call)
			));
		}

		// `instance:WaitForChild(name, timeout)`
		//
		// **The timeout is required, and Roblox's no-timeout form raises rather
		// than waiting for ever.** That is a deliberate divergence from every
		// script that would be ported in, and it is the only honest one
		// available: Roblox's `WaitForChild(name)` waits until the child
		// arrives - warning after five seconds and otherwise never giving up -
		// and a script that waits for ever is a script that never finishes its
		// tick. `Runtime::Run` refuses a suspended thread that nothing will
		// resume, `script/AGENTS.md` records that as a decision rather than a
		// gap, and rule 5 is the whole of the argument: work inside a tick may
		// be parallel, work across ticks may not. A wait with no end is work
		// across an unbounded number of them.
		//
		// **Refused at the call site rather than approximated**, which is
		// `HttpService.cpp`'s and `SoundService.cpp`'s rule applied to an
		// *argument* instead of a member. The two approximations both look
		// reasonable and are worse than a refusal: a silent default timeout
		// gives a script that ported cleanly a nil it never checks for, and a
		// version that returned `FindFirstChild`'s answer immediately
		// typechecks, works in every scene where the child is already there, and
		// answers nil in exactly the case the method exists for.
		//
		// So an author porting a place gets an error naming the fix, once, on
		// the line that needs it - and `mono.tools/bindings` declares the second
		// argument as required, so the Luau and TypeScript halves both refuse it
		// before the script ever runs.
		void WaitForChild(ScriptCall &call) {
			ecs::Store &store = call.World();
			const std::string name = call.AsString(0);

			// **Roblox's own first step, and it is not the cheap version of this
			// method.** A child that is already there is answered on the tick it
			// was asked for; only a miss suspends, which is the half a lookup
			// cannot do. A child that is still arriving is a miss: it would be handed
			// over as nil, and a script that asks until it has one would never yield.
			if (const Entity found =
					FindInstanceChild(store, call.Subject(), name, false, ClientExecution(call));
				found != ecs::NULL_ENTITY && !world::IsArriving(store, found)) {
				call.ReturnInstance(found);
				return;
			}

			if (call.IsNil(1)) {
				call.Raise(
					"WaitForChild needs a timeout in seconds, because this engine has no "
					"unbounded wait: work does not cross a tick here, so pass "
					"WaitForChild(name, seconds) and handle a nil answer"
				);
			}

			// **A deadline in ticks, through the same `TicksFor` `task.wait` and
			// `Debris:AddItem` use.** Seconds is what an author means and what
			// Roblox takes; ticks is what a deadline has to be, or the same
			// script gives up after a different amount of simulation on a busy
			// machine than on an idle one.
			const uint64_t waiter = call.Waiters().Add(
				call.Subject(),
				name,
				call.Clock().Now(store) + call.Clock().CountFor(store, call.AsNumber(1)),
				ClientExecution(call)
			);

			if (waiter == 0) {
				// Refused rather than evicting somebody else's wait - see
				// `ChildWaiters::Add`, which carries the direction and why.
				call.Raise("too many instances are waiting for a child at once");
			}

			call.AwaitChild(waiter);
		}

		Entity FindScriptChild(ScriptCall &call, ecs::ClassId wanted, bool derived, bool recursive) {
			if (!wanted.IsValid()) return ecs::NULL_ENTITY;
			Entity found;
			const auto match = [&](Entity child) {
				if (found != ecs::NULL_ENTITY) return;
				if (derived ? call.World().IsA(child, wanted) : call.World().ClassOf(child) == wanted)
					found = child;
			};
			EachInstanceChild(call.World(), call.Subject(), match, ClientExecution(call));
			if (found == ecs::NULL_ENTITY && recursive)
				EachInstanceDescendant(call.World(), call.Subject(), match, ClientExecution(call));
			return found;
		}

		// `instance:FindFirstChildOfClass(className)`
		void FindFirstChildOfClass(ScriptCall &call) {
			call.ReturnInstance(FindScriptChild(call, ClassArgument(call, 0), false, false));
		}

		// `instance:FindFirstChildWhichIsA(className, recursive)`
		void FindFirstChildWhichIsA(ScriptCall &call) {
			call.ReturnInstance(
				FindScriptChild(call, ClassArgument(call, 0), true, call.OptionalBoolean(1, false))
			);
		}

		// The first child (or descendant, when `recursive`) carrying every component
		// in `wanted`. Children are checked before descendants, as
		// `FindScriptChild` does. A name nothing declared never matches, which is
		// `HasComponent`'s rule: asking is not reaching.
		Entity
		FindChildWithComponents(ScriptCall &call, std::span<const std::string> wanted, bool recursive) {
			std::vector<ecs::ComponentId> ids;
			for (const std::string &name : wanted) {
				const ecs::ComponentId id = ecs::Components::Find(core::FindName(name));
				if (!id.IsValid()) return ecs::NULL_ENTITY;
				ids.push_back(id);
			}
			Entity found;
			const auto match = [&](Entity child) {
				if (found != ecs::NULL_ENTITY) return;
				for (const ecs::ComponentId id : ids) {
					if (!call.World().HasComponent(child, id)) return;
				}
				found = child;
			};
			EachInstanceChild(call.World(), call.Subject(), match, ClientExecution(call));
			if (found == ecs::NULL_ENTITY && recursive)
				EachInstanceDescendant(call.World(), call.Subject(), match, ClientExecution(call));
			return found;
		}

		// `instance:FindFirstChildWhichHasComponent(component, recursive)`
		//
		// `component` is a name such as "scene.Visual", which is also what
		// `EngineComponents.Visual` holds.
		void FindFirstChildWhichHasComponent(ScriptCall &call) {
			const std::string name = call.AsString(0);
			call.ReturnInstance(
				FindChildWithComponents(call, std::span(&name, 1), call.OptionalBoolean(1, false))
			);
		}

		// `instance:FindFirstChildWhichHasComponents({ component... }, recursive)`
		//
		// Matches a child carrying all of the named components. An empty list
		// matches the first child.
		void FindFirstChildWhichHasComponents(ScriptCall &call) {
			ScriptValue list;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, list, why)) call.Raise(Describe(why));
			if (list.Tag != ValueTag::Array && !(list.Tag == ValueTag::Map && list.Entries.empty()))
				call.Raise("FindFirstChildWhichHasComponents takes an array of component names");
			std::vector<std::string> names;
			for (const ScriptValue &item : list.Items) {
				if (item.Tag != ValueTag::String)
					call.Raise("FindFirstChildWhichHasComponents takes an array of component names");
				names.push_back(item.Text);
			}
			call.ReturnInstance(FindChildWithComponents(call, names, call.OptionalBoolean(1, false)));
		}

		Entity FindScriptAncestor(ScriptCall &call, const std::function<bool(Entity)> &matches) {
			for (Entity ancestor = call.World().ParentOf(ScriptReadSubject(call));
				 ancestor != ecs::NULL_ENTITY;
				 ancestor = call.World().ParentOf(ancestor)) {
				if (InstanceVisibleToScript(call.World(), ancestor, ClientExecution(call)) &&
					matches(ancestor))
					return ancestor;
			}
			return ecs::NULL_ENTITY;
		}

		// Answers with the ancestor found, or with `game`, the last one, when
		// nothing nearer matched and it does.
		void ReturnAncestor(ScriptCall &call, Entity found, bool gameMatches) {
			const bool game = found == ecs::NULL_ENTITY && gameMatches &&
							  UnderDataModel(call.World(), ScriptReadSubject(call));
			call.ReturnInstance(game ? DATA_MODEL : found);
		}

		// `instance:FindFirstAncestor(name)`
		void FindFirstAncestor(ScriptCall &call) {
			const Name wanted = call.AsKnownName(0);
			ReturnAncestor(
				call,
				!wanted.IsValid()
					? ecs::NULL_ENTITY
					: FindScriptAncestor(
						  call,
						  [&](Entity ancestor) { return call.World().InstanceNameOf(ancestor) == wanted; }
					  ),
				call.AsString(0) == DATA_MODEL_NAME
			);
		}

		// `instance:FindFirstAncestorOfClass(className)`
		void FindFirstAncestorOfClass(ScriptCall &call) {
			const auto wanted = ClassArgument(call, 0);
			ReturnAncestor(
				call,
				wanted.IsValid()
					? FindScriptAncestor(
						  call, [&](Entity ancestor) { return call.World().ClassOf(ancestor) == wanted; }
					  )
					: ecs::NULL_ENTITY,
				call.AsString(0) == DATA_MODEL_CLASS
			);
		}

		// `instance:FindFirstAncestorWhichIsA(className)`
		void FindFirstAncestorWhichIsA(ScriptCall &call) {
			const auto wanted = ClassArgument(call, 0);
			ReturnAncestor(
				call,
				wanted.IsValid()
					? FindScriptAncestor(
						  call, [&](Entity ancestor) { return call.World().IsA(ancestor, wanted); }
					  )
					: ecs::NULL_ENTITY,
				DataModelIsA(call.AsString(0))
			);
		}

		// `instance:GetFullName()`
		void GetFullName(ScriptCall &call) {
			// A path starts at the service, so `game` is in none but its own.
			call.ReturnString(
				call.Subject() == DATA_MODEL ? std::string(DATA_MODEL_NAME)
											 : call.World().GetFullName(ScriptReadSubject(call))
			);
		}

		// `instance:IsDescendantOf(ancestor)`
		//
		// No case for the workspace, and losing it was the point:
		// `part:IsDescendantOf(workspace)` used to be true for every live
		// instance in the world, because the world was every root's ancestor. It
		// is the real subtree question - the same one the renderer asks - so a
		// script and the render gate cannot disagree about whether something is
		// in the scene. `game` is above every service, so it asks whether an
		// instance is in the tree at all.
		void IsDescendantOf(ScriptCall &call) {
			call.ReturnBoolean(IsScriptDescendantOf(
				call.World(),
				ScriptReadSubject(call),
				InstanceForScriptRead(call.World(), call.AsInstance(0), ClientExecution(call))
			));
		}

		// `instance:IsAncestorOf(descendant)`
		//
		// **Roblox's other half, and this engine only had one of them.**
		// `IsDescendantOf` reversed rather than a second walk: `Store` answers
		// the question one way and asking it the other way round is the same
		// answer with the arguments swapped, so there is nothing here for the
		// two to disagree about.
		void IsAncestorOf(ScriptCall &call) {
			call.ReturnBoolean(IsScriptDescendantOf(
				call.World(),
				InstanceForScriptRead(call.World(), call.AsInstance(0), ClientExecution(call)),
				ScriptReadSubject(call)
			));
		}

		// `instance:GetPropertyChangedSignal(name)`
		void GetPropertyChangedSignal(ScriptCall &call) {
			const std::string field = call.AsString(0);

			// Refused for a property that does not exist, which is the one place
			// a typo in a signal name can still be caught. A signal that silently
			// never fired would be indistinguishable from a value that never
			// changed.
			//
			// **`ScriptableProperty` and not a bare name compare**, which is the
			// behaviour change this method's migration carries: the JavaScript
			// half used to ignore `PropertyDescriptor::Scriptable`, so the two
			// languages disagreed about whether a script may watch a member it
			// cannot read.
			const bool ofGame = call.Subject() == DATA_MODEL &&
								(field == "Name" || field == "ClassName" || field == "Parent");
			if (!ofGame && ScriptableProperty(call.World(), call.Subject(), field) == nullptr) {
				call.Raise(("'" + field + "' is not a valid member of this instance").c_str());
			}

			call.ReturnSignal(SignalKind::PropertyChanged, Name(field));
		}

		// --- the world's sleep -------------------------------------------------

		// `instance:KeepWorldAwake(reason)`
		void KeepWorldAwake(ScriptCall &call) {
			if (ClientExecution(call) || call.World().AdoptOnly())
				call.Raise("world sleep is owned by the server");
			// **The reason is required**, which is the one thing this surface
			// insists on. A world that will not sleep costs a machine until
			// somebody works out what is holding it up, and the answer should be
			// a sentence rather than an entity id - see `scene/Awake.hpp`.
			const Name reason(call.AsString(0));
			if (!scene::KeepWorldAwake(call.World(), call.Subject(), reason)) {
				call.Raise("KeepWorldAwake needs a live instance");
			}
		}

		// `instance:LetWorldSleep()`
		void LetWorldSleep(ScriptCall &call) {
			if (ClientExecution(call) || call.World().AdoptOnly())
				call.Raise("world sleep is owned by the server");
			scene::LetWorldSleep(call.World(), call.Subject());
		}

		// `instance:IsKeepingWorldAwake()`
		void IsKeepingWorldAwake(ScriptCall &call) {
			call.ReturnBoolean(scene::HoldsWorldAwake(call.World(), call.Subject()));
		}

		// --- who simulates a body ----------------------------------------------

		// `instance:SetNetworkOwner(player)`
		//
		// **Roblox's pair, spelled Roblox's way, including the nil.** Passing no
		// argument gives the body back to the server, which is what
		// `SetNetworkOwner(nil)` means there and what a script that has just seen
		// a player leave will reach for.
		//
		// The refusal raises rather than answering `false`, which departs from
		// the tag calls above and for the reason those give: a full tag table is
		// a *scene* running out of room, where handing a body to a `Folder` is a
		// script naming the wrong variable. A silent `false` there is a body
		// nothing simulates and no line of output.
		//
		// **Two things are refused and the message names both**, because a
		// script that gets this wrong is far more likely to have passed a good
		// player and an anchored part than a bad player: ownership decides who
		// runs the physics, and an anchored part has none to run.
		//
		// **`IsNil` first and `AsInstance` second, which is the whole of what
		// made this not a straight lift.** The Luau half raised for a
		// non-instance and the JavaScript half read a null entity out of
		// anything at all, so `SetNetworkOwner(5)` was a refusal in one language
		// and a silent hand-back to the server in the other until a hand-written
		// guard was added beside it. Asking the two questions in this order is
		// one body that refuses in both.
		void SetNetworkOwner(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const Entity player = call.IsNil(0) ? ecs::NULL_ENTITY : call.AsInstance(0);

			if (!scene::SetNetworkOwner(call.World(), call.Subject(), player)) {
				call.Raise("SetNetworkOwner needs a Player or nil, and an unanchored part to hand over");
			}
		}

		// `instance:GetNetworkOwner()`
		//
		// Nil is "the server", which is the same answer Roblox gives and the
		// same answer an unassigned body gives. A script that wants to know which
		// of the two it is asked the wrong question.
		void GetNetworkOwner(ScriptCall &call) {
			call.ReturnInstance(scene::NetworkOwnerOf(call.World(), call.Subject()));
		}

		// A `Vector3` argument, raising with `method`'s own name when the
		// value is not one - `AttributeValue` carries every datatype
		// `ScriptCall::AsCFrame` and its siblings do not, and this is the
		// door onto it for the one that `AddVertex` and its neighbours need.
		core::Vector3 AsVector3(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue value;
			call.ReadAttribute(index, value);
			if (value.Type != ecs::PropertyType::Vector3) {
				call.Raise((std::string(method) + " needs a Vector3").c_str());
			}
			return value.Vector3;
		}

		// The same, for `Vector2`.
		core::Vector2 AsVector2(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue value;
			call.ReadAttribute(index, value);
			if (value.Type != ecs::PropertyType::Vector2) {
				call.Raise((std::string(method) + " needs a Vector2").c_str());
			}
			return value.Vector2;
		}

		// The same, for `Color3`.
		core::Color3 AsColor3(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue value;
			call.ReadAttribute(index, value);
			if (value.Type != ecs::PropertyType::Color3) {
				call.Raise((std::string(method) + " needs a Color3").c_str());
			}
			return value.Color3;
		}

		// `editableMesh:AddVertex(position, normal?, uv?)`
		void EditableMeshAddVertex(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const core::Vector3 position = AsVector3(call, 0, "AddVertex");
			const core::Vector3 normal = call.Arguments() > 1 && !call.IsNil(1)
											 ? AsVector3(call, 1, "AddVertex")
											 : core::Vector3{0.0f, 1.0f, 0.0f};
			const core::Vector2 uv =
				call.Arguments() > 2 && !call.IsNil(2) ? AsVector2(call, 2, "AddVertex") : core::Vector2{};

			const auto id = scene::AddVertex(call.World(), call.Subject(), position, normal, uv);
			if (!id.has_value()) {
				call.Raise("AddVertex needs an EditableMesh");
			}
			call.ReturnNumber(static_cast<double>(*id));
		}

		// `editableMesh:AddTriangle(a, b, c)`
		//
		// **Raises for the wrong instance and returns `nil` for a bad
		// vertex id, and the two are told apart rather than folded
		// together.** The first is a script calling this on something that
		// was never going to work; the second is the ordinary shape of
		// building a mesh from computed indices, where asking "did that
		// work" is ordinary control flow and not a bug to stop the script
		// over.
		void EditableMeshAddTriangle(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("AddTriangle needs an EditableMesh");
			}

			const auto a = static_cast<uint32_t>(call.AsNumber(0));
			const auto b = static_cast<uint32_t>(call.AsNumber(1));
			const auto c = static_cast<uint32_t>(call.AsNumber(2));

			const auto id = scene::AddTriangle(call.World(), call.Subject(), a, b, c);
			if (!id.has_value()) {
				call.ReturnNil();
				return;
			}
			call.ReturnNumber(static_cast<double>(*id));
		}

		// `editableMesh:RemoveTriangle(id)`
		//
		// **Returns whether it removed one, and does not raise on a
		// range failure** - `RemoveTriangle`'s own header explains the
		// swap-and-pop this can otherwise silently walk into, and a script
		// asking "did that work" is the ordinary way to stay clear of it.
		void EditableMeshRemoveTriangle(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const auto id = static_cast<uint32_t>(call.AsNumber(0));
			call.ReturnBoolean(scene::RemoveTriangle(call.World(), call.Subject(), id));
		}

		// `editableMesh:SetVertexPosition(id, position)`
		void EditableMeshSetVertexPosition(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const auto id = static_cast<uint32_t>(call.AsNumber(0));
			const core::Vector3 position = AsVector3(call, 1, "SetVertexPosition");
			call.ReturnBoolean(scene::SetVertexPosition(call.World(), call.Subject(), id, position));
		}

		// `editableMesh:SetVertexNormal(id, normal)`
		void EditableMeshSetVertexNormal(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const auto id = static_cast<uint32_t>(call.AsNumber(0));
			const core::Vector3 normal = AsVector3(call, 1, "SetVertexNormal");
			call.ReturnBoolean(scene::SetVertexNormal(call.World(), call.Subject(), id, normal));
		}

		// `editableMesh:SetVertexUV(id, uv)`
		void EditableMeshSetVertexUV(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const auto id = static_cast<uint32_t>(call.AsNumber(0));
			const core::Vector2 uv = AsVector2(call, 1, "SetVertexUV");
			call.ReturnBoolean(scene::SetVertexUV(call.World(), call.Subject(), id, uv));
		}

		// `editableMesh:SetVertexColor(id, colour, alpha?)`
		void EditableMeshSetVertexColor(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const auto id = static_cast<uint32_t>(call.AsNumber(0));
			const core::Color3 colour = AsColor3(call, 1, "SetVertexColor");
			const float alpha =
				call.Arguments() > 2 && !call.IsNil(2) ? static_cast<float>(call.AsNumber(2)) : 0.0f;
			call.ReturnBoolean(scene::SetVertexColor(call.World(), call.Subject(), id, colour, alpha));
		}

		// `editableMesh:SetGeometry(vertices, indices)`
		//
		// One VM crossing for a complete mesh. Preparation happens in the runtime's
		// deterministic mesh batch and the world row is changed once, on its owner
		// thread, after the target revision is checked.
		void EditableMeshSetGeometry(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("SetGeometry needs an EditableMesh");
			}

			scene::EditableMeshGeometry geometry;
			call.ReadEditableMeshGeometry(0, geometry);
			call.AwaitEditableMesh(std::move(geometry));
		}

		ScriptValue NumberArray(std::span<const float> values) {
			ScriptValue out(ValueTag::Array);
			out.Items.reserve(values.size());
			for (const float v : values) {
				ScriptValue item(ValueTag::Number);
				item.Number = v;
				out.Items.push_back(std::move(item));
			}
			return out;
		}

		// `editableMesh:ToGltf()` -> buffer?: the mesh (positions, normals, UVs,
		// indices, and its skin where it has one) as a one-mesh `.glb`, or nil
		// when it has no triangles. A skin's skeleton takes each slot's name,
		// parent, rest and bind from the bones of the rig the mesh sits under;
		// a slot no bone fills is a root at the origin.
		void EditableMeshToGltf(ScriptCall &call) {
			const scene::EditableMesh *mesh = call.World().Get<scene::EditableMesh>(call.Subject());
			if (mesh == nullptr) call.Raise("ToGltf needs an EditableMesh");
			if (mesh->Positions.empty() || mesh->Indices.size() < 3) {
				call.ReturnNil();
				return;
			}
			std::vector<float> positions, normals, uvs, indices, joints, weights;
			for (const core::Vector3 &p : mesh->Positions)
				positions.insert(positions.end(), {p.X, p.Y, p.Z});
			if (mesh->Normals.size() == mesh->Positions.size())
				for (const core::Vector3 &n : mesh->Normals)
					normals.insert(normals.end(), {n.X, n.Y, n.Z});
			if (mesh->UVs.size() == mesh->Positions.size())
				for (const core::Vector2 &uv : mesh->UVs)
					uvs.insert(uvs.end(), {uv.X, uv.Y});
			for (const uint32_t i : mesh->Indices)
				indices.push_back(float(i));

			// The skeleton spans every slot a vertex weights and every slot the
			// parent rig declares.
			size_t jointCount = 0;
			if (mesh->Joints.size() == mesh->Positions.size() &&
				mesh->Weights.size() == mesh->Positions.size())
				for (size_t v = 0; v < mesh->Joints.size(); ++v)
					for (size_t slot = 0; slot < 4; ++slot)
						if (mesh->Weights[v][slot] > 0.0f)
							jointCount = std::max(jointCount, size_t(mesh->Joints[v][slot]) + 1);
			const ecs::Entity rig = call.World().ParentOf(call.Subject());
			const scene::Skeleton *rigSkeleton =
				rig == ecs::NULL_ENTITY ? nullptr : call.World().Get<scene::Skeleton>(rig);
			if (jointCount > 0 && rigSkeleton != nullptr)
				jointCount = std::max<size_t>(jointCount, rigSkeleton->JointCount);
			ScriptValue skeleton(ValueTag::Array);
			if (jointCount > 0) {
				for (size_t v = 0; v < mesh->Joints.size(); ++v) {
					for (size_t slot = 0; slot < 4; ++slot) {
						const float weight = mesh->Weights[v][slot];
						joints.push_back(weight > 0.0f ? float(mesh->Joints[v][slot]) : 0.0f);
						weights.push_back(weight > 0.0f ? weight : 0.0f);
					}
				}
				auto joint = [](std::string jointName,
								double parent,
								const core::CFrame &rest,
								const core::CFrame &world) {
					ScriptValue out(ValueTag::Map);
					ScriptValue text(ValueTag::String);
					text.Text = std::move(jointName);
					out.Entries.emplace_back("Name", std::move(text));
					ScriptValue number(ValueTag::Number);
					number.Number = parent;
					out.Entries.emplace_back("Parent", std::move(number));
					ScriptValue restFrame(ValueTag::CFrame);
					restFrame.Frame = rest;
					out.Entries.emplace_back("Rest", std::move(restFrame));
					ScriptValue worldFrame(ValueTag::CFrame);
					worldFrame.Frame = world;
					out.Entries.emplace_back("World", std::move(worldFrame));
					return out;
				};
				for (size_t slot = 0; slot < jointCount; ++slot)
					skeleton.Items.push_back(joint("Joint" + std::to_string(slot), -1, {}, {}));
				if (rigSkeleton != nullptr) {
					call.World().EachDescendant(rig, [&](ecs::Entity descendant) {
						const scene::Bone *bone = call.World().Get<scene::Bone>(descendant);
						if (bone == nullptr || bone->Joint >= jointCount) return;
						const double parent =
							bone->ParentJoint < bone->Joint ? double(bone->ParentJoint) : -1.0;
						skeleton.Items[bone->Joint] = joint(
							std::string(call.World().InstanceNameOf(descendant).Text()),
							parent,
							bone->Rest,
							bone->InverseBind.Inverse()
						);
					});
				}
			}

			ScriptValue entry(ValueTag::Map);
			ScriptValue name(ValueTag::String);
			name.Text = std::string(call.World().InstanceNameOf(call.Subject()).Text());
			entry.Entries.emplace_back("Name", std::move(name));
			entry.Entries.emplace_back("Positions", NumberArray(positions));
			if (!normals.empty()) entry.Entries.emplace_back("Normals", NumberArray(normals));
			if (!uvs.empty()) entry.Entries.emplace_back("Uvs", NumberArray(uvs));
			if (jointCount > 0) {
				entry.Entries.emplace_back("Joints", NumberArray(joints));
				entry.Entries.emplace_back("Weights", NumberArray(weights));
			}
			entry.Entries.emplace_back("Indices", NumberArray(indices));
			ScriptValue meshes(ValueTag::Array);
			meshes.Items.push_back(std::move(entry));
			ScriptValue scene(ValueTag::Map);
			scene.Entries.emplace_back("Meshes", std::move(meshes));
			if (jointCount > 0) scene.Entries.emplace_back("Skeleton", std::move(skeleton));
			std::vector<std::byte> out;
			std::string failure;
			if (!gltf::Encode(scene, out, failure)) {
				call.ReturnNil();
				return;
			}
			call.ReturnBytes(out);
		}

		// `editableMesh:FromGltf(bytes, mesh?)` -> boolean: replaces the geometry
		// with mesh `mesh` (from 0, default 0; one entry per primitive) of a
		// `.glb`: positions, normals, UVs, indices and its first skin set's
		// joints and weights. A weighted joint past `MAX_JOINTS` refuses.
		void EditableMeshFromGltf(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr)
				call.Raise("FromGltf needs an EditableMesh");
			const auto bytes = call.AsBytes(0, size_t(256) << 20);
			size_t which = 0;
			if (call.Arguments() > 1 && !call.IsNil(1)) {
				const double value = call.AsNumber(1);
				if (!(value >= 0) || value > 1e6 || std::floor(value) != value)
					call.Raise("mesh must be a whole number from 0");
				which = size_t(value);
			}
			gltf::Parts parts;
			ScriptValue scene;
			std::string failure;
			if (!gltf::Split(bytes, parts, failure) || !gltf::DecodeScene(parts, 1.0, scene, failure)) {
				call.ReturnBoolean(false);
				return;
			}
			auto field = [](const ScriptValue &map, std::string_view name) -> const ScriptValue * {
				for (const auto &[key, value] : map.Entries)
					if (key == name) return &value;
				return nullptr;
			};
			const ScriptValue *meshes = field(scene, "Meshes");
			if (meshes == nullptr || which >= meshes->Items.size()) {
				call.ReturnBoolean(false);
				return;
			}
			const ScriptValue &entry = meshes->Items[which];
			auto numbers = [&](std::string_view name) {
				std::vector<double> out;
				if (const ScriptValue *list = field(entry, name))
					for (const ScriptValue &item : list->Items)
						out.push_back(item.Number);
				return out;
			};
			const std::vector<double> positions = numbers("Positions"), normals = numbers("Normals"),
									  uvs = numbers("Uvs"), indices = numbers("Indices"),
									  joints = numbers("Joints"), weights = numbers("Weights");
			const size_t count = positions.size() / 3;
			if (count == 0) {
				call.ReturnBoolean(false);
				return;
			}
			scene::EditableMeshGeometry geometry;
			for (size_t v = 0; v < count; ++v) {
				geometry.Positions.push_back(
					core::Vector3(
						float(positions[v * 3]), float(positions[v * 3 + 1]), float(positions[v * 3 + 2])
					)
				);
				geometry.Normals.push_back(
					normals.size() == count * 3
						? core::Vector3(
							  float(normals[v * 3]), float(normals[v * 3 + 1]), float(normals[v * 3 + 2])
						  )
						: core::Vector3(0, 1, 0)
				);
				geometry.UVs.push_back(
					uvs.size() == count * 2 ? core::Vector2(float(uvs[v * 2]), float(uvs[v * 2 + 1]))
											: core::Vector2()
				);
			}
			geometry.Colours.assign(count, core::Color3(1, 1, 1));
			geometry.Alphas.assign(count, 0.0f); // transparency: opaque
			if (joints.size() == count * 4 && weights.size() == count * 4) {
				geometry.Joints.resize(count);
				geometry.Weights.resize(count);
				for (size_t slot = 0; slot < count * 4; ++slot) {
					const bool weighted = weights[slot] > 0;
					if (weighted && !(joints[slot] >= 0 && joints[slot] < double(scene::MAX_JOINTS))) {
						call.ReturnBoolean(false);
						return;
					}
					geometry.Joints[slot / 4][slot % 4] = weighted ? uint16_t(joints[slot]) : 0;
					geometry.Weights[slot / 4][slot % 4] = weighted ? float(weights[slot]) : 0.0f;
				}
			}
			if (indices.empty())
				for (uint32_t i = 0; i < count; ++i)
					geometry.Indices.push_back(i);
			for (const double i : indices) {
				if (!(i >= 0) || i >= double(count)) {
					call.ReturnBoolean(false);
					return;
				}
				geometry.Indices.push_back(uint32_t(i));
			}
			call.ReturnBoolean(
				scene::ReplaceEditableMesh(call.World(), call.Subject(), geometry) !=
				scene::EditableMeshCommit::Invalid
			);
		}

		// A whole-number argument inside `[0, maximum]`, or a raise naming the method.
		uint32_t AsIndex(ScriptCall &call, size_t index, double maximum, const char *message) {
			const double value = call.AsNumber(index);
			if (!std::isfinite(value) || value < 0 || value > maximum || std::floor(value) != value) {
				call.Raise(message);
			}
			return static_cast<uint32_t>(value);
		}

		// An array of at most `limit` numbers, or a raise.
		std::vector<double> AsNumberList(ScriptCall &call, size_t index, size_t limit, const char *message) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, value, why) ||
				(value.Tag != ValueTag::Array && !(value.Tag == ValueTag::Map && value.Entries.empty())) ||
				value.Items.size() > limit) {
				call.Raise(message);
			}
			std::vector<double> numbers;
			for (const ScriptValue &item : value.Items) {
				if (item.Tag != ValueTag::Number) call.Raise(message);
				numbers.push_back(item.Number);
			}
			return numbers;
		}

		// `editableMesh:SetVertexSkin(vertex, joints, weights)`
		void EditableMeshSetVertexSkin(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("SetVertexSkin needs an EditableMesh");
			}
			const uint32_t vertex = AsIndex(call, 0, 4294967295.0, "SetVertexSkin needs a vertex id");
			const char *message = "SetVertexSkin takes up to four joints and as many weights";
			const std::vector<double> joints = AsNumberList(call, 1, 4, message);
			const std::vector<double> weights = AsNumberList(call, 2, 4, message);
			if (joints.size() != weights.size()) call.Raise(message);
			std::array<uint16_t, 4> slots{};
			std::array<float, 4> amounts{};
			for (size_t slot = 0; slot < joints.size(); slot++) {
				if (!(joints[slot] >= 0) || joints[slot] >= scene::MAX_JOINTS ||
					std::floor(joints[slot]) != joints[slot]) {
					call.ReturnBoolean(false);
					return;
				}
				slots[slot] = static_cast<uint16_t>(joints[slot]);
				amounts[slot] = static_cast<float>(weights[slot]);
			}
			call.ReturnBoolean(
				scene::SetVertexSkin(
					call.World(),
					call.Subject(),
					vertex,
					std::span(slots.data(), joints.size()),
					std::span(amounts.data(), weights.size())
				)
			);
		}

		// `editableMesh:GetVertexSkin(vertex)` -> `{ Joints, Weights }` or nil
		void EditableMeshGetVertexSkin(ScriptCall &call) {
			const auto *mesh = call.World().Get<scene::EditableMesh>(call.Subject());
			if (mesh == nullptr) call.Raise("GetVertexSkin needs an EditableMesh");
			const uint32_t vertex = AsIndex(call, 0, 4294967295.0, "GetVertexSkin needs a vertex id");
			if (vertex >= mesh->Positions.size()) {
				call.ReturnNil();
				return;
			}
			ScriptValue joints{ValueTag::Array};
			ScriptValue weights{ValueTag::Array};
			for (size_t slot = 0; slot < 4; slot++) {
				ScriptValue joint{ValueTag::Number};
				ScriptValue weight{ValueTag::Number};
				if (!mesh->Joints.empty()) {
					joint.Number = mesh->Joints[vertex][slot];
					weight.Number = mesh->Weights[vertex][slot];
				}
				joints.Items.push_back(joint);
				weights.Items.push_back(weight);
			}
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Joints", std::move(joints));
			record.Entries.emplace_back("Weights", std::move(weights));
			call.ReturnValue(record);
		}

		// `editableMesh:SetVertexAttribute(vertex, channel, values)`
		void EditableMeshSetVertexAttribute(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("SetVertexAttribute needs an EditableMesh");
			}
			const uint32_t vertex = AsIndex(call, 0, 4294967295.0, "SetVertexAttribute needs a vertex id");
			const uint32_t channel = AsIndex(
				call, 1, scene::EDITABLE_ATTRIBUTE_CHANNELS - 1, "SetVertexAttribute channel is 0 to 3"
			);
			const std::vector<double> values =
				AsNumberList(call, 2, 4, "SetVertexAttribute takes up to four numbers");
			scene::EditableAttribute value{};
			for (size_t component = 0; component < values.size(); component++)
				value[component] = static_cast<float>(values[component]);
			call.ReturnBoolean(
				scene::SetVertexAttribute(call.World(), call.Subject(), vertex, channel, value)
			);
		}

		// Reads a `SetGeometryFromBuffer` layout record. Returns why it was
		// refused, or empty.
		std::string ReadBufferLayout(const ScriptValue &value, scene::EditableBufferLayout &out) {
			if (value.Tag != ValueTag::Map) return "the layout must be a record";
			const auto whole = [](const ScriptValue &number, uint32_t &into) {
				if (number.Tag != ValueTag::Number || !std::isfinite(number.Number) || number.Number < 0 ||
					number.Number > 4294967295.0 || std::floor(number.Number) != number.Number)
					return false;
				into = static_cast<uint32_t>(number.Number);
				return true;
			};
			uint32_t stride = 0;
			bool counted = false;
			for (const auto &[key, entry] : value.Entries)
				if (key == "Stride" && !whole(entry, stride)) return "Stride must be a whole number of bytes";
			struct Named {
				const char *Name;
				scene::EditableBufferField *Field;
			};
			const Named fields[] = {
				{"Position", &out.Position},
				{"Normal", &out.Normal},
				{"UV", &out.UV},
				{"Color", &out.Colour},
				{"Alpha", &out.Alpha},
				{"Joints", &out.Joints},
				{"Weights", &out.Weights},
				{"Attribute0", &out.Attributes[0]},
				{"Attribute1", &out.Attributes[1]},
				{"Attribute2", &out.Attributes[2]},
				{"Attribute3", &out.Attributes[3]},
			};
			for (const auto &[key, entry] : value.Entries) {
				if (key == "Stride") continue;
				if (key == "VertexCount") {
					if (!whole(entry, out.VertexCount)) return "VertexCount must be a whole number";
					counted = true;
					continue;
				}
				if (key == "IndexFormat") {
					if (entry.Tag != ValueTag::String || (entry.Text != "u16" && entry.Text != "u32"))
						return "IndexFormat must be \"u16\" or \"u32\"";
					out.WideIndices = entry.Text == "u32";
					continue;
				}
				const auto named =
					std::find_if(std::begin(fields), std::end(fields), [&](const Named &field) {
						return key == field.Name;
					});
				if (named == std::end(fields)) return "unknown layout field " + key;
				scene::EditableBufferField &field = *named->Field;
				field.Present = true;
				field.Stride = stride;
				if (entry.Tag == ValueTag::Number) {
					if (!whole(entry, field.Offset)) return key + " must be a byte offset";
					continue;
				}
				if (entry.Tag != ValueTag::Map) return key + " must be an offset or { Offset, Stride }";
				bool offset = false;
				for (const auto &[part, number] : entry.Entries) {
					if (part == "Offset" && whole(number, field.Offset)) {
						offset = true;
					} else if (part != "Stride" || !whole(number, field.Stride)) {
						return key + " takes only a whole Offset and Stride";
					}
				}
				if (!offset) return key + " needs an Offset";
			}
			if (!counted) return "the layout needs a VertexCount";
			return {};
		}

		// The largest vertex buffer `SetGeometryFromBuffer` copies: the vertex
		// ceiling at the widest vertex every field together can describe.
		constexpr size_t MAXIMUM_VERTEX_BUFFER_BYTES = size_t(scene::MAXIMUM_EDITABLE_MESH_VERTICES) * 128;
		constexpr size_t MAXIMUM_INDEX_BUFFER_BYTES = size_t(scene::MAXIMUM_EDITABLE_MESH_INDICES) * 4;

		// `editableMesh:SetGeometryFromBuffer(layout, vertices, indices)`
		//
		// `SetGeometry` without a VM value per vertex: the bytes are copied once
		// and decoded in C++, then committed through the same transaction.
		void EditableMeshSetGeometryFromBuffer(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("SetGeometryFromBuffer needs an EditableMesh");
			}
			ScriptValue layoutValue;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, layoutValue, why))
				call.Raise("SetGeometryFromBuffer needs a layout record");
			scene::EditableBufferLayout layout;
			if (const std::string refused = ReadBufferLayout(layoutValue, layout); !refused.empty()) {
				call.Raise(("SetGeometryFromBuffer: " + refused).c_str());
			}
			const std::vector<std::byte> vertices = call.AsBytes(1, MAXIMUM_VERTEX_BUFFER_BYTES);
			const std::vector<std::byte> indices = call.AsBytes(2, MAXIMUM_INDEX_BUFFER_BYTES);
			scene::EditableMeshGeometry geometry;
			if (const std::string refused =
					scene::DecodeEditableMeshBuffers(layout, vertices, indices, geometry);
				!refused.empty()) {
				call.Raise(("SetGeometryFromBuffer: " + refused).c_str());
			}
			call.AwaitEditableMesh(std::move(geometry));
		}

		// `editableMesh:SetGeometryFromMesh(mesh)`, for what `math.mesh` builds as
		// lists: `{ Positions: { Vector3 }, Indices: { number } }`. UVs are zero,
		// vertices white and opaque, and the normals computed. True when the mesh
		// now holds the geometry. A mesh of buffers goes through
		// `SetGeometryFromBuffer`.
		void EditableMeshSetGeometryFromMesh(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr)
				call.Raise("SetGeometryFromMesh needs an EditableMesh");
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			const ScriptValue *positions = nullptr, *indices = nullptr;
			if (call.ReadValue(0, value, why) && value.Tag == ValueTag::Map)
				for (const auto &[name, field] : value.Entries) {
					if (name == "Positions") positions = &field;
					if (name == "Indices") indices = &field;
				}
			if (positions == nullptr || indices == nullptr)
				call.Raise("SetGeometryFromMesh needs { Positions, Indices } lists");

			// An empty list crosses as an empty map.
			const auto listed = [](const ScriptValue &field) {
				return field.Tag == ValueTag::Array || (field.Tag == ValueTag::Map && field.Entries.empty());
			};
			scene::EditableMeshGeometry geometry;
			if (!listed(*positions) || !listed(*indices))
				call.Raise("SetGeometryFromMesh needs { Positions, Indices } lists");
			geometry.Positions.reserve(positions->Items.size());
			for (const ScriptValue &item : positions->Items) {
				if (item.Tag != ValueTag::Vector3) call.Raise("Positions must be a list of Vector3");
				geometry.Positions.push_back(item.Vector);
			}
			const double vertices = double(geometry.Positions.size());
			geometry.Indices.reserve(indices->Items.size());
			for (const ScriptValue &item : indices->Items) {
				if (item.Tag != ValueTag::Number || !(item.Number >= 0.0 && item.Number < vertices) ||
					std::floor(item.Number) != item.Number)
					call.Raise("Indices must name vertices that exist, counted from 0");
				geometry.Indices.push_back(uint32_t(item.Number));
			}
			if (geometry.Indices.size() % 3 != 0) call.Raise("Indices must be whole triangles");
			geometry.Normals.assign(geometry.Positions.size(), core::Vector3(0, 1, 0));
			geometry.UVs.assign(geometry.Positions.size(), core::Vector2());
			geometry.Colours.assign(geometry.Positions.size(), core::Color3(1, 1, 1));
			geometry.Alphas.assign(geometry.Positions.size(), 0.0f);

			const auto result = scene::ReplaceEditableMesh(call.World(), call.Subject(), std::move(geometry));
			const bool ok = result == scene::EditableMeshCommit::Applied ||
							result == scene::EditableMeshCommit::Unchanged;
			if (ok) (void)scene::RecalculateEditableMeshNormals(call.World(), call.Subject());
			call.ReturnBoolean(ok);
		}

		// `editableMesh:SetGeometryFromFields(layout, fields, indices, ...sources)`
		//
		// `SetGeometryFromBuffer` with the vertex buffer packed here instead of
		// by the script: the layout is the same record (the record size is the
		// Position field's Stride, the count its VertexCount), and each field
		// copies `components` values per vertex out of one of the trailing
		// source buffers, converting type, so a script hands over its separate
		// streams (or sections of one blob) in a single call.
		//   fields  { { at, type, components, source, offset, stride, from,
		//             rows?, rowOffset?, multiply?, divide? } }: written at byte
		//             `at` of each record as `type`, read from source number
		//             `source` (from 1) at `offset` + row * `stride` as `from`
		//             ("u8", "u16", "u32" or "f32"); row r is the u32 at
		//             `rowOffset` + r * 4 of source `rows` when given
		void EditableMeshSetGeometryFromFields(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr)
				call.Raise("SetGeometryFromFields needs an EditableMesh");
			ScriptValue layoutValue, fieldsValue;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, layoutValue, why))
				call.Raise("SetGeometryFromFields needs a layout record");
			scene::EditableBufferLayout layout;
			if (const std::string refused = ReadBufferLayout(layoutValue, layout); !refused.empty())
				call.Raise(("SetGeometryFromFields: " + refused).c_str());
			if (!call.ReadValue(1, fieldsValue, why) || fieldsValue.Tag != ValueTag::Array)
				call.Raise("SetGeometryFromFields needs an array of fields");
			// Each is a pass over every vertex, in one call no budget can interrupt.
			if (fieldsValue.Items.size() > 256) call.Raise("SetGeometryFromFields takes at most 256 fields");
			const std::vector<std::byte> indices = call.AsBytes(2, MAXIMUM_INDEX_BUFFER_BYTES);
			// One ceiling for all of them, since a script may name one buffer
			// thousands of times.
			std::vector<std::vector<std::byte>> sources;
			size_t left = MAXIMUM_VERTEX_BUFFER_BYTES;
			for (size_t a = 3; a < call.Arguments(); ++a) {
				sources.push_back(call.AsBytes(a, left));
				left -= sources.back().size();
			}

			const uint64_t stride = layout.Position.Stride, count = layout.VertexCount;
			if (stride == 0 || stride * count > MAXIMUM_VERTEX_BUFFER_BYTES)
				call.Raise(
					"SetGeometryFromFields: the Position Stride and VertexCount give no vertex buffer"
				);
			std::vector<std::byte> vertices(size_t(stride * count));
			auto typeOf = [&](const ScriptValue &v, const char *what) {
				const std::string_view t =
					v.Tag == ValueTag::String ? std::string_view(v.Text) : std::string_view();
				if (t == "u8") return core::math::streams::FieldType::U8;
				if (t == "u16") return core::math::streams::FieldType::U16;
				if (t == "u32") return core::math::streams::FieldType::U32;
				if (t == "f32") return core::math::streams::FieldType::F32;
				call.Raise((std::string("SetGeometryFromFields: ") + what +
							" must be \"u8\", \"u16\", \"u32\" or \"f32\"")
							   .c_str());
				return core::math::streams::FieldType::F32;
			};
			for (const ScriptValue &field : fieldsValue.Items) {
				if (field.Tag != ValueTag::Map)
					call.Raise("SetGeometryFromFields: each field must be a record");
				const ScriptValue *at = nullptr, *type = nullptr, *components = nullptr, *source = nullptr,
								  *offset = nullptr, *sourceStride = nullptr, *from = nullptr,
								  *rows = nullptr, *rowOffset = nullptr, *multiply = nullptr,
								  *divide = nullptr;
				for (const auto &[key, value] : field.Entries) {
					const std::pair<const char *, const ScriptValue **> names[] = {
						{"at", &at},
						{"type", &type},
						{"components", &components},
						{"source", &source},
						{"offset", &offset},
						{"stride", &sourceStride},
						{"from", &from},
						{"rows", &rows},
						{"rowOffset", &rowOffset},
						{"multiply", &multiply},
						{"divide", &divide},
					};
					for (const auto &[name, slot] : names)
						if (key == name) *slot = &value;
				}
				auto whole = [&](const ScriptValue *v, double fallback, const char *what) {
					if (v == nullptr) return fallback;
					if (v->Tag != ValueTag::Number || !(v->Number >= 0 && v->Number <= 4294967295.0) ||
						std::floor(v->Number) != v->Number)
						call.Raise((std::string("SetGeometryFromFields: ") + what +
									" must be a whole number from 0")
									   .c_str());
					return v->Number;
				};
				auto number = [&](const ScriptValue *v, double fallback) {
					if (v == nullptr) return fallback;
					if (v->Tag != ValueTag::Number)
						call.Raise("SetGeometryFromFields: multiply and divide must be numbers");
					return v->Number;
				};
				if (at == nullptr || type == nullptr || components == nullptr || source == nullptr ||
					from == nullptr)
					call.Raise("SetGeometryFromFields: a field needs at, type, components, source and from");
				const size_t which = size_t(whole(source, 0, "source"));
				if (which < 1 || which > sources.size())
					call.Raise("SetGeometryFromFields: source names no trailing buffer");
				std::optional<core::math::ConstBytes> rowBytes;
				if (rows != nullptr) {
					const size_t r = size_t(whole(rows, 0, "rows"));
					if (r < 1 || r > sources.size())
						call.Raise("SetGeometryFromFields: rows names no trailing buffer");
					rowBytes = core::math::ConstBytes(sources[r - 1]);
				}
				const core::math::streams::Field to{
					uint64_t(whole(at, 0, "at")), stride, typeOf(*type, "type")
				};
				const core::math::streams::Field read{
					uint64_t(whole(offset, 0, "offset")),
					uint64_t(whole(sourceStride, 0, "stride")),
					typeOf(*from, "from")
				};
				if (!core::math::streams::Interleave(
						vertices,
						to,
						sources[which - 1],
						read,
						uint32_t(whole(components, 0, "components")),
						uint32_t(count),
						rowBytes,
						uint64_t(whole(rowOffset, 0, "rowOffset")),
						number(multiply, 1.0),
						number(divide, 1.0)
					))
					call.Raise("SetGeometryFromFields: a field reads or writes past its buffer");
			}
			scene::EditableMeshGeometry geometry;
			if (const std::string refused =
					scene::DecodeEditableMeshBuffers(layout, vertices, indices, geometry);
				!refused.empty())
				call.Raise(("SetGeometryFromFields: " + refused).c_str());
			call.AwaitEditableMesh(std::move(geometry));
		}

		// The optional `first, count` pair at `index` of a stream call.
		std::pair<uint32_t, std::optional<uint32_t>>
		AsVertexRange(ScriptCall &call, size_t index, const char *message) {
			uint32_t first = 0;
			std::optional<uint32_t> count;
			if (call.Arguments() > index && !call.IsNil(index))
				first = AsIndex(call, index, 4294967295.0, message);
			if (call.Arguments() > index + 1 && !call.IsNil(index + 1))
				count = AsIndex(call, index + 1, 4294967295.0, message);
			return {first, count};
		}

		// `editableMesh:SetVertexStreamFromBuffer(field, buffer, first?, count?)`
		//
		// Rewrites one vertex stream from packed little-endian records without
		// replacing the mesh. False, changing nothing, for a range or length
		// that does not match.
		void EditableMeshSetVertexStreamFromBuffer(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("SetVertexStreamFromBuffer needs an EditableMesh");
			}
			struct Named {
				const char *Name;
				scene::EditableVertexStream Stream;
			};
			static constexpr Named streams[] = {
				{"Position", scene::EditableVertexStream::Position},
				{"Normal", scene::EditableVertexStream::Normal},
				{"UV", scene::EditableVertexStream::UV},
				{"Color", scene::EditableVertexStream::Colour},
				{"Attribute0", scene::EditableVertexStream::Attribute0},
				{"Attribute1", scene::EditableVertexStream::Attribute1},
				{"Attribute2", scene::EditableVertexStream::Attribute2},
				{"Attribute3", scene::EditableVertexStream::Attribute3},
				{"Weld", scene::EditableVertexStream::Weld},
			};
			const std::string field(call.AsString(0));
			const auto named = std::find_if(std::begin(streams), std::end(streams), [&](const Named &entry) {
				return field == entry.Name;
			});
			if (named == std::end(streams)) {
				call.Raise(
					"SetVertexStreamFromBuffer field is Position, Normal, UV, Color, Attribute0 to "
					"Attribute3 or Weld"
				);
			}
			const std::vector<std::byte> bytes = call.AsBytes(1, MAXIMUM_VERTEX_BUFFER_BYTES);
			const auto [first, count] =
				AsVertexRange(call, 2, "SetVertexStreamFromBuffer first and count are vertex counts");
			call.ReturnBoolean(
				scene::SetEditableVertexStream(
					call.World(), call.Subject(), named->Stream, bytes, first, count
				)
			);
		}

		// `editableMesh:RecalculateNormals(first?, count?)`
		void EditableMeshRecalculateNormals(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::EditableMesh>(call.Subject()) == nullptr) {
				call.Raise("RecalculateNormals needs an EditableMesh");
			}
			const auto [first, count] =
				AsVertexRange(call, 0, "RecalculateNormals first and count are vertex counts");
			call.ReturnBoolean(
				scene::RecalculateEditableMeshNormals(call.World(), call.Subject(), first, count)
			);
		}

		// `skinnedMeshPart:SetBones(bones)`
		void SkinnedMeshPartSetBones(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::Skeleton>(call.Subject()) == nullptr) {
				call.Raise("SetBones needs a SkinnedMeshPart");
			}
			std::vector<Entity> bones;
			call.ReadInstances(0, bones);
			for (const Entity bone : bones)
				RequireOwnedMutation(call, bone);
			if (const std::string refused = scene::BindSkeletonBones(call.World(), call.Subject(), bones);
				!refused.empty()) {
				call.Raise(("SetBones: " + refused).c_str());
			}
			call.ReturnNil();
		}

		// `editableMesh:Clear()`, `particleEmitter:Clear()` or `projectedDecal:Clear()`
		void EditableMeshClear(ScriptCall &call) {
			if (call.World().Get<scene::Terrain>(call.Subject()) != nullptr) return ClearTerrain(call);
			if (call.World().Get<effects::ProjectedDecal>(call.Subject()) != nullptr) {
				RequireStampable(call);
				call.ReturnBoolean(effects::ClearDecalStamps(call.World(), call.Subject()) > 0);
				return;
			}
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<effects::ParticleEmitter>(call.Subject()) != nullptr) {
				call.ReturnBoolean(effects::ClearParticles(call.World(), call.Subject()));
				return;
			}
			call.ReturnBoolean(scene::ClearEditableMesh(call.World(), call.Subject()));
		}

		void RequireAnimationBuffer(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::AnimationBuffer>(call.Subject()) == nullptr) {
				call.Raise((std::string(method) + " needs an AnimationBuffer").c_str());
			}
		}

		bool ValidProceduralKey(const assets::AnimationKeyframe &key, float duration) {
			const core::CFrame &frame = key.Transform;
			const float rotationSquare =
				frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
				frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			return std::isfinite(key.Time) && key.Time >= 0.0f && key.Time <= duration &&
				   std::isfinite(frame.Position.X) && std::isfinite(frame.Position.Y) &&
				   std::isfinite(frame.Position.Z) && std::isfinite(frame.QuaternionX) &&
				   std::isfinite(frame.QuaternionY) && std::isfinite(frame.QuaternionZ) &&
				   std::isfinite(frame.QuaternionW) && std::abs(rotationSquare - 1.0f) <= 0.01f;
		}

		// Procedural keyframes are fixed 36-byte little-endian records:
		// joint u16, reserved u16, time f32, position xyz f32, quaternion xyzw f32.
		void BakeAnimation(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireAnimationBuffer(call, "BakeAnimation");
			const float duration = static_cast<float>(call.AsNumber(0));
			constexpr size_t MAXIMUM_INPUT =
				static_cast<size_t>(assets::Animation::MAXIMUM_KEYS) * scene::AnimationBuffer::KEYFRAME_BYTES;
			const std::vector<std::byte> records = call.AsBytes(1, MAXIMUM_INPUT);
			if (!std::isfinite(duration) || duration <= 0.0f || records.empty() ||
				records.size() % scene::AnimationBuffer::KEYFRAME_BYTES != 0) {
				call.ReturnBoolean(false);
				return;
			}

			std::array<std::vector<assets::AnimationKeyframe>, assets::Animation::MAXIMUM_JOINTS> channels;
			core::ByteReader reader(records);
			while (!reader.AtEnd()) {
				const uint16_t joint = reader.ReadUInt16();
				const uint16_t reserved = reader.ReadUInt16();
				assets::AnimationKeyframe key;
				key.Time = reader.ReadFloat();
				key.Transform.Position.X = reader.ReadFloat();
				key.Transform.Position.Y = reader.ReadFloat();
				key.Transform.Position.Z = reader.ReadFloat();
				key.Transform.QuaternionX = reader.ReadFloat();
				key.Transform.QuaternionY = reader.ReadFloat();
				key.Transform.QuaternionZ = reader.ReadFloat();
				key.Transform.QuaternionW = reader.ReadFloat();
				if (reader.Failed() || reserved != 0 || joint >= assets::Animation::MAXIMUM_JOINTS ||
					!ValidProceduralKey(key, duration)) {
					call.ReturnBoolean(false);
					return;
				}
				channels[joint].push_back(key);
			}

			assets::AnimationData animation;
			animation.Duration = duration;
			for (uint16_t joint = 0; joint < assets::Animation::MAXIMUM_JOINTS; joint++) {
				if (channels[joint].empty()) {
					continue;
				}
				auto &keys = channels[joint];
				std::sort(keys.begin(), keys.end(), [](const auto &left, const auto &right) {
					return left.Time < right.Time;
				});
				animation.Channels.push_back(assets::AnimationChannel{joint, std::move(keys)});
			}

			core::ByteWriter writer;
			if (!assets::Animation::Write(writer, animation) ||
				!scene::SetAnimationBuffer(call.World(), call.Subject(), writer.Bytes())) {
				call.ReturnBoolean(false);
				return;
			}
			call.ReturnBoolean(true);
		}

		void SetAnimationData(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireAnimationBuffer(call, "SetAnimationData");
			const std::vector<std::byte> bytes = call.AsBytes(0, scene::AnimationBuffer::MAXIMUM_BYTES);
			core::ByteReader reader(bytes);
			assets::AnimationData animation;
			if (!assets::Animation::Read(reader, animation) || !reader.AtEnd()) {
				call.ReturnBoolean(false);
				return;
			}
			call.ReturnBoolean(scene::SetAnimationBuffer(call.World(), call.Subject(), bytes));
		}

		void GetAnimationData(ScriptCall &call) {
			RequireAnimationBuffer(call, "GetAnimationData");
			call.ReturnBytes(call.World().Get<scene::AnimationBuffer>(call.Subject())->Data);
		}

		void ClearAnimationData(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireAnimationBuffer(call, "ClearAnimationData");
			call.ReturnBoolean(scene::SetAnimationBuffer(call.World(), call.Subject(), {}));
		}

		// `particleEmitter:Emit(count)`
		void ParticleEmitterEmit(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const double requested = call.AsNumber(0);
			if (!std::isfinite(requested) || requested < 0.0 || requested > 4294967295.0 ||
				std::floor(requested) != requested) {
				call.Raise("Emit needs a non-negative whole particle count");
			}
			if (!effects::EmitParticles(call.World(), call.Subject(), static_cast<uint32_t>(requested))) {
				call.Raise("Emit needs a ParticleEmitter");
			}
		}

		// `projectedDecal:Stamp(place, part?)`. False when the decal allows no stamps
		// or the part has no place.
		void ProjectedDecalStamp(ScriptCall &call) {
			RequireStampable(call);
			if (call.World().Get<effects::ProjectedDecal>(call.Subject()) == nullptr)
				call.Raise("Stamp needs a ProjectedDecal");
			const core::CFrame place = call.AsCFrame(0);
			const Entity part = call.IsNil(1) ? ecs::NULL_ENTITY : call.AsInstance(1);
			call.ReturnBoolean(effects::StampDecal(call.World(), call.Subject(), place, part));
		}

		// Raises unless the subject is an `EditableImage`. These methods share
		// this guard rather than each spelling it, because
		// their own return value is already spoken for: `false` means "this
		// EditableImage refused the call" - an absurd `Resize`, mainly -
		// and folding "the wrong kind of instance entirely" into the same
		// boolean would make the two indistinguishable from a script that
		// only checked the result.
		void RequireEditableImage(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::EditableImage>(call.Subject()) == nullptr) {
				call.Raise((std::string(method) + " needs an EditableImage").c_str());
			}
		}

		// `editableImage:Resize(width, height)`
		void EditableImageResize(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "Resize");
			const auto width = static_cast<uint32_t>(call.AsNumber(0));
			const auto height = static_cast<uint32_t>(call.AsNumber(1));
			call.ReturnBoolean(scene::ResizeEditableImage(call.World(), call.Subject(), width, height));
		}

		// `editableImage:ToBuffer()`
		void EditableImageToBuffer(ScriptCall &call) {
			RequireEditableImage(call, "ToBuffer");
			call.ReturnBytes(scene::EditableImageToBuffer(call.World(), call.Subject()));
		}

		// `editableImage:FromBuffer(pixels)`. A buffer beyond the image ceiling
		// raises through `AsBytes`; a bounded buffer with the wrong exact length
		// returns false from the scene layer without changing the image.
		void EditableImageFromBuffer(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "FromBuffer");
			const std::vector<std::byte> pixels =
				call.AsBytes(0, static_cast<size_t>(scene::MAXIMUM_EDITABLE_IMAGE_PIXELS) * 4);
			call.ReturnBoolean(scene::EditableImageFromBuffer(call.World(), call.Subject(), pixels));
		}

		bool ImageEncodedFormat(std::string_view name, imagecodec::Format &format) {
			if (name == "png")
				format = imagecodec::Format::Png;
			else if (name == "jpeg")
				format = imagecodec::Format::Jpeg;
			else
				return false;
			return true;
		}
		bool
		ImportEncodedImage(ScriptCall &call, std::span<const std::byte> bytes, imagecodec::Format format) {
			imagecodec::Image decoded;
			std::string failure;
			if (!imagecodec::Decode(bytes, format, decoded, failure)) return false;
			return scene::SetEditableImagePixels(
				call.World(),
				call.Subject(),
				decoded.Width,
				decoded.Height,
				decoded.Pixels,
				scene::EditableImageSpace::SRGB
			);
		}
		void EditableImageFromBase64(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "FromBase64");
			const auto formatName = call.AsBoundedString(1, 16);
			imagecodec::Format format = imagecodec::Format::Png;
			if (formatName != "rgba8" && !ImageEncodedFormat(formatName, format)) {
				call.ReturnBoolean(false);
				return;
			}
			const auto *held = call.World().Get<scene::EditableImage>(call.Subject());
			if (formatName == "rgba8" && (held->Width == 0 || held->Height == 0 ||
										  held->Width > scene::MAXIMUM_EDITABLE_IMAGE_IMPORT_WIDTH ||
										  held->Height > scene::MAXIMUM_EDITABLE_IMAGE_IMPORT_HEIGHT)) {
				call.ReturnBoolean(false);
				return;
			}
			const auto text = call.AsBoundedString(0, 11059200);
			std::vector<std::byte> bytes;
			std::string failure;
			if (!imagecodec::DecodeBase64(text, bytes, failure)) {
				call.ReturnBoolean(false);
				return;
			}
			if (formatName == "rgba8") {
				call.ReturnBoolean(
					scene::SetEditableImagePixels(
						call.World(), call.Subject(), held->Width, held->Height, bytes, held->Space
					)
				);
				return;
			}
			call.ReturnBoolean(ImportEncodedImage(call, bytes, format));
		}
		void EditableImageFromEncodedBuffer(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "FromEncodedBuffer");
			imagecodec::Format format = imagecodec::Format::Png;
			if (!ImageEncodedFormat(call.AsBoundedString(1, 16), format)) {
				call.ReturnBoolean(false);
				return;
			}
			const auto bytes = call.AsBytes(0, scene::MAXIMUM_EDITABLE_IMAGE_IMPORT_BYTES);
			call.ReturnBoolean(ImportEncodedImage(call, bytes, format));
		}
		// `editableImage:ToEncodedBuffer(format?)` -> buffer?: the pixels as PNG
		// bytes ("png", the default and the one format written), or nil when
		// the image is empty or too large to encode.
		void EditableImageToEncodedBuffer(ScriptCall &call) {
			RequireEditableImage(call, "ToEncodedBuffer");
			const std::string format =
				call.Arguments() > 0 && !call.IsNil(0) ? std::string(call.AsBoundedString(0, 16)) : "png";
			if (format != "png") call.Raise("ToEncodedBuffer writes \"png\" only");
			const auto *held = call.World().Get<scene::EditableImage>(call.Subject());
			std::vector<std::byte> encoded;
			std::string failure;
			if (held->Width == 0 || held->Height == 0 ||
				!imagecodec::EncodePng(
					held->Width,
					held->Height,
					scene::EditableImageToBuffer(call.World(), call.Subject()),
					encoded,
					failure
				)) {
				call.ReturnNil();
				return;
			}
			call.ReturnBytes(encoded);
		}

		void EditableImageToBase64(ScriptCall &call) {
			RequireEditableImage(call, "ToBase64");
			const auto *held = call.World().Get<scene::EditableImage>(call.Subject());
			std::string encoded;
			if (held->Width <= scene::MAXIMUM_EDITABLE_IMAGE_IMPORT_WIDTH &&
				held->Height <= scene::MAXIMUM_EDITABLE_IMAGE_IMPORT_HEIGHT) {
				const auto bytes = scene::EditableImageToBuffer(call.World(), call.Subject());
				std::string failure;
				(void)imagecodec::EncodeBase64(bytes, encoded, failure);
			}
			call.ReturnString(encoded);
		}

		// `editableImage:DrawRectangle(position, size, colour, transparency?)`
		void EditableImageDrawRectangle(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "DrawRectangle");
			const core::Vector2 position = AsVector2(call, 0, "DrawRectangle");
			const core::Vector2 size = AsVector2(call, 1, "DrawRectangle");
			const core::Color3 colour = AsColor3(call, 2, "DrawRectangle");
			const float transparency =
				call.Arguments() > 3 && !call.IsNil(3) ? static_cast<float>(call.AsNumber(3)) : 0.0f;
			call.ReturnBoolean(
				scene::DrawRectangle(call.World(), call.Subject(), position, size, colour, transparency)
			);
		}

		// `editableImage:DrawLine(from, to, colour, transparency?)`
		void EditableImageDrawLine(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "DrawLine");
			const core::Vector2 from = AsVector2(call, 0, "DrawLine");
			const core::Vector2 to = AsVector2(call, 1, "DrawLine");
			const core::Color3 colour = AsColor3(call, 2, "DrawLine");
			const float transparency =
				call.Arguments() > 3 && !call.IsNil(3) ? static_cast<float>(call.AsNumber(3)) : 0.0f;
			call.ReturnBoolean(scene::DrawLine(call.World(), call.Subject(), from, to, colour, transparency));
		}

		// `editableImage:DrawCircle(centre, radius, colour, transparency?)`
		void EditableImageDrawCircle(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			RequireEditableImage(call, "DrawCircle");
			const core::Vector2 centre = AsVector2(call, 0, "DrawCircle");
			const auto radius = static_cast<float>(call.AsNumber(1));
			const core::Color3 colour = AsColor3(call, 2, "DrawCircle");
			const float transparency =
				call.Arguments() > 3 && !call.IsNil(3) ? static_cast<float>(call.AsNumber(3)) : 0.0f;
			call.ReturnBoolean(
				scene::DrawCircle(call.World(), call.Subject(), centre, radius, colour, transparency)
			);
		}

		// `part:SetLocalTransparency(value)`
		//
		// **The one door onto `scene::LocalTransparency`, and it is a method
		// rather than a property write for the reason its own header gives:**
		// `part.LocalTransparency = x` would go through `Store::SetProperty`,
		// which refuses every write on a replica regardless of which property -
		// and a viewer fading their own character, standing in a world they do
		// not own, is exactly the case this exists for. `Instance:SetAttribute`
		// already asks an author to accept a method for the same reason.
		//
		// Reading is the ordinary property table: `part.LocalTransparency`
		// works everywhere, because a read is never refused.
		void SetLocalTransparency(ScriptCall &call) {
			const float value = static_cast<float>(call.AsNumber(0));
			if (!scene::SetLocalTransparency(call.World(), call.Subject(), value)) {
				call.Raise("SetLocalTransparency needs a BasePart");
			}
		}

		// `part:GetPortalTransit()` -> (serial, transform, scale): the
		// cumulative portal map the part has crossed, as `scene::PortalTransit`
		// holds it. Zero, identity and one for a part that never crossed. A camera
		// script compares the serial with the last it saw and turns its angles by
		// the change in `transform`'s rotation.
		void GetPortalTransit(ScriptCall &call) {
			if (!call.World().Has<scene::Transform>(call.Subject())) {
				call.Raise("GetPortalTransit needs a BasePart");
			}
			// As drawn: a predicting client's own root reports the crossings
			// its prediction made before the authority's row holds them.
			scene::PortalTransit went;
			const bool crossed = scene::DrawnTransitOf(call.World(), call.Subject(), went);
			call.ReturnNumber(crossed ? static_cast<double>(went.Serial) : 0.0);
			call.ReturnCFrame(crossed ? went.Frame : core::CFrame{});
			call.ReturnNumber(crossed ? static_cast<double>(went.Scale) : 1.0);
		}

		// `part:GetRenderCFrame()` -> CFrame: where the part is drawn this frame.
		// A predicting client's own character is drawn from its prediction
		// rather than its row, and anything else is blended between ticks; a
		// camera script reads this to stay on the body it follows.
		void GetRenderCFrame(ScriptCall &call) {
			core::CFrame frame;
			if (!scene::RenderFrameOf(call.World(), call.Subject(), frame)) {
				call.Raise("GetRenderCFrame needs a BasePart");
			}
			call.ReturnCFrame(frame);
		}

		// A body that is sleeping has no `Motion` row. The physics accessors answer
		// zero in that state, which gives scripts a stable velocity type without
		// exposing solver storage.
		void GetLinearVelocity(ScriptCall &call) {
			call.ReturnVector3(physics::LinearVelocity(call.World(), call.Subject()));
		}

		void GetAngularVelocity(ScriptCall &call) {
			call.ReturnVector3(physics::AngularVelocity(call.World(), call.Subject()));
		}

		void GetAppliedForce(ScriptCall &call) {
			call.ReturnVector3(physics::AppliedForce(call.World(), call.Subject()));
		}

		void GetAppliedTorque(ScriptCall &call) {
			call.ReturnVector3(physics::AppliedTorque(call.World(), call.Subject()));
		}

		void SetLinearVelocity(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::SetLinearVelocity(
					call.World(), call.Subject(), AsVector3(call, 0, "SetLinearVelocity")
				)) {
				call.Raise("SetLinearVelocity needs a simulated non-static BasePart and a physics world");
			}
		}

		void SetAngularVelocity(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::SetAngularVelocity(
					call.World(), call.Subject(), AsVector3(call, 0, "SetAngularVelocity")
				)) {
				call.Raise("SetAngularVelocity needs a simulated non-static BasePart and a physics world");
			}
		}

		void ApplyImpulse(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::ApplyImpulse(call.World(), call.Subject(), AsVector3(call, 0, "ApplyImpulse"))) {
				call.Raise("ApplyImpulse needs a simulated dynamic BasePart and a physics world");
			}
		}

		void ApplyImpulseAtPosition(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::ApplyImpulseAtPosition(
					call.World(),
					call.Subject(),
					AsVector3(call, 0, "ApplyImpulseAtPosition"),
					AsVector3(call, 1, "ApplyImpulseAtPosition")
				)) {
				call.Raise("ApplyImpulseAtPosition needs a simulated dynamic BasePart and a physics world");
			}
		}

		void ApplyAngularImpulse(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::ApplyAngularImpulse(
					call.World(), call.Subject(), AsVector3(call, 0, "ApplyAngularImpulse")
				)) {
				call.Raise("ApplyAngularImpulse needs a simulated dynamic BasePart and a physics world");
			}
		}

		// What a constraint held its parts with over the last physics step, in
		// newtons and newton metres. Zero while nothing solves it.
		void GetConstraintForce(ScriptCall &call) {
			call.ReturnNumber(static_cast<double>(physics::JointLoadOf(call.World(), call.Subject()).Force));
		}

		void GetConstraintTorque(ScriptCall &call) {
			call.ReturnNumber(static_cast<double>(physics::JointLoadOf(call.World(), call.Subject()).Torque));
		}

		void SetAppliedForce(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::SetAppliedForce(
					call.World(), call.Subject(), AsVector3(call, 0, "SetAppliedForce")
				)) {
				call.Raise("SetAppliedForce needs a simulated dynamic BasePart and a physics world");
			}
		}

		void SetAppliedTorque(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!physics::SetAppliedTorque(
					call.World(), call.Subject(), AsVector3(call, 0, "SetAppliedTorque")
				)) {
				call.Raise("SetAppliedTorque needs a simulated dynamic BasePart and a physics world");
			}
		}

		void SetSpawnSamples(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::GpuParticleField>(call.Subject()) == nullptr) {
				call.ReturnBoolean(false);
				return;
			}
			const auto bytes = call.AsBytes(
				0, scene::MAX_GPU_PARTICLE_SPAWN_SAMPLES * scene::GPU_PARTICLE_SPAWN_SAMPLE_BYTES
			);
			call.ReturnBoolean(scene::SetGpuParticleSpawnSamples(call.World(), call.Subject(), bytes));
		}
		void SetParticleLayer(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (call.World().Get<scene::GpuParticleField>(call.Subject()) == nullptr) {
				call.ReturnBoolean(false);
				return;
			}
			const double index = call.AsNumber(0);
			if (!std::isfinite(index) || index < 0 || index > 2 || std::floor(index) != index) {
				call.ReturnBoolean(false);
				return;
			}
			scene::GpuParticleStyle style;
			style.Colour = AsColor3(call, 1, "SetLayer");
			style.Alpha = static_cast<float>(call.AsNumber(2));
			style.Size = static_cast<float>(call.AsNumber(3));
			style.Acceleration = AsVector3(call, 4, "SetLayer");
			call.ReturnBoolean(
				scene::SetGpuParticleStyle(call.World(), call.Subject(), static_cast<uint32_t>(index), style)
			);
		}

		// `breakGroup:Break()` cuts the whole group loose.
		void Break(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			const ecs::ClassId breakGroup = ecs::Classes::Find(Name("BreakGroup"));
			if (!breakGroup.IsValid() || !call.World().IsA(call.Subject(), breakGroup)) {
				call.Raise("Break needs a BreakGroup");
			}
			call.ReturnNumber(static_cast<double>(scene::ReleaseBreakGroup(call.World(), call.Subject())));
		}

		// `breakGroup:BreakPiece(piece)` breaks one piece off, and lets go what it
		// held up.
		void BreakPiece(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!call.World().Has<scene::BreakGroup>(call.Subject()))
				call.Raise("BreakPiece needs a BreakGroup");
			const Entity piece = call.AsInstance(0);
			if (scene::BreakGroupOf(call.World(), piece) != call.Subject())
				call.Raise("BreakPiece needs a part of this group");
			const scene::BreakResult result = scene::BreakPieces(call.World(), call.Subject(), {&piece, 1});
			if (result.Refused) call.Raise("this group holds more pieces or links than the world allows");
			call.ReturnNumber(static_cast<double>(result.Released));
		}

		// `breakGroup:BakePieces(part, divisions, foundation)` replaces a box with
		// a grid of welded pieces.
		void BakePieces(ScriptCall &call) {
			RequireOwnedMutation(call, call.Subject());
			if (!call.World().Has<scene::BreakGroup>(call.Subject()))
				call.Raise("BakePieces needs a BreakGroup");
			const Entity part = call.AsInstance(0);
			RequireOwnedSubtree(call, part);
			const core::Vector3 wanted = AsVector3(call, 1, "BakePieces");
			uint32_t divisions[3] = {};
			const float along[3] = {wanted.X, wanted.Y, wanted.Z};
			for (size_t axis = 0; axis < 3; axis++) {
				if (!(along[axis] >= 1.0f && along[axis] <= float(scene::MAXIMUM_BAKED_PIECES_PER_AXIS)))
					call.Raise("BakePieces needs 1 to 64 pieces along each axis");
				divisions[axis] = static_cast<uint32_t>(along[axis]);
			}
			const Entity foundation =
				call.Arguments() > 2 && !call.IsNil(2) ? call.AsInstance(2) : ecs::NULL_ENTITY;
			const size_t made = scene::BakePieces(call.World(), call.Subject(), part, divisions, foundation);
			if (made == 0)
				call.Raise(
					"BakePieces needs a Block part, a foundation outside the group and at most 512 pieces"
				);
			call.ReturnNumber(static_cast<double>(made));
		}

		// The table both VMs install.
		//
		// **Order is install order and nothing depends on it**, unlike the service
		// catalogue: a method table is a map from a name to a callable and no
		// entry can be reached before another. Grouped by what they do, so a
		// reader can see that the four attribute calls arrived together.
		constexpr std::array<InstanceMethod, 229> SCRIPT_METHODS{{
			{"TrackSurface", TrackerTrackSurface},
			{"GetSurfaceAt", WaterGetSurfaceAt},
			{"GetVolume", WaterGetVolume},
			{"AddWater", WaterAddWater},
			{"GetWaterContact", PartGetWaterContact},
			{"Splash", WetnessSplash},
			{"Wipe", WetnessWipe},
			{"SetDrops", WetnessSetDrops},
			{"GetWetness", WetnessGetWetness},
			{"Solve", BoneControllerSolve},
			{"GetChain", BoneControllerGetChain},
			{"SetChain", BoneControllerSetChain},
			{"AddBone", BoneControllerAddBone},
			{"ClearChain", BoneControllerClearChain},
			{"GetBoneInterpolations", BoneControllerGetBoneInterpolations},
			{"GetDeformedVertices", SoftBodyGetDeformedVertices},
			{"GetDisplacements", SoftBodyGetDisplacements},
			{"Poke", SoftBodyPoke},
			{"TrackVertex", TrackerTrackVertex},
			{"TrackTriangle", TrackerTrackTriangle},
			{"TrackClosest", TrackerTrackClosest},
			{"RaycastMesh", MeshRaycast},
			{"GetVertexPosition", MeshGetVertexPosition},
			{"GetVertexPositions", MeshGetVertexPositions},
			{"GetTriangleVertices", MeshGetTriangleVertices},
			{"GetTargetError", BoneControllerGetTargetError},
			{"GetParticles", ClothGetParticles},
			{"SetPoints", StrandSetPoints, "ClothStrand"},
			{"GetPoints", StrandGetPoints, "ClothStrand"},
			{"GetParticleUVs", ClothGetParticleUVs},
			{"GetParticle", ClothGetParticle},
			{"PushParticle", ClothPushParticle},
			{"PlaceParticle", ClothPlaceParticle},
			{"GetParticleVelocity", ClothGetParticleVelocity},
			{"FindNearestParticle", ClothFindNearestParticle},
			{"PinParticle", ClothPinParticle},
			{"FindNearestVertex", SoftBodyFindNearestVertex},
			{"GetVertexVelocity", SoftBodyGetVertexVelocity},
			{"PlaceVertex", SoftBodyPlaceVertex},
			{"PinVertex", SoftBodyPinVertex},
			{"GetVolumeRatio", SoftBodyGetVolumeRatio},
			{"GetLatticeNodes", TissueGetLatticeNodes},
			{"SetRestOffsets", TissueSetRestOffsets},
			{"GetDeformedPositionsAsync", MeshDeformGetPositions},
			{"GetDeformedAttributesAsync", MeshDeformGetAttributes},
			{"GetDeformedReadTime", MeshDeformGetReadTime},
			{"GetContacts", SkinContactGetContacts},
			{"GetContactors", SkinContactGetContactors},
			{"GetTornCount", DeformGetTornCount},
			{"Mend", DeformMend},
			{"GetPieces", ClothGetPieces},
			{"GetParticlePieces", ClothGetParticlePieces},
			{"DropPiece", ClothDropPiece},
			{"GetStretch", ClothGetStretch},
			{"Reset", DeformReset},
			{"Sample", SampleWeather},
			{"SampleVortex", SampleWeatherVortex},
			{"SetSpawnSamples", SetSpawnSamples},
			{"SetLayer", SetParticleLayer},
			{"SetInput", ImageGraphSetInput},
			{"GetInput", ImageGraphGetInput},
			{"GetImage", ImageGraphGetImage},
			{"SetGraphDocument", ImageGraphSetDocument},
			{"GetGraphDocument", ImageGraphGetDocument},
			{"ClearCache", ImageGraphClearCache},
			{"ReadImage", ReadImage},
			{"SetTileTextures", SetTileTextures},
			{"SetMaterialParameter", SetMaterialParameter},
			{"SetMaterialTexture", SetMaterialTexture},
			{"GetPivot", GetPivot},
			{"PivotTo", PivotTo},
			{"BulkMoveTo", BulkMoveTo},
			{"BulkPivotTo", BulkPivotTo},
			{"SetLocalTransparency", SetLocalTransparency},
			{"GetPortalTransit", GetPortalTransit},
			{"GetRenderCFrame", GetRenderCFrame},
			{"GetLinearVelocity", GetLinearVelocity},
			{"GetAngularVelocity", GetAngularVelocity},
			{"GetAppliedForce", GetAppliedForce},
			{"GetAppliedTorque", GetAppliedTorque},
			{"SetLinearVelocity", SetLinearVelocity},
			{"SetAngularVelocity", SetAngularVelocity},
			{"ApplyImpulse", ApplyImpulse},
			{"ApplyImpulseAtPosition", ApplyImpulseAtPosition},
			{"ApplyAngularImpulse", ApplyAngularImpulse},
			{"GetConstraintForce", GetConstraintForce},
			{"GetConstraintTorque", GetConstraintTorque},
			{"SetAppliedForce", SetAppliedForce},
			{"SetAppliedTorque", SetAppliedTorque},
			{"Break", Break},
			{"BreakPiece", BreakPiece},
			{"BakePieces", BakePieces},

			{"AddVertex", EditableMeshAddVertex},
			{"AddTriangle", EditableMeshAddTriangle},
			{"RemoveTriangle", EditableMeshRemoveTriangle},
			{"SetVertexPosition", EditableMeshSetVertexPosition},
			{"SetVertexNormal", EditableMeshSetVertexNormal},
			{"SetVertexUV", EditableMeshSetVertexUV},
			{"SetVertexColor", EditableMeshSetVertexColor},
			{"SetGeometry", EditableMeshSetGeometry},
			{"SetGeometryFromBuffer", EditableMeshSetGeometryFromBuffer},
			{"SetGeometryFromMesh", EditableMeshSetGeometryFromMesh},
			{"SetGeometryFromFields", EditableMeshSetGeometryFromFields},
			{"SetVertexSkin", EditableMeshSetVertexSkin},
			{"GetVertexSkin", EditableMeshGetVertexSkin},
			{"SetVertexAttribute", EditableMeshSetVertexAttribute},
			{"SetVertexStreamFromBuffer", EditableMeshSetVertexStreamFromBuffer},
			{"RecalculateNormals", EditableMeshRecalculateNormals},
			{"SetBones", SkinnedMeshPartSetBones},
			{"Clear", EditableMeshClear},
			{"Emit", ParticleEmitterEmit},
			{"Stamp", ProjectedDecalStamp},

			{"BakeAnimation", BakeAnimation},
			{"SetAnimationData", SetAnimationData},
			{"GetAnimationData", GetAnimationData},
			{"ClearAnimationData", ClearAnimationData},
			{"SetMarkers", AnimationBufferSetMarkers},
			{"GetMarkers", AnimationBufferGetMarkers},
			{"LoadAnimation", AnimatorLoadAnimation},
			{"Play", AnimationTrackPlay},
			{"Stop", AnimationTrackStop},
			{"Resume", SoundResume},
			{"AdjustSpeed", AnimationTrackAdjustSpeed},
			{"AdjustWeight", AnimationTrackAdjustWeight},
			{"GetMarkerReachedSignal", AnimationTrackGetMarkerReachedSignal},
			{"SetMask", AnimationTrackSetMask},
			{"GetMask", AnimationTrackGetMask},

			{"BuildLocomotion", MotionDatabaseBuildLocomotion},
			{"BuildFromClips", MotionDatabaseBuild},
			{"GetClips", MotionDatabaseGetClips},
			{"GetLocomotionRig", MotionDatabaseGetLocomotionRig},
			{"LoadMotionMatcher", AnimatorLoadMotionMatcher},
			{"GetMatchInfo", MotionMatcherGetMatchInfo},
			{"MatchRigs", RetargetProfileMatchRigs},
			{"SetBone", RetargetProfileSetBone},
			{"GetBones", RetargetProfileGetBones},
			{"RetargetClip", RetargetProfileRetarget},
			{"CompressClip", AnimationBufferCompress},
			{"SetMorphWeight", MorphSetWeight},
			{"GetMorphWeight", MorphGetWeight},
			{"GetMorphTargets", MorphGetTargets},
			{"SetMorphTarget", MorphSetTarget},
			{"SayLine", FaceSay},
			{"IsSpeaking", FaceIsSpeaking},
			{"SetPose", FaceSetPose},
			{"GetPose", FaceGetPose},
			{"GetPoses", FaceGetPoses},

			{"Resize", EditableImageResize},
			{"ToBuffer", EditableImageToBuffer},
			{"FromBuffer", EditableImageFromBuffer},
			{"FromBase64", EditableImageFromBase64},
			{"FromEncodedBuffer", EditableImageFromEncodedBuffer},
			{"ToBase64", EditableImageToBase64},
			{"ToEncodedBuffer", EditableImageToEncodedBuffer},
			{"ToGltf", EditableMeshToGltf},
			{"FromGltf", EditableMeshFromGltf},
			{"DrawRectangle", EditableImageDrawRectangle},
			{"DrawLine", EditableImageDrawLine},
			{"DrawCircle", EditableImageDrawCircle},

			{"AddTag", AddTag},
			{"RemoveTag", RemoveTag},
			{"HasTag", HasTag},
			{"GetTags", GetTags},

			{"GetAttribute", GetAttribute},
			{"SetAttribute", SetAttribute},
			{"GetAttributes", GetAttributes},
			{"GetAttributeChangedSignal", GetAttributeChangedSignal},

			{"Equals", Equals},

			{"GetPlayers", GetPlayers},
			{"GetPlayerByUserId", GetPlayerByUserId},
			{"GetPlayerFromCharacter", GetPlayerFromCharacter},
			{"LoadCharacter", LoadCharacter},
			{"GetCharacters", PlayerGetCharacters},
			{"AddCharacter", PlayerAddCharacter},
			{"RemoveCharacter", PlayerRemoveCharacter},
			{"SetActiveCharacter", PlayerSetActiveCharacter},
			{"Move", Move},
			{"SetFacingDirection", PlayerSetFacingDirection},

			{"FireServer", FireServerMethod},
			{"FireClient", FireClientMethod},
			{"FireAllClients", FireAllClientsMethod},
			{"InvokeServer", InvokeServerMethod, "RemoteFunction"},
			{"InvokeClient", InvokeClientMethod, "RemoteFunction"},
			{"Fire", [](ScriptCall &call) { call.FireBindable(); }, "BindableEvent"},
			{"Invoke", [](ScriptCall &call) { call.InvokeBindable(); }, "BindableFunction"},

			{"CreateCharacter", CharacterServiceCreateCharacter},
			{"GetOutfits", CharacterServiceGetOutfits},
			{"AcquireDriver", CharacterServiceAcquireDriver},
			{"SetIntent", CharacterServiceSetIntent},
			{"ReleaseDriver", CharacterServiceReleaseDriver},
			{"GetDriver", CharacterServiceGetDriver},
			{"SetImportant", CharacterServiceSetImportant},
			{"Promote", CharacterServicePromote},
			{"GetFidelity", CharacterServiceGetFidelity},
			{"SetFidelitySettings", CharacterServiceSetFidelitySettings},
			{"GetFidelitySettings", CharacterServiceGetFidelitySettings},
			{"GetStatistics", CharacterServiceGetStatistics},
			{"GetState", HumanoidGetState},
			{"ChangeState", HumanoidChangeState},
			{"SetStateEnabled", HumanoidSetStateEnabled},
			{"GetStateEnabled", HumanoidGetStateEnabled},
			{"AddAccessory", AddAccessory},
			{"CutTo", CutTo},
			{"Render", RenderCameraOnce},
			{"ViewportPointToRay", ViewportPointToRay},

			{"IsA", IsA},
			{"Destroy", Destroy},
			{"ClearAllChildren", ClearAllChildren},
			{"Clone", Clone},
			{"GetChildren", GetChildren},
			{"GetDescendants", GetDescendants},
			{"FindFirstChild", FindFirstChild},
			{"WaitForChild", WaitForChild},
			{"FindFirstChildOfClass", FindFirstChildOfClass},
			{"FindFirstChildWhichIsA", FindFirstChildWhichIsA},
			{"FindFirstChildWhichHasComponent", FindFirstChildWhichHasComponent},
			{"FindFirstChildWhichHasComponents", FindFirstChildWhichHasComponents},
			{"FindFirstAncestor", FindFirstAncestor},
			{"FindFirstAncestorOfClass", FindFirstAncestorOfClass},
			{"FindFirstAncestorWhichIsA", FindFirstAncestorWhichIsA},
			{"GetFullName", GetFullName},
			{"IsDescendantOf", IsDescendantOf},
			{"IsAncestorOf", IsAncestorOf},
			{"GetPropertyChangedSignal", GetPropertyChangedSignal},

			{"KeepWorldAwake", KeepWorldAwake},
			{"LetWorldSleep", LetWorldSleep},
			{"IsKeepingWorldAwake", IsKeepingWorldAwake},

			{"SetNetworkOwner", SetNetworkOwner},
			{"GetNetworkOwner", GetNetworkOwner},
		}};
	}

	std::span<const InstanceMethod> NeutralInstanceMethods() {
		// **One table built from two arrays, and a function-local static because
		// the order across a translation-unit boundary is otherwise nobody's.**
		// Both VMs install every row and each carries the row's *index* - the
		// Luau trampoline on an upvalue and the JavaScript one as magic - so the
		// concatenation has to happen once and hand back the same span forever.
		static const std::vector<InstanceMethod> ALL = [] {
			std::vector<InstanceMethod> rows(SCRIPT_METHODS.begin(), SCRIPT_METHODS.end());
			const std::span<const InstanceMethod> gui = GuiInstanceMethods();
			rows.insert(rows.end(), gui.begin(), gui.end());
			const std::span<const InstanceMethod> chat = ChatInstanceMethods();
			rows.insert(rows.end(), chat.begin(), chat.end());
			const std::span<const InstanceMethod> localization = LocalizationInstanceMethods();
			rows.insert(rows.end(), localization.begin(), localization.end());
			const std::span<const InstanceMethod> tools = ToolInstanceMethods();
			rows.insert(rows.end(), tools.begin(), tools.end());
			const std::span<const InstanceMethod> streaming = StreamingInstanceMethods();
			rows.insert(rows.end(), streaming.begin(), streaming.end());
			const std::span<const InstanceMethod> teleport = TeleportInstanceMethods();
			rows.insert(rows.end(), teleport.begin(), teleport.end());
			const std::span<const InstanceMethod> bodies = BodyFieldInstanceMethods();
			rows.insert(rows.end(), bodies.begin(), bodies.end());
			const std::span<const InstanceMethod> foliage = FoliageInstanceMethods();
			rows.insert(rows.end(), foliage.begin(), foliage.end());
			const std::span<const InstanceMethod> groups = InstanceGroupInstanceMethods();
			rows.insert(rows.end(), groups.begin(), groups.end());
			const std::span<const InstanceMethod> terrain = TerrainInstanceMethods();
			rows.insert(rows.end(), terrain.begin(), terrain.end());
			const std::span<const InstanceMethod> works = TerrainWorkInstanceMethods();
			rows.insert(rows.end(), works.begin(), works.end());
			const std::span<const InstanceMethod> gravity = GravityInstanceMethods();
			rows.insert(rows.end(), gravity.begin(), gravity.end());
			const std::span<const InstanceMethod> vehicles = VehicleInstanceMethods();
			rows.insert(rows.end(), vehicles.begin(), vehicles.end());
			const std::span<const InstanceMethod> sound = SoundServiceInstanceMethods();
			rows.insert(rows.end(), sound.begin(), sound.end());
			const std::span<const InstanceMethod> sockets = WebSocketInstanceMethods();
			rows.insert(rows.end(), sockets.begin(), sockets.end());
			return rows;
		}();
		return ALL;
	}

	bool IsOtherClassMethod(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
		// Only the rows with a class, because this runs on every method lookup.
		static const std::vector<InstanceMethod> OWNED = [] {
			std::vector<InstanceMethod> rows;
			for (const InstanceMethod &method : NeutralInstanceMethods())
				if (method.Class != nullptr) rows.push_back(method);
			return rows;
		}();
		bool other = false;
		for (const InstanceMethod &method : OWNED) {
			if (name != method.Name) continue;
			if (store.IsA(instance, ecs::Classes::Find(Name(method.Class)))) return false;
			other = true;
		}
		return other;
	}

	const InstanceMethod &InstanceMethodFor(const ecs::Store &store, ecs::Entity instance, size_t row) {
		// By row, the next one of the same name, round and round.
		static const std::vector<size_t> NEXT = [] {
			const std::span<const InstanceMethod> rows = NeutralInstanceMethods();
			std::map<std::string_view, std::vector<size_t>> named;
			for (size_t at = 0; at < rows.size(); ++at)
				named[rows[at].Name].push_back(at);
			std::vector<size_t> next(rows.size());
			for (const auto &[name, same] : named)
				for (size_t at = 0; at < same.size(); ++at)
					next[same[at]] = same[(at + 1) % same.size()];
			return next;
		}();
		const std::span<const InstanceMethod> rows = NeutralInstanceMethods();
		for (size_t at = NEXT[row]; at != row; at = NEXT[at])
			if (rows[at].Class != nullptr && store.IsA(instance, ecs::Classes::Find(Name(rows[at].Class))))
				return rows[at];
		return rows[row];
	}
}
