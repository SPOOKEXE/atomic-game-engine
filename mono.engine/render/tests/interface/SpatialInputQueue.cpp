#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/SpatialInputQueue.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>

TEST_SUITE_ID("engine.render.spatialinputqueue")

using namespace engine;
using namespace engine::render;

namespace {
	struct DiscardLog {
		struct Entry {
			uint64_t Host = 0, Sequence = 0;
			std::byte Value{};
			SpatialInputQueue::DiscardReason Reason{};
		};
		std::array<Entry, 16> Entries{};
		size_t Count = 0;
	};
	thread_local DiscardLog *CurrentDiscards = nullptr;
	void CaptureDiscard(
		uint64_t host,
		uint64_t sequence,
		std::span<const std::byte> payload,
		SpatialInputQueue::DiscardReason reason
	) {
		if (CurrentDiscards && CurrentDiscards->Count < CurrentDiscards->Entries.size()) {
			auto &entry = CurrentDiscards->Entries[CurrentDiscards->Count++];
			entry = {host, sequence, payload.empty() ? std::byte{} : payload.front(), reason};
		}
	}
	void ThrowDiscard(uint64_t, uint64_t, std::span<const std::byte>, SpatialInputQueue::DiscardReason) {
		throw 1;
	}
	struct DiscardCapture {
		DiscardLog Log;
		DiscardCapture() {
			CurrentDiscards = &Log;
		}
		~DiscardCapture() {
			CurrentDiscards = nullptr;
		}
	};

	struct FakeDepth : SpatialInputDepth {
		SpatialDepthFrameStatus FrameStatus = SpatialDepthFrameStatus::Unknown;
		SpatialDepthReadbackStatus ReadStatus = SpatialDepthReadbackStatus::Pending;
		SpatialDepthFrameInfo Frame;
		float Depth = 1.0f;
		int Queued = 0, Cancelled = 0;
		bool CanCancel = true;
		SpatialDepthFrameStatus Status(SpatialDepthFrameKey) override {
			return FrameStatus;
		}
		std::optional<SpatialDepthFrameInfo> Info(SpatialDepthFrameKey) override {
			return Frame;
		}
		uint64_t Queue(SpatialDepthFrameKey, uint32_t, uint32_t) override {
			++Queued;
			return 123;
		}
		SpatialDepthReadbackResult Take(SpatialDepthFrameKey key, uint64_t) override {
			return {ReadStatus, key, Depth};
		}
		bool Cancel(SpatialDepthFrameKey, uint64_t) override {
			++Cancelled;
			return CanCancel;
		}
	};

	gui::PointerFrame MakeScreenFrame() {
		gui::RegisterGuiClasses();
		ecs::Store store("queue fixture");
		const auto collector = store.CreateInstance(gui::GuiClass("ScreenGui"), "collector");
		const auto button = store.CreateInstance(gui::GuiClass("TextButton"), "button");
		store.SetParent(button, collector);
		gui::DrawList list;
		list.CanvasSize = {800, 600};
		gui::DrawCommand command;
		command.Source = button;
		command.Collector = collector;
		command.Bounds = {{0, 0}, {100, 100}};
		command.Clip = command.Bounds;
		list.Commands.push_back(command);
		gui::Router router;
		return router.CapturePointerFrame(store, list);
	}

	gui::PointerFrame MakeSpatialFrame(bool interactive = true) {
		gui::RegisterGuiClasses();
		ecs::Store store("spatial queue fixture");
		const auto collector = store.CreateInstance(gui::GuiClass("SurfaceGui"), "collector");
		const auto button = store.CreateInstance(gui::GuiClass("TextButton"), "button");
		store.SetParent(button, collector);
		gui::SpatialCanvas canvas;
		canvas.Origin = {-1, -1, .5f};
		canvas.AxisX = {2, 0, 0};
		canvas.AxisY = {0, 2, 0};
		canvas.Normal = {0, 0, -1};
		canvas.Size = {100, 100};
		canvas.Interactive = interactive;
		store.Set<gui::SpatialCanvas>(collector, canvas);
		gui::DrawList list;
		list.CanvasSize = {800, 600};
		gui::DrawCommand command;
		command.Source = button;
		command.Collector = collector;
		command.Bounds = {{0, 0}, {100, 100}};
		command.Clip = command.Bounds;
		list.Commands.push_back(command);
		gui::Router router;
		return router.CapturePointerFrame(store, list);
	}

	gui::Screen ViewportScreen() {
		gui::Screen screen;
		screen.Width = 800;
		screen.Height = 600;
		return screen;
	}

