#include "Declaration.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controller.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/script/AutomationService.hpp>
#include <engine/script/ChildWaiters.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/Tasks.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/script/WorldQueries.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

namespace engine::script {
	namespace {
		using scene::AutomationRefusal;
		using scene::AutomationState;
		using scene::InputAutomationEvent;
		using scene::InputAutomationKind;
		using scene::InputAutomationState;
		using scene::KeyCode;
		using scene::TouchAutomationEvent;
		using scene::TouchAutomationPhase;

		// The control the mouse and the keyboard's text share, so that text typed after a
		// click arrives after it.
		constexpr std::string_view POINTER_LANE = "pointer";
		// How far a script sees when it does not say, and the furthest it may ask for.
		constexpr double DEFAULT_SIGHT = 512.0;
		constexpr double LONGEST_SIGHT = 100000.0;
		// How many parts one look answers with.
		constexpr uint32_t DEFAULT_PARTS = 64;
		constexpr uint32_t MOST_PARTS = 256;
		// The most moves one drag is made of.
		constexpr uint64_t DRAG_MOVES = 60;
		// How long `WaitUntilIdle` waits when the script does not say.
		constexpr double DEFAULT_IDLE_SECONDS = 60.0;

		// --- values --------------------------------------------------------------

		ScriptValue AutomationText(std::string_view text) {
			ScriptValue out(ValueTag::String);
			out.Text = text;
			return out;
		}

		ScriptValue AutomationNumber(double number) {
			ScriptValue out(ValueTag::Number);
			out.Number = number;
			return out;
		}

		ScriptValue AutomationFlag(bool flag) {
			ScriptValue out(flag ? ValueTag::True : ValueTag::False);
			out.Boolean = flag;
			return out;
		}

		ScriptValue AutomationVector(const core::Vector3 &vector) {
			ScriptValue out(ValueTag::Vector3);
			out.Vector = vector;
			return out;
		}

		// --- the caller ----------------------------------------------------------

		// Only a client has a screen and a player.
		void RequireClient(ScriptCall &call) {
			if (!call.Role().Client)
				call.Raise("AutomationService can only be used from a client script, such as a LocalScript");
		}

		bool LocalView(const ScriptCall &call) {
			return !call.Role().Server;
		}

		scene::AutomationOwner AutomationOwnerOf(const ScriptCall &call) {
			return {call.RuntimeIdentity(), call.Source()};
		}

		// `(taken, reason?)`, as every request answers.
		void AnswerRequest(ScriptCall &call, AutomationRefusal refusal) {
			call.ReturnBoolean(refusal == AutomationRefusal::None);
			if (refusal == AutomationRefusal::None)
				call.ReturnNil();
			else
				call.ReturnString(scene::Describe(refusal));
		}

		// The world's queue, to read. One that no host has touched refuses everything.
		const AutomationState &AutomationOf(ScriptCall &call) {
			static const AutomationState NOBODY;
			const auto *state = call.World().Resource<AutomationState>();
			return state == nullptr ? NOBODY : *state;
		}

		// Queues one request and answers the script.
		void Ask(ScriptCall &call, std::string_view lane, std::vector<AutomationState::Step> steps) {
			ecs::Store &store = call.World();
			// What a runtime left behind must not hold a control this one wants.
			ReapEndedRuntimes(store);
			AutomationState &state = scene::EnsureAutomation(store);
			const uint64_t tick = store.Time().Tick;
			const AutomationRefusal refusal = state.Admit(tick, steps.size());
			if (refusal == AutomationRefusal::None) {
				RememberRuntime(call);
				state.Queue(lane, std::move(steps), 1, tick, AutomationOwnerOf(call));
			}
			AnswerRequest(call, refusal);
		}

		// --- reading arguments ---------------------------------------------------

		// The point an argument is, or nothing when it is something else.
		std::optional<core::Vector2> PointArgument(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (call.IsNil(index) || !call.ReadBoundedValue(index, value, why, 1024)) return std::nullopt;
			const auto *point = value.As<core::Vector2>();
			return point == nullptr ? std::nullopt : std::optional(*point);
		}

		core::Vector2 RequirePoint(ScriptCall &call, size_t index, const char *what) {
			const auto point = PointArgument(call, index);
			if (!point || !std::isfinite(point->X) || !std::isfinite(point->Y))
				RaiseWith(call, std::string(what) + " expects a Vector2 in pixels");
			return *point;
		}

		bool OnScreen(const AutomationState &state, const core::Vector2 &point) {
			const core::Vector2 size = state.Viewport();
			return point.X >= 0.0f && point.Y >= 0.0f && point.X < size.X && point.Y < size.Y;
		}

		// A duration in ticks, at least one.
		uint64_t TicksArgument(ScriptCall &call, size_t index, const char *what) {
			const double seconds = call.AsNumber(index);
			const double delta = call.World().Time().Delta;
			if (!std::isfinite(seconds) || seconds < 0.0)
				RaiseWith(call, std::string(what) + " expects a time in seconds");
			const double ticks = delta > 0.0 ? std::ceil(seconds / delta - 1e-6) : 1.0;
			if (ticks > static_cast<double>(scene::MAXIMUM_AUTOMATION_TICKS)) {
				RaiseWith(
					call,
					std::string(what) + " lasts at most " + std::to_string(scene::MAXIMUM_AUTOMATION_TICKS) +
						" ticks"
				);
			}
			return std::max<uint64_t>(1, static_cast<uint64_t>(ticks));
		}

