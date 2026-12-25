// `InputActionService`: a client's named, typed actions, in neither language.
//
//     local actions = game:GetService("InputActionService")
//     actions:GetActionSignal("Jump", "Performed"):Connect(leap)
//     local steer = actions:GetActionValue("Steer") -- a Vector2
//
// Everything is one local player's, the first unless a method is told another.
// A definition is spelt as in a map's JSON, and everything the service hands
// back is a record with names like `Phase`.
//
// `InputActionSignals.cpp` holds what the signals pass.
//
// @tier L9 · shared

#include "InputActionLayer.hpp"
#include "Json.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/inputactions/Names.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/InputActionSignals.hpp>
#include <engine/script/InputEdges.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		using inputactions::ActionDefinition;
		using inputactions::ActionValue;
		using inputactions::BindingDefinition;
		using inputactions::DeviceHandle;
		using inputactions::InputActions;
		using inputactions::MapDefinition;
		using inputactions::MapIssue;
		using inputactions::SlotState;
		using inputactions::TransitionKind;
		using inputactions::ValueKind;

		[[noreturn]] void RefuseInput(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		InputActions &Actions(ScriptCall &call) {
			inputactions::ReadMapsBeforeFirstTick(call.World());
			InputActions *actions = inputactions::ActionsOf(call.World());
			if (actions == nullptr)
				call.Raise("InputActionService works on a client only: nobody plays in this world");
			return *actions;
		}

		// Has the world take back whatever this runtime makes once it has ended.
		void KeepWhileRunning(ScriptCall &call) {
			const uint64_t runtime = call.RuntimeIdentity();
			inputactions::TieOwner(call.World(), runtime, call.Devices().Life(), InputActionLayer(runtime));
		}

		// --- arguments -----------------------------------------------------------

		// The options table of a method, with every field asked for by name so that
		// a misspelt one is refused.
		class InputOptions {
		  public:
			InputOptions(ScriptCall &call, size_t index, const char *method) : Call(call), Method(method) {
				if (call.IsNil(index)) return;
				CodecStatus why = CodecStatus::Ok;
				ScriptValue read;
				if (!call.ReadValue(index, read, why)) RefuseInput(call, Method + ": " + call.Refused(why));
				// An empty table is an array in one language and a map in the other.
				if (read.Tag == ValueTag::Array && read.Items.empty()) return;
				if (read.Tag != ValueTag::Map) RefuseInput(call, Method + " takes its options as a table");
				Entries = std::move(read.Entries);
			}

			std::optional<ScriptValue> Take(std::string_view name) {
				const auto found =
					std::ranges::find(Entries, name, &std::pair<std::string, ScriptValue>::first);
				if (found == Entries.end()) return std::nullopt;
				ScriptValue value = std::move(found->second);
				Entries.erase(found);
				if (value.Tag == ValueTag::Nil) return std::nullopt;
				return value;
			}

			std::optional<double> Number(std::string_view name) {
				const std::optional<ScriptValue> value = Take(name);
				if (!value) return std::nullopt;
				if (value->Tag != ValueTag::Number || !std::isfinite(value->Number)) Wrong(name, "a number");
				return value->Number;
			}

			std::optional<bool> Flag(std::string_view name) {
				const std::optional<ScriptValue> value = Take(name);
				if (!value) return std::nullopt;
				if (value->Tag != ValueTag::True && value->Tag != ValueTag::False)
					Wrong(name, "true or false");
				return value->Tag == ValueTag::True;
			}

			std::optional<std::string> Text(std::string_view name) {
				std::optional<ScriptValue> value = Take(name);
				if (!value) return std::nullopt;
				if (value->Tag != ValueTag::String) Wrong(name, "text");
				return std::move(value->Text);
			}

			std::optional<std::vector<std::string>> Texts(std::string_view name) {
				std::optional<ScriptValue> value = Take(name);
				if (!value) return std::nullopt;
				if (value->Tag != ValueTag::Array && !(value->Tag == ValueTag::Map && value->Entries.empty()))
					Wrong(name, "a list of names");
				std::vector<std::string> out;
				for (ScriptValue &item : value->Items) {
					if (item.Tag != ValueTag::String) Wrong(name, "a list of names");
					out.push_back(std::move(item.Text));
				}
				return out;
			}

			// The local player a call is about.
			uint8_t Player();

			// The model of pad a call is about, or empty for every device.
			std::string Model() {
				const std::string model = Text("Model").value_or("");
				if (!model.empty() && !inputactions::IsModel(model))
					Wrong("Model", "a device's Model from GetDevices");
				return model;
			}

			// Raises for whatever nobody asked for.
			void Done() {
				if (!Entries.empty())
					RefuseInput(Call, Method + " has no option '" + Entries.front().first + "'");
			}

			[[noreturn]] void Wrong(std::string_view name, std::string_view wanted) {
				RefuseInput(Call, Method + ": " + std::string(name) + " must be " + std::string(wanted));
			}

		  private:
			ScriptCall &Call;
			std::string Method;
			std::vector<std::pair<std::string, ScriptValue>> Entries;
		};

		// A player's number, counted from one, as a slot somebody plays at.
		uint8_t SlotFrom(ScriptCall &call, double number) {
			const InputActions &actions = Actions(call);
			if (number >= 1.0 && number <= static_cast<double>(inputactions::MAXIMUM_SLOTS) &&
				number == std::floor(number)) {
				const auto slot = static_cast<uint8_t>(number - 1.0);
				if (actions.Slot(slot) != nullptr) return slot;
			}
			RefuseInput(call, "there is no such local player: GetLocalPlayers lists them, counted from 1");
		}

		uint8_t InputOptions::Player() {
			const std::optional<double> number = Number("Player");
			return number ? SlotFrom(Call, *number) : uint8_t{0};
		}

		uint8_t PlayerArgument(ScriptCall &call, size_t index) {
			return call.IsNil(index) ? uint8_t{0} : SlotFrom(call, call.AsNumber(index));
		}

		std::string NameArgument(ScriptCall &call, size_t index) {
			return call.AsBoundedString(index, inputactions::MAXIMUM_PATH_BYTES);
		}

		// A model of pad, empty for every device, or nothing when it was left out.
		std::optional<std::string> ModelArgument(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) return std::nullopt;
			std::string model = NameArgument(call, index);
			if (!model.empty() && !inputactions::IsModel(model))
				call.Raise("a model is a device's Model from GetDevices, or empty for every device");
			return model;
		}

		// The action a call names, as the player has it bound.
		const ActionDefinition &ActionArgument(ScriptCall &call, size_t index, uint8_t slot) {
			const std::string name = NameArgument(call, index);
			const ActionDefinition *action = Actions(call).MapOf(slot).FindAction(name);
			if (action == nullptr) RefuseInput(call, "there is no input action '" + name + "'");
			return *action;
		}

		DeviceHandle DeviceArgument(ScriptCall &call, size_t index) {
			const DeviceHandle device = InputDeviceFrom(call.AsNumber(index));
			if (Actions(call).Devices().Find(device) == nullptr)
				call.Raise("that device is gone, or never was one: GetDevices lists them");
			return device;
		}

		// --- reading -------------------------------------------------------------

		// The reading of an action, or the neutral one of an action the next tick
		// will be the first to have.
		inputactions::ActionReading Read(ScriptCall &call, size_t index, uint8_t slot) {
			const InputActions &actions = Actions(call);
			const core::Name name = call.AsName(index);
			inputactions::ActionReading reading = actions.Read(slot, name);
			if (reading.Known) return reading;
			const ActionDefinition *action = actions.Map().FindAction(name.Text());
			if (action == nullptr)
				RefuseInput(call, "there is no input action '" + std::string(name.Text()) + "'");
			reading.Value = ActionValue::Neutral(action->Kind);
			return reading;
		}

		void GetActionValue(ScriptCall &call) {
			const ActionValue value = Read(call, 0, PlayerArgument(call, 1)).Value;
			// The kinds read every frame go without a tree.
			switch (value.Kind) {
			case ValueKind::Boolean:
				return call.ReturnBoolean(value.AsBoolean());
			case ValueKind::Scalar:
				return call.ReturnNumber(value.AsScalar());
			case ValueKind::Vector2:
				return call.ReturnVector2(value.AsVector2());
			case ValueKind::Vector3:
				return call.ReturnVector3(value.AsVector3());
			default:
				if (!value.PositionValid && !value.OrientationValid) return call.ReturnNil();
				return call.ReturnCFrame(value.Frame);
			}
		}

		void IsActionActive(ScriptCall &call) {
			call.ReturnBoolean(
				Read(call, 0, PlayerArgument(call, 1)).Phase == inputactions::ActionPhase::Performed
			);
		}

		void GetActionState(ScriptCall &call) {
			const inputactions::ActionReading reading = Read(call, 0, PlayerArgument(call, 1));
			ScriptValue out(ValueTag::Map);
			out.Entries = {
				{"Type", InputText(Describe(reading.Value.Kind))},
				{"Phase", InputText(Describe(reading.Phase))},
				{"Value", InputActionValue(reading.Value)},
				{"Performed", InputNumber(reading.Performed)},
				{"Completed", InputNumber(reading.Completed)},
				{"Control", InputText(inputactions::PathOf(reading.Control))},
				{"Binding", InputText(reading.Binding)},
			};
			if (reading.Value.Kind == ValueKind::Pose) {
				out.Entries.emplace_back("PositionValid", InputTruth(reading.Value.PositionValid));
				out.Entries.emplace_back("OrientationValid", InputTruth(reading.Value.OrientationValid));
			}
			call.ReturnValue(out);
		}

		TransitionKind TransitionArgument(ScriptCall &call, size_t index) {
			const std::string name = NameArgument(call, index);
			for (size_t kind = 0; kind < static_cast<size_t>(TransitionKind::Count); kind++) {
				if (Describe(static_cast<TransitionKind>(kind)) == name)
					return static_cast<TransitionKind>(kind);
			}
			RefuseInput(call, "an action's signals are Started, Performed, Changed, Completed and Cancelled");
		}

		void GetActionSignal(ScriptCall &call) {
			// An action that is not there yet may still come, from a map that
			// replicates or a script that runs later.
			const std::string action = NameArgument(call, 0);
			call.ReturnSignal(
				SignalKind::InputAction, InputActionSignal(action, TransitionArgument(call, 1))
			);
		}

		void GetActions(ScriptCall &call) {
			const inputactions::InputNames names(call.World());
			ScriptValue out(ValueTag::Array);
			for (const ActionDefinition &action : Actions(call).Map().Actions) {
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"Name", InputText(action.Name)},
					{"Type", InputText(Describe(action.Kind))},
					{"DisplayName", InputText(names.Action(action))},
					{"Category", InputText(names.Category(action))},
					{"Contexts", InputTexts(action.Contexts)},
					{"Rebindable", InputTruth(action.Rebindable)},
					{"Toggleable", InputTruth(action.Toggleable)},
				};
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		// --- the map -------------------------------------------------------------

		// A definition as a map's source, with an empty table as the empty list the
		// schema means wherever it takes something empty.
		void EmptyTablesAreLists(ScriptValue &value) {
			if (value.Tag == ValueTag::Map && value.Entries.empty()) value.Tag = ValueTag::Array;
			for (ScriptValue &item : value.Items)
				EmptyTablesAreLists(item);
			for (auto &[name, entry] : value.Entries)
				EmptyTablesAreLists(entry);
		}

		ScriptValue DefinitionArgument(ScriptCall &call, size_t index, const char *method) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, value, why))
				RefuseInput(call, std::string(method) + ": " + call.Refused(why));
			if (value.Tag != ValueTag::Map)
				RefuseInput(call, std::string(method) + " takes a definition table");
			EmptyTablesAreLists(value);
			return value;
		}

		[[noreturn]] void
		RefuseIssues(ScriptCall &call, const char *method, const std::vector<MapIssue> &issues) {
			std::string message = method;
			for (const MapIssue &issue : issues) {
				if (!issue.Fatal) continue;
				message += ": " + issue.Where + (issue.Where.empty() ? "" : " ") + issue.Message;
				break;
			}
			RefuseInput(call, message);
		}

		MapDefinition Parse(ScriptCall &call, const char *method, std::string_view source) {
			std::vector<MapIssue> issues;
			std::optional<MapDefinition> map = inputactions::ParseMap(source, issues);
			if (!map) RefuseIssues(call, method, issues);
			return std::move(*map);
		}

		// This runtime's own layer, to change and put back.
		MapDefinition OwnLayer(ScriptCall &call) {
			const MapDefinition *layer = Actions(call).Layer(InputActionLayer(call.RuntimeIdentity()));
			return layer == nullptr ? MapDefinition{} : *layer;
		}

		void SetOwnLayer(ScriptCall &call, const char *method, MapDefinition layer) {
			InputActions &actions = Actions(call);
			const std::string owner = InputActionLayer(call.RuntimeIdentity());
			if (layer.Actions.empty() && layer.Contexts.empty() && layer.Touch.empty()) {
				(void)actions.RemoveLayer(owner);
				return;
			}
			KeepWhileRunning(call);
			std::vector<MapIssue> issues;
			if (!actions.SetLayer(owner, inputactions::RUNTIME_LAYER_ORDER, std::move(layer), issues))
				RefuseIssues(call, method, issues);
		}

		// Lays a source over this runtime's layer. A context it names and does not
		// describe is the one the map already has.
		void AddSource(ScriptCall &call, const char *method, ScriptValue root) {
			const auto list = [&root](std::string_view name) -> std::vector<ScriptValue> & {
				for (auto &[key, value] : root.Entries)
					if (key == name) return value.Items;
				return root.Entries.emplace_back(std::string(name), ScriptValue(ValueTag::Array))
					.second.Items;
			};
			const auto textOf = [](const ScriptValue &row, std::string_view name) -> std::string_view {
				for (const auto &[key, value] : row.Entries)
					if (key == name) return value.Text;
				return {};
			};
			std::vector<std::string> wanted;
			for (const ScriptValue &action : list("actions")) {
				for (const auto &[key, value] : action.Entries) {
					if (key != "contexts") continue;
					for (const ScriptValue &context : value.Items)
						wanted.push_back(context.Text);
				}
			}
			const MapDefinition &under = Actions(call).Map();
			std::vector<ScriptValue> &contexts = list("contexts");
			for (const std::string &name : wanted) {
				const inputactions::ContextDefinition *context = under.FindContext(name);
				if (context == nullptr || std::ranges::any_of(contexts, [&](const ScriptValue &row) {
						return textOf(row, "name") == name;
					}))
					continue;
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"name", InputText(name)},
					{"priority", InputNumber(context->Priority)},
					{"active", InputTruth(context->Active)},
					{"modal", InputTruth(context->Modal)},
				};
				contexts.push_back(std::move(row));
			}
			if (std::ranges::none_of(root.Entries, [](const auto &entry) {
					return entry.first == "version";
				}))
				root.Entries.emplace_back("version", InputNumber(MapDefinition::VERSION));

			std::string source;
			if (const std::string failure = WriteJsonText(root, source); !failure.empty())
				RefuseInput(call, std::string(method) + ": " + failure);
			const std::array layers{OwnLayer(call), Parse(call, method, source)};
			SetOwnLayer(call, method, inputactions::MergeMaps(layers));
		}

		void AddMap(ScriptCall &call) {
			AddSource(call, "AddMap", DefinitionArgument(call, 0, "AddMap"));
		}

		void CreateAction(ScriptCall &call) {
			ScriptValue root(ValueTag::Map);
			root.Entries.emplace_back("actions", ScriptValue(ValueTag::Array))
				.second.Items.push_back(DefinitionArgument(call, 0, "CreateAction"));
			AddSource(call, "CreateAction", std::move(root));
		}

		void CreateContext(ScriptCall &call) {
			ScriptValue root(ValueTag::Map);
			root.Entries.emplace_back("contexts", ScriptValue(ValueTag::Array))
				.second.Items.push_back(DefinitionArgument(call, 0, "CreateContext"));
			AddSource(call, "CreateContext", std::move(root));
		}

		void RemoveAction(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			MapDefinition layer = OwnLayer(call);
			const bool found = std::erase_if(layer.Actions, [&](const ActionDefinition &row) {
								   return row.Name == name;
							   }) != 0;
			if (found) SetOwnLayer(call, "RemoveAction", std::move(layer));
			call.ReturnBoolean(found);
		}

		void RemoveContext(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			MapDefinition layer = OwnLayer(call);
			const bool found = std::erase_if(layer.Contexts, [&](const inputactions::ContextDefinition &row) {
								   return row.Name == name;
							   }) != 0;
			if (found) SetOwnLayer(call, "RemoveContext", std::move(layer));
			call.ReturnBoolean(found);
		}

		// This runtime's own copy of an action, contexts included, ready to change.
		ActionDefinition &OwnAction(ScriptCall &call, MapDefinition &layer, const std::string &name) {
			const MapDefinition &map = Actions(call).Map();
			const ActionDefinition *action = map.FindAction(name);
			if (action == nullptr) RefuseInput(call, "there is no input action '" + name + "'");
			for (const std::string &context : action->Contexts) {
				if (layer.FindContext(context) != nullptr) continue;
				layer.Contexts.push_back(*map.FindContext(context));
				std::ranges::sort(layer.Contexts, {}, &inputactions::ContextDefinition::Name);
			}
			if (ActionDefinition *own = layer.FindAction(name)) return *own;
			layer.Actions.push_back(*action);
			std::ranges::sort(layer.Actions, {}, &ActionDefinition::Name);
			return *layer.FindAction(name);
		}

		void AddBinding(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			std::string source;
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(1, value, why)) RefuseInput(call, "AddBinding: " + call.Refused(why));
			EmptyTablesAreLists(value);
			if (const std::string failure = WriteJsonText(value, source); !failure.empty())
				RefuseInput(call, "AddBinding: " + failure);
			std::vector<MapIssue> issues;
			std::optional<BindingDefinition> binding = inputactions::ParseBinding(source, "binding", issues);
			if (!binding) RefuseIssues(call, "AddBinding", issues);

			MapDefinition layer = OwnLayer(call);
			OwnAction(call, layer, name).Bindings.push_back(std::move(*binding));
			SetOwnLayer(call, "AddBinding", std::move(layer));
			// The map gave it an id if the script did not.
			call.ReturnString(Actions(call).Map().FindAction(name)->Bindings.back().Id);
		}

		void RemoveBinding(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			const std::string id = NameArgument(call, 1);
			MapDefinition layer = OwnLayer(call);
			const bool found =
				std::erase_if(OwnAction(call, layer, name).Bindings, [&](const BindingDefinition &row) {
					return row.Id == id;
				}) != 0;
			if (found) SetOwnLayer(call, "RemoveBinding", std::move(layer));
			call.ReturnBoolean(found);
		}

		// --- contexts ------------------------------------------------------------

		void PushContext(ScriptCall &call) {
			InputActions &actions = Actions(call);
			const std::string name = NameArgument(call, 0);
			InputOptions options(call, 1, "PushContext");
			const uint8_t slot = options.Player();
			const std::optional<double> priority = options.Number("Priority");
			options.Done();
			const ecs::Entity owner = call.IsNil(2) ? ecs::NULL_ENTITY : call.AsInstance(2);
			if (actions.Map().FindContext(name) == nullptr)
				RefuseInput(call, "there is no input context '" + name + "'");
			if (priority && std::abs(*priority) > 1e6)
				call.Raise("a context's priority is within a million of zero");
			KeepWhileRunning(call);
			const std::string ownerName =
				owner == ecs::NULL_ENTITY ? std::string("a script") : call.World().GetFullName(owner);
			const uint64_t token = actions.PushContext(
				slot,
				name,
				priority ? std::optional(static_cast<int32_t>(*priority)) : std::nullopt,
				call.RuntimeIdentity(),
				ownerName
			);
			if (token == 0) call.Raise("too many input contexts are pushed: 64 at most for one player");
			if (owner != ecs::NULL_ENTITY) inputactions::TieContext(call.World(), token, owner);
			call.ReturnNumber(static_cast<double>(token));
		}

		void PopContext(ScriptCall &call) {
			const double token = call.AsNumber(0);
			call.ReturnBoolean(
				token >= 1.0 && token < 9007199254740992.0 &&
				Actions(call).PopContext(static_cast<uint64_t>(token))
			);
		}

		void EnableContext(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			const uint8_t slot = PlayerArgument(call, 2);
			if (!Actions(call).EnableContext(slot, name, call.OptionalBoolean(1, true)))
				RefuseInput(call, "there is no input context '" + name + "'");
		}

		void GetActiveContexts(ScriptCall &call) {
			const SlotState *state = Actions(call).Slot(PlayerArgument(call, 0));
			ScriptValue out(ValueTag::Array);
			for (const inputactions::ContextEntry &entry : state->Live) {
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"Name", InputText(entry.Name.Text())},
					{"Priority", InputNumber(entry.Priority)},
					{"Owner", InputText(entry.OwnerName)},
				};
				if (entry.Token != 0)
					row.Entries.emplace_back("Token", InputNumber(static_cast<double>(entry.Token)));
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		// --- players and devices -------------------------------------------------

		void GetLocalPlayers(ScriptCall &call) {
			const InputActions &actions = Actions(call);
			ScriptValue out(ValueTag::Array);
			for (uint8_t slot = 0; slot < inputactions::MAXIMUM_SLOTS; slot++)
				if (actions.Slot(slot) != nullptr) out.Items.push_back(LocalPlayerNumber(slot));
			call.ReturnValue(out);
		}

		void AddLocalPlayer(ScriptCall &call) {
			InputActions &actions = Actions(call);
			for (uint8_t slot = 0; slot < inputactions::MAXIMUM_SLOTS; slot++)
				if (actions.ActivateSlot(slot)) return call.ReturnNumber(slot + 1.0);
			call.Raise("this client already has 8 local players");
		}

		void RemoveLocalPlayer(ScriptCall &call) {
			const uint8_t slot = SlotFrom(call, call.AsNumber(0));
			if (slot == 0) call.Raise("the first local player always plays");
			(void)Actions(call).DeactivateSlot(slot);
		}

		void GetDevices(ScriptCall &call) {
			ScriptValue out(ValueTag::Array);
			for (const inputactions::DeviceRecord &device : Actions(call).Devices().All())
				if (device.Connected) out.Items.push_back(InputDeviceRecord(device));
			call.ReturnValue(out);
		}

		void AssignDevice(ScriptCall &call) {
			const DeviceHandle device = DeviceArgument(call, 0);
			const uint8_t slot = call.IsNil(1) ? inputactions::NO_SLOT : SlotFrom(call, call.AsNumber(1));
			call.ReturnBoolean(Actions(call).AssignDevice(device, slot));
		}

		// --- bindings and rebinding ----------------------------------------------

		void GetBindings(ScriptCall &call) {
			const uint8_t slot = PlayerArgument(call, 1);
			const InputActions &actions = Actions(call);
			const std::string &played = actions.Slot(slot)->Model;
			const std::string model = ModelArgument(call, 2).value_or(played);
			const ActionDefinition &now = ActionArgument(call, 0, slot);
			const MapDefinition other = model == played ? MapDefinition{} : actions.MapFor(slot, model);
			const ActionDefinition &action = model == played ? now : *other.FindAction(now.Name);
			const inputactions::InputProfile profile = actions.Slot(slot)->Profile.For(model);
			const inputactions::InputNames names(call.World());
			ScriptValue out(ValueTag::Array);
			for (const BindingDefinition &binding : action.Bindings) {
				ScriptValue parts(ValueTag::Array);
				for (const std::string_view part : inputactions::PartNamesOf(binding.Shape))
					parts.Items.push_back(InputText(part));
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"Id", InputText(binding.Id)},
					{"Scheme", InputText(binding.Scheme)},
					{"Controls", InputTexts(binding.Controls)},
					{"Parts", std::move(parts)},
					{"Modifiers", InputTexts(binding.Modifiers)},
					{"Display", InputText(names.Binding(binding))},
					{"Changed", InputTruth(profile.Find(action.Name, binding.Id) != nullptr)},
				};
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		void GetBindingDisplay(ScriptCall &call) {
			const uint8_t slot = PlayerArgument(call, 2);
			const ActionDefinition &action = ActionArgument(call, 0, slot);
			std::string scheme;
			if (!call.IsNil(1)) {
				scheme = NameArgument(call, 1);
			} else {
				const std::string_view preferred = ReadInputDevices(call.World()).Preferred;
				scheme = preferred == "KeyboardAndMouse" ? "KeyboardMouse" : std::string(preferred);
			}
			const inputactions::InputNames names(call.World());
			for (const BindingDefinition &binding : action.Bindings) {
				if (binding.Scheme != scheme) continue;
				const std::string display = names.Binding(binding);
				if (!display.empty()) return call.ReturnString(display);
			}
			call.ReturnNil();
		}

		// A binding's control by its number or the name the map gives it, counted
		// from zero.
		uint8_t PartFrom(ScriptCall &call, const ScriptValue &part, const BindingDefinition &binding) {
			if (part.Tag == ValueTag::Number && part.Number >= 1.0 && part.Number <= 64.0)
				return static_cast<uint8_t>(part.Number - 1.0);
			const auto names = inputactions::PartNamesOf(binding.Shape);
			const auto found = std::ranges::find(names, part.Text);
			if (part.Tag != ValueTag::String || found == names.end())
				call.Raise("Part is one of the binding's Parts, or its number");
			return static_cast<uint8_t>(found - names.begin());
		}

		void BeginRebind(ScriptCall &call) {
			InputOptions options(call, 1, "BeginRebind");
			const uint8_t slot = options.Player();
			const ActionDefinition &action = ActionArgument(call, 0, slot);
			const std::string id = options.Text("Binding").value_or("");
			InputActions::RebindOptions request;
			if (const std::optional<ScriptValue> part = options.Take("Part")) {
				const auto binding = id.empty()
										 ? action.Bindings.begin()
										 : std::ranges::find(action.Bindings, id, &BindingDefinition::Id);
				if (binding == action.Bindings.end()) call.Raise("the action has no such binding");
				request.Part = PartFrom(call, *part, *binding);
			}
			if (const std::optional<double> seconds = options.Number("Timeout")) {
				if (*seconds <= 0.0 || *seconds > 600.0) options.Wrong("Timeout", "seconds, up to 600");
				const double delta = call.World().Time().Delta;
				request.TimeoutTicks = static_cast<uint32_t>(
					std::max(1.0, std::ceil(*seconds / (delta > 0.0 ? delta : 1.0 / 60.0)))
				);
			}
			if (const auto devices = options.Texts("Devices")) {
				for (const std::string &name : *devices) {
					const inputactions::DeviceKind kind = inputactions::DeviceKindFromName(name);
					if (kind == inputactions::DeviceKind::Count) options.Wrong("Devices", "device kinds");
					request.Devices =
						static_cast<uint8_t>(request.Devices | 1u << static_cast<uint8_t>(kind));
				}
			}
			request.EscapeCancels = options.Flag("EscapeCancels").value_or(true);
			request.Model = options.Model();
			options.Done();
			std::string reason;
			if (!Actions(call).BeginRebind(slot, action.Name, id, request, reason))
				RefuseInput(call, "BeginRebind: " + reason);
		}

		void ResolveRebind(ScriptCall &call) {
			const std::string name = NameArgument(call, 0);
			constexpr std::array<std::string_view, 4> NAMES{"Replace", "Swap", "KeepBoth", "Cancel"};
			const auto found = std::ranges::find(NAMES, name);
			if (found == NAMES.end())
				call.Raise("a conflict is resolved with Replace, Swap, KeepBoth or Cancel");
			const uint8_t slot = PlayerArgument(call, 1);
			call.ReturnBoolean(Actions(call).ResolveRebind(
				slot, static_cast<inputactions::ConflictPolicy>(found - NAMES.begin())
			));
		}

		void CancelRebind(ScriptCall &call) {
			call.ReturnBoolean(Actions(call).CancelRebind(PlayerArgument(call, 0)));
		}

		void GetRebind(ScriptCall &call) {
			call.ReturnValue(RebindRecord(Actions(call).Slot(PlayerArgument(call, 0))->Rebind));
		}

		void SetBinding(ScriptCall &call) {
			InputOptions options(call, 2, "SetBinding");
			const uint8_t slot = options.Player();
			const ActionDefinition &action = ActionArgument(call, 0, slot);
			inputactions::BindingOverride changed;
			changed.Action = action.Name;
			changed.Binding = NameArgument(call, 1);
			const auto binding = std::ranges::find(action.Bindings, changed.Binding, &BindingDefinition::Id);
			if (binding == action.Bindings.end()) call.Raise("the action has no such binding");
			if (!action.Rebindable) call.Raise("the game does not let this action be rebound");
			const std::string model = options.Model();
			changed.Controls = options.Texts("Controls").value_or(binding->Controls);
			changed.Modifiers = options.Texts("Modifiers").value_or(binding->Modifiers);
			options.Done();
			std::string reason;
			if (!Actions(call).SetBinding(slot, std::move(changed), reason, model))
				RefuseInput(call, "SetBinding: " + reason);
		}

		// `ResetBindings(action?, binding?, player?, model?)`: the author's controls again.
		// With a model, or an empty one, only what is kept for it or for every device.
		void ResetBindings(ScriptCall &call) {
			const uint8_t slot = PlayerArgument(call, 2);
			InputActions &actions = Actions(call);
			inputactions::InputProfile profile = actions.Slot(slot)->Profile;
			const std::string action = call.IsNil(0) ? std::string() : NameArgument(call, 0);
			const std::string binding = call.IsNil(1) ? std::string() : NameArgument(call, 1);
			const std::optional<std::string> model = ModelArgument(call, 3);
			const auto reset = [&](std::vector<inputactions::BindingOverride> &rows) {
				std::erase_if(rows, [&](const inputactions::BindingOverride &row) {
					return (action.empty() || row.Action == action) &&
						   (binding.empty() || row.Binding == binding);
				});
			};
			if (!model || model->empty()) reset(profile.Overrides);
			for (inputactions::PadProfile &pad : profile.Pads)
				if (!model || *model == pad.Model) reset(pad.Overrides);
			profile.Tidy();
			(void)actions.SetProfile(slot, std::move(profile));
		}

		void GetConflicts(ScriptCall &call) {
			const uint8_t slot = PlayerArgument(call, 1);
			const std::string action = call.IsNil(0) ? std::string() : ActionArgument(call, 0, slot).Name;
			ScriptValue out(ValueTag::Array);
			for (const inputactions::BindingConflict &conflict :
				 inputactions::FindConflicts(Actions(call).MapOf(slot), action)) {
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"Control", InputText(conflict.Control)},
					{"Action", InputText(conflict.Action)},
					{"Binding", InputText(conflict.Binding)},
					{"OtherAction", InputText(conflict.OtherAction)},
					{"OtherBinding", InputText(conflict.OtherBinding)},
					{"Hard", InputTruth(conflict.Hard)},
				};
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		// --- accessibility -------------------------------------------------------

		void GetAccessibility(ScriptCall &call) {
			const inputactions::Accessibility access = Actions(call)
														   .Slot(PlayerArgument(call, 0))
														   ->Profile.For(ModelArgument(call, 1).value_or(""))
														   .Access;
			ScriptValue out(ValueTag::Map);
			out.Entries = {
				{"Toggles", InputTexts(access.Toggles)},
				{"SwapSticks", InputTruth(access.SwapSticks)},
				{"StickSensitivity", InputNumber(access.StickSensitivity)},
				{"MouseSensitivity", InputNumber(access.MouseSensitivity)},
				{"InvertStickY", InputTruth(access.InvertStickY)},
				{"InvertMouseY", InputTruth(access.InvertMouseY)},
				{"HoldScale", InputNumber(access.HoldScale)},
				{"RepeatScale", InputNumber(access.RepeatScale)},
				{"StickyModifiers", InputTruth(access.StickyModifiers)},
				{"ChordSeconds", InputNumber(access.ChordSeconds)},
				{"RumbleStrength", InputNumber(access.RumbleStrength)},
				{"TouchScale", InputNumber(access.TouchScale)},
				{"TouchOpacity", InputNumber(access.TouchOpacity)},
				{"TouchMirrored", InputTruth(access.TouchMirrored)},
			};
			if (access.StickDeadzone >= 0.0f)
				out.Entries.emplace_back("StickDeadzone", InputNumber(access.StickDeadzone));
			call.ReturnValue(out);
		}

		// The settings one model of pad may have of its own. `Reset` names the ones that go
		// back to those for every pad.
		void SetPadSettings(
			ScriptCall &call,
			InputOptions &options,
			const InputActions &actions,
			inputactions::InputProfile &profile,
			const std::string &model
		) {
			std::string name;
			for (const inputactions::DeviceRecord &device : actions.Devices().All())
				if (device.Connected && ModelOf(device) == model) name = device.DisplayName;
			inputactions::PadProfile *pad = profile.EditPad(model, name);
			if (pad == nullptr) call.Raise("too many models of pad have their own settings");
			inputactions::PadSettings &settings = pad->Settings;
			for (const std::string &field : options.Texts("Reset").value_or(std::vector<std::string>{})) {
				if (field == "SwapSticks")
					settings.SwapSticks.reset();
				else if (field == "StickDeadzone")
					settings.StickDeadzone.reset();
				else if (field == "StickSensitivity")
					settings.StickSensitivity.reset();
				else if (field == "InvertStickY")
					settings.InvertStickY.reset();
				else if (field == "RumbleStrength")
					settings.RumbleStrength.reset();
				else
					options.Wrong("Reset", "names of settings a model of pad can have");
			}
			if (const auto value = options.Flag("SwapSticks")) settings.SwapSticks = value;
			if (const auto value = options.Flag("InvertStickY")) settings.InvertStickY = value;
			const auto number = [&](std::string_view field, std::optional<float> &out) {
				if (const auto value = options.Number(field)) out = static_cast<float>(*value);
			};
			number("StickDeadzone", settings.StickDeadzone);
			number("StickSensitivity", settings.StickSensitivity);
			number("RumbleStrength", settings.RumbleStrength);
			// The values as they count, so that what is read back is what plays.
			const inputactions::Accessibility counts = settings.Over(profile.Access);
			if (settings.StickDeadzone) settings.StickDeadzone = counts.StickDeadzone;
			if (settings.StickSensitivity) settings.StickSensitivity = counts.StickSensitivity;
			if (settings.RumbleStrength) settings.RumbleStrength = counts.RumbleStrength;
		}

		// Changes the settings it names and leaves the rest. What an author did not
		// mark toggleable is refused rather than ignored.
		void SetAccessibility(ScriptCall &call) {
			InputOptions options(call, 0, "SetAccessibility");
			const uint8_t slot = options.Player();
			InputActions &actions = Actions(call);
			inputactions::InputProfile profile = actions.Slot(slot)->Profile;
			if (const std::string model = options.Model(); !model.empty()) {
				SetPadSettings(call, options, actions, profile, model);
				options.Done();
				profile.Tidy();
				(void)actions.SetProfile(slot, std::move(profile));
				return;
			}
			inputactions::Accessibility &access = profile.Access;
			if (auto toggles = options.Texts("Toggles")) {
				for (const std::string &name : *toggles) {
					const ActionDefinition *action = actions.Map().FindAction(name);
					if (action == nullptr || !action->Toggleable)
						RefuseInput(
							call,
							"SetAccessibility: '" + name + "' is not an action the game lets a person toggle"
						);
				}
				access.Toggles = std::move(*toggles);
			}
			const auto flag = [&](std::string_view name, bool &out) {
				if (const auto value = options.Flag(name)) out = *value;
			};
			const auto number = [&](std::string_view name, float &out) {
				if (const auto value = options.Number(name)) out = static_cast<float>(*value);
			};
			flag("SwapSticks", access.SwapSticks);
			flag("InvertStickY", access.InvertStickY);
			flag("InvertMouseY", access.InvertMouseY);
			number("StickDeadzone", access.StickDeadzone);
			number("StickSensitivity", access.StickSensitivity);
			number("MouseSensitivity", access.MouseSensitivity);
			number("HoldScale", access.HoldScale);
			number("RepeatScale", access.RepeatScale);
			flag("StickyModifiers", access.StickyModifiers);
			number("ChordSeconds", access.ChordSeconds);
			number("RumbleStrength", access.RumbleStrength);
			number("TouchScale", access.TouchScale);
			number("TouchOpacity", access.TouchOpacity);
			flag("TouchMirrored", access.TouchMirrored);
			options.Done();
			(void)actions.SetProfile(slot, std::move(profile));
		}

		// --- rumble --------------------------------------------------------------

		// `PlayRumble({ Low = 0.8, High = 0.2, Seconds = 0.3 })`.
		void PlayRumble(ScriptCall &call) {
			InputOptions options(call, 0, "PlayRumble");
			const uint8_t slot = options.Player();
			DeviceHandle device;
			if (const std::optional<double> id = options.Number("Device")) {
				device = InputDeviceFrom(*id);
				if (Actions(call).Devices().Find(device) == nullptr)
					call.Raise("that device is gone, or never was one: GetDevices lists them");
			}
			inputactions::RumbleEffect effect;
			const auto strength = [&](std::string_view name, float &out) {
				const double asked = options.Number(name).value_or(0.0);
				if (asked < 0.0 || asked > 1.0) options.Wrong(name, "from 0 to 1");
				out = static_cast<float>(asked);
			};
			strength("Low", effect.Levels.Low);
			strength("High", effect.Levels.High);
			strength("LeftTrigger", effect.Levels.LeftTrigger);
			strength("RightTrigger", effect.Levels.RightTrigger);
			const std::optional<double> seconds = options.Number("Seconds");
			if (!seconds || *seconds <= 0.0 || *seconds > inputactions::MAXIMUM_RUMBLE_SECONDS)
				options.Wrong("Seconds", "above 0 and at most 5");
			effect.Seconds = static_cast<float>(*seconds);
			options.Done();
			KeepWhileRunning(call);
			const uint64_t token = Actions(call).PlayRumble(slot, effect, device, call.RuntimeIdentity());
			if (token == 0) return call.ReturnNil();
			call.ReturnNumber(static_cast<double>(token));
		}

		// `StopRumble(token?, player?)`: one effect, or all of a player's.
		void StopRumble(ScriptCall &call) {
			InputActions &actions = Actions(call);
			if (call.IsNil(0)) return actions.StopRumbles(PlayerArgument(call, 1));
			const double token = call.AsNumber(0);
			if (token >= 1.0 && token < 9007199254740992.0)
				(void)actions.StopRumble(static_cast<uint64_t>(token));
		}

		// --- the map's touch controls --------------------------------------------

		void GetTouchControls(ScriptCall &call) {
			const auto point = [](const core::Vector2 &value) {
				return InputActionValue(ActionValue::Of(value));
			};
			const InputActions &actions = Actions(call);
			const SlotState *slot = actions.Slot(actions.Devices().At(inputactions::TOUCH_DEVICE).Slot);
			const float opacity = slot == nullptr ? 1.0f : slot->Profile.Access.TouchOpacity;
			ScriptValue out(ValueTag::Array);
			for (const inputactions::TouchControlState &control : actions.Touch().Controls()) {
				const bool stick = control.Definition.Kind == inputactions::TouchControlKind::Stick;
				ScriptValue row(ValueTag::Map);
				row.Entries = {
					{"Name", InputText(control.Definition.Name)},
					{"Type", InputText(Describe(control.Definition.Kind))},
					{"Action", InputText(control.Definition.Action)},
					{"Label", InputText(control.Definition.Label)},
					{"Icon", InputText(control.Definition.Icon)},
					{"Position",
					 point(stick && control.Fingers != 0 ? control.Origin : control.Place.Centre)},
					{"Size", InputNumber(control.Place.Size)},
					{"Shown", InputTruth(control.Shown)},
					{"Floating", InputTruth(control.Place.HasArea)},
					{"Held", InputTruth(control.Fingers != 0)},
					{"Value", point(control.Value)},
					{"Opacity", InputNumber(opacity)},
				};
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		// `SetTouchControls({ Enabled = true, FixedSticks = false, Hidden = { "Jump" } })`.
		void SetTouchControls(ScriptCall &call) {
			InputActions &actions = Actions(call);
			InputOptions options(call, 0, "SetTouchControls");
			inputactions::TouchOptions asked = actions.Touch().Options();
			asked.Enabled = options.Flag("Enabled").value_or(asked.Enabled);
			asked.FixedSticks = options.Flag("FixedSticks").value_or(asked.FixedSticks);
			if (auto hidden = options.Texts("Hidden")) asked.Hidden = std::move(*hidden);
			options.Done();
			KeepWhileRunning(call);
			actions.SetTouchOptions(std::move(asked), call.RuntimeIdentity());
		}

		void IsTouchControl(ScriptCall &call) {
			call.ReturnBoolean(Actions(call).Touch().Owns(call.ReadTouch(0)));
		}

		// --- on-screen controls --------------------------------------------------

		// `OpenControls("Pedals", "Left", { Force = "Scalar" }, { Player = 1 })`.
		void OpenControls(ScriptCall &call) {
			inputactions::SourceDescription source;
			source.Definition = NameArgument(call, 0);
			source.Instance = NameArgument(call, 1);
			InputOptions fields(call, 2, "OpenControls");
			std::vector<std::string> names;
			call.ReadFieldNames(2, names);
			// Both languages hand a table over in their own order.
			std::ranges::sort(names);
			for (const std::string &name : names) {
				const std::optional<std::string> kind = fields.Text(name);
				const auto parsed = kind ? inputactions::ValueKindFromName(*kind) : std::nullopt;
				if (!parsed) fields.Wrong(name, "Boolean, Scalar, Vector2, Vector3 or Pose");
				source.Fields.push_back({name, *parsed});
			}
			InputOptions options(call, 3, "OpenControls");
			source.Slot = options.Player();
			options.Done();
			KeepWhileRunning(call);
			const DeviceHandle opened = Actions(call).OpenSource(source, call.RuntimeIdentity());
			if (!opened.IsValid())
				RefuseInput(
					call,
					"OpenControls: '" + source.Definition + "/" + source.Instance +
						"' is open already, has a bad name, or has none or more than 32 fields, or 32 "
						"devices are "
						"connected"
				);
			call.ReturnNumber(InputDeviceNumber(opened));
		}

		// The script's own open controls. Nobody publishes for a pad.
		DeviceHandle ControlsArgument(ScriptCall &call) {
			const DeviceHandle device = DeviceArgument(call, 0);
			if (Actions(call).Devices().Find(device)->Kind != inputactions::DeviceKind::Virtual)
				call.Raise("that is a real device: only what OpenControls gave can be set");
			return device;
		}

		void SetControl(ScriptCall &call) {
			InputActions &actions = Actions(call);
			const DeviceHandle source = ControlsArgument(call);
			const std::string name = NameArgument(call, 1);
			const std::optional<uint8_t> field = actions.FieldOf(source, name);
			if (!field) RefuseInput(call, "SetControl: there is no field '" + name + "'");
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(2, value, why)) RefuseInput(call, "SetControl: " + call.Refused(why));
			std::optional<ActionValue> typed;
			if (value.Tag == ValueTag::True || value.Tag == ValueTag::False)
				typed = ActionValue::Of(value.Tag == ValueTag::True);
			else if (value.Tag == ValueTag::Number)
				typed = ActionValue::Of(static_cast<float>(value.Number));
			else if (value.Tag == ValueTag::Vector3)
				typed = ActionValue::Of(value.Vector);
			else if (value.Tag == ValueTag::CFrame)
				typed = ActionValue::Of(value.Frame);
			else if (const auto *vector = value.As<core::Vector2>())
				typed = ActionValue::Of(*vector);
			else if (value.Tag == ValueTag::Nil)
				// A tracker that lost what it was following.
				typed = ActionValue::Neutral(ValueKind::Pose);
			if (!typed || !actions.Publish(source, *field, *typed))
				RefuseInput(
					call, "SetControl: '" + name + "' takes a finite value of the type it was opened with"
				);
		}

		void ReleaseControls(ScriptCall &call) {
			(void)Actions(call).CancelSource(ControlsArgument(call));
		}

		void CloseControls(ScriptCall &call) {
			(void)Actions(call).CloseSource(ControlsArgument(call));
		}
	}

	const ServiceSurface &InputActionServiceSurface() {
		static constexpr std::array<ServiceMethod, 41> METHODS{{
			{"GetActionValue", GetActionValue},
			{"GetActionState", GetActionState},
			{"IsActionActive", IsActionActive},
			{"GetActionSignal", GetActionSignal},
			{"GetActions", GetActions},
			{"AddMap", AddMap},
			{"CreateAction", CreateAction},
			{"RemoveAction", RemoveAction},
			{"CreateContext", CreateContext},
			{"RemoveContext", RemoveContext},
			{"AddBinding", AddBinding},
			{"RemoveBinding", RemoveBinding},
			{"PushContext", PushContext},
			{"PopContext", PopContext},
			{"EnableContext", EnableContext},
			{"GetActiveContexts", GetActiveContexts},
			{"GetLocalPlayers", GetLocalPlayers},
			{"AddLocalPlayer", AddLocalPlayer},
			{"RemoveLocalPlayer", RemoveLocalPlayer},
			{"GetDevices", GetDevices},
			{"AssignDevice", AssignDevice},
			{"GetBindings", GetBindings},
			{"GetBindingDisplay", GetBindingDisplay},
			{"SetBinding", SetBinding},
			{"ResetBindings", ResetBindings},
			{"GetConflicts", GetConflicts},
			{"BeginRebind", BeginRebind},
			{"ResolveRebind", ResolveRebind},
			{"CancelRebind", CancelRebind},
			{"GetRebind", GetRebind},
			{"GetAccessibility", GetAccessibility},
			{"SetAccessibility", SetAccessibility},
			{"PlayRumble", PlayRumble},
			{"StopRumble", StopRumble},
			{"GetTouchControls", GetTouchControls},
			{"SetTouchControls", SetTouchControls},
			{"IsTouchControl", IsTouchControl},
			{"OpenControls", OpenControls},
			{"SetControl", SetControl},
			{"ReleaseControls", ReleaseControls},
			{"CloseControls", CloseControls},
		}};

		// One kind told apart by name, as `UserInputService`'s are.
		static constexpr std::array<ServiceSignal, 10> SIGNALS{{
			{"ActionStarted", SignalKind::InputAction, "ActionStarted"},
			{"ActionPerformed", SignalKind::InputAction, "ActionPerformed"},
			{"ActionChanged", SignalKind::InputAction, "ActionChanged"},
			{"ActionCompleted", SignalKind::InputAction, "ActionCompleted"},
			{"ActionCancelled", SignalKind::InputAction, "ActionCancelled"},
			{"DeviceAssigned", SignalKind::InputAction, "DeviceAssigned"},
			{"DeviceUnassigned", SignalKind::InputAction, "DeviceUnassigned"},
			{"DeviceActivated", SignalKind::InputAction, "DeviceActivated"},
			{"BindingsChanged", SignalKind::InputAction, "BindingsChanged"},
			{"RebindChanged", SignalKind::InputAction, "RebindChanged"},
		}};

		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "InputActionService";
			surface.Methods = METHODS;
			surface.Signals = SIGNALS;
			return surface;
		}();
		return SURFACE;
	}
}