	// Stages a screen-only frame as sequence 1 for host 41 on viewport 7, publishes it, and
	// returns its store identity for SealBatch.
	uint64_t PublishScreen(SpatialInputQueue &queue) {
		auto frame = MakeScreenFrame();
		const auto store = frame.StoreIdentity();
		REQUIRE(queue.Stage(1, std::move(frame), 7, 41, {}));
		FrameResult presented;
		presented.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		presented.SpatialSnapshotSequence = 1;
		REQUIRE(queue.Publish(presented, 7));
		return store;
	}

	// Stages a SurfaceGui frame as sequence 1 for `host` on viewport 7 with a ready 800 x 600
	// scene depth frame, publishes it, and returns its store identity.
	uint64_t
	PublishSpatial(SpatialInputQueue &queue, FakeDepth &depth, uint64_t host, bool interactive = true) {
		auto frame = MakeSpatialFrame(interactive);
		const auto store = frame.StoreIdentity();
		REQUIRE(queue.Stage(1, std::move(frame), 7, host, ViewportScreen()));
		depth.FrameStatus = SpatialDepthFrameStatus::Ready;
		depth.Frame.Key = {1, store, 7, 9};
		depth.Frame.SnapshotSequence = 1;
		depth.Frame.Width = 800;
		depth.Frame.Height = 600;
		FrameResult presented;
		presented.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		presented.SpatialSnapshotSequence = 1;
		presented.SpatialDepth = depth.Frame.Key;
		REQUIRE(queue.Publish(presented, 7));
		return store;
	}

	// Polls the head, requires `state`, and acknowledges it.
	SpatialInputQueue::Result
	PollAcknowledge(SpatialInputQueue &queue, FakeDepth &depth, SpatialInputQueue::Status state) {
		auto result = queue.Poll(depth);
		REQUIRE(result.State == state);
		REQUIRE(queue.Acknowledge(result.Event));
		return result;
	}

	gui::Pointer PointerAt(float x, float y, bool down = false) {
		gui::Pointer pointer;
		pointer.Position = {x, y};
		pointer.Down = down;
		return pointer;
	}
}

using Status = SpatialInputQueue::Status;
using Reason = SpatialInputQueue::DiscardReason;

TEST_CASE("discarded opaque events report each payload once, with its reason", "[render][spatialqueue]") {
	{
		// Cancellation reports every queued payload in order, and Reset does not report again.
		DiscardCapture captured;
		SpatialInputQueue queue;
		FakeDepth depth;
		const auto store = PublishScreen(queue);
		const std::array first{std::byte{1}}, second{std::byte{2}};
		REQUIRE(queue.EnqueueOpaque(1, 41, first, false, 0, CaptureDiscard));
		REQUIRE(queue.EnqueueOpaque(1, 41, second, false, 0, CaptureDiscard));
		REQUIRE(queue.SealBatch(41, store));
		REQUIRE(queue.RequestCancel());
		PollAcknowledge(queue, depth, Status::Cancelled);
		REQUIRE(captured.Log.Count == 2);
		CHECK(captured.Log.Entries[0].Value == std::byte{1});
		CHECK(captured.Log.Entries[1].Value == std::byte{2});
		CHECK(captured.Log.Entries[0].Host == 41);
		CHECK(captured.Log.Entries[0].Sequence == 1);
		CHECK(captured.Log.Entries[0].Reason == Reason::Cancellation);
		REQUIRE(queue.Reset(depth));
		CHECK(captured.Log.Count == 2);
	}
	{
		// A delivered event is not reported; a borrowed one discarded is, and so is one left
		// queued when the queue is destroyed.
		DiscardCapture captured;
		FakeDepth depth;
		{
			SpatialInputQueue queue;
			const auto store = PublishScreen(queue);
			const std::array bytes{std::byte{3}};
			REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
			REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
			REQUIRE(queue.SealBatch(41, store));
			REQUIRE(queue.Preflight(depth) == Status::Ready);
			PollAcknowledge(queue, depth, Status::Ready);
			CHECK(captured.Log.Count == 0);
			REQUIRE(queue.Poll(depth).State == Status::Ready);
			REQUIRE(queue.DiscardBorrowed());
			REQUIRE(captured.Log.Count == 1);
			CHECK(captured.Log.Entries[0].Reason == Reason::Borrowed);
			REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
		}
		REQUIRE(captured.Log.Count == 2);
		CHECK(captured.Log.Entries[1].Reason == Reason::Destruction);
	}
	{
		// A throwing observer does not stop the next event's report.
		DiscardCapture captured;
		SpatialInputQueue queue;
		FakeDepth depth;
		const auto store = PublishScreen(queue);
		const std::array bytes{std::byte{8}};
		REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, ThrowDiscard));
		REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
		REQUIRE(queue.SealBatch(41, store));
		REQUIRE(queue.RequestCancel());
		PollAcknowledge(queue, depth, Status::Cancelled);
		REQUIRE(captured.Log.Count == 1);
		CHECK(captured.Log.Entries[0].Value == std::byte{8});
	}
	{
		// A cancellation whose depth readback refuses to cancel stays pending and reports
		// nothing until a retry succeeds.
		DiscardCapture captured;
		SpatialInputQueue queue;
		FakeDepth depth;
		const auto store = PublishSpatial(queue, depth, 41);
		REQUIRE(queue.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
		const std::array bytes{std::byte{12}};
		REQUIRE(queue.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
		REQUIRE(queue.SealBatch(41, store));
		REQUIRE(queue.Preflight(depth) == Status::Pending);
		depth.CanCancel = false;
		REQUIRE(queue.RequestCancel());
		CHECK(queue.Poll(depth).State == Status::Pending);
		CHECK(captured.Log.Count == 0);
		depth.CanCancel = true;
		PollAcknowledge(queue, depth, Status::Cancelled);
		REQUIRE(captured.Log.Count == 1);
		CHECK(captured.Log.Entries[0].Reason == Reason::Cancellation);
		CHECK(captured.Log.Entries[0].Value == std::byte{12});
		REQUIRE(queue.Reset(depth));
		CHECK(captured.Log.Count == 1);
	}
	{
		// An opaque record tied to a pointer gesture is revoked with that gesture.
		DiscardCapture captured;
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		q.ObservePhysicalPrimary(true);
		uint64_t generation = 0;
		REQUIRE(q.EnqueuePointer(1, {}, PointerAt(20, 20, true), 41, false, &generation));
		REQUIRE(generation != 0);
		REQUIRE(q.SealBatch(41, id));
		const std::array bytes{std::byte{1}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes, false, generation, CaptureDiscard));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.RequestCancel());
		PollAcknowledge(q, depth, Status::Cancelled);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		REQUIRE(q.Poll(depth).State == Status::BatchEnd);
		REQUIRE(captured.Log.Count == 1);
		CHECK(captured.Log.Entries[0].Reason == Reason::Revoked);
	}
}