		std::string ButtonArgument(ScriptCall &call, size_t index, const char *what) {
			if (call.IsNil(index)) return "left";
			core::Name member;
			if (call.ReadEnum(index, core::Name("UserInputType"), member)) {
				if (member == core::Name("MouseButton1")) return "left";
				if (member == core::Name("MouseButton2")) return "right";
				if (member == core::Name("MouseButton3")) return "middle";
			}
			RaiseWith(
				call,
				std::string(what) + " expects Enum.UserInputType.MouseButton1, MouseButton2 or MouseButton3"
			);
			return {};
		}

		KeyCode KeyArgument(ScriptCall &call, size_t index, const char *what) {
			core::Name member;
			if (!call.ReadEnum(index, core::Name("KeyCode"), member))
				RaiseWith(call, std::string(what) + " expects an Enum.KeyCode");
			const KeyCode key = scene::KeyFromName(member.Text());
			if (key == KeyCode::Thumbstick1 || key == KeyCode::Thumbstick2)
				RaiseWith(call, std::string(what) + " cannot press a stick. Use SetThumbstick");
			if (key == KeyCode::Unknown)
				RaiseWith(call, std::string(what) + " expects a key and not Enum.KeyCode.Unknown");
			return key;
		}

		uint32_t FingerArgument(ScriptCall &call, size_t index, const char *what) {
			if (call.IsNil(index)) return 0;
			const double finger = call.AsNumber(index);
			if (!(finger >= 0.0 && finger <= 9.0) || std::floor(finger) != finger)
				RaiseWith(call, std::string(what) + " expects a finger from 0 to 9");
			return static_cast<uint32_t>(finger);
		}

		ecs::Entity InstanceArgument(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) return ecs::NULL_ENTITY;
			return InstanceForScriptRead(call.World(), call.AsInstance(index), LocalView(call));
		}

		// --- the mouse -----------------------------------------------------------

		InputAutomationEvent MoveTo(core::Vector2 point, bool relative = false) {
			InputAutomationEvent event;
			event.Kind = InputAutomationKind::MouseMove;
			event.X = point.X;
			event.Y = point.Y;
			event.Relative = relative;
			return event;
		}

		InputAutomationEvent PressOf(const std::string &button, InputAutomationState state) {
			InputAutomationEvent event;
			event.Kind = InputAutomationKind::MouseButton;
			event.State = state;
			event.Button = button;
			return event;
		}

		// `MoveMouse(point): (boolean, string?)`
		void MoveMouse(ScriptCall &call) {
			RequireClient(call);
			const core::Vector2 point = RequirePoint(call, 0, "MoveMouse");
			const AutomationState &state = AutomationOf(call);
			if (state.Blocked() == AutomationRefusal::None && !OnScreen(state, point))
				return AnswerRequest(call, AutomationRefusal::OutsideViewport);
			Ask(call, POINTER_LANE, {{0, MoveTo(point)}});
		}

		// `MoveMouseBy(delta): (boolean, string?)` - what turns a camera that hides the
		// pointer.
		void MoveMouseBy(ScriptCall &call) {
			RequireClient(call);
			Ask(call, POINTER_LANE, {{0, MoveTo(RequirePoint(call, 0, "MoveMouseBy"), true)}});
		}

		// `Click(target?, button?): (boolean, string?)` - at a point, on a `GuiObject`, or
		// where the pointer is.
		void ClickAt(ScriptCall &call) {
			RequireClient(call);
			const std::string button = ButtonArgument(call, 1, "Click");
			std::optional<core::Vector2> target;
			if (!call.IsNil(0)) {
				const AutomationState &state = AutomationOf(call);
				target = PointArgument(call, 0);
				if (!target) {
					gui::ScreenElement seen;
					if (!gui::ScreenElementOf(call.World(), InstanceArgument(call, 0), seen))
						return AnswerRequest(call, AutomationRefusal::NotVisible);
					target = (seen.Visible.Min + seen.Visible.Max) * 0.5f;
				}
				if (state.Blocked() == AutomationRefusal::None && !OnScreen(state, *target))
					return AnswerRequest(call, AutomationRefusal::OutsideViewport);
			}
			std::vector<AutomationState::Step> steps;
			if (target) steps.push_back({0, MoveTo(*target)});
			steps.push_back({0, PressOf(button, InputAutomationState::Down)});
			steps.push_back({1, PressOf(button, InputAutomationState::Up)});
			Ask(call, POINTER_LANE, std::move(steps));
		}

		// `MouseDown(button?)` and `MouseUp(button?)`.
		//@{
		void MouseDown(ScriptCall &call) {
			RequireClient(call);
			Ask(call,
				POINTER_LANE,
				{{0, PressOf(ButtonArgument(call, 0, "MouseDown"), InputAutomationState::Down)}});
		}
		void MouseUp(ScriptCall &call) {
			RequireClient(call);
			Ask(call,
				POINTER_LANE,
				{{0, PressOf(ButtonArgument(call, 0, "MouseUp"), InputAutomationState::Up)}});
		}
		//@}

