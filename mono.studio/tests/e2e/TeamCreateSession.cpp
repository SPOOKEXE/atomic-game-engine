// Two editors build one scene together over a team create session.
//
// A host and a guest join over real loopback transports, and every step below
// is something one of them does in the editor: insert, record a group, cancel
// one, resize, delete, undo and redo, and finally edit what the other made.
// Each step checks what crossed, what the far side now holds, and that neither
// history takes in the other's work. Only a path crosses, so the last step
// works only if identity survives a rebuild at both ends.

#include "../EditSession.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

TEST_SUITE_ID("studio.e2e.team-create-session")
TEST_TIER("e2e")
TEST_DEPENDS("studio.editstream")
TEST_DEPENDS("studio.commands")
TEST_DEPENDS("engine.replication.usermessages")

using editsession::Fixture;
using editsession::Session;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using studio::FinishOperation;

TEST_CASE("two editors build one scene together", "[studio][editstream][e2e]") {
	Fixture jobs;
	Session session;
	editsession::Editor &host = session.Host;
	editsession::Editor &guest = session.Guest;

	// Joining. A host needs nobody's permission to edit its own document.
	CHECK(session.HostStream->Hosting());
	CHECK_FALSE(session.GuestStream->Hosting());
	CHECK(session.HostStream->Connected());
	REQUIRE(session.Connect());
	CHECK(session.GuestStream->Connected());
	CHECK(session.HostStream->Editors() == 2);

	// An empty group is not a message: a peer would wake up to apply nothing.
	CHECK_FALSE(session.HostStream->Publish(0, {}, session.Now));
	CHECK(session.HostStream->Counters().Sent == 0);

	const Entity hostWorkspace = host.Workspace();
	const Entity guestWorkspace = guest.Workspace();
	const size_t baseline = guest.ChildCount(guestWorkspace);
	REQUIRE(host.ChildCount(hostWorkspace) == baseline);

	// The host inserts a part and it arrives, outside the guest's undo stack:
	// Ctrl+Z is a promise about what you did, not what a colleague did.
	const Entity part = host.Insert(hostWorkspace, "Part");
	session.Settle();
	CHECK(guest.ChildCount(guestWorkspace) == baseline + 1);
	CHECK(guest.Find({"Workspace", "Part"}) != NULL_ENTITY);
	CHECK(session.HostStream->Counters().Sent == 1);
	CHECK(session.GuestStream->Counters().Received == 1);
	CHECK(session.GuestStream->Counters().Applied == 1);
	CHECK(guest.Log.Depth() == 0);

	// The guest inserts one, and the host relays what it applied, which keeps
	// the ordering one process's rather than an argument between guests.
	guest.Insert(guestWorkspace, "FromGuest");
	session.Settle();
	CHECK(host.Find({"Workspace", "FromGuest"}) != NULL_ENTITY);
	CHECK(host.Log.Depth() == 1);
	CHECK(session.HostStream->Counters().Received == 1);
	CHECK(session.HostStream->Counters().Relayed == 1);

	// A recording crosses whole, as one message, once it commits. Half of a
	// group is a state its author never saw.
	uint64_t sent = session.HostStream->Counters().Sent;
	const uint64_t applied = session.GuestStream->Counters().Applied;
	const auto recording = host.Log.TryBeginRecording("Insert three");
	REQUIRE(recording.has_value());
	host.Insert(hostWorkspace, "A");
	const Entity doomed = host.Insert(hostWorkspace, "B");
	host.Insert(hostWorkspace, "C");
	CHECK(session.HostStream->Counters().Sent == sent);
	session.Settle();
	CHECK(guest.ChildCount(guestWorkspace) == baseline + 2);
	REQUIRE(host.Log.FinishRecording(*recording, FinishOperation::Commit));
	session.Settle();
	CHECK(session.HostStream->Counters().Sent == sent + 1);
	CHECK(session.GuestStream->Counters().Applied == applied + 3);
	CHECK(guest.ChildCount(guestWorkspace) == baseline + 5);

	// A cancelled recording reaches nobody: the rollback already put
	// everything back, and telling a peer would describe a state that never
	// existed anywhere.
	sent = session.HostStream->Counters().Sent;
	const auto abandoned = host.Log.TryBeginRecording("Abandoned");
	REQUIRE(abandoned.has_value());
	host.Insert(hostWorkspace, "D");
	host.Insert(hostWorkspace, "E");
	REQUIRE(host.Log.FinishRecording({}, FinishOperation::Cancel));
	session.Settle();
	CHECK(session.HostStream->Counters().Sent == sent);
	CHECK(guest.ChildCount(guestWorkspace) == baseline + 5);
	CHECK(host.ChildCount(hostWorkspace) == baseline + 5);

	// A property write crosses with its value, and so do its undo and redo.
	const float original = host.SizeOf(part);
	host.Resize(part, 7.0f);
	session.Settle();
	CHECK(guest.SizeOf(guest.Find({"Workspace", "Part"})) == 7.0f);
	REQUIRE(host.Log.Undo());
	session.Settle();
	CHECK(guest.SizeOf(guest.Find({"Workspace", "Part"})) == original);
	REQUIRE(host.Log.Redo());
	session.Settle();
	CHECK(guest.SizeOf(guest.Find({"Workspace", "Part"})) == 7.0f);

	// A destroy takes the right instance, and its undo brings it back.
	host.Destroy(doomed, "B");
	session.Settle();
	CHECK(guest.ChildCount(guestWorkspace) == baseline + 4);
	CHECK(guest.Find({"Workspace", "B"}) == NULL_ENTITY);
	CHECK(guest.Find({"Workspace", "A"}) != NULL_ENTITY);
	REQUIRE(host.Log.Undo());
	session.Settle();
	CHECK(guest.Find({"Workspace", "B"}) != NULL_ENTITY);
	REQUIRE(host.Log.Redo());
	session.Settle();
	CHECK(guest.Find({"Workspace", "B"}) == NULL_ENTITY);
	CHECK(host.Find({"Workspace", "A"}) != NULL_ENTITY);

	// Undoing a create removes it from the peer, and redoing restores it.
	host.Insert(hostWorkspace, "Late");
	session.Settle();
	REQUIRE(guest.Find({"Workspace", "Late"}) != NULL_ENTITY);
	REQUIRE(host.Log.Undo());
	session.Settle();
	CHECK(guest.Find({"Workspace", "Late"}) == NULL_ENTITY);
	REQUIRE(host.Log.Redo());
	session.Settle();
	CHECK(guest.Find({"Workspace", "Late"}) != NULL_ENTITY);

	// The host's reversals are somebody else's edits at the guest.
	CHECK(guest.Log.Depth() == 1);
	CHECK(session.GuestStream->Counters().Undelivered == 0);

	// The guest edits what the host made. Creating holds what was made, so
	// the host's hold lapses first, in steps, because a link has an idle
	// timeout as well as a hold.
	for (double elapsed = 0.0; elapsed < 20.0; elapsed += 0.5) {
		session.Now += 0.5;
		session.Settle(2);
	}
	const size_t hostDepth = host.Log.Depth();
	const Entity theirs = guest.Find({"Workspace", "Part"});
	REQUIRE(theirs != NULL_ENTITY);
	guest.Resize(theirs, 3.0f);
	session.Settle();
	CHECK(host.SizeOf(part) == 3.0f);

	const uint64_t guestSent = session.GuestStream->Counters().Sent;
	guest.Destroy(theirs, "Part");
	session.Settle();
	CHECK(session.GuestStream->Counters().Sent == guestSent + 1);
	CHECK(session.GuestStream->Counters().Undelivered == 0);
	CHECK(host.Find({"Workspace", "Part"}) == NULL_ENTITY);

	// Neither editor's history holds the other's work.
	CHECK(guest.Log.Depth() == 3);
	CHECK(host.Log.Depth() == hostDepth);
}