TEST_CASE(
	"sealed batches keep host barriers and retiring a host keeps the others", "[render][spatialqueue]"
) {
	{
		// Each seal is its own batch, ended by a BatchEnd.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		REQUIRE(q.EnqueuePointer(1, {}, PointerAt(20, 20), 41));
		REQUIRE(q.SealBatch(41, id));
		const std::array bytes{std::byte{2}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		const auto first = PollAcknowledge(q, depth, Status::Ready);
		const auto end = PollAcknowledge(q, depth, Status::BatchEnd);
		CHECK(end.Batch == first.Batch);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		const auto next = q.Poll(depth);
		REQUIRE(next.State == Status::Ready);
		CHECK(next.Type == SpatialInputQueue::Kind::Opaque);
		CHECK(next.Batch != first.Batch);
	}
	{
		// Interleaved hosts seal only their own contiguous events, in arrival order.
		SpatialInputQueue q;
		FakeDepth depth;
		auto a = MakeScreenFrame();
		auto b = MakeScreenFrame();
		const auto aid = a.StoreIdentity();
		const auto bid = b.StoreIdentity();
		REQUIRE(q.Stage(1, std::move(a), 7, 41, {}));
		REQUIRE(q.Stage(2, std::move(b), 8, 42, {}));
		FrameResult p;
		p.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		p.SpatialSnapshotSequence = 1;
		REQUIRE(q.Publish(p, 7));
		p.SpatialSnapshotSequence = 2;
		REQUIRE(q.Publish(p, 8));
		const std::array bytes{std::byte{1}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.EnqueueOpaque(2, 42, bytes));
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.SealBatch(41, aid));
		REQUIRE(q.SealBatch(42, bid));
		REQUIRE(q.SealBatch(41, aid));
		for (const auto host : {41u, 42u, 41u}) {
			REQUIRE(q.Preflight(depth) == Status::Ready);
			CHECK(PollAcknowledge(q, depth, Status::Ready).HostToken == host);
			PollAcknowledge(q, depth, Status::BatchEnd);
		}
	}
	{
		// Retiring the old host on a viewport keeps the replacement's frame.
		SpatialInputQueue q;
		FakeDepth depth;
		auto old = MakeScreenFrame();
		auto fresh = MakeScreenFrame();
		const auto id = fresh.StoreIdentity();
		REQUIRE(q.Stage(1, std::move(old), 7, 41, {}));
		REQUIRE(q.Stage(2, std::move(fresh), 7, 42, {}));
		FrameResult p;
		p.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		p.SpatialSnapshotSequence = 2;
		REQUIRE(q.Publish(p, 7));
		REQUIRE(q.RetireHost(depth, 41, 7));
		REQUIRE(q.EnqueuePointer(2, {}, PointerAt(20, 20), 42));
		REQUIRE(q.SealBatch(42, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::Ready);
	}
	{
		// A capacity failure belongs to no host's events, so retiring the frame owner does not
		// wait for it, and it is still delivered afterwards.
		SpatialInputQueue q;
		FakeDepth depth;
		for (uint64_t sequence = 1; sequence <= SpatialInputQueue::MAX_FRAMES; ++sequence)
			REQUIRE(q.Stage(sequence, MakeScreenFrame(), 7, 41, {}));
		CHECK_FALSE(q.Stage(SpatialInputQueue::MAX_FRAMES + 1, MakeScreenFrame(), 7, 41, {}));
		REQUIRE(q.HasPending());
		CHECK(q.RetireHost(depth, 41, 7));
		PollAcknowledge(q, depth, Status::Cancelled);
		CHECK(q.Stage(SpatialInputQueue::MAX_FRAMES + 2, MakeScreenFrame(), 7, 42, {}));
	}
	{
		// Retirement retries a refused readback cancellation and reports the discard only once
		// it succeeds; the other host's batch still runs.
		DiscardCapture captured;
		SpatialInputQueue q;
		FakeDepth depth;
		auto old = MakeSpatialFrame();
		auto fresh = MakeScreenFrame();
		const auto oid = old.StoreIdentity();
		const auto fid = fresh.StoreIdentity();
		REQUIRE(q.Stage(1, std::move(old), 7, 41, ViewportScreen()));
		REQUIRE(q.Stage(2, std::move(fresh), 7, 42, {}));
		depth.FrameStatus = SpatialDepthFrameStatus::Ready;
		depth.Frame.Key = {1, oid, 7, 9};
		depth.Frame.SnapshotSequence = 1;
		depth.Frame.Width = 800;
		depth.Frame.Height = 600;
		FrameResult p;
		p.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		p.SpatialSnapshotSequence = 1;
		p.SpatialDepth = depth.Frame.Key;
		REQUIRE(q.Publish(p, 7));
		p.SpatialSnapshotSequence = 2;
		p.SpatialDepth = {};
		REQUIRE(q.Publish(p, 7));
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
		const std::array bytes{std::byte{3}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
		REQUIRE(q.SealBatch(41, oid));
		REQUIRE(q.EnqueueOpaque(2, 42, bytes));
		REQUIRE(q.SealBatch(42, fid));
		REQUIRE(q.Preflight(depth) == Status::Pending);
		depth.CanCancel = false;
		CHECK_FALSE(q.RetireHost(depth, 41, 7));
		CHECK(captured.Log.Count == 0);
		depth.CanCancel = true;
		REQUIRE(q.RetireHost(depth, 41, 7));
		REQUIRE(captured.Log.Count == 1);
		CHECK(captured.Log.Entries[0].Reason == Reason::HostRetired);
		CHECK(depth.Cancelled == 2);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		const auto event = q.Poll(depth);
		REQUIRE(event.State == Status::Ready);
		CHECK(event.HostToken == 42);
	}
}

TEST_CASE("a cancelled contact stays cancelled until the physical release", "[render][spatialqueue]") {
	{
		// Activating with the button already held suppresses contact until it is released.
		SpatialInputQueue q;
		REQUIRE(q.BeginPhysicalTracking(true));
		CHECK(q.SuppressingContact());
		q.ObservePhysicalPrimary(true);
		CHECK(q.SuppressingContact());
		q.ObservePhysicalPrimary(false);
		CHECK_FALSE(q.SuppressingContact());
	}
	{
		// A resize that invalidates the held contact cancels it, then a second cancellation
		// with Down false arrives on the physical release.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		const auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::Ready);
		PollAcknowledge(q, depth, Status::BatchEnd);
		gui::Screen resized;
		resized.Width += 1;
		CHECK_FALSE(q.EnqueuePointer(1, resized, pointer, 41));
		CHECK(PollAcknowledge(q, depth, Status::Cancelled).Pointer.Down);
		CHECK(q.SuppressingContact());
		q.ObservePhysicalPrimary(false);
		CHECK_FALSE(PollAcknowledge(q, depth, Status::Cancelled).Pointer.Down);
		CHECK_FALSE(q.SuppressingContact());
	}
	{
		// Samples of the cancelled contact queued behind the cancellation do not restart it;
		// a new press after release does.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		pointer.Down = false;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::Ready);
		REQUIRE(q.RequestCancel());
		PollAcknowledge(q, depth, Status::Cancelled);
		PollAcknowledge(q, depth, Status::BatchEnd);
		q.ObservePhysicalPrimary(false);
		PollAcknowledge(q, depth, Status::Cancelled);
		for (int i = 0; i < 2; ++i) {
			REQUIRE(q.Preflight(depth) == Status::Ready);
			PollAcknowledge(q, depth, Status::BatchEnd);
		}
		q.ObservePhysicalPrimary(true);
		pointer.Down = true;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::Ready);
	}
	{
		// Cancelling during an opaque prefix revokes the contact discarded with it.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		const std::array bytes{std::byte{1}};
		const auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.RequestCancel());
		PollAcknowledge(q, depth, Status::Cancelled);
		PollAcknowledge(q, depth, Status::BatchEnd);
		q.ObservePhysicalPrimary(false);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::BatchEnd);
	}
	{
		// An authoring release tagged with the cancelled contact's generation is dropped with it.
		SpatialInputQueue queue;
		FakeDepth depth;
		const auto id = PublishScreen(queue);
		auto pointer = PointerAt(20, 20, true);
		queue.ObservePhysicalPrimary(true);
		uint64_t generation = 0;
		REQUIRE(queue.EnqueuePointer(1, {}, pointer, 41, false, &generation));
		REQUIRE(generation);
		REQUIRE(queue.SealBatch(41, id));
		queue.ObservePhysicalPrimary(false);
		pointer.Down = false;
		REQUIRE(queue.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(queue.SealBatch(41, id));
		REQUIRE(queue.EnqueuePointer(1, {}, pointer, 41, true, nullptr, generation));
		REQUIRE(queue.SealBatch(41, id));
		REQUIRE(queue.RequestCancel());
		PollAcknowledge(queue, depth, Status::Cancelled);
		PollAcknowledge(queue, depth, Status::BatchEnd);
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		PollAcknowledge(queue, depth, Status::BatchEnd);
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		CHECK(queue.Poll(depth).State == Status::BatchEnd);
	}
	{
		// An explicit cancelled sample from one viewport revokes the held contact's later
		// samples on a replacement viewport.
		SpatialInputQueue q;
		FakeDepth depth;
		auto old = MakeScreenFrame();
		auto replacement = MakeScreenFrame();
		const auto a = old.StoreIdentity();
		const auto b = replacement.StoreIdentity();
		REQUIRE(q.Stage(1, std::move(old), 7, 41, {}));
		REQUIRE(q.Stage(2, std::move(replacement), 8, 42, {}));
		FrameResult p;
		p.SpatialSnapshot = SpatialSnapshotStatus::Ready;
		p.SpatialSnapshotSequence = 1;
		REQUIRE(q.Publish(p, 7));
		p.SpatialSnapshotSequence = 2;
		REQUIRE(q.Publish(p, 8));
		auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		uint64_t generation = 0;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41, false, &generation));
		REQUIRE(q.SealBatch(41, a));
		pointer.Cancelled = true;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41, false, nullptr, generation));
		REQUIRE(q.SealBatch(41, a));
		pointer.Cancelled = false;
		REQUIRE(q.EnqueuePointer(2, {}, pointer, 42));
		REQUIRE(q.SealBatch(42, b));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::Ready);
		CHECK(q.HasContact());
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		REQUIRE(PollAcknowledge(q, depth, Status::Ready).Pointer.Cancelled);
		CHECK(q.SuppressingContact());
		PollAcknowledge(q, depth, Status::BatchEnd);
		q.ObservePhysicalPrimary(false);
		PollAcknowledge(q, depth, Status::Cancelled);
		CHECK_FALSE(q.HasContact());
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::BatchEnd);
	}
}