		// `Scroll(notches): (boolean, string?)`, up and away from the player when positive.
		void ScrollWheel(ScriptCall &call) {
			RequireClient(call);
			const double notches = call.AsNumber(0);
			if (!(std::abs(notches) <= 100.0)) call.Raise("Scroll expects at most 100 notches");
			InputAutomationEvent event;
			event.Kind = InputAutomationKind::MouseWheel;
			event.Wheel = static_cast<float>(notches);
			Ask(call, POINTER_LANE, {{0, std::move(event)}});
		}

		// --- keys, buttons and sticks --------------------------------------------

		InputAutomationEvent KeyEventOf(KeyCode key, InputAutomationState state) {
			InputAutomationEvent event;
			event.Kind =
				key >= KeyCode::ButtonA ? InputAutomationKind::GamepadButton : InputAutomationKind::Key;
			event.State = state;
			event.Code = key;
			return event;
		}

		std::string KeyLane(KeyCode key) {
			return std::string("key ") + scene::Describe(key);
		}

		// `KeyDown(key)` and `KeyUp(key)`. A `KeyCode` from `ButtonA` on is a gamepad's.
		//@{
		void PressKey(ScriptCall &call) {
			RequireClient(call);
			const KeyCode key = KeyArgument(call, 0, "KeyDown");
			Ask(call, KeyLane(key), {{0, KeyEventOf(key, InputAutomationState::Down)}});
		}
		void LiftKey(ScriptCall &call) {
			RequireClient(call);
			const KeyCode key = KeyArgument(call, 0, "KeyUp");
			Ask(call, KeyLane(key), {{0, KeyEventOf(key, InputAutomationState::Up)}});
		}
		//@}

		void HoldFor(ScriptCall &call, KeyCode key, uint64_t ticks) {
			Ask(call,
				KeyLane(key),
				{{0, KeyEventOf(key, InputAutomationState::Down)},
				 {ticks, KeyEventOf(key, InputAutomationState::Up)}});
		}

		// `TapKey(key): (boolean, string?)`
		void TapKey(ScriptCall &call) {
			RequireClient(call);
			HoldFor(call, KeyArgument(call, 0, "TapKey"), 1);
		}

		// `HoldKey(key, seconds): (boolean, string?)`
		void HoldKey(ScriptCall &call) {
			RequireClient(call);
			const KeyCode key = KeyArgument(call, 0, "HoldKey");
			HoldFor(call, key, TicksArgument(call, 1, "HoldKey"));
		}

		// `TypeText(text): (boolean, string?)` - into whatever text box has the keyboard.
		void TypeText(ScriptCall &call) {
			RequireClient(call);
			InputAutomationEvent event;
			event.Kind = InputAutomationKind::Text;
			event.Text = call.AsBoundedString(0, scene::MAXIMUM_AUTOMATION_TEXT);
			if (event.Text.empty()) return AnswerRequest(call, AutomationRefusal::None);
			for (const char letter : event.Text) {
				const auto byte = static_cast<unsigned char>(letter);
				if (byte < 0x20 || byte == 0x7F)
					call.Raise("TypeText takes no control characters. Use TapKey for Return and Backspace");
			}
			Ask(call, POINTER_LANE, {{0, std::move(event)}});
		}

		// `SetThumbstick(Enum.KeyCode.Thumbstick1, Vector2): (boolean, string?)`, held
		// until it is set again. The number is the one `InputObject.Position` reports.
		void SetThumbstick(ScriptCall &call) {
			RequireClient(call);
			core::Name member;
			if (!call.ReadEnum(0, core::Name("KeyCode"), member) ||
				(member != core::Name("Thumbstick1") && member != core::Name("Thumbstick2")))
				call.Raise("SetThumbstick expects Enum.KeyCode.Thumbstick1 or Thumbstick2");
			const auto value = PointArgument(call, 1);
			if (!value || !(std::abs(value->X) <= 1.0f && std::abs(value->Y) <= 1.0f))
				call.Raise("SetThumbstick expects a Vector2 from -1 to 1");
			InputAutomationEvent event;
			event.Kind = InputAutomationKind::GamepadAxis;
			event.Code = scene::KeyFromName(member.Text());
			event.X = value->X;
			event.Y = value->Y;
			Ask(call, KeyLane(event.Code), {{0, std::move(event)}});
		}

		// --- fingers -------------------------------------------------------------

		TouchAutomationEvent FingerAt(uint32_t finger, TouchAutomationPhase phase, core::Vector2 point) {
			return {finger, phase, point.X, point.Y};
		}

		std::string FingerLane(uint32_t finger) {
			return "finger " + std::to_string(finger);
		}

		// `TouchTap(point, finger?): (boolean, string?)`
		void TouchTap(ScriptCall &call) {
			RequireClient(call);
			const core::Vector2 point = RequirePoint(call, 0, "TouchTap");
			const uint32_t finger = FingerArgument(call, 1, "TouchTap");
			const AutomationState &state = AutomationOf(call);
			if (state.Blocked() == AutomationRefusal::None && !OnScreen(state, point))
				return AnswerRequest(call, AutomationRefusal::OutsideViewport);
			Ask(call,
				FingerLane(finger),
				{{0, FingerAt(finger, TouchAutomationPhase::Down, point)},
				 {1, FingerAt(finger, TouchAutomationPhase::Up, point)}});
		}

