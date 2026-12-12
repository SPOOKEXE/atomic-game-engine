#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>

TEST_SUITE_ID("engine.replication.attribute-resources")
TEST_DEPENDS("engine.ecs.attributes")

using namespace engine;

TEST_CASE("empty attribute exports preserve clears across table transitions", "[replication][attributes]") {
	ecs::RegisterAttributeComponents();
	ecs::Store source("empty-attribute-exports");
	const auto first = source.Create();
	const auto second = source.Create();
	const std::array owners{first, second, first};
	CHECK(ecs::SelectAttributes(source, owners).Rows().empty());
	source.SetResource(ecs::AttributeTable{});
	CHECK(ecs::SelectAttributes(source, owners).Rows().empty());
	ecs::AttributeValue value;
	value.Type = ecs::PropertyType::Double;
	value.Double = 29;
	REQUIRE(ecs::SetAttribute(source, first, core::Name("Value"), value));
	CHECK(ecs::SelectAttributes(source, owners).Rows().size() == 1);
	REQUIRE(ecs::ClearAttributes(source, first) == 1);
	const auto selected = ecs::SelectAttributes(source, owners);
	CHECK(selected.Rows().empty());
	CHECK(selected.NextRevision == 1);
	core::ByteWriter encoded;
	ecs::Components::Describe(ecs::Components::Assigned<ecs::AttributeTable>()).Write(encoded, &selected, 1);
	REQUIRE(encoded.Size() == sizeof(uint32_t));
	core::ByteReader reader(encoded.Bytes());
	CHECK(reader.ReadUInt32() == 0);
	CHECK(reader.AtEnd());
	REQUIRE(ecs::SetAttribute(source, second, core::Name("Value"), value));
	CHECK_FALSE(ecs::SelectAttributes(source, std::array{first}).HasValues());
}

TEST_CASE("empty attribute resource writes retain predicted local state", "[replication][attributes]") {
	ecs::RegisterAttributeComponents();
	ecs::Store store("empty-attribute-writes");
	const auto authority = store.Create();
	const auto predicted = store.CreatePredicted();
	const auto key = core::Name("LocalValue");
	bool present = true;
	bool revisions = false;
	bool attributes = false;
	SECTION("no preceding resource") {
		present = false;
	}
	SECTION("empty maps with a live revision counter") {}
	SECTION("predicted revisions without attributes") {
		revisions = true;
	}
	SECTION("predicted attributes and revisions") {
		revisions = attributes = true;
	}
	ecs::AttributeTable preceding;
	preceding.NextRevision = 99;
	const auto predictedKey = static_cast<uint32_t>(predicted.Id);
	const auto authorityKey = static_cast<uint32_t>(authority.Id);
	ecs::AttributeValue value;
	if (attributes) {
		value.Type = ecs::PropertyType::Double;
		value.Double = 43;
	}
	if (revisions || attributes) {
		preceding.SetValue(predictedKey, key.Id(), value, 71);
		preceding.SetValue(authorityKey, key.Id(), value, 72);
	}
	if (present) store.SetResource(preceding);
	core::ByteWriter bytes;
	bytes.WriteUInt32(0);
	replication::Delta delta;
	delta.Components.push_back({core::Name("ecs.AttributeTable"), {ecs::NULL_ENTITY}, bytes.TakeBytes()});
	const auto outcome = replication::WriteComponents(store, delta);
	REQUIRE(outcome.Status == replication::ApplyStatus::Ok);
	REQUIRE(outcome.Whole);
	const auto *written = store.Resource<ecs::AttributeTable>();
	REQUIRE(written != nullptr);
	// The authority's attribute was removed by this write, so it takes one new
	// revision a listener can hear; the predicted one is unchanged and keeps 71.
	CHECK(written->NextRevision == (present ? (attributes ? 100 : 99) : 1));
	const auto live =
		std::ranges::count_if(written->Rows(), [](const ecs::AttributeRow &row) { return row.Live != 0; });
	const auto revisionOf = [&](uint32_t entity) {
		const auto *slot = written->FindSlot(entity, key.Id());
		return slot == nullptr ? uint64_t{0} : slot->Revision;
	};
	CHECK(live == (attributes ? 1 : 0));
	CHECK(written->Rows().size() == (revisions ? (attributes ? 2 : 1) : 0));
	if (attributes) CHECK(revisionOf(authorityKey) == 99);
	ecs::AttributeValue kept;
	if (attributes) CHECK((written->Read(predictedKey, key.Id(), kept) && kept.Double == 43));
	if (revisions) CHECK(revisionOf(predictedKey) == 71);
}