TEST_CASE("a newer contact survives cancellation of an older one", "[render][spatialqueue]") {
	{
		// The older contact is released and a new one pressed before RequestCancel runs.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		q.ObservePhysicalPrimary(false);
		pointer.Down = false;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		q.ObservePhysicalPrimary(true);
		pointer.Down = true;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.RequestCancel());
		CHECK_FALSE(PollAcknowledge(q, depth, Status::Cancelled).Pointer.Down);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::Ready);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		q.ObservePhysicalPrimary(false);
		pointer.Down = false;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(PollAcknowledge(q, depth, Status::Ready).Pointer.Down);
		const auto up = q.Poll(depth);
		REQUIRE(up.State == Status::Ready);
		CHECK_FALSE(up.Pointer.Down);
	}
	{
		// The same with an explicit cancelled sample in place of RequestCancel.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishScreen(q);
		auto pointer = PointerAt(20, 20, true);
		q.ObservePhysicalPrimary(true);
		uint64_t generation = 0;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41, false, &generation));
		REQUIRE(q.SealBatch(41, id));
		pointer.Cancelled = true;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41, false, nullptr, generation));
		REQUIRE(q.SealBatch(41, id));
		pointer.Cancelled = false;
		pointer.Down = false;
		q.ObservePhysicalPrimary(false);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		pointer.Down = true;
		q.ObservePhysicalPrimary(true);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		for (int i = 0; i < 2; ++i) {
			REQUIRE(q.Preflight(depth) == Status::Ready);
			const auto event = PollAcknowledge(q, depth, Status::Ready);
			if (i == 1) {
				CHECK(event.Pointer.Cancelled);
				CHECK_FALSE(event.Pointer.Down);
			}
			PollAcknowledge(q, depth, Status::BatchEnd);
		}
		CHECK_FALSE(q.SuppressingContact());
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(PollAcknowledge(q, depth, Status::Ready).Pointer.Down);
		PollAcknowledge(q, depth, Status::BatchEnd);
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		q.ObservePhysicalPrimary(false);
		pointer.Down = false;
		REQUIRE(q.EnqueuePointer(1, {}, pointer, 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		PollAcknowledge(q, depth, Status::Ready);
		const auto release = q.Poll(depth);
		REQUIRE(release.State == Status::Ready);
		CHECK_FALSE(release.Pointer.Down);
	}
}