		// `TouchDrag(from, to, seconds, finger?): (boolean, string?)`
		void TouchDrag(ScriptCall &call) {
			RequireClient(call);
			const core::Vector2 from = RequirePoint(call, 0, "TouchDrag");
			const core::Vector2 to = RequirePoint(call, 1, "TouchDrag");
			const uint64_t ticks = TicksArgument(call, 2, "TouchDrag");
			const uint32_t finger = FingerArgument(call, 3, "TouchDrag");
			const AutomationState &state = AutomationOf(call);
			if (state.Blocked() == AutomationRefusal::None &&
				(!OnScreen(state, from) || !OnScreen(state, to)))
				return AnswerRequest(call, AutomationRefusal::OutsideViewport);

			std::vector<AutomationState::Step> steps;
			const uint64_t moves = std::min(ticks, DRAG_MOVES);
			steps.push_back({0, FingerAt(finger, TouchAutomationPhase::Down, from)});
			for (uint64_t move = 1; move <= moves; move++) {
				const float along = static_cast<float>(move) / static_cast<float>(moves);
				steps.push_back(
					{move * ticks / moves,
					 FingerAt(finger, TouchAutomationPhase::Move, from + (to - from) * along)}
				);
			}
			steps.push_back({ticks + 1, FingerAt(finger, TouchAutomationPhase::Up, to)});
			Ask(call, FingerLane(finger), std::move(steps));
		}

		// `ReleaseAll()` - forgets what this script has waiting and lets go of what it holds.
		void ReleaseAll(ScriptCall &call) {
			RequireClient(call);
			// Releases, as a player who lets go. `StopAutomation` takes the input back instead.
			if (auto *state = call.World().ResourceMutable<AutomationState>())
				state->Release(AutomationOwnerOf(call), call.World().Time().Tick);
		}

		// --- looking at the screen -----------------------------------------------

		// What `FindGui` and its kin look for. Everything given has to match.
		struct GuiQuery {
			std::string Name;
			std::string Text;
			std::string TextContains;
			ecs::ClassId Class;
			std::optional<bool> Interactive;
			ecs::Entity Root;
			bool LocalView = true;
		};

		GuiQuery ReadGuiQuery(ScriptCall &call, size_t index, const char *what) {
			GuiQuery query;
			query.LocalView = LocalView(call);
			const ScriptValue value = ReadDeclaration(call, index, what);
			if (value.Tag == ValueTag::String) {
				query.Name = value.Text;
				return query;
			}
			Declaration fields(call, &value, std::string(what) + " query");
			query.Name = fields.Text("Name");
			query.Text = fields.Text("Text");
			query.TextContains = fields.Text("TextContains");
			if (const std::string name = fields.Text("Class"); !name.empty()) {
				query.Class = ecs::Classes::Find(core::Name(name));
				if (!query.Class.IsValid()) fields.Refuse("Class", "is not a class");
			}
			if (fields.Take("Interactive") != nullptr) query.Interactive = fields.Flag("Interactive");
			fields.Finish();
			return query;
		}

		bool Matches(const ecs::Store &store, const GuiQuery &query, const gui::ScreenElement &element) {
			if (query.Interactive && *query.Interactive != element.Interactive) return false;
			if (query.Class.IsValid() && !store.IsA(element.Instance, query.Class)) return false;
			if (!query.Name.empty() && store.InstanceNameOf(element.Instance).Text() != query.Name)
				return false;
			if (!query.Text.empty() || !query.TextContains.empty()) {
				const auto *label = store.Get<gui::Label>(element.Instance);
				if (label == nullptr) return false;
				if (!query.Text.empty() && label->Text != query.Text) return false;
				if (label->Text.find(query.TextContains) == std::string::npos) return false;
			}
			return InstanceVisibleToScript(store, element.Instance, query.LocalView);
		}

		// The matching elements, front to back.
		std::vector<ecs::Entity> LookForGui(const ecs::Store &store, const GuiQuery &query, bool first) {
			std::vector<gui::ScreenElement> seen;
			std::vector<ecs::Entity> found;
			gui::ScreenElements(store, query.Root, seen);
			for (const gui::ScreenElement &element : seen) {
				if (!Matches(store, query, element)) continue;
				found.push_back(element.Instance);
				if (first) break;
			}
			return found;
		}

		void AnswerInstance(ScriptCall &call, ecs::Entity instance) {
			if (instance == ecs::NULL_ENTITY)
				call.ReturnNil();
			else
				call.ReturnInstance(instance);
		}

		// `FindGui(query, root?): GuiObject?`
		void FindGui(ScriptCall &call) {
			RequireClient(call);
			GuiQuery query = ReadGuiQuery(call, 0, "FindGui");
			query.Root = InstanceArgument(call, 1);
			const auto found = LookForGui(call.World(), query, true);
			AnswerInstance(call, found.empty() ? ecs::NULL_ENTITY : found.front());
		}

