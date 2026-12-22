// What arrives from a peer nobody vouches for: every component reader a server
// can address, and every play message either end decodes.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Content.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/LimbPose.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Bus.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <new>
#include <random>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.hostile")
TEST_DEPENDS("engine.game.content")
TEST_DEPENDS("engine.game.play")

namespace {
	using namespace engine;

	// One constructed row of a component this suite only knows by descriptor.
	class Row {
	  public:
		explicit Row(const ecs::TypeDescriptor &type)
			: Type(type), Memory(::operator new(type.Size, std::align_val_t{type.Alignment})) {
			Type.DefaultConstruct(Memory, 1);
		}
		~Row() {
			if (Type.Destruct != nullptr) Type.Destruct(Memory, 1);
			::operator delete(Memory, std::align_val_t{Type.Alignment});
		}
		Row(const Row &) = delete;
		Row &operator=(const Row &) = delete;

		void *Data() {
			return Memory;
		}

	  private:
		const ecs::TypeDescriptor &Type;
		void *Memory;
	};

	std::vector<std::byte> Written(const ecs::TypeDescriptor &type, Row &row) {
		core::ByteWriter writer;
		type.Write(writer, row.Data(), 1);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// Reads `bytes` into a fresh row and, when they pass, writes the row back:
	// a value the reader lets through has to be one the writer can index with.
	void Offer(const ecs::TypeDescriptor &type, std::span<const std::byte> bytes) {
		Row row(type);
		core::ByteReader reader(bytes);
		type.Read(reader, row.Data(), 1);
		if (!reader.Failed()) (void)Written(type, row);
	}

	std::vector<std::byte> Damaged(std::span<const std::byte> whole, std::minstd_rand &random) {
		std::vector<std::byte> bytes(whole.begin(), whole.end());
		if (bytes.empty()) return bytes;
		for (size_t flips = 1 + random() % 4; flips != 0; flips--) {
			// Half the time the largest byte, which is what a lying count is made of.
			const auto value = random() % 2 == 0 ? std::byte{0xFF} : static_cast<std::byte>(random() % 256);
			bytes[random() % bytes.size()] = value;
		}
		return bytes;
	}
}

TEST_CASE("no component reader is harmed by what a server sends it", "[game][security][fuzz]") {
	game::RegisterGameClasses();
	std::minstd_rand random(28);
	size_t readers = 0;
	for (size_t index = 0; index < ecs::Components::Count(); index++) {
		const auto &type = ecs::Components::Describe(ecs::ComponentId{static_cast<uint32_t>(index)});
		if (!type.Serialisable || type.Size == 0 || type.Read == nullptr || type.Write == nullptr) continue;
		INFO("component: " << type.Name.Text());
		readers++;

		Row plain(type);
		const std::vector<std::byte> whole = Written(type, plain);
		for (size_t length = 0; length < whole.size(); length += 1 + whole.size() / 64)
			Offer(type, std::span(whole).first(length));
		for (size_t round = 0; round < 64; round++)
			Offer(type, Damaged(whole, random));
		for (const std::byte filler : {std::byte{0}, std::byte{1}, std::byte{4}, std::byte{0xFF}})
			Offer(type, std::vector<std::byte>(512, filler));
	}
	CHECK(readers > 200);
}

TEST_CASE("a component's count is checked before it is believed", "[game][security]") {
	game::RegisterGameClasses();
	const auto read = [](std::string_view name, std::span<const std::byte> bytes) {
		const auto &type = ecs::Components::Describe(ecs::Components::Find(core::Name(name)));
		Row row(type);
		core::ByteReader reader(bytes);
		type.Read(reader, row.Data(), 1);
		return !reader.Failed();
	};

	// A mesh that says four billion vertices in four bytes, and one whose
	// triangle points past the vertices it has.
	core::ByteWriter huge;
	huge.WriteUInt32(0xFFFFFFFFu);
	CHECK_FALSE(read("scene.EditableMesh", huge.Bytes()));
	{
		const auto &type = ecs::Components::Describe(ecs::Components::Of<scene::EditableMesh>());
		Row row(type);
		auto &mesh = *static_cast<scene::EditableMesh *>(row.Data());
		mesh.Positions.assign(3, {});
		mesh.Normals.assign(3, {});
		mesh.UVs.assign(3, {});
		mesh.Colours.assign(3, {});
		mesh.Alphas.assign(3, 0.0f);
		mesh.Indices = {0, 1, 2};
		CHECK(read("scene.EditableMesh", Written(type, row)));
		mesh.Indices = {0, 1, 3};
		CHECK_FALSE(read("scene.EditableMesh", Written(type, row)));
	}

	// A bus payload, which a snapshot carries inside a world's mailbox.
	world::Envelope envelope;
	envelope.Payload.assign(8, std::byte{7});
	core::ByteWriter writer;
	world::WriteEnvelope(writer, envelope);
	std::vector<std::byte> bytes(writer.Bytes().begin(), writer.Bytes().end());
	for (size_t at = bytes.size() - 12; at < bytes.size() - 8; at++)
		bytes[at] = std::byte{0xFF};
	core::ByteReader reader(bytes);
	const world::Envelope lying = world::ReadEnvelope(reader);
	CHECK(reader.Failed());
	CHECK(lying.Payload.capacity() == 0);
}

TEST_CASE("play messages survive a peer that invents them", "[game][security][fuzz]") {
	game::RegisterGameClasses();
	const auto offer = [](std::span<const std::byte> bytes) {
		game::PlayerMotion motion;
		(void)game::DecodePlayerMotion(bytes, motion);
		game::JoinNotice notice;
		(void)game::DecodeJoinNotice(bytes, notice);
		game::MoveInput move;
		(void)game::DecodeMoveInput(bytes, move);
		game::TeleportRequest request;
		(void)game::DecodeTeleportRequest(bytes, request);
		game::TeleportRequestResult result;
		(void)game::DecodeTeleportResult(bytes, result);
		game::TeleportHandoff handoff;
		(void)game::DecodeTeleportHandoff(bytes, handoff);
		game::TeleportClaim claim;
		(void)game::DecodeTeleportClaim(bytes, claim);
		script::TeleportNotice told;
		(void)game::DecodeTeleportNotice(bytes, told);
		game::PortalSessionMessage session;
		if (game::DecodePortalSession(bytes, session)) (void)game::EncodePortalSession(session);
		game::ContentDirectory directory;
		(void)game::DecodeContentDirectory(bytes, directory);
		game::ContentRouteRequest route;
		(void)game::DecodeContentRequest(bytes, route);
		game::ContentChunk chunk;
		(void)game::DecodeContentChunk(bytes, chunk);
		game::ContentRefusal refusal;
		(void)game::DecodeContentRefusal(bytes, refusal);
		script::TextChatSendRequest said;
		(void)game::DecodeTextChatSend(bytes, said);
		script::TextChatMessage heard;
		(void)game::DecodeTextChatMessage(bytes, heard);
		std::string locale;
		(void)game::DecodeViewerLocale(bytes, locale);
		std::vector<physics::LimbPose> pose;
		(void)game::DecodeLimbPose(bytes, pose);
		scene::ToolActivationRequest use;
		(void)game::DecodeToolActivation(bytes, use);
	};

	game::TeleportRequest ask;
	ask.Id = 1;
	ask.Place = "arena";
	game::ContentDirectory origins;
	origins.Endpoints = {{"near", "http", "http://127.0.0.1:1"}};
	script::TextChatMessage line;
	line.Id = 1;
	line.Channel = "all";
	line.Text = "hello";

	std::vector<std::vector<std::byte>> known;
	known.push_back(game::EncodeMoveInput({}));
	known.push_back(game::EncodeTeleportRequest(ask));
	known.push_back(game::EncodeTeleportResult({.Id = 1, .Message = "no"}));
	known.push_back(game::EncodeContentDirectory(origins));
	known.push_back(
		game::EncodeContentChunk({.Ticket = 1, .TotalBytes = 4, .Bytes = std::vector<std::byte>(4)})
	);
	known.push_back(game::EncodeTextChatSend({"all", "hello"}));
	known.push_back(game::EncodeTextChatMessage(line));
	known.push_back(game::EncodeViewerLocale("en-gb"));
	game::PortalSessionMessage ready;
	ready.Kind = game::PortalSessionKind::Ready;
	ready.Attempt = 1;
	ready.World = "arena";
	ready.Player = ecs::Entity{1};
	known.push_back(game::EncodePortalSession(ready));

	std::minstd_rand random(28);
	for (const auto &whole : known) {
		REQUIRE_FALSE(whole.empty());
		for (size_t length = 0; length <= whole.size(); length++)
			offer(std::span(whole).first(length));
		for (size_t round = 0; round < 400; round++)
			offer(Damaged(whole, random));
	}
	// Every tag in front of noise, so a decoder with no sample above is met too.
	for (size_t tag = 0; tag < 256; tag++) {
		for (size_t round = 0; round < 16; round++) {
			std::vector<std::byte> bytes(1 + random() % 200);
			for (std::byte &value : bytes)
				value = static_cast<std::byte>(random() % (round % 2 == 0 ? 256 : 4));
			bytes.front() = static_cast<std::byte>(tag);
			offer(bytes);
		}
	}
	SUCCEED("nothing above crashed");
}
