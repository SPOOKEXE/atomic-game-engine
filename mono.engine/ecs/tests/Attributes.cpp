// Attributes, and the eighteen-case conversion that puts one in a save file.
//
// **The module had no suite of its own.** Attributes were covered from the
// scripting side, through both VMs, which exercises the two or three types a
// script test happens to use and none of the rest - and the half that has to be
// right for all eighteen is the serialisation, because an attribute survives a
// save and a wrong case there is a value that changes when a world is reloaded.
// That is the failure this file is aimed at, and it is the same one the
// component sweep in `engine.ecs.invariants` is aimed at one level down.
//
// Every allowed `PropertyType` is written, saved, loaded into a fresh world and
// compared, in one table rather than eighteen cases - a list nobody has to
// remember to extend is the only kind that stays complete.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <ranges>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.ecs.attributes")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::AttributeNames;
using engine::ecs::AttributeTable;
using engine::ecs::AttributeTypeAllowed;
using engine::ecs::AttributeValue;
using engine::ecs::CarryAttributeRevisions;
using engine::ecs::ClearAttributes;
using engine::ecs::Entity;
using engine::ecs::GetAttribute;
using engine::ecs::PropertyType;
using engine::ecs::RegisterAttributeComponents;
using engine::ecs::SetAttribute;
using engine::ecs::Store;

namespace attributes_test {
	namespace core = engine::core;