		// `FindAllGui(query, root?): { GuiObject }`
		void FindAllGui(ScriptCall &call) {
			RequireClient(call);
			GuiQuery query = ReadGuiQuery(call, 0, "FindAllGui");
			query.Root = InstanceArgument(call, 1);
			call.ReturnInstances(LookForGui(call.World(), query, false));
		}

		// `GetInteractiveGui(root?): { GuiObject }`
		void GetInteractiveGui(ScriptCall &call) {
			RequireClient(call);
			GuiQuery query;
			query.Interactive = true;
			query.LocalView = LocalView(call);
			query.Root = InstanceArgument(call, 0);
			call.ReturnInstances(LookForGui(call.World(), query, false));
		}

		// `GetGuiPoint(gui): Vector2?` - the middle of what can be seen of it.
		void GetGuiPoint(ScriptCall &call) {
			RequireClient(call);
			gui::ScreenElement seen;
			if (!gui::ScreenElementOf(call.World(), InstanceArgument(call, 0), seen)) return call.ReturnNil();
			call.ReturnVector2((seen.Visible.Min + seen.Visible.Max) * 0.5f);
		}

		// `GetGuiAtPoint(point): GuiObject?` - what a press there goes to.
		void GetGuiAtPoint(ScriptCall &call) {
			RequireClient(call);
			AnswerInstance(call, gui::ScreenTargetAt(call.World(), RequirePoint(call, 0, "GetGuiAtPoint")));
		}

		// `GetViewportSize(): Vector2`
		void GetViewportSize(ScriptCall &call) {
			RequireClient(call);
			call.ReturnVector2(AutomationOf(call).Viewport());
		}

		// --- looking at the world ------------------------------------------------

		// The view the player looks through, or false when nothing is drawn.
		bool LiveView(const ecs::Store &store, scene::CameraViewport &view) {
			const auto *active = store.Resource<scene::ActiveCamera>();
			return active != nullptr && store.Alive(active->Entity) &&
				   scene::ResolveCameraViewport(store, active->Entity, view) && view.Size.X > 0.0f &&
				   view.Size.Y > 0.0f;
		}

		ecs::Entity OwnCharacter(const ecs::Store &store) {
			const auto *local = store.Resource<scene::LocalPlayer>();
			return local == nullptr || !store.Alive(local->Instance)
					   ? ecs::NULL_ENTITY
					   : scene::CharacterOf(store, local->Instance);
		}

		// The player's own character and everything in it, in the order a query wants.
		std::vector<ecs::Entity> OwnParts(const ecs::Store &store) {
			std::vector<ecs::Entity> parts;
			if (const ecs::Entity own = OwnCharacter(store); own != ecs::NULL_ENTITY) parts.push_back(own);
			for (size_t index = 0; index < parts.size(); index++)
				store.EachChild(parts[index], [&](ecs::Entity child) { parts.push_back(child); });
			std::sort(parts.begin(), parts.end(), [](ecs::Entity left, ecs::Entity right) {
				return left.Id < right.Id;
			});
			return parts;
		}

		// `WorldToScreen(position): (Vector2, boolean, number)` - the pixel, whether it is on
		// the screen, and how far in front of the camera the position is.
		void WorldToScreen(ScriptCall &call) {
			RequireClient(call);
			core::Vector3 position;
			if (!call.ReadProperty(0, ecs::PropertyType::Vector3, core::Name(), &position))
				call.Raise("WorldToScreen expects a Vector3");
			scene::CameraViewport view;
			core::Vector2 point;
			float depth = 0.0f;
			if (LiveView(call.World(), view)) depth = scene::WorldToViewportPoint(view, position, point);
			call.ReturnVector2(point);
			call.ReturnBoolean(
				depth > 0.0f && point.X >= 0.0f && point.Y >= 0.0f && point.X < view.Size.X &&
				point.Y < view.Size.Y
			);
			call.ReturnNumber(depth);
		}

		// `GetWorldAtPoint(point, distance?): RaycastResult?` - the first thing behind a
		// pixel, looking through the player's own character.
		void GetWorldAtPoint(ScriptCall &call) {
			RequireClient(call);
			const core::Vector2 point = RequirePoint(call, 0, "GetWorldAtPoint");
			const double distance = call.IsNil(1) ? DEFAULT_SIGHT : call.AsNumber(1);
			if (!(distance > 0.0 && distance <= LONGEST_SIGHT))
				call.Raise("GetWorldAtPoint expects a distance above 0");
			const ecs::Store &store = call.World();
			scene::CameraViewport view;
			if (!LiveView(store, view)) return call.ReturnHit(ScriptHit{});
			const std::vector<ecs::Entity> own = OwnParts(store);
			physics::PhysicsQueryParams params;
			params.Ignore = own;
			call.ReturnHit(ReportedHit(
				store,
				physics::Raycast(
					store, scene::ViewportPointToRay(view, point), static_cast<float>(distance), params
				)
			));
		}

		struct SeenPart {
			ecs::Entity Part;
			float Distance = 0.0f;
			core::Vector3 Middle;
		};