TEST_CASE("spatial picks wait for valid scene depth and nothing else does", "[render][spatialqueue]") {
	{
		// Preflight queues the readback and holds the batch until it is ready.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 12);
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 12));
		REQUIRE(q.SealBatch(12, id));
		CHECK(q.Preflight(depth) == Status::Pending);
		CHECK(depth.Queued == 1);
		CHECK(q.Poll(depth).State == Status::Pending);
		depth.ReadStatus = SpatialDepthReadbackStatus::Ready;
		REQUIRE(q.Preflight(depth) == Status::Ready);
		const auto result = q.Poll(depth);
		REQUIRE(result.State == Status::Ready);
		CHECK(result.Pointer.Collector != ecs::NULL_ENTITY);
	}
	{
		// Opaque input on the same frame does not queue a readback.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 41);
		const std::array bytes{std::byte{1}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.SealBatch(41, id));
		depth.FrameStatus = SpatialDepthFrameStatus::Pending;
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::Ready);
		CHECK(depth.Queued == 0);
	}
	{
		// A depth outside [0, 1] cancels rather than falling through to a pick.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 41);
		depth.ReadStatus = SpatialDepthReadbackStatus::Ready;
		depth.Depth = 2.0f;
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		CHECK(q.Poll(depth).State == Status::Cancelled);
	}
	{
		// Cancellation is allowed while a readback is pending, and cancels the readback.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 41);
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Pending);
		REQUIRE(q.RequestCancel());
		CHECK(q.Preflight(depth) == Status::Ready);
		REQUIRE(q.Poll(depth).State == Status::Cancelled);
		CHECK(depth.Cancelled == 1);
	}
	{
		// Authoring selects a visible spatial control even when it is not interactive.
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 41, false);
		depth.ReadStatus = SpatialDepthReadbackStatus::Ready;
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41, true));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		const auto selected = q.Poll(depth);
		REQUIRE(selected.State == Status::Ready);
		CHECK(selected.Authoring);
		CHECK_FALSE(selected.Pointer.ScreenOnly);
		CHECK(selected.Pointer.Collector != ecs::NULL_ENTITY);
	}
	{
		// Authoring selection on a screen frame ignores a runtime spatial capture.
		SpatialInputQueue queue;
		FakeDepth depth;
		const auto id = PublishScreen(queue);
		REQUIRE(queue.EnqueuePointer(1, {}, PointerAt(20, 20), 41, true));
		REQUIRE(queue.SealBatch(41, id));
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		const auto result = queue.Poll(depth, ecs::Entity{123}, true);
		CHECK(result.State == Status::Ready);
		CHECK(result.Authoring);
		CHECK(result.Pointer.ScreenOnly);
	}
}