	// One distinctive value per allowed type. Distinctive matters: a writer that
	// put a `Vector2` where a `UDim` belongs would still round-trip if both were
	// left at their defaults.
	std::vector<AttributeValue> EveryType() {
		std::vector<AttributeValue> values;

		const auto add = [&values](PropertyType type, auto fill) {
			AttributeValue value;
			value.Type = type;
			fill(value);
			values.push_back(std::move(value));
		};

		add(PropertyType::Bool, [](AttributeValue &v) { v.Bool = true; });
		add(PropertyType::Int32, [](AttributeValue &v) { v.Int32 = -1'234'567; });
		add(PropertyType::Int64, [](AttributeValue &v) { v.Int64 = -9'000'000'000LL; });
		add(PropertyType::Float, [](AttributeValue &v) { v.Float = 1.5f; });
		add(PropertyType::Double, [](AttributeValue &v) { v.Double = -2.25; });
		add(PropertyType::Name, [](AttributeValue &v) { v.Name = Name("attributes_test.interned"); });
		add(PropertyType::Enum, [](AttributeValue &v) { v.Name = Name("attributes_test.Member"); });
		add(PropertyType::String,
			[](AttributeValue &v) { v.String = std::string("a\0computed\0value", 16); });
		add(PropertyType::Vector3, [](AttributeValue &v) { v.Vector3 = core::Vector3{1.0f, 2.0f, 3.0f}; });
		add(PropertyType::Color3, [](AttributeValue &v) { v.Color3 = core::Color3{0.25f, 0.5f, 0.75f}; });
		add(PropertyType::CFrame, [](AttributeValue &v) {
			v.CFrame.Position = core::Vector3{4.0f, 5.0f, 6.0f};
			v.CFrame.QuaternionX = 0.1f;
			v.CFrame.QuaternionY = 0.2f;
			v.CFrame.QuaternionZ = 0.3f;
			v.CFrame.QuaternionW = 0.4f;
		});
		add(PropertyType::Vector2, [](AttributeValue &v) { v.Vector2 = core::Vector2{7.0f, 8.0f}; });
		add(PropertyType::UDim, [](AttributeValue &v) { v.UDim = core::UDim{0.5f, -9.0f}; });
		add(PropertyType::UDim2, [](AttributeValue &v) { v.UDim2 = core::UDim2{0.1f, 2.0f, 0.3f, 4.0f}; });
		add(PropertyType::Rect, [](AttributeValue &v) { v.Rect = core::Rect{1.0f, 2.0f, 3.0f, 4.0f}; });
		add(PropertyType::NumberRange,
			[](AttributeValue &v) { v.NumberRange = core::NumberRange{-5.0f, 5.0f}; });
		add(PropertyType::NumberSequence, [](AttributeValue &v) {
			v.NumberSequence.Add(core::NumberKeypoint{0.0f, 1.0f, 0.0f});
			v.NumberSequence.Add(core::NumberKeypoint{1.0f, 0.0f, 0.25f});
		});
		add(PropertyType::ColorSequence, [](AttributeValue &v) {
			v.ColorSequence.Add(core::ColorKeypoint{0.0f, core::Color3{1.0f, 0.0f, 0.0f}});
			v.ColorSequence.Add(core::ColorKeypoint{1.0f, core::Color3{0.0f, 0.0f, 1.0f}});
		});

		return values;
	}

	// Compares the field the type selects, and only that one. Every other field
	// is unspecified by `AttributeValue`'s own contract, so comparing the whole
	// struct would be asserting on bytes nobody promised.
	bool Same(const AttributeValue &left, const AttributeValue &right) {
		if (left.Type != right.Type) {
			return false;
		}

		switch (left.Type) {
		case PropertyType::Bool:
			return left.Bool == right.Bool;
		case PropertyType::Int32:
			return left.Int32 == right.Int32;
		case PropertyType::Int64:
			return left.Int64 == right.Int64;
		case PropertyType::Float:
			return left.Float == right.Float;
		case PropertyType::Double:
			return left.Double == right.Double;
		case PropertyType::Name:
		case PropertyType::Enum:
			return left.Name == right.Name;
		case PropertyType::String:
			return left.String == right.String;
		case PropertyType::Vector3:
			return left.Vector3.X == right.Vector3.X && left.Vector3.Y == right.Vector3.Y &&
				   left.Vector3.Z == right.Vector3.Z;
		case PropertyType::Color3:
			return left.Color3.R == right.Color3.R && left.Color3.G == right.Color3.G &&
				   left.Color3.B == right.Color3.B;
		case PropertyType::CFrame:
			return left.CFrame.Position.X == right.CFrame.Position.X &&
				   left.CFrame.Position.Y == right.CFrame.Position.Y &&
				   left.CFrame.Position.Z == right.CFrame.Position.Z &&
				   left.CFrame.QuaternionX == right.CFrame.QuaternionX &&
				   left.CFrame.QuaternionY == right.CFrame.QuaternionY &&
				   left.CFrame.QuaternionZ == right.CFrame.QuaternionZ &&
				   left.CFrame.QuaternionW == right.CFrame.QuaternionW;
		case PropertyType::Vector2:
			return left.Vector2.X == right.Vector2.X && left.Vector2.Y == right.Vector2.Y;
		case PropertyType::UDim:
			return left.UDim.Scale == right.UDim.Scale && left.UDim.Offset == right.UDim.Offset;
		case PropertyType::UDim2:
			return left.UDim2.X.Scale == right.UDim2.X.Scale && left.UDim2.X.Offset == right.UDim2.X.Offset &&
				   left.UDim2.Y.Scale == right.UDim2.Y.Scale && left.UDim2.Y.Offset == right.UDim2.Y.Offset;
		case PropertyType::Rect:
			return left.Rect.Min.X == right.Rect.Min.X && left.Rect.Min.Y == right.Rect.Min.Y &&
				   left.Rect.Max.X == right.Rect.Max.X && left.Rect.Max.Y == right.Rect.Max.Y;
		case PropertyType::NumberRange:
			return left.NumberRange.Minimum == right.NumberRange.Minimum &&
				   left.NumberRange.Maximum == right.NumberRange.Maximum;
		case PropertyType::NumberSequence: {
			if (left.NumberSequence.Count != right.NumberSequence.Count) {
				return false;
			}
			for (uint32_t index = 0; index < left.NumberSequence.Count; index++) {
				const auto &a = left.NumberSequence.Keypoints[index];
				const auto &b = right.NumberSequence.Keypoints[index];
				if (a.Time != b.Time || a.Value != b.Value || a.Envelope != b.Envelope) {
					return false;
				}
			}
			return true;
		}
		case PropertyType::ColorSequence: {
			if (left.ColorSequence.Count != right.ColorSequence.Count) {
				return false;
			}
			for (uint32_t index = 0; index < left.ColorSequence.Count; index++) {
				const auto &a = left.ColorSequence.Keypoints[index];
				const auto &b = right.ColorSequence.Keypoints[index];
				if (a.Time != b.Time || a.Value.R != b.Value.R || a.Value.G != b.Value.G ||
					a.Value.B != b.Value.B) {
					return false;
				}
			}
			return true;
		}
		case PropertyType::Reference:
		case PropertyType::Ray:
		case PropertyType::Opaque:
			return true;
		}
		return false;
	}

	// A name per type, so one entity can carry the whole table at once.
	Name KeyFor(PropertyType type) {
		return Name(std::string("attribute.") + std::string(engine::ecs::Describe(type)));
	}
}

using namespace attributes_test;

TEST_CASE("selected attribute exports include only visible authority owners", "[ecs][attributes]") {
	using namespace engine::ecs;
	RegisterAttributeComponents();
	Store source("attribute-export");
	const auto instanceClass = Classes::RegisterInstanceRoot();
	const Entity visible = source.CreateInstance(instanceClass, "Visible");
	const Entity hidden = source.CreateInstance(instanceClass, "Hidden");
	const Entity localRoot = source.CreateInstance(instanceClass, "ClientLocal");
	const Entity localChild = source.CreateInstance(instanceClass, "LocalChild");
	REQUIRE(source.SetParent(localChild, localRoot));
	source.Set(localRoot, ClientLocal{});
	const Entity predicted = source.CreatePredictedInstance(instanceClass, "Predicted");
	const auto values = EveryType();
	for (const Entity owner : {visible, hidden, localRoot, localChild, predicted}) {
		for (const auto &value : values)
			REQUIRE(SetAttribute(source, owner, KeyFor(value.Type), value));
	}
	const std::array owners{visible, localRoot, localChild, predicted, visible, NULL_ENTITY};
	AttributeTable selected = SelectAttributes(source, owners);
	REQUIRE(selected.Rows().size() == 1);
	CHECK(selected.Rows()[0].Entity == static_cast<uint32_t>(visible.Id));
	CHECK(selected.Rows()[0].Live == values.size());
	for (const auto &slot : selected.Rows()[0].Slots)
		CHECK(slot.Revision == 0);
	AttributeValue changed;
	changed.Type = PropertyType::String;
	changed.String = "server edit after capture";
	REQUIRE(SetAttribute(source, visible, KeyFor(changed.Type), changed));
	Store exported("exported");
	REQUIRE(exported.CreateAt(visible));
	exported.SetResource(selected);
	ByteWriter writer;
	REQUIRE(exported.Save(writer));
	Store restored("restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	for (const auto &value : values) {
		AttributeValue actual;
		REQUIRE(GetAttribute(restored, visible, KeyFor(value.Type), actual));
		CHECK(Same(value, actual));
		for (const Entity omitted : {hidden, localRoot, localChild, predicted})
			CHECK_FALSE(GetAttribute(restored, omitted, KeyFor(value.Type), actual));
	}
}

TEST_CASE("instance clones preserve independent attributes throughout their subtree", "[ecs][attributes]") {
	RegisterAttributeComponents();
	const auto instanceClass = engine::ecs::Classes::RegisterInstanceRoot();
	for (const bool predicted : {false, true}) {
		Store store("clone-attributes");
		const Entity source = store.CreateInstance(instanceClass, "Source");
		const Entity child = store.CreateInstance(instanceClass, "Child");
		REQUIRE(store.SetParent(child, source));
		const auto values = EveryType();
		for (const auto &value : values) {
			REQUIRE(SetAttribute(store, source, KeyFor(value.Type), value));
			REQUIRE(SetAttribute(store, child, KeyFor(value.Type), value));
		}
		const Name textKey = KeyFor(PropertyType::String);
		const auto sourceRevision = AttributeRevision(store, source, textKey);
		store.SetAdoptOnly(predicted);
		const Entity copy = predicted ? store.ClonePredictedInstance(source) : store.CloneInstance(source);
		REQUIRE(copy != engine::ecs::NULL_ENTITY);
		CHECK(Store::IsPredicted(copy) == predicted);
		const Entity copiedChild = store.FindFirstChild(copy, "Child");
		REQUIRE(copiedChild != engine::ecs::NULL_ENTITY);
		CHECK(Store::IsPredicted(copiedChild) == predicted);
		for (const auto &value : values) {
			INFO(engine::ecs::Describe(value.Type));
			for (const Entity cloned : {copy, copiedChild}) {
				AttributeValue back;
				REQUIRE(GetAttribute(store, cloned, KeyFor(value.Type), back));
				CHECK(Same(value, back));
			}
		}
		CHECK(AttributeRevision(store, source, textKey) == sourceRevision);
		CHECK(AttributeRevision(store, copy, textKey) != 0);
		AttributeValue changed;
		changed.Type = PropertyType::String;
		changed.String = "copy text";
		REQUIRE(SetAttribute(store, copy, textKey, changed));
		AttributeValue original;
		REQUIRE(GetAttribute(store, source, textKey, original));
		CHECK(original.String != changed.String);
		store.DestroyInstance(source);
		AttributeValue retained;
		REQUIRE(GetAttribute(store, copiedChild, textKey, retained));
		CHECK(retained.String == original.String);
		CHECK(store.Alive(copy));
	}
}

TEST_CASE("every attribute type a world may hold survives a save", "[ecs][attributes]") {
	// **The case this file exists for.** An attribute reaches a save file
	// through an eighteen-case writer and an eighteen-case reader, and a pair
	// that disagrees about one of them is a value that changes when a world is
	// reloaded - which presents as a game whose settings drift and not as
	// anything a serialisation test would have been asked for.
	RegisterAttributeComponents();

	Store source("source");
	const Entity instance = source.Create();

	const std::vector<AttributeValue> values = EveryType();
	for (const AttributeValue &value : values) {
		INFO("setting " << engine::ecs::Describe(value.Type));
		REQUIRE(SetAttribute(source, instance, KeyFor(value.Type), value));
	}

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	for (const AttributeValue &value : values) {
		INFO("reading back " << engine::ecs::Describe(value.Type));

		AttributeValue back;
		REQUIRE(GetAttribute(restored, instance, KeyFor(value.Type), back));
		CHECK(Same(value, back));
	}
}

TEST_CASE("attribute snapshots have one order for every insertion order", "[ecs][attributes]") {
	RegisterAttributeComponents();
	Store forward("attribute-order");
	Store reverse("attribute-order");
	std::array<Entity, 3> first{};
	std::array<Entity, 3> second{};
	for (size_t index = 0; index < first.size(); index++) {
		first[index] = forward.Create();
		second[index] = reverse.Create();
		REQUIRE(first[index] == second[index]);
	}
	AttributeValue value;
	value.Type = PropertyType::Int32;
	for (size_t index = 0; index < first.size(); index++) {
		value.Int32 = static_cast<int32_t>(index + 1);
		REQUIRE(SetAttribute(forward, first[index], Name("Alpha"), value));
		REQUIRE(SetAttribute(forward, first[index], Name("Beta"), value));
	}
	for (size_t offset = first.size(); offset > 0; offset--) {
		const size_t index = offset - 1;
		value.Int32 = static_cast<int32_t>(index + 1);
		REQUIRE(SetAttribute(reverse, second[index], Name("Beta"), value));
		REQUIRE(SetAttribute(reverse, second[index], Name("Alpha"), value));
	}
	ByteWriter firstImage;
	ByteWriter secondImage;
	REQUIRE(forward.Save(firstImage));
	REQUIRE(reverse.Save(secondImage));
	CHECK(std::ranges::equal(firstImage.Bytes(), secondImage.Bytes()));

	Store restored("attribute-order");
	ByteReader reader(firstImage.Bytes());
	REQUIRE(restored.Load(reader));
	ByteWriter thirdImage;
	REQUIRE(restored.Save(thirdImage));
	CHECK(std::ranges::equal(firstImage.Bytes(), thirdImage.Bytes()));
}

TEST_CASE("every attribute type survives being read straight back", "[ecs][attributes]") {
	// The half above without the file in the way, so that a failure says which
	// of the two the fault is in.
	RegisterAttributeComponents();

	Store store("store");
	const Entity instance = store.Create();

	for (const AttributeValue &value : EveryType()) {
		INFO(engine::ecs::Describe(value.Type));
		REQUIRE(SetAttribute(store, instance, KeyFor(value.Type), value));

		AttributeValue back;
		REQUIRE(GetAttribute(store, instance, KeyFor(value.Type), back));
		CHECK(Same(value, back));
	}
}

TEST_CASE(
	"an attribute table is written, replaced, listed in order, removed and cleared", "[ecs][attributes]"
) {
	RegisterAttributeComponents();

	Store store("store");
	const Entity instance = store.Create();
	const Entity other = store.Create();

	// The one refusal `AttributeTypeAllowed` makes, and its reason: an
	// `ecs::Entity` is a handle within one world and an attribute survives a
	// save file, so storing one would write a number that means a different
	// row when it is read back.
	CHECK_FALSE(AttributeTypeAllowed(PropertyType::Reference));
	CHECK_FALSE(AttributeTypeAllowed(PropertyType::Opaque));
	CHECK(AttributeTypeAllowed(PropertyType::String));
	AttributeValue reference;
	reference.Type = PropertyType::Reference;
	CHECK_FALSE(SetAttribute(store, instance, Name("Target"), reference));

	// `AttributeValue` keeps every field and clears none of them, which is the
	// discipline its own header states. What must not survive a second write
	// of another type is the *type*: a reader trusting `Type` has to see the
	// last thing written.
	AttributeValue number;
	number.Type = PropertyType::Float;
	number.Float = 3.5f;
	REQUIRE(SetAttribute(store, instance, Name("zebra"), number));
	AttributeValue text;
	text.Type = PropertyType::String;
	text.String = "now a string";
	REQUIRE(SetAttribute(store, instance, Name("zebra"), text));
	AttributeValue back;
	REQUIRE(GetAttribute(store, instance, Name("zebra"), back));
	CHECK(back.Type == PropertyType::String);
	CHECK(back.String == "now a string");

	// Both callers - a script iterating and a document being written - want
	// the same answer twice, which hash order does not promise between runs.
	AttributeValue flag;
	flag.Type = PropertyType::Bool;
	flag.Bool = true;
	for (const char *name : {"apple", "mango", "banana"}) {
		REQUIRE(SetAttribute(store, instance, Name(name), flag));
	}
	REQUIRE(SetAttribute(store, other, Name("apple"), flag));
	const std::vector<Name> names = AttributeNames(store, instance);
	REQUIRE(names.size() == 4);
	CHECK(names[0].Text() == "apple");
	CHECK(names[1].Text() == "banana");
	CHECK(names[2].Text() == "mango");
	CHECK(names[3].Text() == "zebra");

	// Roblox's `SetAttribute(name, nil)`, and the only spelling there is - a
	// separate remove would be a second way to say it, and the two would
	// drift.
	AttributeValue nothing;
	nothing.Type = PropertyType::Opaque;
	REQUIRE(SetAttribute(store, instance, Name("mango"), nothing));
	CHECK_FALSE(GetAttribute(store, instance, Name("mango"), back));
	CHECK(AttributeNames(store, instance).size() == 3);

	CHECK(ClearAttributes(store, instance) == 3);
	CHECK(AttributeNames(store, instance).empty());

	// The other instance keeps its own, which is what a row per entity buys
	// and what a single map keyed by a pair would have made easy to get wrong.
	CHECK(AttributeNames(store, other).size() == 1);

	// And clearing again is nothing rather than a second count.
	CHECK(ClearAttributes(store, instance) == 0);
}

TEST_CASE("an attribute revision advances for each effective table mutation", "[ecs][attributes]") {
	RegisterAttributeComponents();

	Store store("attribute_revisions");
	const Entity instance = store.Create();
	const Name key("Value");
	AttributeValue value;
	value.Type = PropertyType::Int32;
	value.Int32 = 7;

	CHECK(AttributeRevision(store, instance, key) == 0);
	REQUIRE(SetAttribute(store, instance, key, value));
	const uint64_t written = AttributeRevision(store, instance, key);
	REQUIRE(written != 0);

	value.Type = PropertyType::Opaque;
	REQUIRE(SetAttribute(store, instance, key, value));
	const uint64_t removed = AttributeRevision(store, instance, key);
	CHECK(removed > written);

	REQUIRE(SetAttribute(store, instance, key, value));
	CHECK(AttributeRevision(store, instance, key) == removed);
}

TEST_CASE(
	"a replaced table keeps revisions for unchanged values and moves changed ones", "[ecs][attributes]"
) {
	// A replica replaces its whole table on each arrival and every read restarts
	// revisions at one, so without carrying them a changed value could land on
	// the revision its old value had and a listener would never hear it.
	const Name kept("Kept");
	const Name changed("Changed");
	const Name dropped("Dropped");
	const auto table = [&](int32_t keptValue, int32_t changedValue, bool withDropped) {
		AttributeTable result;
		AttributeValue value;
		value.Type = PropertyType::Int32;
		value.Int32 = keptValue;
		result.SetValue(3, kept.Id(), value, 1);
		value.Int32 = changedValue;
		result.SetValue(3, changed.Id(), value, 2);
		if (withDropped) result.SetValue(3, dropped.Id(), value, 3);
		result.NextRevision = 4;
		return result;
	};
	const auto revision = [](const AttributeTable &table, Name name) {
		const auto *slot = table.FindSlot(3, name.Id());
		return slot == nullptr ? uint64_t{0} : slot->Revision;
	};

	AttributeTable previous = table(1, 2, true);
	AttributeTable incoming = table(1, 5, false);
	CarryAttributeRevisions(previous, incoming);

	CHECK(revision(incoming, kept) == revision(previous, kept));
	CHECK(revision(incoming, changed) >= previous.NextRevision);
	CHECK(revision(incoming, dropped) >= previous.NextRevision);
	CHECK(incoming.Find(3)->Live == 2);
	AttributeValue gone;
	CHECK_FALSE(incoming.Read(3, dropped.Id(), gone));
	CHECK(incoming.NextRevision > revision(incoming, changed));

	// Arriving again unchanged moves nothing.
	AttributeTable again = table(1, 5, false);
	const AttributeTable settled = incoming;
	CarryAttributeRevisions(settled, again);
	CHECK(revision(again, kept) == revision(settled, kept));
	CHECK(revision(again, changed) == revision(settled, changed));

	// A slot that held a sequence before its string compares as the string.
	AttributeTable retyped;
	AttributeValue sequence;
	sequence.Type = PropertyType::NumberSequence;
	(void)sequence.NumberSequence.Add(engine::core::NumberKeypoint{0.0f, 1.0f, 0.0f});
	retyped.SetValue(3, kept.Id(), sequence, 6);
	AttributeValue text;
	text.Type = PropertyType::String;
	text.String = "same";
	retyped.SetValue(3, kept.Id(), text, 7);
	retyped.NextRevision = 8;
	AttributeTable arriving;
	arriving.SetValue(3, kept.Id(), text, 0);
	CarryAttributeRevisions(retyped, arriving);
	CHECK(revision(arriving, kept) == 7);
}

TEST_CASE(
	"a dead instance takes neither a read nor a write, and its index inherits nothing", "[ecs][attributes]"
) {
	// **`AttributeTable`'s rows are keyed by 32 bits of a 64-bit handle**, and
	// this is the case that says why that is safe rather than lucky.
	//
	// `Entity::Id` carries an index in its low half and a generation in its
	// high half; the map key is `instance.Id` narrowed to `uint32_t`, so it is
	// the index alone and the generation is gone. Two *live* entities can never
	// collide - an index is only handed out once at a time - but a destroyed
	// entity's index is handed out again, and its row would be read by whoever
	// gets it next.
	//
	// What makes that not happen is `StoreState.cpp`'s `DropAttributes`, which
	// erases the row when the entity is destroyed. That is the invariant this
	// case pins: delete the hook and the narrowing becomes a real leak, and
	// nothing else in the suite would notice.
	RegisterAttributeComponents();

	Store store("store");
	const Entity first = store.Create();

	AttributeValue carried;
	carried.Type = PropertyType::Int32;
	carried.Int32 = 7;
	REQUIRE(SetAttribute(store, first, Name("Carried"), carried));

	store.Destroy(first);

	AttributeValue read;
	CHECK_FALSE(GetAttribute(store, first, Name("Carried"), read));
	CHECK_FALSE(SetAttribute(store, first, Name("Carried"), carried));

	// The directory hands a freed index back on the next mint.
	const Entity second = store.Create();
	REQUIRE((second.Id & 0xFFFF'FFFFull) == (first.Id & 0xFFFF'FFFFull));
	REQUIRE(second != first);

	// The index matches and the generation does not, which is exactly the pair
	// a 32-bit key cannot tell apart.
	CHECK_FALSE(GetAttribute(store, second, Name("Carried"), read));
	CHECK(AttributeNames(store, second).empty());
}

TEST_CASE("every instance still finds its own attributes while others come and go", "[ecs][attributes]") {
	// The table finds a row through an open-addressed index and moves the last
	// row into an erased one's place. Destroying instances in an order unlike
	// the one they were written in is what makes a probe run past a moved or
	// shifted entry, so every survivor is read back after each round.
	RegisterAttributeComponents();

	Store store("attribute-churn");
	const Name key("Index");
	std::vector<Entity> alive;
	for (int round = 0; round < 4; round++) {
		for (int count = 0; count < 300; count++) {
			const Entity instance = store.Create();
			AttributeValue value;
			value.Type = PropertyType::Int64;
			value.Int64 = static_cast<int64_t>(instance.Id);
			REQUIRE(SetAttribute(store, instance, key, value));
			alive.push_back(instance);
		}
		std::vector<Entity> kept;
		for (size_t index = 0; index < alive.size(); index++) {
			if ((index * 7 + static_cast<size_t>(round)) % 3 == 0)
				store.Destroy(alive[index]);
			else
				kept.push_back(alive[index]);
		}
		alive = std::move(kept);

		size_t found = 0;
		for (const Entity instance : alive) {
			AttributeValue back;
			if (GetAttribute(store, instance, key, back) && back.Int64 == static_cast<int64_t>(instance.Id))
				found++;
		}
		CHECK(found == alive.size());
		CHECK(store.Resource<AttributeTable>()->Rows().size() == alive.size());
	}
}

TEST_CASE("a truncated attribute table is refused rather than half-read", "[ecs][attributes]") {
	// The hostile-input half. An attribute blob carries a length-prefixed string
	// and a keypoint count, both of which a corrupt file can lie about.
	RegisterAttributeComponents();

	Store source("source");
	const Entity instance = source.Create();

	AttributeValue value;
	value.Type = PropertyType::String;
	value.String = "long enough that cutting the file lands inside it";
	REQUIRE(SetAttribute(source, instance, Name("Text"), value));

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	const std::span<const std::byte> saved = writer.Bytes();
	for (const size_t cut : {saved.size() / 4, saved.size() / 2, saved.size() - 1}) {
		INFO("cut at " << cut);

		Store target("target");
		ByteReader reader(saved.subspan(0, cut));
		CHECK_FALSE(target.Load(reader));

		// Empty rather than an entity with half a table on it.
		CHECK(target.TableCount() == 0);
	}
}

TEST_CASE("the attribute journal lists each changed row once and only what changed", "[ecs][attributes]") {
	AttributeTable table;
	AttributeValue value;
	value.Type = PropertyType::Double;
	const uint32_t health = Name("Health").Id();
	const uint32_t speed = Name("Speed").Id();

	for (uint32_t entity = 1; entity <= 100; entity++)
		table.SetValue(entity, health, value, table.TakeRevision());
	const uint64_t cursor = table.JournalCursor();
	std::vector<uint32_t> changed;
	table.ChangedSince(cursor, changed);
	CHECK(changed.empty());

	// Rewritten many times, removed, and written on another name: still once,
	// in the order of each row's newest change.
	for (int round = 0; round < 50; round++) {
		table.SetValue(7, health, value, table.TakeRevision());
		table.SetValue(3, speed, value, table.TakeRevision());
	}
	table.SetValue(9, health, AttributeValue{}, table.TakeRevision());
	table.SetValue(50, health, value, table.TakeRevision());
	REQUIRE(table.EraseRow(50));
	table.ChangedSince(cursor, changed);
	CHECK(changed == std::vector<uint32_t>{7, 3, 9});

	// Every row once, however many writes it has seen.
	for (int round = 0; round < 10'000; round++)
		table.SetValue(static_cast<uint32_t>(round % 100 + 1), health, value, table.TakeRevision());
	changed.clear();
	table.ChangedSince(0, changed);
	CHECK(changed.size() == 100);

	// A row written again straight after a reader caught up is listed again.
	const uint64_t caught = table.JournalCursor();
	table.SetValue(7, health, value, table.TakeRevision());
	table.SetValue(7, speed, value, table.TakeRevision());
	changed.clear();
	table.ChangedSince(caught, changed);
	CHECK(changed == std::vector<uint32_t>{7});
	const uint64_t again = table.JournalCursor();
	table.SetValue(7, health, value, table.TakeRevision());
	changed.clear();
	table.ChangedSince(again, changed);
	CHECK(changed == std::vector<uint32_t>{7});

	// A copy is a different journal, so a cursor into the original says
	// nothing about it.
	const AttributeTable copy = table;
	CHECK(copy.JournalId() != table.JournalId());
	AttributeTable cleared = table;
	const uint64_t before = cleared.JournalId();
	cleared.Clear();
	CHECK(cleared.JournalId() != before);
}

TEST_CASE("attribute changes are written since a revision and read back onto a row", "[ecs][attributes]") {
	using engine::ecs::ReadAttributeChanges;
	using engine::ecs::WriteAttributeChanges;
	AttributeTable server;
	AttributeTable client;
	const uint32_t entity = 4;
	const auto write = [&](std::string_view name, const AttributeValue &value) {
		server.SetValue(entity, Name(name).Id(), value, server.TakeRevision());
	};
	const auto send = [&](uint64_t after) {
		ByteWriter writer;
		const uint64_t through = WriteAttributeChanges(writer, *server.Find(entity), after);
		ByteReader reader(writer.Bytes());
		REQUIRE(ReadAttributeChanges(reader, &client, entity));
		CHECK(reader.AtEnd());
		return through;
	};
	const auto holds = [&](std::string_view name, double expected) {
		AttributeValue read;
		return client.Read(entity, Name(name).Id(), read) && read.Type == PropertyType::Double &&
			   read.Double == expected;
	};

	AttributeValue number;
	number.Type = PropertyType::Double;
	number.Double = 1;
	write("A", number);
	write("B", number);
	// A value the server never held: the whole row takes it away.
	client.SetValue(entity, Name("Stale").Id(), number, client.TakeRevision());
	const uint64_t whole = send(0);
	CHECK(holds("A", 1));
	CHECK(holds("B", 1));
	CHECK_FALSE(client.Read(entity, Name("Stale").Id(), number));

	// Since `whole`: one change, one removal, one type change.
	number.Double = 2;
	write("A", number);
	write("B", AttributeValue{});
	AttributeValue text;
	text.Type = PropertyType::String;
	text.String = "c";
	write("C", text);
	ByteWriter partial;
	const uint64_t through = WriteAttributeChanges(partial, *server.Find(entity), whole);
	CHECK(through > whole);
	ByteReader reader(partial.Bytes());
	REQUIRE(ReadAttributeChanges(reader, &client, entity));
	CHECK(holds("A", 2));
	CHECK_FALSE(client.Read(entity, Name("B").Id(), number));
	AttributeValue read;
	REQUIRE(client.Read(entity, Name("C").Id(), read));
	CHECK(read.String == "c");

	// Nothing newer, nothing written; an unchanged value keeps its revision.
	ByteWriter none;
	CHECK(WriteAttributeChanges(none, *server.Find(entity), through) == 0);
	CHECK(none.Size() == 0);
	const uint64_t revision = client.FindSlot(entity, Name("A").Id())->Revision;
	ByteReader again(partial.Bytes());
	REQUIRE(ReadAttributeChanges(again, &client, entity));
	CHECK(client.FindSlot(entity, Name("A").Id())->Revision == revision);

	// A truncated entry is refused.
	ByteReader cut(std::span(partial.Bytes()).first(partial.Size() - 1));
	CHECK_FALSE(ReadAttributeChanges(cut, nullptr, entity));
}

TEST_CASE("an attribute's curve holds no more keypoints than were sent", "[ecs][attributes][hostile]") {
	for (const PropertyType type : {PropertyType::NumberSequence, PropertyType::ColorSequence}) {
		INFO(static_cast<int>(type));
		ByteWriter writer;
		writer.WriteUInt16(1 << 1);
		writer.WriteName(Name("Curve"));
		writer.WriteUInt8(static_cast<uint8_t>(type));
		writer.WriteUInt32(0xFFFFFFFFu);
		AttributeTable table;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(ReadAttributeChanges(reader, &table, 1));
		CHECK(table.Rows().empty());
	}
}