		// The parts whose sphere is in the view, nearest first.
		std::vector<SeenPart> PartsInView(
			const ecs::Store &store,
			const scene::CameraViewport &view,
			ecs::Entity root,
			float reach,
			bool localView
		) {
			const ecs::Entity own = OwnCharacter(store);
			// The four sides of the picture as planes that face inwards, seen from the eye.
			const glm::mat4 rows = glm::transpose(
				scene::ResolveCamera(core::CFrame{}, view.Lens, view.Size.X / view.Size.Y).Projection
			);
			std::array<glm::vec4, 4> sides{
				rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1]
			};
			for (glm::vec4 &side : sides)
				side /= glm::length(glm::vec3(side));
			std::vector<SeenPart> seen;
			// `Each` has no const overload; the walk only reads.
			const_cast<ecs::Store &>(store)
				.Each<const scene::Transform, const scene::Bounds, const scene::Visual>(
					[&](ecs::Entity part,
						const scene::Transform &transform,
						const scene::Bounds &bounds,
						const scene::Visual &visual) {
						if (!visual.Visible || visual.Transparency >= 1.0f) return;
						const core::Vector3 local = view.Frame.PointToObjectSpace(transform.Frame.Position);
						const float radius = bounds.HalfExtent.Magnitude();
						const float depth = -local.Z;
						const float distance = local.Magnitude();
						if (depth + radius <= 0.0f || distance - radius > reach) return;
						const glm::vec4 middle(local.X, local.Y, local.Z, 1.0f);
						for (const glm::vec4 &side : sides)
							if (glm::dot(side, middle) < -radius) return;
						seen.push_back({part, distance, transform.Frame.Position});
					}
				);
			std::erase_if(seen, [&](const SeenPart &part) {
				return (own != ecs::NULL_ENTITY && store.IsDescendantOf(part.Part, own)) ||
					   (root != ecs::NULL_ENTITY && part.Part != root &&
						!store.IsDescendantOf(part.Part, root)) ||
					   !InstanceVisibleToScript(store, part.Part, localView);
			});
			std::sort(seen.begin(), seen.end(), [](const SeenPart &left, const SeenPart &right) {
				return left.Distance != right.Distance ? left.Distance < right.Distance
													   : left.Part.Id < right.Part.Id;
			});
			return seen;
		}

		// Whether nothing stands between the picture and the middle of a part. A camera
		// without a vanishing point looks along parallel lines, not out of one eye.
		bool InPlainSight(
			const ecs::Store &store,
			const scene::CameraViewport &view,
			const SeenPart &part,
			const physics::PhysicsQueryParams &params
		) {
			core::Vector3 from = view.Frame.Position;
			if (!scene::HasVanishingPoint(view.Lens)) {
				core::Vector2 point;
				// The middle is beside or behind the camera, so nothing can be in front.
				if (scene::WorldToViewportPoint(view, part.Middle, point) <= 0.0f) return true;
				from = scene::ViewportPointToRay(view, point).Origin;
			}
			const core::Vector3 way = part.Middle - from;
			const float length = way.Magnitude();
			if (length <= 0.001f) return true;
			const auto hit = physics::Raycast(store, core::Ray{from, way * (1.0f / length)}, length, params);
			// What stands in front hides it. A part nothing can touch hides nothing.
			return !hit || hit->Owner == part.Part;
		}

		// `GetVisibleParts(options?, root?): ({ BasePart }, { number })` - the parts in view
		// and how far each is from the camera, nearest first.
		void GetVisibleParts(ScriptCall &call) {
			RequireClient(call);
			double reach = DEFAULT_SIGHT;
			uint32_t most = DEFAULT_PARTS;
			bool unobstructed = false;
			if (!call.IsNil(0)) {
				const ScriptValue value = ReadDeclaration(call, 0, "GetVisibleParts");
				Declaration options(call, &value, "GetVisibleParts options");
				reach = options.Number("MaxDistance").value_or(DEFAULT_SIGHT);
				if (!(reach > 0.0 && reach <= LONGEST_SIGHT)) options.Refuse("MaxDistance", "is above 0");
				most = options.Whole("MaxParts").value_or(DEFAULT_PARTS);
				if (most == 0 || most > MOST_PARTS) options.Refuse("MaxParts", "is from 1 to 256");
				unobstructed = options.Flag("Unobstructed");
				options.Finish();
			}
			const ecs::Store &store = call.World();
			const ecs::Entity root = InstanceArgument(call, 1);
			std::vector<ecs::Entity> parts;
			ScriptValue distances(ValueTag::Array);
			scene::CameraViewport view;
			if (LiveView(store, view)) {
				ENGINE_PROFILE_CAT("automation look", core::ProfileCategory::Script);
				const std::vector<ecs::Entity> own = OwnParts(store);
				physics::PhysicsQueryParams params;
				params.Ignore = own;
				for (const SeenPart &part :
					 PartsInView(store, view, root, static_cast<float>(reach), LocalView(call))) {
					if (parts.size() >= most) break;
					if (unobstructed && !InPlainSight(store, view, part, params)) continue;
					parts.push_back(part.Part);
					distances.Items.push_back(AutomationNumber(part.Distance));
				}
			}
			call.ReturnInstances(parts);
			call.ReturnValue(distances);
		}

		// `GetCharacterState(): CharacterReport?` - the local player's own character.
		void GetCharacterState(ScriptCall &call) {
			RequireClient(call);
			const ecs::Store &store = call.World();
			const ecs::Entity character = OwnCharacter(store);
			const ecs::Entity humanoid =
				character == ecs::NULL_ENTITY ? character : scene::HumanoidOfCharacter(store, character);
			const auto *body = humanoid == ecs::NULL_ENTITY ? nullptr : store.Get<scene::Humanoid>(humanoid);
			const auto *place = body == nullptr ? nullptr : store.Get<scene::Transform>(body->RootPart);
			if (place == nullptr) return call.ReturnNil();
			const auto *motion = store.Get<scene::Motion>(body->RootPart);
			ScriptValue out(ValueTag::Map);
			out.Entries = {
				{"Position", AutomationVector(place->Frame.Position)},
				{"LookVector", AutomationVector(place->Frame.LookVector())},
				{"Velocity", AutomationVector(motion == nullptr ? core::Vector3{} : motion->Linear)},
				{"MoveDirection", AutomationVector(body->MoveDirection)},
				{"State", AutomationText(scene::CharacterStateOf(store, humanoid).Text())},
				{"Grounded", AutomationFlag(body->GroundEntity != ecs::NULL_ENTITY)},
				{"Health", AutomationNumber(body->Health)},
				{"MaxHealth", AutomationNumber(body->MaxHealth)},
				{"WalkSpeed", AutomationNumber(body->WalkSpeed)},
				{"JumpSpeed", AutomationNumber(body->JumpSpeed)},
			};
			call.ReturnValue(out);
		}

		// --- itself --------------------------------------------------------------

		// `GetHeldInput(): HeldInput` - what is held now, by whoever holds it.
		void GetHeldInput(ScriptCall &call) {
			RequireClient(call);
			ScriptValue keys(ValueTag::Array);
			ScriptValue buttons(ValueTag::Array);
			core::Vector2 mouse;
			std::array<core::Vector2, 2> sticks;
			const auto name = [](KeyCode key) { return AutomationText(scene::Describe(key)); };
			if (const auto *input = call.World().Resource<scene::InputState>()) {
				mouse = input->MousePosition;
				for (size_t key = 1; key < static_cast<size_t>(KeyCode::KeyboardCount); key++) {
					if (input->IsKeyDown(static_cast<KeyCode>(key)))
						keys.Items.push_back(name(static_cast<KeyCode>(key)));
				}
				for (uint8_t button = 0; button < static_cast<uint8_t>(scene::MouseButton::Count); button++) {
					if (input->IsButtonDown(static_cast<scene::MouseButton>(button)))
						buttons.Items.push_back(AutomationText("MouseButton" + std::to_string(button + 1)));
				}
			}
			if (const auto *pads = call.World().Resource<scene::ControllerState>()) {
				for (const auto &pad : pads->Slots) {
					if (!pad.Connected) continue;
					for (uint8_t button = 0; button < static_cast<uint8_t>(scene::ControllerButton::Count);
						 button++) {
						const auto which = static_cast<scene::ControllerButton>(button);
						if (pad.IsDown(which)) keys.Items.push_back(name(scene::KeyOf(which)));
					}
					const auto axis = [&](scene::ControllerAxis which) {
						return pad.Axes[static_cast<size_t>(which)];
					};
					sticks = {
						core::Vector2{axis(scene::ControllerAxis::LeftX), axis(scene::ControllerAxis::LeftY)},
						core::Vector2{
							axis(scene::ControllerAxis::RightX), axis(scene::ControllerAxis::RightY)
						}
					};
					break;
				}
			}
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Keys", std::move(keys));
			out.Entries.emplace_back("MouseButtons", std::move(buttons));
			out.Entries.emplace_back("MousePosition", ScriptValue::Of(mouse));
			out.Entries.emplace_back("Thumbstick1", ScriptValue::Of(sticks[0]));
			out.Entries.emplace_back("Thumbstick2", ScriptValue::Of(sticks[1]));
			call.ReturnValue(out);
		}

		// `GetStatus(): AutomationStatus`
		void GetAutomationStatus(ScriptCall &call) {
			RequireClient(call);
			const AutomationState &state = AutomationOf(call);
			const scene::AutomationOwner owner = AutomationOwnerOf(call);
			const auto held = std::count_if(
				state.Held().begin(), state.Held().end(), [&](const scene::AutomationHold &hold) {
					return hold.Owner == owner;
				}
			);
			ScriptValue out(ValueTag::Map);
			out.Entries = {
				{"Available", AutomationFlag(state.Blocked() == AutomationRefusal::None)},
				{"Waiting", AutomationNumber(static_cast<double>(state.Waiting(owner)))},
				{"Held", AutomationNumber(static_cast<double>(held))},
				{"Fed", AutomationNumber(static_cast<double>(state.Fed()))},
				{"Refused", AutomationNumber(static_cast<double>(state.RefusedRequests()))},
			};
			if (state.Blocked() != AutomationRefusal::None)
				out.Entries.emplace_back("Reason", AutomationText(scene::Describe(state.Blocked())));
			call.ReturnValue(out);
		}

		// --- waiting -------------------------------------------------------------

		uint64_t WaitDeadline(ScriptCall &call, double seconds, const char *what) {
			if (!std::isfinite(seconds) || seconds < 0.0)
				RaiseWith(call, std::string(what) + " expects a time in seconds");
			const ecs::Store &store = call.World();
			return call.Clock().Now(store) + call.Clock().CountFor(store, seconds);
		}

		void Suspend(ScriptCall &call, uint64_t waiter) {
			if (waiter == 0) call.Raise("too many waits are already outstanding");
			call.AwaitChild(waiter);
		}

		// `WaitForGui(query, seconds, root?): GuiObject?`
		void WaitForGui(ScriptCall &call) {
			RequireClient(call);
			GuiQuery query = ReadGuiQuery(call, 0, "WaitForGui");
			if (call.IsNil(1)) call.Raise("WaitForGui needs how many seconds to wait");
			const uint64_t due = WaitDeadline(call, call.AsNumber(1), "WaitForGui");
			query.Root = InstanceArgument(call, 2);
			if (const auto found = LookForGui(call.World(), query, true); !found.empty())
				return call.ReturnInstance(found.front());
			const bool rooted = query.Root != ecs::NULL_ENTITY;
			Suspend(
				call,
				call.Waiters().AddCondition(
					[query, rooted](const ecs::Store &store, ChildWaiters::Resumption &answer) {
						// Nothing can appear under a root that has gone.
						if (rooted && !store.Alive(query.Root)) return true;
						const auto found = LookForGui(store, query, true);
						if (!found.empty()) answer.Child = found.front();
						return !found.empty();
					},
					due
				)
			);
		}

		// `WaitUntilIdle(seconds?): boolean` - until everything this script asked for has been
		// fed and the game has had a tick to react to it.
		void WaitUntilIdle(ScriptCall &call) {
			RequireClient(call);
			const uint64_t due =
				WaitDeadline(call, call.IsNil(0) ? DEFAULT_IDLE_SECONDS : call.AsNumber(0), "WaitUntilIdle");
			const scene::AutomationOwner owner = AutomationOwnerOf(call);
			const uint64_t stops = AutomationOf(call).Cancels();
			Suspend(
				call,
				call.Waiters().AddCondition(
					[owner, stops](const ecs::Store &store, ChildWaiters::Resumption &answer) {
						const auto *state = store.Resource<AutomationState>();
						if (state == nullptr) return true;
						if (state->Cancels() != stops) return true;
						answer.Met = state->Waiting(owner) == 0 && store.Time().Tick > state->LastFed() + 1;
						return *answer.Met;
					},
					due,
					true
				)
			);
		}

		constexpr std::array<ServiceMethod, 29> AUTOMATION_METHODS{{
			{"MoveMouse", MoveMouse},
			{"MoveMouseBy", MoveMouseBy},
			{"Click", ClickAt},
			{"MouseDown", MouseDown},
			{"MouseUp", MouseUp},
			{"Scroll", ScrollWheel},
			{"KeyDown", PressKey},
			{"KeyUp", LiftKey},
			{"TapKey", TapKey},
			{"HoldKey", HoldKey},
			{"TypeText", TypeText},
			{"SetThumbstick", SetThumbstick},
			{"TouchTap", TouchTap},
			{"TouchDrag", TouchDrag},
			{"ReleaseAll", ReleaseAll},
			{"GetViewportSize", GetViewportSize, true},
			{"GetGuiPoint", GetGuiPoint, true},
			{"GetGuiAtPoint", GetGuiAtPoint, true},
			{"FindGui", FindGui, true},
			{"FindAllGui", FindAllGui, true},
			{"GetInteractiveGui", GetInteractiveGui, true},
			{"WorldToScreen", WorldToScreen, true},
			{"GetWorldAtPoint", GetWorldAtPoint, true},
			{"GetVisibleParts", GetVisibleParts, true},
			{"GetCharacterState", GetCharacterState, true},
			{"GetHeldInput", GetHeldInput, true},
			{"GetStatus", GetAutomationStatus, true},
			{"WaitForGui", WaitForGui},
			{"WaitUntilIdle", WaitUntilIdle},
		}};

		constexpr std::array<ServiceSignal, 1> AUTOMATION_SIGNALS{{
			{"OnStopped", SignalKind::AutomationStopped},
		}};
	}

	std::string PumpAutomation(ScriptCall &call, uint64_t &seen) {
		ecs::Store &store = call.World();
		if (store.Resource<AutomationState>() == nullptr) return {};
		AutomationState &state = scene::EnsureAutomation(store);
		state.ReleaseMissing(store, store.Time().Tick);
		if (state.Cancels() == seen) return {};
		seen = state.Cancels();
		if (!call.Listening(SignalKind::AutomationStopped, ecs::NULL_ENTITY)) return {};
		const std::array<VirtualDeviceArgument, 1> reason{AutomationText(state.CancelReason())};
		return call.DispatchDevice(SignalKind::AutomationStopped, ecs::NULL_ENTITY, reason, ecs::NULL_ENTITY);
	}

	void StopAutomation(ScriptCall &call, ecs::Entity script) {
		if (auto *state = call.World().ResourceMutable<AutomationState>())
			state->ReleaseScript({call.RuntimeIdentity(), script}, call.World().Time().Tick);
	}

	const ServiceSurface &AutomationServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "AutomationService";
			surface.Methods = AUTOMATION_METHODS;
			surface.Signals = AUTOMATION_SIGNALS;
			return surface;
		}();
		return SURFACE;
	}
}