TEST_CASE("depth preflight respects bounded slots and drains out of order", "[render][spatialqueue]") {
	// Eight readback slots; odd tokens up to 8 stay pending until All, so completions arrive
	// out of order and the queue must still deliver in FIFO order.
	struct SlotDepth final : FakeDepth {
		uint64_t Next = 1;
		std::vector<uint64_t> Started;
		bool Ready = false, All = false;
		uint64_t Queue(SpatialDepthFrameKey, uint32_t, uint32_t) override {
			Started.push_back(Next);
			return Next++;
		}
		SpatialDepthReadbackResult Take(SpatialDepthFrameKey key, uint64_t token) override {
			if (!Ready || (!All && token <= 8 && token % 2 == 1))
				return {SpatialDepthReadbackStatus::Pending, key, 0};
			return {SpatialDepthReadbackStatus::Ready, key, 0.8f};
		}
	} depth;
	SpatialInputQueue q;
	const auto id = PublishSpatial(q, depth, 41);
	for (int i = 0; i < 10; ++i)
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
	REQUIRE(q.SealBatch(41, id));
	CHECK(q.Preflight(depth) == Status::Pending);
	CHECK(depth.Started.size() == 8);
	depth.Ready = true;
	CHECK(q.Preflight(depth) == Status::Pending);
	CHECK(depth.Started.size() == 10);
	CHECK(q.Poll(depth).State == Status::Pending);
	depth.All = true;
	REQUIRE(q.Preflight(depth) == Status::Ready);
	for (int i = 0; i < 10; ++i) {
		PollAcknowledge(q, depth, Status::Ready);
	}
}

