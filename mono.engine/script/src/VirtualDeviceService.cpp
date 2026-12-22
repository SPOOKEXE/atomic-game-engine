#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/VirtualDeviceService.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::script {
	namespace {
		using scene::VirtualDevice;
		using scene::VirtualDeviceDefinition;
		using scene::VirtualDeviceEvent;
		using scene::VirtualDeviceEventKind;
		using scene::VirtualDeviceField;
		using scene::VirtualDeviceRefusal;
		using scene::VirtualDeviceRegistry;
		using scene::VirtualDeviceResult;
		using scene::VirtualDeviceStatus;
		using scene::VirtualDeviceValueType;

		// The largest whole number a script number holds exactly.
		constexpr double LARGEST_WHOLE = 9007199254740991.0;
		// Room for reading a schema or a set of options. Far above any that is allowed.
		constexpr size_t DECLARATION_BYTES = 512u * 1024u;

		// --- building values -----------------------------------------------------

		ScriptValue DeviceText(std::string_view text) {
			ScriptValue out(ValueTag::String);
			out.Text = text;
			return out;
		}

		ScriptValue NumberValue(double number) {
			ScriptValue out(ValueTag::Number);
			out.Number = number;
			return out;
		}

		ScriptValue NumberValue(uint64_t number) {
			return NumberValue(static_cast<double>(number));
		}

		ScriptValue FlagValue(bool flag) {
			ScriptValue out(flag ? ValueTag::True : ValueTag::False);
			out.Boolean = flag;
			return out;
		}

		ScriptValue EnumValue(const char *name, std::string_view member) {
			return ScriptValue::Of(EnumMember{core::Name(name), core::Name(member)});
		}

		ScriptValue TypedValue(const scene::VirtualDeviceValue &value) {
			if (const auto *flag = std::get_if<bool>(&value)) return FlagValue(*flag);
			if (const auto *number = std::get_if<double>(&value)) return NumberValue(*number);
			if (const auto *two = std::get_if<core::Vector2>(&value)) return ScriptValue::Of(*two);
			if (const auto *three = std::get_if<core::Vector3>(&value)) {
				ScriptValue out(ValueTag::Vector3);
				out.Vector = *three;
				return out;
			}
			const auto &pose = std::get<scene::VirtualPose>(value);
			ScriptValue frame(ValueTag::CFrame);
			frame.Frame = pose.Frame;
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("CFrame", std::move(frame));
			out.Entries.emplace_back("PositionValid", FlagValue(pose.PositionValid));
			out.Entries.emplace_back("OrientationValid", FlagValue(pose.OrientationValid));
			return out;
		}

		ScriptValue
		SampleValue(const scene::VirtualDeviceSchema &schema, const scene::VirtualDeviceSample &sample) {
			ScriptValue out(ValueTag::Map);
			out.Entries.reserve(schema.Fields.size());
			for (size_t index = 0; index < schema.Fields.size(); index++) {
				out.Entries.emplace_back(schema.Fields[index].Name, TypedValue(sample.Values[index]));
			}
			return out;
		}

		// --- reading values ------------------------------------------------------

		const ScriptValue *EntryOf(const ScriptValue &record, std::string_view name) {
			for (const auto &[key, value] : record.Entries) {
				if (key == name) return value.Tag == ValueTag::Nil ? nullptr : &value;
			}
			return nullptr;
		}

		// An empty table reads as an empty array, and is an empty record as well.
		bool IsRecord(const ScriptValue &value) {
			return value.Tag == ValueTag::Map || (value.Tag == ValueTag::Array && value.Items.empty());
		}

		bool IsFlag(const ScriptValue &value) {
			return value.Tag == ValueTag::True || value.Tag == ValueTag::False;
		}

		std::string Named(std::string_view name) {
			std::string text = "'";
			text += name;
			text += '\'';
			return text;
		}

		// Raises a refusal as "Reason: words", which a script can match on.
		void Require(ScriptCall &call, const VirtualDeviceResult &result) {
			if (result) return;
			std::string text(scene::Describe(result.Refusal));
			if (!result.Detail.empty()) text += ": " + result.Detail;
			call.Raise(text.c_str());
		}

		void RaiseText(ScriptCall &call, const std::string &text) {
			call.Raise(text.c_str());
		}

		// Reads a table a script declares something with, refusing names it does not have.
		class Declaration {
		  public:
			Declaration(ScriptCall &call, const ScriptValue *record, std::string what)
				: Call(call), Record(record), What(std::move(what)) {
				if (Record != nullptr && !IsRecord(*Record)) RaiseText(Call, What + " is a table");
			}

			const ScriptValue *Take(std::string_view name) {
				Known.push_back(name);
				return Record == nullptr ? nullptr : EntryOf(*Record, name);
			}

			std::string Text(std::string_view name) {
				const ScriptValue *value = Take(name);
				if (value == nullptr) return {};
				if (value->Tag != ValueTag::String) Refuse(name, "is a string");
				return value->Text;
			}

			std::optional<double> Number(std::string_view name) {
				const ScriptValue *value = Take(name);
				if (value == nullptr) return std::nullopt;
				if (value->Tag != ValueTag::Number || !std::isfinite(value->Number)) {
					Refuse(name, "is a finite number");
				}
				return value->Number;
			}

			std::optional<uint32_t> Whole(std::string_view name) {
				const std::optional<double> number = Number(name);
				if (!number) return std::nullopt;
				if (*number < 0.0 || *number > 4294967295.0 || std::floor(*number) != *number) {
					Refuse(name, "is a whole number");
				}
				return static_cast<uint32_t>(*number);
			}

			bool Flag(std::string_view name) {
				const ScriptValue *value = Take(name);
				if (value == nullptr) return false;
				if (!IsFlag(*value)) Refuse(name, "is a boolean");
				return value->Tag == ValueTag::True;
			}

			// The ordinal of an enum item, or of its name as text.
			std::optional<size_t> Choice(std::string_view name, const char *enumName) {
				const ScriptValue *value = Take(name);
				if (value == nullptr) return std::nullopt;
				core::Name member;
				if (value->Tag == ValueTag::String) {
					member = core::Name(value->Text);
				} else if (const auto *item = value->As<EnumMember>();
						   item && item->Enum == core::Name(enumName)) {
					member = item->Member;
				}
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(core::Name(enumName), member, ordinal)) {
					Refuse(name, (std::string("is an Enum.") + enumName).c_str());
				}
				return ordinal;
			}

			// Raises for a name nothing asked about, which is a spelling mistake.
			void Finish() {
				if (Record == nullptr) return;
				for (const auto &[key, value] : Record->Entries) {
					if (std::find(Known.begin(), Known.end(), key) == Known.end()) {
						RaiseText(Call, What + " has no " + Named(key));
					}
				}
			}

			void Refuse(std::string_view name, const char *why) {
				RaiseText(Call, What + ": " + std::string(name) + " " + why);
			}

		  private:
			ScriptCall &Call;
			const ScriptValue *Record;
			std::string What;
			std::vector<std::string_view> Known;
		};

		// The typed value a script value stands for, or false.
		bool ReadTyped(const ScriptValue &value, scene::VirtualDeviceValue &out) {
			switch (value.Tag) {
			case ValueTag::True:
			case ValueTag::False:
				out = value.Tag == ValueTag::True;
				return true;
			case ValueTag::Number:
				out = value.Number;
				return true;
			case ValueTag::Vector3:
				out = value.Vector;
				return true;
			case ValueTag::CFrame:
				out = scene::VirtualPose{value.Frame, true, true};
				return true;
			case ValueTag::Map: {
				const ScriptValue *frame = EntryOf(value, "CFrame");
				const ScriptValue *position = EntryOf(value, "PositionValid");
				const ScriptValue *orientation = EntryOf(value, "OrientationValid");
				const size_t known =
					size_t(frame != nullptr) + size_t(position != nullptr) + size_t(orientation != nullptr);
				if (frame == nullptr || frame->Tag != ValueTag::CFrame || known != value.Entries.size() ||
					(position != nullptr && !IsFlag(*position)) ||
					(orientation != nullptr && !IsFlag(*orientation))) {
					return false;
				}
				out = scene::VirtualPose{
					frame->Frame,
					position == nullptr || position->Tag == ValueTag::True,
					orientation == nullptr || orientation->Tag == ValueTag::True,
				};
				return true;
			}
			default:
				if (const auto *vector = value.As<core::Vector2>()) {
					out = *vector;
					return true;
				}
				return false;
			}
		}

		ScriptValue ReadDeclaration(ScriptCall &call, size_t index, const char *what) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadBoundedValue(index, value, why, DECLARATION_BYTES)) {
				RaiseText(call, std::string(what) + ": " + call.Refused(why, "cannot be used here"));
			}
			return value;
		}

		scene::VirtualDeviceSchema ReadSchema(ScriptCall &call, size_t index) {
			const ScriptValue value = ReadDeclaration(call, index, "schema");
			if (!IsRecord(value)) call.Raise("a schema is a table of fields by name");
			scene::VirtualDeviceSchema schema;
			for (const auto &[name, entry] : value.Entries) {
				Declaration field(call, &entry, "field " + Named(name));
				VirtualDeviceField declared;
				declared.Name = name;
				const std::optional<size_t> type = field.Choice("Type", "VirtualDeviceValueType");
				if (!type) field.Refuse("Type", "is missing");
				declared.Type = static_cast<VirtualDeviceValueType>(*type);
				declared.Default = scene::EmptyVirtualDeviceValue(declared.Type);
				if (const ScriptValue *fallback = field.Take("Default")) {
					if (!ReadTyped(*fallback, declared.Default))
						field.Refuse("Default", "is not of its type");
				}
				declared.Optional = field.Flag("Optional");
				declared.Minimum = field.Number("Min");
				declared.Maximum = field.Number("Max");
				declared.Units = field.Text("Units");
				declared.Space = field.Text("Space");
				field.Finish();
				schema.Fields.push_back(std::move(declared));
				// One above the limit is enough to be refused, and no more is copied.
				if (schema.Fields.size() > scene::MAX_VIRTUAL_DEVICE_VALUES) break;
			}
			return schema;
		}

		core::Vector3 ReadScale(Declaration &field, std::string_view name, float fallback) {
			const ScriptValue *value = field.Take(name);
			if (value == nullptr) return {fallback, fallback, fallback};
			if (value->Tag == ValueTag::Number) {
				const auto number = static_cast<float>(value->Number);
				return {number, number, number};
			}
			if (value->Tag == ValueTag::Vector3) return value->Vector;
			if (const auto *two = value->As<core::Vector2>()) return {two->X, two->Y, fallback};
			field.Refuse(name, "is a number or a vector");
			return {};
		}

		scene::VirtualDeviceProfile ReadProfile(ScriptCall &call, const ScriptValue *value) {
			scene::VirtualDeviceProfile profile;
			if (value == nullptr) return profile;
			Declaration options(call, value, "Profile");
			profile.Name = options.Text("Name");
			const ScriptValue *fields = options.Take("Fields");
			options.Finish();
			if (profile.Name.empty()) options.Refuse("Name", "is missing");
			if (fields == nullptr) return profile;
			if (!IsRecord(*fields)) options.Refuse("Fields", "is a table of fields by name");
			for (const auto &[name, entry] : fields->Entries) {
				Declaration field(call, &entry, "the profile of " + Named(name));
				scene::VirtualDeviceFieldProfile correction;
				correction.Field = name;
				correction.Scale = ReadScale(field, "Scale", 1.0f);
				correction.Offset = ReadScale(field, "Offset", 0.0f);
				correction.Deadzone = field.Number("Deadzone").value_or(0.0);
				if (const ScriptValue *transform = field.Take("Transform")) {
					if (transform->Tag != ValueTag::CFrame) field.Refuse("Transform", "is a CFrame");
					correction.Transform = transform->Frame;
				}
				correction.From = field.Text("From");
				correction.Press = field.Number("Press").value_or(0.5);
				correction.Release = field.Number("Release").value_or(correction.Press);
				correction.DebounceTicks = field.Whole("DebounceTicks").value_or(0);
				field.Finish();
				profile.Fields.push_back(std::move(correction));
			}
			return profile;
		}

		// --- the world -----------------------------------------------------------

		VirtualDeviceIngress &EnsureIngress(ecs::Store &store) {
			if (auto *ingress = store.ResourceMutable<VirtualDeviceIngress>()) return *ingress;
			store.SetResource(VirtualDeviceIngress{});
			return *store.ResourceMutable<VirtualDeviceIngress>();
		}

		// Whether the player is looking at this world. A world with no input state,
		// which is a server or a test, has nobody to look away.
		bool Focused(const ecs::Store &store) {
			const auto *input = store.Resource<scene::InputState>();
			return input == nullptr || input->Focused;
		}

		// A server with no client of its own reads and writes a scope of its own.
		bool ServerScope(const ScriptCall &call) {
			return call.Role().Server && !call.Role().Client;
		}

		scene::VirtualDeviceOwner OwnerOf(const ScriptCall &call) {
			return {call.RuntimeIdentity(), call.ExecutingScript()};
		}

		uint64_t TickOf(ScriptCall &call) {
			return call.World().Time().Tick;
		}

		void ReleaseReplaced(ScriptCall &call) {
			for (const CallbackRef callback : call.Devices().TakeReleased())
				call.ReleaseCallback(callback);
		}

		VirtualDeviceHandle ObserverOf(ecs::Entity device) {
			return {VirtualDeviceHandle::Kind::Device, false, device.Id};
		}

		// --- the service ---------------------------------------------------------

		// `DefineDevice(name, multiplicity, schema, options?): VirtualDeviceDefinition`
		void DefineDevice(ScriptCall &call) {
			const std::string name = call.AsBoundedString(0, 4096);
			core::Name member;
			size_t multiplicity = 0;
			if (!call.ReadEnum(1, core::Name("VirtualDeviceDefinitions"), member) ||
				!ecs::EnumTable::OrdinalOf(core::Name("VirtualDeviceDefinitions"), member, multiplicity)) {
				call.Raise("DefineDevice needs an Enum.VirtualDeviceDefinitions");
			}
			scene::VirtualDeviceSchema schema = ReadSchema(call, 2);
			if (!call.IsNil(3)) {
				const ScriptValue value = ReadDeclaration(call, 3, "options");
				Declaration options(call, &value, "DefineDevice options");
				schema.Revision = options.Whole("Revision").value_or(1);
				options.Finish();
			}
			// A definition a runtime left behind must not refuse this one.
			ReapVirtualDevices(call.World());
			EnsureIngress(call.World()).Remember(call.RuntimeIdentity(), call.Devices().Life());
			uint64_t serial = 0;
			Require(
				call,
				scene::EnsureVirtualDevices(call.World())
					.Define(
						name,
						static_cast<scene::VirtualDeviceMultiplicity>(multiplicity),
						std::move(schema),
						OwnerOf(call),
						ServerScope(call),
						serial
					)
			);
			call.ReturnDevice({VirtualDeviceHandle::Kind::Definition, true, serial});
		}

		// `GetDefinitions(): { VirtualDeviceDefinition }`, in name order.
		void GetDefinitions(ScriptCall &call) {
			std::vector<VirtualDeviceHandle> handles;
			if (const auto *registry = call.World().Resource<VirtualDeviceRegistry>()) {
				for (const VirtualDeviceDefinition &definition : registry->Definitions()) {
					if (definition.ServerLocal != ServerScope(call)) continue;
					handles.push_back({VirtualDeviceHandle::Kind::Definition, false, definition.Serial});
				}
			}
			call.ReturnDevices(handles);
		}

		// `GetDefinition(name): VirtualDeviceDefinition?`
		void GetDefinition(ScriptCall &call) {
			const std::string name = call.AsBoundedString(0, 4096);
			const auto *registry = call.World().Resource<VirtualDeviceRegistry>();
			const auto *definition = registry == nullptr ? nullptr : registry->FindDefinition(name);
			if (definition == nullptr || definition->ServerLocal != ServerScope(call)) {
				call.ReturnNil();
				return;
			}
			call.ReturnDevice({VirtualDeviceHandle::Kind::Definition, false, definition->Serial});
		}

		// `GetDevices(filter?): { VirtualDevice }`, in the order they were made.
		void GetDevices(ScriptCall &call) {
			std::string wanted;
			std::optional<uint32_t> player;
			std::optional<size_t> status;
			if (!call.IsNil(0)) {
				const ScriptValue value = ReadDeclaration(call, 0, "filter");
				Declaration filter(call, &value, "GetDevices filter");
				wanted = filter.Text("Definition");
				player = filter.Whole("LocalPlayer");
				status = filter.Choice("Status", "VirtualDeviceStatus");
				filter.Finish();
			}
			std::vector<VirtualDeviceHandle> handles;
			if (const auto *registry = call.World().Resource<VirtualDeviceRegistry>()) {
				for (const VirtualDevice &device : registry->Devices()) {
					if (device.Options.ServerLocal != ServerScope(call)) continue;
					if (!wanted.empty() && device.DefinitionName != wanted) continue;
					if (player && device.Options.LocalPlayer != *player) continue;
					if (status && static_cast<size_t>(device.Status) != *status) continue;
					handles.push_back(ObserverOf(device.Handle));
				}
			}
			call.ReturnDevices(handles);
		}

		// `GetDevice(definition, name?, localPlayer?): VirtualDevice?`
		void GetDevice(ScriptCall &call) {
			const std::string definition = call.AsBoundedString(0, 4096);
			const std::string name = call.IsNil(1) ? std::string() : call.AsBoundedString(1, 4096);
			const double player = call.IsNil(2) ? 1.0 : call.AsNumber(2);
			if (const auto *registry = call.World().Resource<VirtualDeviceRegistry>()) {
				for (const VirtualDevice &device : registry->Devices()) {
					if (device.DefinitionName != definition ||
						device.Options.ServerLocal != ServerScope(call) ||
						static_cast<double>(device.Options.LocalPlayer) != player) {
						continue;
					}
					if (name.empty()) {
						const auto *of = registry->FindDefinition(device.Definition);
						if (of->Multiplicity != scene::VirtualDeviceMultiplicity::Singleton) {
							RaiseText(
								call, Named(definition) + " takes several devices, so GetDevice needs a name"
							);
						}
					} else if (device.Options.Name != name) {
						continue;
					}
					call.ReturnDevice(ObserverOf(device.Handle));
					return;
				}
			}
			call.ReturnNil();
		}

		// --- a definition --------------------------------------------------------

		// The definition a handle names. A handle that is old raises.
		const VirtualDeviceDefinition &DefinitionOf(ScriptCall &call) {
			const auto *registry = call.World().Resource<VirtualDeviceRegistry>();
			const auto *definition =
				registry == nullptr ? nullptr : registry->FindDefinition(call.Device().Id);
			if (definition == nullptr) call.Raise("Destroyed: the device definition has gone");
			return *definition;
		}

		// `definition:CreateDevice(name?, options?): VirtualDevice`
		void CreateDevice(ScriptCall &call) {
			if (!call.Device().Producer) {
				call.Raise("NotOwner: call DefineDevice to get a definition that can create devices");
			}
			(void)DefinitionOf(call);
			scene::VirtualDeviceOptions made;
			if (!call.IsNil(0)) {
				made.Name = call.AsBoundedString(0, 4096);
				if (made.Name.empty()) call.Raise("InvalidName: a device needs a name of 1 to 64 bytes");
			}
			const ScriptValue value = call.IsNil(1) ? ScriptValue() : ReadDeclaration(call, 1, "options");
			Declaration options(call, call.IsNil(1) ? nullptr : &value, "CreateDevice options");
			made.StaleAfterTicks =
				options.Whole("StaleAfterTicks").value_or(scene::DEFAULT_VIRTUAL_DEVICE_STALE_TICKS);
			made.LocalPlayer = options.Whole("LocalPlayer").value_or(1);
			made.ExternalSource = options.Text("ExternalSource");
			const bool serverLocal = options.Flag("ServerLocal");
			made.Profile = ReadProfile(call, options.Take("Profile"));
			options.Finish();
			if (serverLocal != ServerScope(call)) {
				call.Raise(
					serverLocal ? "InvalidOptions: only a server script may set ServerLocal"
								: "InvalidOptions: a server script has no local player. Set ServerLocal to "
								  "make a device "
								  "for the server's own use"
				);
			}
			ecs::Entity device;
			Require(
				call,
				scene::EnsureVirtualDevices(call.World())
					.CreateDevice(
						call.World(), call.Device().Id, std::move(made), OwnerOf(call), TickOf(call), device
					)
			);
			call.ReturnDevice({VirtualDeviceHandle::Kind::Device, true, device.Id});
		}

		// `definition:Destroy()`
		void DestroyDefinition(ScriptCall &call) {
			if (!call.Device().Producer)
				call.Raise("NotOwner: only the script that defined it may destroy it");
			auto *registry = call.World().ResourceMutable<VirtualDeviceRegistry>();
			// Gone already is what was asked for.
			if (registry == nullptr || registry->FindDefinition(call.Device().Id) == nullptr) return;
			Require(call, registry->Undefine(call.Device().Id, OwnerOf(call)));
		}

		void DefinitionName(ScriptCall &call) {
			call.ReturnString(DefinitionOf(call).Name);
		}

		void DefinitionMultiplicity(ScriptCall &call) {
			call.ReturnEnum(
				core::Name("VirtualDeviceDefinitions"),
				core::Name(scene::Describe(DefinitionOf(call).Multiplicity))
			);
		}

		void DefinitionRevision(ScriptCall &call) {
			call.ReturnNumber(DefinitionOf(call).Schema->Revision);
		}

		// The declared fields in schema order, each with what it was declared with.
		void DefinitionFields(ScriptCall &call) {
			ScriptValue out(ValueTag::Array);
			for (const VirtualDeviceField &field : DefinitionOf(call).Schema->Fields) {
				ScriptValue entry(ValueTag::Map);
				entry.Entries.emplace_back("Name", DeviceText(field.Name));
				entry.Entries.emplace_back(
					"Type", EnumValue("VirtualDeviceValueType", scene::Describe(field.Type))
				);
				entry.Entries.emplace_back("Default", TypedValue(field.Default));
				entry.Entries.emplace_back("Optional", FlagValue(field.Optional));
				if (field.Minimum) entry.Entries.emplace_back("Min", NumberValue(*field.Minimum));
				if (field.Maximum) entry.Entries.emplace_back("Max", NumberValue(*field.Maximum));
				if (!field.Units.empty()) entry.Entries.emplace_back("Units", DeviceText(field.Units));
				if (!field.Space.empty()) entry.Entries.emplace_back("Space", DeviceText(field.Space));
				out.Items.push_back(std::move(entry));
			}
			call.ReturnFrozen(out);
		}

		constexpr std::array<ServiceMethod, 2> DEFINITION_METHODS{{
			{"CreateDevice", CreateDevice},
			{"Destroy", DestroyDefinition},
		}};

		constexpr std::array<ServiceProperty, 4> DEFINITION_PROPERTIES{{
			{"Name", DefinitionName, nullptr},
			{"Multiplicity", DefinitionMultiplicity, nullptr},
			{"Revision", DefinitionRevision, nullptr},
			{"Fields", DefinitionFields, nullptr},
		}};

		// --- a device ------------------------------------------------------------

		// The device a handle names, or null for one that has gone.
		const VirtualDevice *LiveDevice(ScriptCall &call) {
			const auto *registry = call.World().Resource<VirtualDeviceRegistry>();
			return registry == nullptr ? nullptr : registry->Find(ecs::Entity{call.Device().Id});
		}

		const VirtualDevice &RequireDevice(ScriptCall &call) {
			const VirtualDevice *device = LiveDevice(call);
			if (device == nullptr) call.Raise("Destroyed: the virtual device has gone");
			return *device;
		}

		void RequireProducer(ScriptCall &call, const char *what) {
			if (call.Device().Producer) return;
			RaiseText(call, std::string("NotOwner: only the script that created the device may ") + what);
		}

		// `device:PushData(raw, source?): (boolean, string?)`
		void PushDeviceData(ScriptCall &call) {
			RequireProducer(call, "push data");
			const auto answer = [&](VirtualDeviceRefusal refusal) {
				call.ReturnBoolean(refusal == VirtualDeviceRefusal::None);
				if (refusal == VirtualDeviceRefusal::None)
					call.ReturnNil();
				else
					call.ReturnString(scene::Describe(refusal));
			};
			const VirtualDevice *device = LiveDevice(call);
			if (device == nullptr) return answer(VirtualDeviceRefusal::Destroyed);
			auto &registry = scene::EnsureVirtualDevices(call.World());
			const auto refuse = [&](VirtualDeviceRefusal refusal) {
				registry.Refuse(device->Handle, refusal);
				answer(refusal);
			};
			const auto read = [&](size_t index, ScriptValue &out) {
				// Twice the entry limit, so that a table a little over it is refused by
				// that name. A larger one stops the reader before it is copied.
				constexpr size_t ROOM =
					MAX_RAW_SAMPLE_BYTES + 2 * MAX_RAW_SAMPLE_ENTRIES * (sizeof(ScriptValue) + 64);
				CodecStatus why = CodecStatus::Ok;
				if (call.ReadBoundedValue(index, out, why, ROOM)) return VirtualDeviceRefusal::None;
				if (why == CodecStatus::TooDeep) return VirtualDeviceRefusal::TooDeep;
				if (why == CodecStatus::TooLarge) return VirtualDeviceRefusal::SampleTooLarge;
				return VirtualDeviceRefusal::UnsupportedValue;
			};

			ScriptValue raw;
			if (call.IsNil(0)) return refuse(VirtualDeviceRefusal::UnsupportedValue);
			if (const auto refusal = read(0, raw); refusal != VirtualDeviceRefusal::None)
				return refuse(refusal);
			ScriptValue metadata(ValueTag::Map);
			scene::VirtualDeviceSource source;
			if (!call.IsNil(1)) {
				if (const auto refusal = read(1, metadata); refusal != VirtualDeviceRefusal::None) {
					return refuse(refusal);
				}
				// A wrong source is a mistake in the script and not in the data.
				std::string reason;
				if (!ReadDeviceSource(metadata, source, reason)) RaiseText(call, "InvalidOptions: " + reason);
			}
			answer(QueueDeviceSample(
				call.World(), device->Handle, std::move(raw), std::move(metadata), std::move(source)
			));
		}

		// `device:GetLatestSample(): { [string]: any }?`
		void LatestSample(ScriptCall &call) {
			const VirtualDevice *device = LiveDevice(call);
			if (device == nullptr || !device->HasSample) {
				call.ReturnNil();
				return;
			}
			call.ReturnFrozen(SampleValue(*device->Schema, *device->Current));
		}

		// `device:GetValue(field): any`
		void DeviceValue(ScriptCall &call) {
			const std::string field = call.AsBoundedString(0, 4096);
			const VirtualDevice &device = RequireDevice(call);
			const size_t index = device.Schema->IndexOf(field);
			if (index == device.Schema->Fields.size()) {
				RaiseText(
					call, "UnknownField: " + Named(device.DefinitionName) + " has no field " + Named(field)
				);
			}
			call.ReturnFrozen(TypedValue(device.Current->Values[index]));
		}

		// `device:GetStatus(): VirtualDeviceStatusSnapshot`
		void DeviceStatus(ScriptCall &call) {
			const VirtualDevice *device = LiveDevice(call);
			ScriptValue out(ValueTag::Map);
			const auto put = [&](const char *name, ScriptValue value) {
				out.Entries.emplace_back(name, std::move(value));
			};
			if (device == nullptr) {
				put("Status",
					EnumValue("VirtualDeviceStatus", scene::Describe(VirtualDeviceStatus::Destroyed)));
				put("Reason", DeviceText("Destroyed"));
				call.ReturnFrozen(out);
				return;
			}
			const uint64_t now = TickOf(call);
			put("Status", EnumValue("VirtualDeviceStatus", scene::Describe(device->Status)));
			put("Reason", DeviceText(device->StatusReason));
			put("StatusTick", NumberValue(device->StatusTick));
			if (device->HasSample) {
				put("LastDataTick", NumberValue(device->LastCommitTick));
				put("LastDataAgeTicks", NumberValue(now - std::min(now, device->LastCommitTick)));
			}
			put("StaleAfterTicks", NumberValue(uint64_t(device->Options.StaleAfterTicks)));
			put("Sequence", NumberValue(device->Sequence));
			put("Session", NumberValue(uint64_t(device->SessionGeneration)));
			if (!device->Session.empty()) put("SourceSession", DeviceText(device->Session));
			if (device->LastSourceSequence) put("SourceSequence", NumberValue(*device->LastSourceSequence));
			if (!device->Options.Profile.Name.empty())
				put("Profile", DeviceText(device->Options.Profile.Name));
			if (!device->Options.ExternalSource.empty()) {
				put("ExternalSource", DeviceText(device->Options.ExternalSource));
			}
			put("ServerLocal", FlagValue(device->Options.ServerLocal));
			call.ReturnFrozen(out);
		}

		// `device:GetDiagnostics(): VirtualDeviceDiagnostics`
		void DeviceDiagnostics(ScriptCall &call) {
			const VirtualDevice &device = RequireDevice(call);
			const auto &counted = device.Diagnostics;
			const auto *ingress = call.World().Resource<VirtualDeviceIngress>();
			ScriptValue out(ValueTag::Map);
			const auto put = [&](const char *name, ScriptValue value) {
				out.Entries.emplace_back(name, std::move(value));
			};
			put("Accepted", NumberValue(counted.Accepted));
			put("Rejected", NumberValue(counted.Rejected));
			put("Dropped", NumberValue(counted.Dropped));
			put("Reordered", NumberValue(counted.Reordered));
			put("Refused", NumberValue(counted.Refused));
			put("Cancellations", NumberValue(counted.Cancellations));
			put("Pending", NumberValue(uint64_t(ingress ? ingress->Pending(device.Handle) : 0)));
			put("PendingBytes", NumberValue(uint64_t(ingress ? ingress->PendingBytes(device.Handle) : 0)));
			if (counted.LastRefusal != VirtualDeviceRefusal::None) {
				put("LastRefusal", DeviceText(scene::Describe(counted.LastRefusal)));
				if (!counted.LastMessage.empty()) put("LastMessage", DeviceText(counted.LastMessage));
			}
			ScriptValue ranges(ValueTag::Map);
			for (size_t index = 0; index < device.Observed.size(); index++) {
				const scene::VirtualDeviceObservedRange &seen = device.Observed[index];
				if (!seen.Seen) continue;
				ScriptValue range(ValueTag::Map);
				range.Entries.emplace_back("Min", NumberValue(seen.Minimum));
				range.Entries.emplace_back("Max", NumberValue(seen.Maximum));
				ranges.Entries.emplace_back(device.Schema->Fields[index].Name, std::move(range));
			}
			put("Ranges", std::move(ranges));
			call.ReturnFrozen(out);
		}

		// `device:SetProfile(profile?)`
		void SetDeviceProfile(ScriptCall &call) {
			RequireProducer(call, "set its profile");
			const VirtualDevice &device = RequireDevice(call);
			const ScriptValue value = call.IsNil(0) ? ScriptValue() : ReadDeclaration(call, 0, "profile");
			scene::VirtualDeviceProfile profile = ReadProfile(call, call.IsNil(0) ? nullptr : &value);
			Require(
				call,
				scene::EnsureVirtualDevices(call.World())
					.SetProfile(device.Handle, std::move(profile), device.Owner)
			);
		}

		// `device:Disconnect(reason?)`
		void DisconnectDevice(ScriptCall &call) {
			RequireProducer(call, "disconnect it");
			const std::string reason = call.IsNil(0) ? "Requested" : call.AsBoundedString(0, 256);
			const VirtualDevice *device = LiveDevice(call);
			if (device == nullptr) return;
			EnsureIngress(call.World()).Clear(device->Handle);
			call.Devices().Discard(device->Handle);
			scene::EnsureVirtualDevices(call.World())
				.Cancel(device->Handle, VirtualDeviceStatus::Disconnected, reason, TickOf(call));
		}

		// `device:Destroy()`
		void DestroyDevice(ScriptCall &call) {
			RequireProducer(call, "destroy it");
			const ecs::Entity device{call.Device().Id};
			call.Devices().SetCallback(device, std::nullopt);
			ReleaseReplaced(call);
			if (LiveDevice(call) == nullptr) return;
			EnsureIngress(call.World()).Clear(device);
			scene::EnsureVirtualDevices(call.World())
				.Destroy(call.World(), device, "Requested", TickOf(call));
		}

		struct DeviceNames {
			std::string_view Definition;
			std::string_view Name;
			uint32_t LocalPlayer = 0;
		};

		// The names of a device, alive or lately gone.
		DeviceNames NamesOf(const ecs::Store &store, ecs::Entity device) {
			const auto *registry = store.Resource<VirtualDeviceRegistry>();
			if (registry == nullptr) return {};
			if (const VirtualDevice *live = registry->Find(device)) {
				return {live->DefinitionName, live->Options.Name, live->Options.LocalPlayer};
			}
			if (const auto *gone = registry->FindRetired(device)) {
				return {gone->DefinitionName, gone->Name, gone->LocalPlayer};
			}
			return {};
		}

		void DeviceName(ScriptCall &call) {
			call.ReturnString(NamesOf(call.World(), ecs::Entity{call.Device().Id}).Name);
		}

		void DeviceDefinitionName(ScriptCall &call) {
			call.ReturnString(NamesOf(call.World(), ecs::Entity{call.Device().Id}).Definition);
		}

		void DeviceLocalPlayer(ScriptCall &call) {
			call.ReturnNumber(NamesOf(call.World(), ecs::Entity{call.Device().Id}).LocalPlayer);
		}

		void DeviceIsProducer(ScriptCall &call) {
			call.ReturnBoolean(call.Device().Producer);
		}

		void GetPreprocess(ScriptCall &call) {
			// The callback belongs to its creator, and an observer does not see it.
			const auto held = call.Device().Producer
								  ? call.Devices().CallbackOf(ecs::Entity{call.Device().Id})
								  : std::nullopt;
			if (held)
				call.ReturnCallback(*held);
			else
				call.ReturnNil();
		}

		void SetPreprocess(ScriptCall &call) {
			RequireProducer(call, "set PreprocessData");
			const VirtualDevice &device = RequireDevice(call);
			std::optional<CallbackRef> callback;
			if (!call.IsNil(0)) callback = call.RetainCallback(0);
			call.Devices().SetCallback(device.Handle, callback);
			ReleaseReplaced(call);
		}

		template <SignalKind Kind> void DeviceSignal(ScriptCall &call) {
			(void)RequireDevice(call);
			call.ReturnSignal(Kind, {});
		}

		constexpr std::array<ServiceMethod, 8> DEVICE_METHODS{{
			{"PushData", PushDeviceData},
			{"GetLatestSample", LatestSample, true},
			{"GetValue", DeviceValue, true},
			{"GetStatus", DeviceStatus, true},
			{"GetDiagnostics", DeviceDiagnostics, true},
			{"SetProfile", SetDeviceProfile},
			{"Disconnect", DisconnectDevice},
			{"Destroy", DestroyDevice},
		}};

		constexpr std::array<ServiceProperty, 9> DEVICE_PROPERTIES{{
			{"Name", DeviceName, nullptr},
			{"DefinitionName", DeviceDefinitionName, nullptr},
			{"LocalPlayer", DeviceLocalPlayer, nullptr},
			{"IsProducer", DeviceIsProducer, nullptr},
			{"PreprocessData", GetPreprocess, SetPreprocess},
			{"OnDataReceived", DeviceSignal<SignalKind::VirtualDeviceData>, nullptr},
			{"OnValueChanged", DeviceSignal<SignalKind::VirtualDeviceValue>, nullptr},
			{"OnStatusChanged", DeviceSignal<SignalKind::VirtualDeviceStatusChanged>, nullptr},
			{"OnError", DeviceSignal<SignalKind::VirtualDeviceError>, nullptr},
		}};

		constexpr std::array<SignalKind, 4> DEVICE_SIGNALS{
			SignalKind::VirtualDeviceData,
			SignalKind::VirtualDeviceValue,
			SignalKind::VirtualDeviceStatusChanged,
			SignalKind::VirtualDeviceError,
		};

		constexpr std::array<ServiceMethod, 5> SERVICE_METHODS{{
			{"DefineDevice", DefineDevice},
			{"GetDefinitions", GetDefinitions, true},
			{"GetDefinition", GetDefinition, true},
			{"GetDevices", GetDevices, true},
			{"GetDevice", GetDevice, true},
		}};

		constexpr std::array<ServiceSignal, 2> SERVICE_SIGNALS{{
			{"OnDeviceConnected", SignalKind::VirtualDeviceConnected},
			{"OnDeviceDisconnected", SignalKind::VirtualDeviceDisconnected},
		}};

		// --- the pump ------------------------------------------------------------

		// What every handler is told beside the value: when, which and from where.
		ScriptValue EventMetadata(const ecs::Store &store, const VirtualDeviceEvent &event) {
			const DeviceNames names = NamesOf(store, event.Device);
			const scene::VirtualDeviceSample &sample = *event.Sample;
			ScriptValue out(ValueTag::Map);
			const auto put = [&](const char *name, ScriptValue value) {
				out.Entries.emplace_back(name, std::move(value));
			};
			put("Tick", NumberValue(event.Tick));
			put("Definition", DeviceText(names.Definition));
			put("Device", DeviceText(names.Name));
			put("LocalPlayer", NumberValue(uint64_t(names.LocalPlayer)));
			put("SchemaRevision", NumberValue(uint64_t(sample.SchemaRevision)));
			put("Sequence", NumberValue(sample.Sequence));
			put("Session", NumberValue(uint64_t(sample.SessionGeneration)));
			put("Cancelled", FlagValue(event.Kind == VirtualDeviceEventKind::Status));
			if (!event.Reason.empty()) put("Reason", DeviceText(event.Reason));
			if (event.Kind == VirtualDeviceEventKind::Data) put("Admission", NumberValue(sample.Admission));
			if (!sample.Source.Session.empty()) put("SourceSession", DeviceText(sample.Source.Session));
			if (sample.Source.Sequence) put("SourceSequence", NumberValue(*sample.Source.Sequence));
			if (sample.Source.Timestamp) put("SourceTimestamp", NumberValue(*sample.Source.Timestamp));
			return out;
		}

		// Delivers one transition as its signals, in the order the service promises:
		// connected or disconnected, status, data, then each changed value by name.
		class Delivery {
		  public:
			Delivery(ScriptCall &call, const VirtualDeviceEvent &event) : Call(call), Event(event) {}

			std::string Run() {
				const bool ended = Event.After == VirtualDeviceStatus::Destroyed;
				const VirtualDeviceHandle device = ObserverOf(Event.Device);
				const auto reason = [&] { return DeviceText(Event.Reason); };
				if (Event.Kind == VirtualDeviceEventKind::Error) {
					if (!Heard(SignalKind::VirtualDeviceError, Event.Device)) return Error;
					ScriptValue info(ValueTag::Map);
					info.Entries.emplace_back("Reason", reason());
					info.Entries.emplace_back("Message", DeviceText(Event.Message));
					info.Entries.emplace_back("Tick", NumberValue(Event.Tick));
					Fire(SignalKind::VirtualDeviceError, Event.Device, {std::move(info)});
					return Error;
				}

				if (Event.Before != Event.After) {
					if (Event.After == VirtualDeviceStatus::Connected &&
						Heard(SignalKind::VirtualDeviceConnected, ecs::NULL_ENTITY)) {
						Fire(SignalKind::VirtualDeviceConnected, ecs::NULL_ENTITY, {device, Metadata()});
					}
					if (Event.Before == VirtualDeviceStatus::Connected &&
						Heard(SignalKind::VirtualDeviceDisconnected, ecs::NULL_ENTITY)) {
						Fire(
							SignalKind::VirtualDeviceDisconnected,
							ecs::NULL_ENTITY,
							{device, reason(), Metadata()}
						);
					}
					if (Heard(SignalKind::VirtualDeviceStatusChanged, Event.Device)) {
						Fire(
							SignalKind::VirtualDeviceStatusChanged,
							Event.Device,
							{EnumValue("VirtualDeviceStatus", scene::Describe(Event.After)),
							 reason(),
							 Metadata()}
						);
					}
				}
				if (Event.Kind == VirtualDeviceEventKind::Data &&
					Heard(SignalKind::VirtualDeviceData, Event.Device)) {
					Fire(
						SignalKind::VirtualDeviceData,
						Event.Device,
						{SampleValue(*Event.Schema, *Event.Sample), Metadata()}
					);
				}
				// A device that has ended has no values left to change.
				if (!ended && Heard(SignalKind::VirtualDeviceValue, Event.Device)) {
					for (size_t index = 0; index < Event.Schema->Fields.size(); index++) {
						const auto &now = Event.Sample->Values[index];
						const auto &before = Event.Previous->Values[index];
						if (now == before) continue;
						Fire(
							SignalKind::VirtualDeviceValue,
							Event.Device,
							{DeviceText(Event.Schema->Fields[index].Name),
							 TypedValue(now),
							 TypedValue(before),
							 Metadata()}
						);
					}
				}
				if (ended) Call.ForgetDevice(Event.Device);
				return Error;
			}

		  private:
			bool Heard(SignalKind kind, ecs::Entity subject) {
				return Call.Listening(kind, subject);
			}

			const ScriptValue &Metadata() {
				if (Facts.Tag == ValueTag::Nil) Facts = EventMetadata(Call.World(), Event);
				return Facts;
			}

			void Fire(SignalKind kind, ecs::Entity subject, std::vector<VirtualDeviceArgument> arguments) {
				// A device destroyed by one handler has nothing left to tell the next
				// one, except that it was destroyed.
				const ecs::Entity alive =
					Event.After == VirtualDeviceStatus::Destroyed ? ecs::NULL_ENTITY : Event.Device;
				std::string failed = Call.DispatchDevice(kind, subject, arguments, alive);
				if (Error.empty()) Error = std::move(failed);
			}

			ScriptCall &Call;
			// A copy, because a handler may push the original out of the ring.
			const VirtualDeviceEvent Event;
			ScriptValue Facts;
			std::string Error;
		};

		// Turns one raw sample into a committed one, or into a counted failure.
		void
		ProcessSample(ScriptCall &call, PendingDeviceSample &sample, std::optional<CallbackRef> callback) {
			const uint64_t tick = TickOf(call);
			auto *registry = call.World().ResourceMutable<VirtualDeviceRegistry>();
			if (!registry->Admit(sample.Device, sample.Source, tick)) return;

			ScriptValue record;
			if (callback) {
				ENGINE_PROFILE_CAT("virtual device preprocess", core::ProfileCategory::Script);
				const std::array<ScriptValue, 2> arguments{std::move(sample.Raw), std::move(sample.Metadata)};
				std::string error;
				const bool answered = call.InvokeCallback(*callback, arguments, record, error, false);
				// The callback may have made the registry move, or ended the device.
				registry = call.World().ResourceMutable<VirtualDeviceRegistry>();
				if (!answered) {
					registry->Fail(sample.Device, VirtualDeviceRefusal::PreprocessFailed, error, tick);
					return;
				}
				if (record.Tag == ValueTag::Nil) {
					registry->Drop(sample.Device);
					return;
				}
			} else {
				record = std::move(sample.Raw);
			}

			std::vector<scene::VirtualDeviceInput> values;
			VirtualDeviceResult result = ReadDeviceRecord(record, values);
			if (result)
				result = registry->Commit(sample.Device, values, sample.Source, sample.Admission, tick);
			if (!result && result.Refusal != VirtualDeviceRefusal::Destroyed) {
				registry->Fail(sample.Device, result.Refusal, result.Detail, tick);
			}
		}
	}

	VirtualDeviceHost &ScriptCall::Devices() {
		Raise("virtual devices are not supported by this adapter");
	}

	RawSampleSize MeasureRawSample(const ScriptValue &value) {
		RawSampleSize size;
		size.Bytes = 1 + value.Text.size();
		if (value.Tag == ValueTag::Number || value.Tag == ValueTag::DateTime) size.Bytes += 8;
		if (value.Tag == ValueTag::Vector3 || value.Tag == ValueTag::Color3) size.Bytes += 12;
		if (value.Tag == ValueTag::CFrame) size.Bytes += 28;
		// The largest fixed datatype is a region of six floats, and a sequence is counted by its points.
		if (value.Data != nullptr) {
			size.Bytes += 24;
			if (const auto *numbers = value.As<core::NumberSequence>()) size.Bytes += sizeof(*numbers);
			if (const auto *colours = value.As<core::ColorSequence>()) size.Bytes += sizeof(*colours);
		}
		const auto under = [&](const ScriptValue &child, size_t key) {
			const RawSampleSize inner = MeasureRawSample(child);
			size.Bytes += inner.Bytes + key;
			size.Entries += inner.Entries + 1;
			size.Depth = std::max(size.Depth, inner.Depth + 1);
		};
		for (const ScriptValue &item : value.Items)
			under(item, 0);
		for (const auto &[key, entry] : value.Entries)
			under(entry, key.size());
		// An empty table is still a table.
		if ((value.Tag == ValueTag::Array || value.Tag == ValueTag::Map) && size.Depth == 0) size.Depth = 1;
		return size;
	}

	VirtualDeviceRefusal VirtualDeviceIngress::Push(
		VirtualDeviceRegistry &registry,
		const VirtualDevice &device,
		ScriptValue raw,
		ScriptValue metadata,
		scene::VirtualDeviceSource source
	) {
		const ecs::Entity handle = device.Handle;
		const uint64_t runtime = device.Owner.Runtime;
		const auto refuse = [&](VirtualDeviceRefusal refusal) {
			registry.Refuse(handle, refusal);
			return refusal;
		};
		const RawSampleSize data = MeasureRawSample(raw);
		const RawSampleSize about = MeasureRawSample(metadata);
		if (data.Depth > MAX_RAW_SAMPLE_DEPTH || about.Depth > MAX_RAW_SAMPLE_DEPTH) {
			return refuse(VirtualDeviceRefusal::TooDeep);
		}
		if (data.Entries + about.Entries > MAX_RAW_SAMPLE_ENTRIES) {
			return refuse(VirtualDeviceRefusal::TooManyEntries);
		}
		const size_t bytes = data.Bytes + about.Bytes;
		if (bytes > MAX_RAW_SAMPLE_BYTES) return refuse(VirtualDeviceRefusal::SampleTooLarge);

		size_t deviceCount = 0;
		size_t runtimeCount = 0;
		size_t runtimeBytes = 0;
		for (const PendingDeviceSample &waiting : this->Waiting) {
			if (waiting.Runtime != runtime) continue;
			runtimeCount++;
			runtimeBytes += waiting.Bytes;
			if (waiting.Device == handle) deviceCount++;
		}
		if (deviceCount >= MAX_PENDING_DEVICE_SAMPLES) return refuse(VirtualDeviceRefusal::QueueFull);
		if (runtimeCount >= MAX_PENDING_RUNTIME_SAMPLES)
			return refuse(VirtualDeviceRefusal::RuntimeQueueFull);
		if (runtimeBytes + bytes > MAX_PENDING_RUNTIME_BYTES) {
			return refuse(VirtualDeviceRefusal::RuntimeBytesFull);
		}

		PendingDeviceSample sample;
		sample.Device = handle;
		sample.Runtime = runtime;
		sample.Admission = Admit();
		sample.Bytes = bytes;
		sample.Raw = std::move(raw);
		sample.Metadata = std::move(metadata);
		sample.Source = std::move(source);
		Waiting.push_back(std::move(sample));
		return VirtualDeviceRefusal::None;
	}

	std::vector<PendingDeviceSample> VirtualDeviceIngress::Take(uint64_t runtime) {
		std::vector<PendingDeviceSample> taken;
		std::vector<PendingDeviceSample> kept;
		for (PendingDeviceSample &sample : Waiting)
			(sample.Runtime == runtime ? taken : kept).push_back(std::move(sample));
		Waiting = std::move(kept);
		return taken;
	}

	void VirtualDeviceIngress::Remember(uint64_t runtime, std::weak_ptr<const int> life) {
		for (const auto &[known, _] : Owners) {
			if (known == runtime) return;
		}
		Owners.emplace_back(runtime, std::move(life));
	}

	std::vector<uint64_t> VirtualDeviceIngress::TakeGone() {
		std::vector<uint64_t> gone;
		std::erase_if(Owners, [&](const auto &owner) {
			if (!owner.second.expired()) return false;
			gone.push_back(owner.first);
			return true;
		});
		return gone;
	}

	void VirtualDeviceIngress::Clear(ecs::Entity device) {
		std::erase_if(Waiting, [device](const PendingDeviceSample &sample) {
			return sample.Device == device;
		});
	}

	size_t VirtualDeviceIngress::Pending(ecs::Entity device) const {
		return static_cast<size_t>(std::count_if(
			Waiting.begin(), Waiting.end(), [device](const auto &sample) { return sample.Device == device; }
		));
	}

	size_t VirtualDeviceIngress::PendingBytes(ecs::Entity device) const {
		size_t bytes = 0;
		for (const PendingDeviceSample &sample : Waiting) {
			if (sample.Device == device) bytes += sample.Bytes;
		}
		return bytes;
	}

	std::optional<CallbackRef> VirtualDeviceHost::CallbackOf(ecs::Entity device) const {
		for (const auto &[subject, callback] : Callbacks) {
			if (subject == device) return callback;
		}
		return std::nullopt;
	}

	void VirtualDeviceHost::SetCallback(ecs::Entity device, std::optional<CallbackRef> callback) {
		const auto found = std::find_if(Callbacks.begin(), Callbacks.end(), [&](const auto &entry) {
			return entry.first == device;
		});
		if (found != Callbacks.end()) {
			Released.push_back(found->second);
			Callbacks.erase(found);
		}
		if (callback) Callbacks.emplace_back(device, *callback);
	}

	void VirtualDeviceHost::DropCallback(CallbackRef callback) {
		std::erase_if(Callbacks, [callback](const auto &entry) { return entry.second == callback; });
		std::erase(Released, callback);
	}

	std::vector<CallbackRef> VirtualDeviceHost::TakeReleased() {
		if (Pumping) return {};
		return std::exchange(Released, {});
	}

	void VirtualDeviceHost::Discard(ecs::Entity device) {
		if (Pumping && !Discarded(device)) Dropped.push_back(device);
	}

	bool VirtualDeviceHost::Discarded(ecs::Entity device) const {
		return std::find(Dropped.begin(), Dropped.end(), device) != Dropped.end();
	}

	void VirtualDeviceHost::BeginPump() {
		Pumping = true;
		Dropped.clear();
	}

	void VirtualDeviceHost::EndPump() {
		Pumping = false;
		Dropped.clear();
	}

	bool ReadDeviceSource(const ScriptValue &metadata, scene::VirtualDeviceSource &out, std::string &reason) {
		if (!IsRecord(metadata)) {
			reason = "the source of a sample is a table";
			return false;
		}
		if (const ScriptValue *sequence = EntryOf(metadata, "SourceSequence")) {
			if (sequence->Tag != ValueTag::Number || !(sequence->Number >= 0.0) ||
				sequence->Number > LARGEST_WHOLE || std::floor(sequence->Number) != sequence->Number) {
				reason = "SourceSequence is a whole number from 0";
				return false;
			}
			out.Sequence = static_cast<uint64_t>(sequence->Number);
		}
		if (const ScriptValue *timestamp = EntryOf(metadata, "SourceTimestamp")) {
			if (timestamp->Tag != ValueTag::Number || !std::isfinite(timestamp->Number)) {
				reason = "SourceTimestamp is a number of seconds";
				return false;
			}
			out.Timestamp = timestamp->Number;
		}
		if (const ScriptValue *session = EntryOf(metadata, "SourceSession")) {
			if (session->Tag != ValueTag::String || !scene::ValidVirtualDeviceName(session->Text)) {
				reason = "SourceSession is a name of 1 to 64 bytes";
				return false;
			}
			out.Session = session->Text;
		}
		return true;
	}

	VirtualDeviceResult
	ReadDeviceRecord(const ScriptValue &record, std::vector<scene::VirtualDeviceInput> &out) {
		if (!IsRecord(record)) {
			return {VirtualDeviceRefusal::WrongType, "a sample is a table of values by field name"};
		}
		out.clear();
		out.reserve(std::min(record.Entries.size(), scene::MAX_VIRTUAL_DEVICE_VALUES + 1));
		for (const auto &[name, value] : record.Entries) {
			// A field that is nil is a field that was left out.
			if (value.Tag == ValueTag::Nil) continue;
			scene::VirtualDeviceInput input{name, false};
			if (!ReadTyped(value, input.Value)) {
				return {
					VirtualDeviceRefusal::WrongType,
					Named(name) + " is not a boolean, a number, a vector or a pose"
				};
			}
			out.push_back(std::move(input));
			// More than the most a schema holds, so one of these names is unknown.
			if (out.size() > scene::MAX_VIRTUAL_DEVICE_VALUES) break;
		}
		return {};
	}

	VirtualDeviceRefusal QueueDeviceSample(
		ecs::Store &store,
		ecs::Entity device,
		ScriptValue raw,
		ScriptValue metadata,
		scene::VirtualDeviceSource source
	) {
		auto *registry = store.ResourceMutable<VirtualDeviceRegistry>();
		const VirtualDevice *live = registry == nullptr ? nullptr : registry->Find(device);
		if (live == nullptr) return VirtualDeviceRefusal::Destroyed;
		if (!live->Options.ServerLocal && !Focused(store)) {
			registry->Refuse(device, VirtualDeviceRefusal::NotFocused);
			return VirtualDeviceRefusal::NotFocused;
		}
		return EnsureIngress(store).Push(
			*registry, *live, std::move(raw), std::move(metadata), std::move(source)
		);
	}

	void VirtualDeviceHost::Start(ecs::Store &store) {
		ReapVirtualDevices(store);
		const auto *registry = store.Resource<VirtualDeviceRegistry>();
		Cursor = registry == nullptr ? 0 : registry->LastEvent();
	}

	std::string PumpVirtualDevices(ScriptCall &call) {
		ecs::Store &store = call.World();
		VirtualDeviceHost &host = call.Devices();
		auto *registry = store.ResourceMutable<VirtualDeviceRegistry>();
		if (registry == nullptr) return {};

		ENGINE_PROFILE_CAT("virtual devices", core::ProfileCategory::Script);
		ReapVirtualDevices(store);
		const uint64_t runtime = call.RuntimeIdentity();
		const uint64_t tick = TickOf(call);

		// A script that was destroyed takes its devices with it.
		std::vector<ecs::Entity> orphans;
		std::vector<ecs::Entity> mine;
		for (const VirtualDevice &device : registry->Devices()) {
			if (device.Owner.Runtime != runtime) continue;
			const ecs::Entity script = device.Owner.Script;
			if (script != ecs::NULL_ENTITY && !store.Alive(script))
				orphans.push_back(script);
			else
				mine.push_back(device.Handle);
		}
		for (const ecs::Entity script : orphans)
			StopVirtualDevices(call, script);

		if (!Focused(store)) {
			for (const ecs::Entity device : mine) {
				const VirtualDevice *live = registry->Find(device);
				if (live->Options.ServerLocal) continue;
				EnsureIngress(store).Clear(device);
				if (live->Status == VirtualDeviceStatus::Connected ||
					live->Status == VirtualDeviceStatus::Stale) {
					registry->Cancel(device, VirtualDeviceStatus::Disconnected, "FocusLost", tick);
				}
			}
		}

		std::string firstError;
		size_t delivered = 0;
		const auto deliver = [&] {
			while (delivered < MAX_DEVICE_DELIVERIES) {
				registry = store.ResourceMutable<VirtualDeviceRegistry>();
				const VirtualDeviceEvent *event = registry->Next(host.Cursor, host.Missed);
				if (event == nullptr) break;
				host.Cursor = event->Index;
				// A device that ended since has only its end left to tell.
				if (event->After != VirtualDeviceStatus::Destroyed &&
					registry->Find(event->Device) == nullptr) {
					continue;
				}
				delivered++;
				ENGINE_PROFILE_CAT("virtual device delivery", core::ProfileCategory::Script);
				std::string failed = Delivery(call, *event).Run();
				if (firstError.empty()) firstError = std::move(failed);
			}
		};
		// First what other runtimes and earlier calls left, so that order is kept.
		host.BeginPump();
		deliver();

		std::vector<PendingDeviceSample> batch;
		if (auto *ingress = store.ResourceMutable<VirtualDeviceIngress>();
			ingress != nullptr && ingress->Size() > 0) {
			batch = ingress->Take(runtime);
		}
		// Every callback is fixed before the first sample runs, so a handler that
		// replaces one changes the next pump and not this one.
		std::vector<std::optional<CallbackRef>> callbacks;
		callbacks.reserve(batch.size());
		for (const PendingDeviceSample &sample : batch)
			callbacks.push_back(host.CallbackOf(sample.Device));
		for (size_t index = 0; index < batch.size(); index++) {
			// Ended or disconnected by a handler of this pump: what was waiting is discarded.
			const ecs::Entity device = batch[index].Device;
			if (registry->Find(device) == nullptr || host.Discarded(device)) continue;
			ProcessSample(call, batch[index], callbacks[index]);
			deliver();
			registry = store.ResourceMutable<VirtualDeviceRegistry>();
		}
		registry->Expire(runtime, tick);
		deliver();
		host.EndPump();
		ReleaseReplaced(call);
		return firstError;
	}

	void StopVirtualDevices(ScriptCall &call, ecs::Entity script) {
		auto *registry = call.World().ResourceMutable<VirtualDeviceRegistry>();
		if (registry == nullptr || script == ecs::NULL_ENTITY) return;
		std::vector<ecs::Entity> ended;
		registry->ReleaseScript(call.World(), {call.RuntimeIdentity(), script}, TickOf(call), ended);
		if (ended.empty()) return;
		VirtualDeviceIngress &ingress = EnsureIngress(call.World());
		for (const ecs::Entity device : ended) {
			ingress.Clear(device);
			call.Devices().SetCallback(device, std::nullopt);
		}
		ReleaseReplaced(call);
	}

	void ReapVirtualDevices(ecs::Store &store) {
		auto *ingress = store.ResourceMutable<VirtualDeviceIngress>();
		if (ingress == nullptr) return;
		for (const uint64_t runtime : ingress->TakeGone()) {
			(void)ingress->Take(runtime);
			scene::EnsureVirtualDevices(store).ReleaseRuntime(store, runtime, store.Time().Tick);
		}
	}

	std::span<const ServiceMethod> VirtualDeviceHandleMethods(VirtualDeviceHandle::Kind kind) {
		if (kind == VirtualDeviceHandle::Kind::Definition) return DEFINITION_METHODS;
		return DEVICE_METHODS;
	}

	std::span<const ServiceProperty> VirtualDeviceHandleProperties(VirtualDeviceHandle::Kind kind) {
		if (kind == VirtualDeviceHandle::Kind::Definition) return DEFINITION_PROPERTIES;
		return DEVICE_PROPERTIES;
	}

	std::span<const SignalKind> VirtualDeviceSignals() {
		return DEVICE_SIGNALS;
	}

	bool AnswersAtOnce(SignalKind kind) {
		return kind == SignalKind::VirtualDeviceConnected || kind == SignalKind::VirtualDeviceDisconnected ||
			   std::find(DEVICE_SIGNALS.begin(), DEVICE_SIGNALS.end(), kind) != DEVICE_SIGNALS.end();
	}

	void RegisterVirtualDeviceComponents() {
		ecs::Components::Register<VirtualDeviceIngress>(
			"script.VirtualDeviceIngress",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<VirtualDeviceIngress *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = {};
			}
		);
	}

	const ServiceSurface &VirtualDeviceServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "VirtualDeviceService";
			surface.Methods = SERVICE_METHODS;
			surface.Signals = SERVICE_SIGNALS;
			return surface;
		}();
		return SURFACE;
	}
}
