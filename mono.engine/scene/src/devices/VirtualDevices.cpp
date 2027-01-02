#include <engine/ecs/Store.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace engine::scene {
	namespace {
		// Producer runs remembered after they ended, so that their late packets stay out.
		constexpr size_t MAX_ENDED_SESSIONS = 8;
		// Names kept for handlers that hear about a device after it has gone.
		constexpr size_t MAX_RETIRED = 64;
		// How far from one a squared quaternion length may be.
		constexpr double UNIT_TOLERANCE = 0.01;

		constexpr std::array<std::string_view, static_cast<size_t>(VirtualDeviceValueType::Count)> TYPES{
			"Boolean", "Scalar", "Vector2", "Vector3", "Pose"
		};
		constexpr std::array<std::string_view, static_cast<size_t>(VirtualDeviceMultiplicity::Count)>
			MULTIPLICITIES{"Singleton", "Multiple"};
		constexpr std::array<std::string_view, static_cast<size_t>(VirtualDeviceStatus::Count)> STATUSES{
			"Created", "Connected", "Stale", "Disconnected", "Destroyed"
		};
		constexpr std::array<std::string_view, static_cast<size_t>(VirtualDeviceRefusal::Count)> REFUSALS{
			"None",			  "AlreadyExists",	  "NotFound",		   "NotOwner",		   "InUse",
			"InvalidName",	  "InvalidSchema",	  "InvalidOptions",	   "DefinitionLimit",  "DeviceLimit",
			"NotFocused",	  "Destroyed",		  "DuplicateSequence", "OldSession",	   "UnknownField",
			"MissingField",	  "WrongType",		  "NotFinite",		   "InvalidTransform", "OutOfRange",
			"QueueFull",	  "RuntimeQueueFull", "SampleTooLarge",	   "RuntimeBytesFull", "TooDeep",
			"TooManyEntries", "UnsupportedValue", "PreprocessFailed",  "Replaying",
		};

		template <class Enum, size_t Size>
		std::string_view NameOf(const std::array<std::string_view, Size> &names, Enum value) {
			const auto index = static_cast<size_t>(value);
			return index < Size ? names[index] : std::string_view("Unknown");
		}

		VirtualDeviceResult Refused(VirtualDeviceRefusal refusal, std::string detail) {
			return {refusal, std::move(detail)};
		}

		std::string Quoted(std::string_view name) {
			std::string text = "'";
			text += name;
			text += '\'';
			return text;
		}

		// The numbers of a value a range or a scale applies to, and how many there are.
		size_t ComponentsOf(const VirtualDeviceValue &value, std::array<double, 3> &out) {
			switch (TypeOf(value)) {
			case VirtualDeviceValueType::Scalar:
				out[0] = std::get<double>(value);
				return 1;
			case VirtualDeviceValueType::Vector2: {
				const auto &vector = std::get<core::Vector2>(value);
				out[0] = vector.X;
				out[1] = vector.Y;
				return 2;
			}
			case VirtualDeviceValueType::Vector3: {
				const auto &vector = std::get<core::Vector3>(value);
				out[0] = vector.X;
				out[1] = vector.Y;
				out[2] = vector.Z;
				return 3;
			}
			case VirtualDeviceValueType::Boolean:
			case VirtualDeviceValueType::Pose:
			case VirtualDeviceValueType::Count:
				break;
			}
			return 0;
		}

		void SetComponents(VirtualDeviceValue &value, const std::array<double, 3> &numbers) {
			if (auto *scalar = std::get_if<double>(&value)) {
				*scalar = numbers[0];
			} else if (auto *two = std::get_if<core::Vector2>(&value)) {
				*two = {static_cast<float>(numbers[0]), static_cast<float>(numbers[1])};
			} else if (auto *three = std::get_if<core::Vector3>(&value)) {
				*three = {
					static_cast<float>(numbers[0]),
					static_cast<float>(numbers[1]),
					static_cast<float>(numbers[2])
				};
			}
		}

		bool Finite(const core::Vector3 &vector) {
			return std::isfinite(vector.X) && std::isfinite(vector.Y) && std::isfinite(vector.Z);
		}

		// Whether a transform is finite and its orientation has unit length.
		VirtualDeviceRefusal CheckFrame(const core::CFrame &frame) {
			const std::array<double, 4> turn{
				frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW
			};
			double squared = 0.0;
			for (const double part : turn) {
				if (!std::isfinite(part)) return VirtualDeviceRefusal::NotFinite;
				squared += part * part;
			}
			if (!Finite(frame.Position)) return VirtualDeviceRefusal::NotFinite;
			return std::abs(squared - 1.0) <= UNIT_TOLERANCE ? VirtualDeviceRefusal::None
															 : VirtualDeviceRefusal::InvalidTransform;
		}

		// Finite, a real transform, and inside the declared range.
		VirtualDeviceRefusal CheckValue(const VirtualDeviceField &field, const VirtualDeviceValue &value) {
			if (const auto *pose = std::get_if<VirtualPose>(&value)) return CheckFrame(pose->Frame);

			std::array<double, 3> numbers{};
			const size_t count = ComponentsOf(value, numbers);
			for (size_t index = 0; index < count; index++) {
				if (!std::isfinite(numbers[index])) return VirtualDeviceRefusal::NotFinite;
				if (field.Minimum && numbers[index] < *field.Minimum) return VirtualDeviceRefusal::OutOfRange;
				if (field.Maximum && numbers[index] > *field.Maximum) return VirtualDeviceRefusal::OutOfRange;
			}
			return VirtualDeviceRefusal::None;
		}

		VirtualDeviceResult Explain(VirtualDeviceRefusal refusal, const VirtualDeviceField &field) {
			if (refusal == VirtualDeviceRefusal::None) return {};
			const char *why = " has a value that is not a finite number";
			if (refusal == VirtualDeviceRefusal::OutOfRange) why = " is outside its declared range";
			if (refusal == VirtualDeviceRefusal::InvalidTransform)
				why = " has an orientation of no unit length";
			return Refused(refusal, Quoted(field.Name) + why);
		}

		// Scale, then offset, then dead zone, then the change of space.
		void Correct(const VirtualDeviceFieldProfile &profile, VirtualDeviceValue &value) {
			if (auto *pose = std::get_if<VirtualPose>(&value)) {
				pose->Frame.Position = pose->Frame.Position * profile.Scale + profile.Offset;
				if (profile.Transform) pose->Frame = *profile.Transform * pose->Frame;
				return;
			}

			std::array<double, 3> numbers{};
			const size_t count = ComponentsOf(value, numbers);
			if (count == 0) return;
			const std::array<double, 3> scale{profile.Scale.X, profile.Scale.Y, profile.Scale.Z};
			const std::array<double, 3> offset{profile.Offset.X, profile.Offset.Y, profile.Offset.Z};
			double squared = 0.0;
			for (size_t index = 0; index < count; index++) {
				numbers[index] = numbers[index] * scale[index] + offset[index];
				squared += numbers[index] * numbers[index];
			}
			if (profile.Deadzone > 0.0 && squared <= profile.Deadzone * profile.Deadzone) numbers = {};
			SetComponents(value, numbers);
			if (auto *vector = std::get_if<core::Vector3>(&value); vector && profile.Transform) {
				*vector = profile.Transform->PointToWorldSpace(*vector);
			}
		}

		std::vector<VirtualDeviceValue> NeutralValues(const VirtualDeviceSchema &schema) {
			std::vector<VirtualDeviceValue> values;
			values.reserve(schema.Fields.size());
			for (const VirtualDeviceField &field : schema.Fields) {
				values.push_back(field.Default);
				if (auto *pose = std::get_if<VirtualPose>(&values.back())) {
					pose->PositionValid = false;
					pose->OrientationValid = false;
				}
			}
			return values;
		}

		VirtualDeviceResult
		CheckProfile(const VirtualDeviceSchema &schema, const VirtualDeviceProfile &profile) {
			const auto bad = [](std::string detail) {
				return Refused(VirtualDeviceRefusal::InvalidOptions, std::move(detail));
			};
			if (profile.Name.empty() && profile.Fields.empty()) return {};
			if (!ValidVirtualDeviceName(profile.Name)) {
				return Refused(VirtualDeviceRefusal::InvalidName, "a profile needs a name of 1 to 64 bytes");
			}
			std::vector<bool> seen(schema.Fields.size(), false);
			for (const VirtualDeviceFieldProfile &entry : profile.Fields) {
				const size_t index = schema.IndexOf(entry.Field);
				if (index == schema.Fields.size()) {
					return Refused(
						VirtualDeviceRefusal::UnknownField, "the profile names " + Quoted(entry.Field)
					);
				}
				if (seen[index]) return bad("the profile corrects " + Quoted(entry.Field) + " twice");
				seen[index] = true;

				const VirtualDeviceValueType type = schema.Fields[index].Type;
				const bool finite = Finite(entry.Scale) && Finite(entry.Offset) &&
									std::isfinite(entry.Deadzone) && std::isfinite(entry.Press) &&
									std::isfinite(entry.Release);
				if (!finite || entry.Deadzone < 0.0) {
					return bad("the profile of " + Quoted(entry.Field) + " has a number it cannot use");
				}
				if (entry.Transform) {
					if (type != VirtualDeviceValueType::Vector3 && type != VirtualDeviceValueType::Pose) {
						return bad("only a Vector3 or a Pose takes a Transform, not " + Quoted(entry.Field));
					}
					if (CheckFrame(*entry.Transform) != VirtualDeviceRefusal::None) {
						return bad("the Transform of " + Quoted(entry.Field) + " is not a transform");
					}
				}
				if (type != VirtualDeviceValueType::Boolean &&
					(!entry.From.empty() || entry.DebounceTicks != 0)) {
					return bad("only a Boolean takes From or DebounceTicks, not " + Quoted(entry.Field));
				}
				if (entry.From.empty()) continue;
				const size_t from = schema.IndexOf(entry.From);
				if (from == schema.Fields.size() ||
					schema.Fields[from].Type != VirtualDeviceValueType::Scalar) {
					return bad(Quoted(entry.Field) + " needs From to name a Scalar field");
				}
				if (entry.Release > entry.Press) {
					return bad(Quoted(entry.Field) + " has a Release above its Press");
				}
			}
			return {};
		}

		const VirtualDeviceFieldProfile *
		ProfileOf(const VirtualDeviceProfile &profile, std::string_view field) {
			for (const VirtualDeviceFieldProfile &entry : profile.Fields) {
				if (entry.Field == field) return &entry;
			}
			return nullptr;
		}
	}

	std::string_view Describe(VirtualDeviceValueType type) {
		return NameOf(TYPES, type);
	}

	std::string_view Describe(VirtualDeviceMultiplicity multiplicity) {
		return NameOf(MULTIPLICITIES, multiplicity);
	}

	std::string_view Describe(VirtualDeviceStatus status) {
		return NameOf(STATUSES, status);
	}

	std::string_view Describe(VirtualDeviceRefusal refusal) {
		return NameOf(REFUSALS, refusal);
	}

	bool VirtualPose::operator==(const VirtualPose &other) const {
		return PositionValid == other.PositionValid && OrientationValid == other.OrientationValid &&
			   Frame.Position == other.Frame.Position && Frame.QuaternionX == other.Frame.QuaternionX &&
			   Frame.QuaternionY == other.Frame.QuaternionY && Frame.QuaternionZ == other.Frame.QuaternionZ &&
			   Frame.QuaternionW == other.Frame.QuaternionW;
	}

	VirtualDeviceValue EmptyVirtualDeviceValue(VirtualDeviceValueType type) {
		switch (type) {
		case VirtualDeviceValueType::Scalar:
			return 0.0;
		case VirtualDeviceValueType::Vector2:
			return core::Vector2{};
		case VirtualDeviceValueType::Vector3:
			return core::Vector3{};
		case VirtualDeviceValueType::Pose:
			return VirtualPose{};
		case VirtualDeviceValueType::Boolean:
		case VirtualDeviceValueType::Count:
			break;
		}
		return false;
	}

	size_t VirtualDeviceSchema::IndexOf(std::string_view name) const {
		const auto found =
			std::lower_bound(Fields.begin(), Fields.end(), name, [](const auto &field, std::string_view key) {
				return std::string_view(field.Name) < key;
			});
		return found != Fields.end() && found->Name == name ? static_cast<size_t>(found - Fields.begin())
															: Fields.size();
	}

	bool ValidVirtualDeviceName(std::string_view name) {
		if (name.empty() || name.size() > MAX_VIRTUAL_DEVICE_NAME_BYTES) return false;
		for (size_t index = 0; index < name.size();) {
			const auto first = static_cast<uint8_t>(name[index]);
			if (first < 0x80) {
				if (first < 0x20 || first == 0x7F || first == '/') return false;
				index++;
				continue;
			}
			// The shortest code point each length may carry, which refuses overlong forms.
			const size_t length = first >= 0xF0 ? 4u : first >= 0xE0 ? 3u : 2u;
			constexpr std::array<uint32_t, 5> SHORTEST{0, 0, 0x80, 0x800, 0x10000};
			if (first < 0xC2 || first > 0xF4 || index + length > name.size()) return false;
			uint32_t point = first & (0x7Fu >> length);
			for (size_t part = 1; part < length; part++) {
				const auto next = static_cast<uint8_t>(name[index + part]);
				if ((next & 0xC0u) != 0x80u) return false;
				point = (point << 6) | (next & 0x3Fu);
			}
			const bool surrogate = point >= 0xD800 && point <= 0xDFFF;
			const bool control = point < 0xA0;
			if (point < SHORTEST[length] || point > 0x10FFFF || surrogate || control) return false;
			index += length;
		}
		return true;
	}

	VirtualDeviceResult PrepareVirtualDeviceSchema(VirtualDeviceSchema &schema) {
		const auto bad = [](std::string detail) {
			return Refused(VirtualDeviceRefusal::InvalidSchema, std::move(detail));
		};
		if (schema.Fields.empty() || schema.Fields.size() > MAX_VIRTUAL_DEVICE_VALUES) {
			return bad("a schema declares 1 to 32 values, not " + std::to_string(schema.Fields.size()));
		}
		if (schema.Revision == 0) return bad("a schema revision starts at 1");
		std::sort(schema.Fields.begin(), schema.Fields.end(), [](const auto &left, const auto &right) {
			return left.Name < right.Name;
		});
		for (size_t index = 0; index < schema.Fields.size(); index++) {
			const VirtualDeviceField &field = schema.Fields[index];
			if (!ValidVirtualDeviceName(field.Name)) {
				return Refused(VirtualDeviceRefusal::InvalidName, "a field needs a name of 1 to 64 bytes");
			}
			if (index > 0 && schema.Fields[index - 1].Name == field.Name) {
				return bad(Quoted(field.Name) + " is declared twice");
			}
			if (field.Type >= VirtualDeviceValueType::Count || TypeOf(field.Default) != field.Type) {
				return bad("the default of " + Quoted(field.Name) + " is not of its type");
			}
			const bool ranged = field.Minimum || field.Maximum;
			if (ranged && (field.Type == VirtualDeviceValueType::Boolean ||
						   field.Type == VirtualDeviceValueType::Pose)) {
				return bad(Quoted(field.Name) + " cannot have a range");
			}
			if ((field.Minimum && !std::isfinite(*field.Minimum)) ||
				(field.Maximum && !std::isfinite(*field.Maximum)) ||
				(field.Minimum && field.Maximum && *field.Minimum > *field.Maximum)) {
				return bad("the range of " + Quoted(field.Name) + " is not a range");
			}
			if (field.Units.size() > MAX_VIRTUAL_DEVICE_NAME_BYTES ||
				field.Space.size() > MAX_VIRTUAL_DEVICE_NAME_BYTES) {
				return bad("the units or the space of " + Quoted(field.Name) + " are over 64 bytes");
			}
			if (const VirtualDeviceResult range = Explain(CheckValue(field, field.Default), field); !range) {
				return bad("the default: " + range.Detail);
			}
		}
		return {};
	}

	VirtualDevice *VirtualDeviceRegistry::Edit(ecs::Entity device) {
		for (VirtualDevice &live : Live) {
			if (live.Handle == device) return &live;
		}
		return nullptr;
	}

	const VirtualDevice *VirtualDeviceRegistry::Find(ecs::Entity device) const {
		for (const VirtualDevice &live : Live) {
			if (live.Handle == device) return &live;
		}
		return nullptr;
	}

	const VirtualDevice *VirtualDeviceRegistry::Find(
		std::string_view definition, std::string_view name, uint32_t localPlayer, bool serverLocal
	) const {
		for (const VirtualDevice &live : Live) {
			if (live.DefinitionName == definition && live.Options.LocalPlayer == localPlayer &&
				live.Options.ServerLocal == serverLocal && live.Options.Name == name) {
				return &live;
			}
		}
		return nullptr;
	}

	const VirtualDeviceDefinition *VirtualDeviceRegistry::FindDefinition(uint64_t serial) const {
		for (const VirtualDeviceDefinition &definition : Defined) {
			if (definition.Serial == serial) return &definition;
		}
		return nullptr;
	}

	const VirtualDeviceDefinition *VirtualDeviceRegistry::FindDefinition(std::string_view name) const {
		for (const VirtualDeviceDefinition &definition : Defined) {
			if (definition.Name == name) return &definition;
		}
		return nullptr;
	}

	const RetiredVirtualDevice *VirtualDeviceRegistry::FindRetired(ecs::Entity device) const {
		for (const RetiredVirtualDevice &gone : Retired) {
			if (gone.Handle == device) return &gone;
		}
		return nullptr;
	}

	const VirtualDeviceEvent *VirtualDeviceRegistry::Next(uint64_t cursor, uint64_t &missed) const {
		if (Events.empty() || cursor >= EventCount) return nullptr;
		const uint64_t oldest = Events.front().Index;
		if (cursor + 1 < oldest) {
			missed += oldest - cursor - 1;
			return &Events.front();
		}
		return &Events[static_cast<size_t>(cursor + 1 - oldest)];
	}

	void VirtualDeviceRegistry::Publish(VirtualDeviceEvent event) {
		event.Index = ++EventCount;
		Events.push_back(std::move(event));
		if (Events.size() > MAX_VIRTUAL_DEVICE_EVENTS) Events.pop_front();
	}

	VirtualDeviceResult VirtualDeviceRegistry::Define(
		std::string_view name,
		VirtualDeviceMultiplicity multiplicity,
		VirtualDeviceSchema schema,
		const VirtualDeviceOwner &owner,
		bool serverLocal,
		uint64_t &out
	) {
		if (!ValidVirtualDeviceName(name)) {
			return Refused(
				VirtualDeviceRefusal::InvalidName,
				"a definition needs a name of 1 to 64 bytes with no '/' and no control character"
			);
		}
		if (multiplicity >= VirtualDeviceMultiplicity::Count) {
			return Refused(VirtualDeviceRefusal::InvalidSchema, "a definition is Singleton or Multiple");
		}
		if (VirtualDeviceResult prepared = PrepareVirtualDeviceSchema(schema); !prepared) return prepared;

		const auto found = std::find_if(Defined.begin(), Defined.end(), [&](const auto &definition) {
			return definition.Name == name;
		});
		if (found == Defined.end()) {
			if (Defined.size() >= MAX_VIRTUAL_DEVICE_DEFINITIONS) {
				return Refused(VirtualDeviceRefusal::DefinitionLimit, "a world holds 32 device definitions");
			}
			VirtualDeviceDefinition definition;
			definition.Serial = NextSerial++;
			definition.Name = name;
			definition.Multiplicity = multiplicity;
			definition.Schema = std::make_shared<const VirtualDeviceSchema>(std::move(schema));
			definition.Owner = owner;
			definition.Users = {owner};
			definition.ServerLocal = serverLocal;
			out = definition.Serial;
			const auto place = std::lower_bound(
				Defined.begin(), Defined.end(), name, [](const auto &left, std::string_view key) {
					return std::string_view(left.Name) < key;
				}
			);
			Defined.insert(place, std::move(definition));
			return {};
		}

		if (found->ServerLocal != serverLocal) {
			return Refused(
				VirtualDeviceRefusal::AlreadyExists,
				Quoted(name) + " is defined on the other side of this world"
			);
		}
		const bool same = found->Multiplicity == multiplicity && found->Schema->Fields == schema.Fields;
		if (!same || schema.Revision > found->Schema->Revision) {
			if (schema.Revision <= found->Schema->Revision) {
				return Refused(
					VirtualDeviceRefusal::AlreadyExists,
					Quoted(name) +
						" is already defined with another schema. A new schema needs a higher Revision"
				);
			}
			if (found->Owner != owner) {
				return Refused(
					VirtualDeviceRefusal::NotOwner,
					"only the script that defined " + Quoted(name) + " may replace it"
				);
			}
			for (const VirtualDevice &live : Live) {
				if (live.Definition == found->Serial) {
					return Refused(
						VirtualDeviceRefusal::InUse, Quoted(name) + " has live devices. Destroy them first"
					);
				}
			}
			found->Multiplicity = multiplicity;
			found->Schema = std::make_shared<const VirtualDeviceSchema>(std::move(schema));
		}
		if (std::find(found->Users.begin(), found->Users.end(), owner) == found->Users.end()) {
			found->Users.push_back(owner);
		}
		out = found->Serial;
		return {};
	}

	VirtualDeviceResult VirtualDeviceRegistry::Undefine(uint64_t serial, const VirtualDeviceOwner &owner) {
		const auto found = std::find_if(Defined.begin(), Defined.end(), [&](const auto &definition) {
			return definition.Serial == serial;
		});
		if (found == Defined.end()) return Refused(VirtualDeviceRefusal::NotFound, "the definition has gone");
		if (found->Owner != owner) {
			return Refused(
				VirtualDeviceRefusal::NotOwner,
				"only the script that defined " + Quoted(found->Name) + " may destroy it"
			);
		}
		for (const VirtualDevice &live : Live) {
			if (live.Definition == serial) {
				return Refused(
					VirtualDeviceRefusal::InUse, Quoted(found->Name) + " has live devices. Destroy them first"
				);
			}
		}
		Defined.erase(found);
		return {};
	}

	VirtualDeviceResult VirtualDeviceRegistry::CreateDevice(
		ecs::Store &store,
		uint64_t definition,
		VirtualDeviceOptions options,
		const VirtualDeviceOwner &owner,
		uint64_t tick,
		ecs::Entity &out
	) {
		const VirtualDeviceDefinition *of = FindDefinition(definition);
		if (of == nullptr) return Refused(VirtualDeviceRefusal::NotFound, "the definition has gone");
		const bool singleton = of->Multiplicity == VirtualDeviceMultiplicity::Singleton;
		if (options.Name.empty()) {
			if (!singleton) {
				return Refused(
					VirtualDeviceRefusal::InvalidName,
					Quoted(of->Name) + " takes several devices, so each needs a name"
				);
			}
			options.Name = of->Name;
		}
		if (!ValidVirtualDeviceName(options.Name)) {
			return Refused(
				VirtualDeviceRefusal::InvalidName,
				"a device needs a name of 1 to 64 bytes with no '/' and no control character"
			);
		}
		if (!options.ExternalSource.empty() && !ValidVirtualDeviceName(options.ExternalSource)) {
			return Refused(VirtualDeviceRefusal::InvalidName, "ExternalSource is not a name");
		}
		if (options.LocalPlayer == 0 || options.LocalPlayer > MAX_VIRTUAL_DEVICE_PLAYERS) {
			return Refused(VirtualDeviceRefusal::InvalidOptions, "LocalPlayer is a slot from 1 to 8");
		}
		if (options.StaleAfterTicks == 0 || options.StaleAfterTicks > MAX_VIRTUAL_DEVICE_STALE_TICKS) {
			return Refused(VirtualDeviceRefusal::InvalidOptions, "StaleAfterTicks is from 1 to 36000");
		}
		options.ServerLocal = of->ServerLocal;
		if (VirtualDeviceResult profile = CheckProfile(*of->Schema, options.Profile); !profile)
			return profile;
		for (const VirtualDevice &live : Live) {
			// Which of two would get a sample would depend on the order they were made in.
			if (!options.ExternalSource.empty() && live.Options.ExternalSource == options.ExternalSource)
				return Refused(
					VirtualDeviceRefusal::AlreadyExists,
					Quoted(live.Options.Name) + " already takes the source " + Quoted(options.ExternalSource)
				);
			if (live.Definition == definition && live.Options.LocalPlayer == options.LocalPlayer &&
				(singleton || live.Options.Name == options.Name)) {
				return Refused(
					VirtualDeviceRefusal::AlreadyExists,
					Quoted(of->Name) + " already has the device " + Quoted(live.Options.Name) +
						" for this local player. Use GetDevice"
				);
			}
		}
		if (Live.size() >= MAX_VIRTUAL_DEVICES) {
			return Refused(VirtualDeviceRefusal::DeviceLimit, "a world holds 32 virtual devices");
		}

		VirtualDevice device;
		device.Handle = store.CreatePredicted();
		if (device.Handle == ecs::NULL_ENTITY) {
			return Refused(VirtualDeviceRefusal::DeviceLimit, "the world has no more local handles");
		}
		device.Definition = definition;
		device.DefinitionName = of->Name;
		device.Options = std::move(options);
		device.Owner = owner;
		device.Schema = of->Schema;
		device.StatusTick = tick;
		device.ChangeTicks.resize(of->Schema->Fields.size(), 0);
		device.Observed.resize(of->Schema->Fields.size());
		Neutralise(device, tick);
		out = device.Handle;
		Live.push_back(std::move(device));
		return {};
	}

	VirtualDeviceResult VirtualDeviceRegistry::SetProfile(
		ecs::Entity device, VirtualDeviceProfile profile, const VirtualDeviceOwner &owner
	) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return Refused(VirtualDeviceRefusal::Destroyed, "the device has gone");
		if (live->Owner != owner) {
			return Refused(VirtualDeviceRefusal::NotOwner, "only the device's creator may set its profile");
		}
		if (VirtualDeviceResult checked = CheckProfile(*live->Schema, profile); !checked) return checked;
		live->Options.Profile = std::move(profile);
		return {};
	}

	void VirtualDeviceRegistry::Neutralise(VirtualDevice &device, uint64_t tick) {
		VirtualDeviceSample neutral;
		neutral.Values = NeutralValues(*device.Schema);
		neutral.Sequence = device.Sequence;
		neutral.Tick = tick;
		neutral.SessionGeneration = device.SessionGeneration;
		neutral.SchemaRevision = device.Schema->Revision;
		neutral.Source.Session = device.Session;
		neutral.Cancelled = true;
		device.Current = std::make_shared<const VirtualDeviceSample>(std::move(neutral));
		std::fill(device.ChangeTicks.begin(), device.ChangeTicks.end(), 0);
	}

	VirtualDeviceResult
	VirtualDeviceRegistry::Admit(ecs::Entity device, const VirtualDeviceSource &source, uint64_t tick) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return Refused(VirtualDeviceRefusal::Destroyed, "the device has gone");

		if (!source.Session.empty() && source.Session != live->Session) {
			const auto &ended = live->EndedSessions;
			if (std::find(ended.begin(), ended.end(), source.Session) != ended.end()) {
				live->Diagnostics.Reordered++;
				return Refused(VirtualDeviceRefusal::OldSession, Quoted(source.Session) + " has ended");
			}
			if (!live->Session.empty()) {
				live->EndedSessions.push_back(live->Session);
				if (live->EndedSessions.size() > MAX_ENDED_SESSIONS) {
					live->EndedSessions.erase(live->EndedSessions.begin());
				}
			}
			if (live->Status == VirtualDeviceStatus::Connected) {
				Cancel(device, VirtualDeviceStatus::Disconnected, "SessionLost", tick);
			}
			live->Session = source.Session;
			live->LastSourceSequence.reset();
		}

		if (source.Sequence) {
			if (live->LastSourceSequence && *source.Sequence <= *live->LastSourceSequence) {
				live->Diagnostics.Reordered++;
				return Refused(
					VirtualDeviceRefusal::DuplicateSequence,
					"sequence " + std::to_string(*source.Sequence) + " is not after " +
						std::to_string(*live->LastSourceSequence)
				);
			}
			live->LastSourceSequence = source.Sequence;
		}
		return {};
	}

	VirtualDeviceResult VirtualDeviceRegistry::Commit(
		ecs::Entity device,
		std::span<const VirtualDeviceInput> values,
		const VirtualDeviceSource &source,
		uint64_t admission,
		uint64_t tick
	) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return Refused(VirtualDeviceRefusal::Destroyed, "the device has gone");
		const VirtualDeviceSchema &schema = *live->Schema;
		const VirtualDeviceProfile &profile = live->Options.Profile;

		std::vector<VirtualDeviceValue> next = NeutralValues(schema);
		std::vector<bool> given(schema.Fields.size(), false);
		for (const VirtualDeviceInput &input : values) {
			const size_t index = schema.IndexOf(input.Name);
			if (index == schema.Fields.size()) {
				return Refused(VirtualDeviceRefusal::UnknownField, "there is no field " + Quoted(input.Name));
			}
			const VirtualDeviceField &field = schema.Fields[index];
			if (TypeOf(input.Value) != field.Type) {
				return Refused(
					VirtualDeviceRefusal::WrongType,
					Quoted(field.Name) + " is a " + std::string(Describe(field.Type)) + ", not a " +
						std::string(Describe(TypeOf(input.Value)))
				);
			}
			next[index] = input.Value;
			given[index] = true;
			// A bad number is refused before the profile, so a dead zone cannot hide it.
			VirtualDeviceField unranged;
			unranged.Name = field.Name;
			if (const VirtualDeviceResult raw = Explain(CheckValue(unranged, next[index]), field); !raw)
				return raw;
			if (const auto *fix = ProfileOf(profile, field.Name)) Correct(*fix, next[index]);
			if (VirtualDeviceResult checked = Explain(CheckValue(field, next[index]), field); !checked) {
				return checked;
			}
		}

		std::vector<uint64_t> changed = live->ChangeTicks;
		for (size_t index = 0; index < schema.Fields.size(); index++) {
			const VirtualDeviceField &field = schema.Fields[index];
			const VirtualDeviceFieldProfile *fix =
				field.Type == VirtualDeviceValueType::Boolean ? ProfileOf(profile, field.Name) : nullptr;
			const bool derived = fix != nullptr && !fix->From.empty();
			if (!given[index] && !field.Optional && !derived) {
				return Refused(VirtualDeviceRefusal::MissingField, Quoted(field.Name) + " is missing");
			}
			if (fix == nullptr) continue;

			const bool before = std::get<bool>(live->Current->Values[index]);
			if (derived) {
				const double strength = std::get<double>(next[schema.IndexOf(fix->From)]);
				next[index] = strength >= (before ? fix->Release : fix->Press);
			}
			if (std::get<bool>(next[index]) == before) continue;
			// Stored one above the tick, so that zero means no change yet.
			if (changed[index] != 0 && tick - (changed[index] - 1) < fix->DebounceTicks) {
				next[index] = before;
			} else {
				changed[index] = tick + 1;
			}
		}
		live->ChangeTicks = std::move(changed);
		return Restore(device, std::move(next), source, admission, tick);
	}

	VirtualDeviceResult VirtualDeviceRegistry::Restore(
		ecs::Entity device,
		std::vector<VirtualDeviceValue> values,
		const VirtualDeviceSource &source,
		uint64_t admission,
		uint64_t tick
	) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return Refused(VirtualDeviceRefusal::Destroyed, "the device has gone");
		const VirtualDeviceSchema &schema = *live->Schema;
		if (values.size() != schema.Fields.size()) {
			return Refused(VirtualDeviceRefusal::MissingField, "the values do not fit the schema");
		}
		for (size_t index = 0; index < values.size(); index++) {
			if (TypeOf(values[index]) != schema.Fields[index].Type) {
				return Refused(
					VirtualDeviceRefusal::WrongType, Quoted(schema.Fields[index].Name) + " has another type"
				);
			}
			if (VirtualDeviceResult checked =
					Explain(CheckValue(schema.Fields[index], values[index]), schema.Fields[index]);
				!checked) {
				return checked;
			}
		}

		for (size_t index = 0; index < values.size(); index++) {
			std::array<double, 3> numbers{};
			const size_t count = ComponentsOf(values[index], numbers);
			VirtualDeviceObservedRange &range = live->Observed[index];
			for (size_t part = 0; part < count; part++) {
				range.Minimum = range.Seen ? std::min(range.Minimum, numbers[part]) : numbers[part];
				range.Maximum = range.Seen ? std::max(range.Maximum, numbers[part]) : numbers[part];
				range.Seen = true;
			}
		}

		// `Admit` has set it for a live sample. A replayed one brings its own.
		if (!source.Session.empty()) live->Session = source.Session;
		VirtualDeviceSample sample;
		sample.Values = std::move(values);
		sample.Sequence = ++live->Sequence;
		sample.Admission = admission;
		sample.Tick = tick;
		sample.SessionGeneration = live->SessionGeneration;
		sample.SchemaRevision = schema.Revision;
		sample.Source = source;
		sample.Source.Session = live->Session;
		live->HasSample = true;
		live->LastCommitTick = tick;
		live->Diagnostics.Accepted++;

		VirtualDeviceEvent event;
		event.Kind = VirtualDeviceEventKind::Data;
		event.Device = device;
		event.Before = live->Status;
		event.After = VirtualDeviceStatus::Connected;
		event.Tick = tick;
		event.Previous = live->Current;
		event.Schema = live->Schema;
		if (live->Status != VirtualDeviceStatus::Connected) {
			event.Reason = live->Status == VirtualDeviceStatus::Created ? "FirstData" : "Recovered";
			live->Status = VirtualDeviceStatus::Connected;
			live->StatusReason = event.Reason;
			live->StatusTick = tick;
		}
		live->Current = std::make_shared<const VirtualDeviceSample>(std::move(sample));
		event.Sample = live->Current;
		Publish(std::move(event));
		return {};
	}

	void VirtualDeviceRegistry::Fail(
		ecs::Entity device, VirtualDeviceRefusal refusal, std::string_view message, uint64_t tick
	) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return;
		live->Diagnostics.Rejected++;
		live->Diagnostics.LastRefusal = refusal;
		live->Diagnostics.LastMessage = message.substr(0, 512);

		VirtualDeviceEvent event;
		event.Kind = VirtualDeviceEventKind::Error;
		event.Device = device;
		event.Before = live->Status;
		event.After = live->Status;
		event.Reason = Describe(refusal);
		event.Message = live->Diagnostics.LastMessage;
		event.Tick = tick;
		event.Sample = live->Current;
		event.Previous = live->Current;
		event.Schema = live->Schema;
		Publish(std::move(event));
	}

	void VirtualDeviceRegistry::Drop(ecs::Entity device) {
		if (VirtualDevice *live = Edit(device)) live->Diagnostics.Dropped++;
	}

	void VirtualDeviceRegistry::Refuse(ecs::Entity device, VirtualDeviceRefusal refusal) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr) return;
		live->Diagnostics.Refused++;
		live->Diagnostics.LastRefusal = refusal;
		live->Diagnostics.LastMessage.clear();
	}

	bool VirtualDeviceRegistry::Cancel(
		ecs::Entity device, VirtualDeviceStatus status, std::string_view reason, uint64_t tick
	) {
		VirtualDevice *live = Edit(device);
		if (live == nullptr || live->Status == status) return false;
		if (status == VirtualDeviceStatus::Stale && live->Status != VirtualDeviceStatus::Connected)
			return false;

		VirtualDeviceEvent event;
		event.Kind = VirtualDeviceEventKind::Status;
		event.Device = device;
		event.Before = live->Status;
		event.After = status;
		event.Reason = reason;
		event.Tick = tick;
		event.Previous = live->Current;
		event.Schema = live->Schema;

		if (live->Status == VirtualDeviceStatus::Connected) {
			live->Diagnostics.Cancellations++;
			live->SessionGeneration++;
			Neutralise(*live, tick);
			// A named session orders its own packets for as long as it lasts. Without
			// one, a producer that starts again would count from the beginning.
			if (live->Session.empty()) live->LastSourceSequence.reset();
		}
		live->Status = status;
		live->StatusReason = reason;
		live->StatusTick = tick;
		event.Sample = live->Current;
		Publish(std::move(event));
		return true;
	}

	void VirtualDeviceRegistry::Expire(uint64_t runtime, uint64_t tick) {
		for (size_t index = 0; index < Live.size(); index++) {
			const VirtualDevice &live = Live[index];
			if (live.Owner.Runtime == runtime && live.Status == VirtualDeviceStatus::Connected &&
				tick >= live.LastCommitTick + live.Options.StaleAfterTicks) {
				Cancel(live.Handle, VirtualDeviceStatus::Stale, "TimedOut", tick);
			}
		}
	}

	bool VirtualDeviceRegistry::Destroy(
		ecs::Store &store, ecs::Entity device, std::string_view reason, uint64_t tick
	) {
		if (!Cancel(device, VirtualDeviceStatus::Destroyed, reason, tick)) return false;
		const auto found =
			std::find_if(Live.begin(), Live.end(), [&](const auto &live) { return live.Handle == device; });
		Retired.push_back({device, found->DefinitionName, found->Options.Name, found->Options.LocalPlayer});
		if (Retired.size() > MAX_RETIRED) Retired.pop_front();
		Live.erase(found);
		store.Destroy(device);
		return true;
	}

	void VirtualDeviceRegistry::GiveUp(uint64_t runtime, const ecs::Entity *script) {
		std::erase_if(Defined, [&](VirtualDeviceDefinition &definition) {
			std::erase_if(definition.Users, [&](const VirtualDeviceOwner &user) {
				return user.Runtime == runtime && (script == nullptr || user.Script == *script);
			});
			definition.Owner = definition.Users.empty() ? VirtualDeviceOwner{} : definition.Users.front();
			return definition.Users.empty() && std::none_of(Live.begin(), Live.end(), [&](const auto &live) {
					   return live.Definition == definition.Serial;
				   });
		});
	}

	void VirtualDeviceRegistry::ReleaseScript(
		ecs::Store &store, const VirtualDeviceOwner &owner, uint64_t tick, std::vector<ecs::Entity> &ended
	) {
		std::vector<ecs::Entity> owned;
		for (const VirtualDevice &live : Live) {
			if (live.Owner == owner) owned.push_back(live.Handle);
		}
		for (const ecs::Entity device : owned) {
			if (Destroy(store, device, "OwnerStopped", tick)) ended.push_back(device);
		}
		GiveUp(owner.Runtime, &owner.Script);
	}

	void VirtualDeviceRegistry::ReleaseRuntime(ecs::Store &store, uint64_t runtime, uint64_t tick) {
		std::vector<ecs::Entity> owned;
		for (const VirtualDevice &live : Live) {
			if (live.Owner.Runtime == runtime) owned.push_back(live.Handle);
		}
		for (const ecs::Entity device : owned) {
			Destroy(store, device, "RuntimeStopped", tick);
		}
		GiveUp(runtime, nullptr);
	}

	VirtualDeviceRegistry &EnsureVirtualDevices(ecs::Store &store) {
		if (auto *registry = store.ResourceMutable<VirtualDeviceRegistry>()) return *registry;
		store.SetResource(VirtualDeviceRegistry{});
		return *store.ResourceMutable<VirtualDeviceRegistry>();
	}
}