TEST_CASE(
	"published projection survives depth eviction without bypassing occlusion", "[render][spatialqueue]"
) {
	SpatialInputQueue queue;
	FakeDepth depth;
	auto frame = MakeSpatialFrame();
	const auto store = frame.StoreIdentity();
	ecs::Entity collector;
	gui::SpatialCanvas canvas;
	REQUIRE(frame.SpatialCanvasAt(0, collector, canvas));
	const gui::Screen screen = ViewportScreen();
	REQUIRE(queue.Stage(1, std::move(frame), 7, 12, screen));
	depth.Frame.Key = {1, store, 7, 9};
	depth.Frame.SnapshotSequence = 1;
	depth.Frame.Width = 800;
	depth.Frame.Height = 600;
	FrameResult presented;
	presented.SpatialSnapshot = SpatialSnapshotStatus::Ready;
	presented.SpatialSnapshotSequence = 1;
	presented.SpatialDepth = depth.Frame.Key;
	presented.SpatialDepthProjection = depth.Frame;
	REQUIRE(queue.Publish(presented, 7));
	// Republishing the same sequence cannot replace its retained projection.
	presented.SpatialDepthProjection->Width = 5;
	REQUIRE(queue.Publish(presented, 7));
	presented.SpatialDepthProjection.reset();
	REQUIRE(queue.Publish(presented, 7));
	depth.FrameStatus = SpatialDepthFrameStatus::Unknown;
	SECTION("a held capture projects without retained depth") {
		REQUIRE(queue.EnqueuePointer(1, screen, PointerAt(400, 300, true), 12));
		REQUIRE(queue.SealBatch(12, store));
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		const auto result = queue.Poll(depth, collector, true);
		REQUIRE(result.State == Status::Ready);
		CHECK(result.Pointer.Collector == collector);
		REQUIRE(result.FrameInfo);
		CHECK(result.FrameInfo->Key == depth.Frame.Key);
		CHECK(result.FrameInfo->Width == 800);
		CHECK(depth.Queued == 0);
	}
	SECTION("metadata-only input keeps its projection") {
		const std::array payload{std::byte{1}};
		REQUIRE(queue.EnqueueOpaque(1, 12, payload, true));
		REQUIRE(queue.SealBatch(12, store));
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		const auto result = queue.Poll(depth);
		REQUIRE(result.State == Status::Ready);
		REQUIRE(result.FrameInfo);
		CHECK(result.FrameInfo->Key == depth.Frame.Key);
		CHECK(result.FrameInfo->Width == 800);
	}
	SECTION("a new spatial pick still requires depth") {
		REQUIRE(queue.EnqueuePointer(1, screen, PointerAt(400, 300), 12));
		REQUIRE(queue.SealBatch(12, store));
		REQUIRE(queue.Preflight(depth) == Status::Ready);
		const auto result = queue.Poll(depth);
		CHECK(result.State == Status::Cancelled);
		CHECK(result.Error == SpatialInputQueue::Failure::DepthUnavailable);
	}
}

TEST_CASE(
	"staged frames and their metadata are owned and borrowed only once published", "[render][spatialqueue]"
) {
	SpatialInputQueue q;
	FakeDepth depth;
	auto frame = MakeScreenFrame();
	const auto id = frame.StoreIdentity();
	std::array bytes{std::byte{1}, std::byte{2}};
	SpatialInputQueue::ResolverView view;
	view.Camera.FieldOfViewRadians = 0.8f;
	REQUIRE(q.Stage(1, std::move(frame), 7, 41, {}, view, bytes));
	// The queue copied the metadata, so this write does not reach it.
	bytes[0] = std::byte{9};
	CHECK_FALSE(q.PublishedMetadata(1).has_value());
	CHECK(q.PublishedFrame(1) == nullptr);

	FrameResult p;
	p.SpatialSnapshot = SpatialSnapshotStatus::Ready;
	p.SpatialSnapshotSequence = 1;
	REQUIRE(q.Publish(p, 7));
	const auto meta = q.PublishedMetadata(1);
	REQUIRE(meta);
	REQUIRE(meta->size() == 2);
	CHECK((*meta)[0] == std::byte{1});

	// Published frames can be borrowed for an idle rebase.
	const auto *retained = q.PublishedFrame(1);
	REQUIRE(retained);
	CHECK(retained->StoreIdentity() == id);
	CHECK(q.PublishedFrame(99) == nullptr);

	REQUIRE(q.EnqueueOpaque(1, 41, {}));
	REQUIRE(q.SealBatch(41, id));
	REQUIRE(q.Preflight(depth) == Status::Ready);
	const auto result = q.Poll(depth);
	REQUIRE(result.Resolver);
	CHECK(result.Resolver->Camera.FieldOfViewRadians == 0.8f);
	CHECK(result.FrameMetadata[0] == std::byte{1});
}

TEST_CASE("retained frame objects count toward the queue byte budget", "[render][spatialqueue]") {
	gui::RegisterGuiClasses();
	ecs::Store store("queue byte limit");
	const auto collector = store.CreateInstance(gui::GuiClass("ScreenGui"), "collector");
	const auto button = store.CreateInstance(gui::GuiClass("TextButton"), "button");
	store.SetParent(button, collector);
	gui::DrawList list;
	gui::DrawCommand command;
	command.Source = button;
	command.Collector = collector;
	command.Key.assign(65535, 'x');
	for (size_t i = 0; i < 245; ++i)
		list.Commands.push_back(command);
	gui::Router router;
	auto first = router.CapturePointerFrame(store, list);
	REQUIRE(first.Valid());
	const size_t frameBytes = first.RetainedBytes();
	REQUIRE(frameBytes < SpatialInputQueue::MAX_RETAINED_BYTES / 4);
	const size_t remaining = SpatialInputQueue::MAX_RETAINED_BYTES - 4 * frameBytes;
	REQUIRE(remaining > 3 * 64);
	const size_t each = (remaining > SpatialInputQueue::MAX_FRAME_METADATA_BYTES + 4 * 64)
							? (remaining - SpatialInputQueue::MAX_FRAME_METADATA_BYTES - 64 + 2) / 3
							: 1;
	REQUIRE(each <= SpatialInputQueue::MAX_FRAME_METADATA_BYTES);
	const size_t last = remaining - 3 * (each + 64) - 64;
	REQUIRE(remaining >= 3 * (each + 64) + 64);
	REQUIRE(last <= SpatialInputQueue::MAX_FRAME_METADATA_BYTES);
	std::vector<std::byte> metadata(each);
	SpatialInputQueue queue;
	REQUIRE(queue.Stage(1, std::move(first), 7, 12, {}, {}, metadata));
	for (uint64_t sequence = 2; sequence <= 3; ++sequence) {
		auto frame = router.CapturePointerFrame(store, list);
		REQUIRE(frame.Valid());
		REQUIRE(frame.RetainedBytes() == frameBytes);
		REQUIRE(queue.Stage(sequence, std::move(frame), 7, 12, {}, {}, metadata));
	}
	auto frame = router.CapturePointerFrame(store, list);
	REQUIRE(frame.Valid());
	REQUIRE(frame.RetainedBytes() == frameBytes);
	metadata.resize(last);
	// The variable payload alone exactly fills the budget; Frame objects cannot fit.
	CHECK_FALSE(queue.Stage(4, std::move(frame), 7, 12, {}, {}, metadata));
}

TEST_CASE(
	"teardown discards only borrowed results and retries readback cancellation", "[render][spatialqueue]"
) {
	{
		DiscardCapture captured;
		SpatialInputQueue q;
		FakeDepth depth;
		const auto id = PublishSpatial(q, depth, 41);
		const std::array bytes{std::byte{1}};
		REQUIRE(q.EnqueueOpaque(1, 41, bytes));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.EnqueuePointer(1, ViewportScreen(), PointerAt(400, 300), 41));
		REQUIRE(q.EnqueueOpaque(1, 41, bytes, false, 0, CaptureDiscard));
		REQUIRE(q.SealBatch(41, id));
		REQUIRE(q.Preflight(depth) == Status::Ready);
		REQUIRE(q.Poll(depth).State == Status::Ready);
		REQUIRE(q.DiscardBorrowed());
		REQUIRE(q.Poll(depth).State == Status::BatchEnd);
		REQUIRE(q.DiscardBorrowed());
		REQUIRE(q.Preflight(depth) == Status::Pending);
		// Nothing is borrowed now, and discarding nothing is allowed.
		REQUIRE(q.DiscardBorrowed());
		depth.CanCancel = false;
		CHECK_FALSE(q.Reset(depth));
		CHECK(captured.Log.Count == 0);
		CHECK(depth.Cancelled == 1);
		depth.CanCancel = true;
		REQUIRE(q.Reset(depth));
		REQUIRE(captured.Log.Count == 1);
		CHECK(captured.Log.Entries[0].Reason == Reason::Reset);
		CHECK(depth.Cancelled == 2);
		CHECK_FALSE(q.HasPending());
	}
	{
		// A borrowed cancellation is discarded the same way.
		SpatialInputQueue q;
		FakeDepth depth;
		REQUIRE(q.RequestCancel());
		REQUIRE(q.Poll(depth).State == Status::Cancelled);
		REQUIRE(q.DiscardBorrowed());
		CHECK_FALSE(q.HasPending());
		REQUIRE(q.Reset(depth));
	}
}
