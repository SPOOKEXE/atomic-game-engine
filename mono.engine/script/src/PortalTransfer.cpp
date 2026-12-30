#include "PortalObservation.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/PortalMotion.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace engine::script {
	namespace {
		// Writes a carried move as the player's intent, under the `Player` lease
		// this world's possession granted. A body the player does not possess
		// here takes nothing.
		void WritePlayerMove(
			ecs::Store &store,
			ecs::Entity player,
			ecs::Entity humanoid,
			const core::Vector3 &direction,
			bool jump
		) {
			const uint32_t lease = scene::PlayerDriverOf(store, humanoid, player);
			(void)scene::WriteIntent(store, humanoid, lease, direction, jump);
		}

		using core::ByteReader;
		using core::ByteWriter;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		constexpr std::string_view PORTAL_TRANSFER_CHANNEL = "engine.portal.transfer";
		constexpr uint32_t MAGIC = 0x35545050;
		constexpr size_t MAXIMUM_ACTIVE = 16;
		// Native input may be queued up to one second ahead of the forwarded clock
		// (the horizon in `SchedulePortalPlayerMove`), so this holds one second of
		// input at 240 Hz.
		constexpr size_t MAXIMUM_NATIVE_INPUTS = 256;
		// How much longer than at first queued moves may come to wait, in seconds.
		constexpr double NATIVE_DRIFT_SECONDS = 0.1;
		// The furthest ahead of its world an input clock is believed, in seconds. A world
		// that stood still longer than this has lost its clients, so a move past it comes
		// from a corrupt or hostile clock.
		constexpr double NATIVE_LEAP_SECONDS = 60.0;
		// Forwarded input is held from the offer until the destination commits and
		// acknowledges it, so this bounds how long a handoff may last before input
		// is refused: about four seconds at 240 Hz, past a 300 ms round trip.
		constexpr size_t MAXIMUM_FORWARDED_INPUTS = 1024;
		// Rows in one Move message. New rows go out as they come; the destination
		// takes rows only in order, so a resend walks the unacknowledged rows from
		// the oldest, one message at a time.
		constexpr size_t MAXIMUM_MOVE_SEGMENT = 64;
		// Ticks between resends of unacknowledged rows: short, because a lost row
		// holds back every row after it. Each resend is the oldest segment and one
		// of those behind it.
		constexpr uint64_t MOVE_RETRY_TICKS = 4;
		// How much forwarded walking time a client may have in hand: this at the
		// offer, one second more for each second that passes, and never above the
		// cap. A step is the client's own word, so without it one row could carry a
		// body any distance. The start covers input already on its way, and the cap
		// an outage whose rows then arrive together.
		constexpr double STARTING_MOVE_SECONDS = 1.0;
		constexpr double MAXIMUM_MOVE_SECONDS = 4.0;
		// How far a body may be moved at once as it comes out of a wormhole, in
		// seconds of walking. Until the commit it stood in the throat and its client
		// showed it there, so what the player held meanwhile leads nowhere: played
		// in full, it throws the body across the far world. This much hides an
		// ordinary handoff.
		constexpr double THROAT_CATCH_UP_SECONDS = 0.5;
		// The step of a row past that allowance. It counts and may jump, but moves
		// nothing. Not zero, which says that the client gave no time: such a row
		// takes a whole world step of its own.
		constexpr double SPENT_STEP_SECONDS = 1e-9;
		struct ScheduledMove {
			uint64_t InputTick = 0;
			uint64_t PhysicsTick = 0;
			core::Vector3 Direction;
			bool Jump = false;
		};
		struct PlayerInputClock {
			Entity Root;
			Entity Humanoid;
			uint64_t AnchorWorldTick = 0;
			uint64_t AnchorInputTick = 0;
			double InputStep = 0;
			double WorldStep = 0;
			uint64_t AppliedInputTick = 0;
			uint64_t LastQueuedInputTick = 0;
			// How many moves were queued since the queue was last looked over, and the
			// fewest world ticks any of them had to wait.
			uint64_t Heard = 0;
			uint64_t LeastWait = 0;
			// That fewest for the first second of moves, or 0 before it is over.
			uint64_t FirstWait = 0;
			bool Native = false;
			size_t Begin = 0;
			size_t Count = 0;
			std::array<ScheduledMove, MAXIMUM_NATIVE_INPUTS> Pending{};
		};
		constexpr size_t MAXIMUM_RECORDS = 64;
		constexpr size_t MAXIMUM_BYTES = 4 * 1024 * 1024;
		constexpr uint64_t RETRY_TICKS = 15;
		// The diagnostic of a wormhole handoff its rider withdrew.
		constexpr std::string_view WORMHOLE_TURNED_BACK = "wormhole rider turned back before the band";
		enum class MessageKind : uint8_t {
			Offer,
			Ready,
			Commit,
			Done,
			Refuse,
			Cancel,
			Cancelled,
			Move,
			MoveAck,
			Prepare,
			Prepared,
			SealBaseline,
			Sealed,
			// This incarnation of the destination has never seen the receipt.
			Unknown
		};
		struct ForwardMove {
			uint64_t Sequence = 0;
			uint64_t JumpSequence = 0;
			uint64_t InputTick = 0;
			double StepSeconds = 0;
			core::Vector3 Direction;
		};
		struct Message {
			PortalTransferId Id;
			uint64_t DestinationIncarnation = 0;
			MessageKind Kind = MessageKind::Offer;
			scene::PortalTransform Through;
			std::vector<std::byte> Body;
			std::string Diagnostic;
			PortalTransferFence Fence;
		};
		struct AnimationHold {
			Entity Owner;
			std::optional<scene::Animator> Animator;
			std::optional<scene::AnimationTrack> Track;
		};
		struct Outgoing {
			PortalTransferReceipt Receipt;
			std::vector<AnimationHold> Animation;
			Entity Subject;
			Entity Root;
			Entity Humanoid;
			scene::Motion OriginalMotion;
			scene::Humanoid OriginalHumanoid;
			bool WasSimulated = false;
			bool WasSleeping = false;
			bool HadOwner = false;
			scene::NetworkOwner OriginalOwner;
			// The destination process this handoff is with, or zero while the body is
			// only offered. A committing record goes back to zero when that process is
			// gone, and its sealed baseline is offered to the next one.
			uint64_t DestinationIncarnation = 0;
			// Newest input the source applied to this body itself before H. The sealed
			// baseline states it so the destination does not replay those rows.
			uint64_t LocalInputTick = 0;
			uint64_t RetryAt = 0;
			uint64_t AdmittedIncarnation = 0;
			world::Ticket Ticket;
			ForwardMove Move{};
			std::vector<ForwardMove> PendingMoves;
			uint64_t AcknowledgedMove = 0;
			// Newest row sent, and when the unacknowledged rows go again.
			uint64_t SentMove = 0;
			uint64_t MoveRetryAt = 0;
			// Where the next resend goes on after, or zero for the oldest row. Not
			// saved: a loaded record starts at the oldest.
			uint64_t ResentMove = 0;
			// Forwarded walking time the client may still use, and the tick it was
			// last added to. Not saved: a loaded record starts at the cap.
			double MoveSeconds = STARTING_MOVE_SECONDS;
			uint64_t MoveSecondsAt = 0;
			bool InputClosed = false;
			std::vector<std::byte> Body;
			std::optional<scene::PortalBodySweep> Sweep;
			std::optional<physics::PortalMouthMotion> SourceMouth;
			std::optional<physics::PortalMouthMotion> DestinationMouth;
			bool BaselineSealed = false;
			bool DecisionAccepted = false;
			// A wormhole handoff: the body is a throat rider, and the source seals
			// only once the rider has gone past the authority band (`WormholeCommitted`).
			bool Wormhole = false;
			bool WormholeCommitted = false;
			// A Prepared reply that arrived before the rider committed, processed then.
			std::optional<Message> HeldPrepared;
		};
		struct Incoming {
			scene::PortalBodyKind Kind = scene::PortalBodyKind::Player;
			PortalTransferId Id;
			std::vector<std::byte> Body;
			scene::PortalTransform Through;
			Entity Subject;
			// The arrival consumes its source sweep. Keep its landed pose out of
			// velocity reconstruction until this world actually moves the body.
			std::optional<core::CFrame> ArrivalFrame;
			bool Committed = false;
			bool Cancelled = false;
			ForwardMove Move{};
			std::vector<ForwardMove> PendingMoves;
			uint64_t AppliedMove = 0;
			uint64_t AppliedJump = 0;
			uint64_t AppliedInputTick = 0;
			// Input the committed baseline already includes; forwarded rows at or
			// before it were applied by the source and are skipped here.
			uint64_t BaselineInputTick = 0;
			// The world tick native input first drove this body, and that input's tick.
			// Zero while forwarded input drives it.
			uint64_t NativeSince = 0;
			uint64_t NativeFrom = 0;
			std::optional<PortalTransferMotion> Motion;
			bool MotionReplyPending = false;
			bool InputClosed = false;
			PortalTransferFence Fence;
			// Seconds this record may still move its body through at once. Only time in
			// which the body stood still adds to it: between the seal and the commit,
			// or, for one out of a wormhole, after the commit while no input came.
			// None of the three is saved: a loaded record starts at the cap.
			double CatchUpSeconds = MAXIMUM_MOVE_SECONDS;
			uint64_t SealedAt = 0;
			bool FromThroat = false;
		};
		struct Peer {
			std::string World;
			uint64_t Incarnation = 0;
			uint64_t RetiredThrough = 0;
			std::vector<uint64_t> RetiredIncarnations;
		};
		struct TransferState {
			uint64_t Incarnation = 0;
			uint64_t NextSequence = 1;
			world::Ticket Opening;
			bool Open = false;
			bool RequirePlayerAdmission = false;
			PortalTransferDurability Durability = PortalTransferDurability::InMemoryOnly;
			std::vector<Outgoing> Out;
			std::vector<Incoming> In;
			std::vector<Peer> Peers;
		};

		bool ValidText(std::string_view text, bool empty = false) {
			return (empty || !text.empty()) && text.size() <= 256 &&
				   text.find('\0') == std::string_view::npos;
		}
		std::string Text(ByteReader &reader, bool empty = false) {
			const uint32_t count = reader.ReadUInt32();
			if (count > 256 || count > reader.Remaining()) {
				reader.Fail();
				return {};
			}
			std::string value(count, '\0');
			reader.ReadRaw(value.data(), count);
			if (!ValidText(value, empty)) reader.Fail();
			return value;
		}
		void WriteId(ByteWriter &writer, const PortalTransferId &id) {
			writer.WriteString(id.SourceWorld);
			writer.WriteUInt64(id.SourceIncarnation);
			writer.WriteUInt64(id.Sequence);
		}
		PortalTransferId ReadId(ByteReader &reader) {
			PortalTransferId id;
			id.SourceWorld = Text(reader);
			id.SourceIncarnation = reader.ReadUInt64();
			id.Sequence = reader.ReadUInt64();
			if (id.SourceIncarnation == 0 || id.Sequence == 0) reader.Fail();
			return id;
		}
		bool ValidFence(const PortalTransferFence &fence, bool sealed = false) {
			return fence.TopologyRevision != 0 && fence.AuthorityEpoch != 0 && fence.PrepareRevision != 0 &&
				   (!sealed ||
					(fence.BaselineId != 0 && !fence.BaselineHash.IsZero() && !fence.H.Domain.empty() &&
					 fence.H.SourceTick != 0 && fence.H.DestinationTick != 0));
		}
		void WriteFence(ByteWriter &writer, const PortalTransferFence &fence) {
			writer.WriteUInt64(fence.TopologyRevision);
			writer.WriteUInt64(fence.AuthorityEpoch);
			writer.WriteUInt64(fence.PrepareRevision);
			writer.WriteUInt64(fence.BaselineId);
			writer.WriteRaw(fence.BaselineHash.Digest.data(), fence.BaselineHash.Digest.size());
			writer.WriteString(fence.H.Domain);
			writer.WriteUInt64(fence.H.SourceTick);
			writer.WriteUInt64(fence.H.DestinationTick);
		}
		PortalTransferFence ReadFence(ByteReader &reader) {
			PortalTransferFence fence;
			fence.TopologyRevision = reader.ReadUInt64();
			fence.AuthorityEpoch = reader.ReadUInt64();
			fence.PrepareRevision = reader.ReadUInt64();
			fence.BaselineId = reader.ReadUInt64();
			reader.ReadRaw(fence.BaselineHash.Digest.data(), fence.BaselineHash.Digest.size());
			fence.H.Domain = Text(reader, true);
			fence.H.SourceTick = reader.ReadUInt64();
			fence.H.DestinationTick = reader.ReadUInt64();
			const bool empty = fence.TopologyRevision == 0 && fence.AuthorityEpoch == 0 &&
							   fence.PrepareRevision == 0 && fence.BaselineId == 0 &&
							   fence.BaselineHash.IsZero() && fence.H.Domain.empty() &&
							   fence.H.SourceTick == 0 && fence.H.DestinationTick == 0;
			if ((!empty && !ValidFence(fence)) || (fence.BaselineId == 0) != fence.BaselineHash.IsZero() ||
				(fence.H.Domain.empty() && (fence.H.SourceTick != 0 || fence.H.DestinationTick != 0)))
				reader.Fail();
			return fence;
		}
		void WriteBytes(ByteWriter &writer, std::span<const std::byte> bytes) {
			writer.WriteUInt32(static_cast<uint32_t>(bytes.size()));
			writer.WriteRaw(bytes.data(), bytes.size());
		}
		std::vector<std::byte> ReadBytes(ByteReader &reader, size_t budget = MAXIMUM_BYTES) {
			const uint32_t size = reader.ReadUInt32();
			if (size > scene::MAXIMUM_PORTAL_BODY_BYTES + 4 || size > reader.Remaining() || size > budget) {
				reader.Fail();
				return {};
			}
			std::vector<std::byte> bytes(size);
			reader.ReadRaw(bytes.data(), size);
			return bytes;
		}
		bool Similarity(const scene::PortalTransform &through) {
			const auto finite = [](const core::Vector3 &v) {
				return std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z);
			};
			const auto q = through.Frame.Rotation();
			const float norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
			return finite(through.Frame.Position) && finite(through.Origin) && std::isfinite(norm) &&
				   std::abs(norm - 1) < .001f && std::isfinite(through.Scale) && through.Scale > 0;
		}
		bool ValidFrame(const core::CFrame &frame) {
			const auto rotation = frame.Rotation();
			const float norm = rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z +
							   rotation.w * rotation.w;
			return std::isfinite(frame.Position.X) && std::isfinite(frame.Position.Y) &&
				   std::isfinite(frame.Position.Z) && std::isfinite(norm) && std::abs(norm - 1) < .001f;
		}
		void WriteThrough(ByteWriter &writer, const scene::PortalTransform &through) {
			writer.WriteRaw(&through.Frame, sizeof(through.Frame));
			writer.WriteRaw(&through.Origin, sizeof(through.Origin));
			writer.WriteFloat(through.Scale);
		}
		scene::PortalTransform ReadThrough(ByteReader &reader) {
			scene::PortalTransform through;
			reader.ReadRaw(&through.Frame, sizeof(through.Frame));
			reader.ReadRaw(&through.Origin, sizeof(through.Origin));
			through.Scale = reader.ReadFloat();
			if (!Similarity(through)) reader.Fail();
			return through;
		}
		bool ValidDirection(const core::Vector3 &direction) {
			return std::isfinite(direction.X) && std::isfinite(direction.Y) && std::isfinite(direction.Z) &&
				   direction.Magnitude() <= 1.001f;
		}
		void WriteMove(ByteWriter &writer, const ForwardMove &move) {
			writer.WriteUInt64(move.Sequence);
			writer.WriteUInt64(move.JumpSequence);
			writer.WriteUInt64(move.InputTick);
			writer.WriteDouble(move.StepSeconds);
			writer.WriteFloat(move.Direction.X);
			writer.WriteFloat(move.Direction.Y);
			writer.WriteFloat(move.Direction.Z);
		}
		void WriteSweep(ByteWriter &writer, const std::optional<scene::PortalBodySweep> &sweep) {
			writer.WriteBool(sweep.has_value());
			if (!sweep) return;
			writer.WriteRaw(&sweep->From, sizeof(sweep->From));
			writer.WriteRaw(&sweep->Displacement, sizeof(sweep->Displacement));
			writer.WriteRaw(&sweep->AngularDisplacement, sizeof(sweep->AngularDisplacement));
		}
		std::optional<scene::PortalBodySweep> ReadSweep(ByteReader &reader) {
			const auto present = reader.ReadUInt8();
			if (present > 1) reader.Fail();
			if (present == 0) return std::nullopt;
			scene::PortalBodySweep sweep;
			reader.ReadRaw(&sweep.From, sizeof(sweep.From));
			reader.ReadRaw(&sweep.Displacement, sizeof(sweep.Displacement));
			reader.ReadRaw(&sweep.AngularDisplacement, sizeof(sweep.AngularDisplacement));
			return sweep;
		}
		void WriteMouth(ByteWriter &writer, const std::optional<physics::PortalMouthMotion> &mouth) {
			writer.WriteBool(mouth.has_value());
			if (mouth) writer.WriteRaw(&*mouth, sizeof(*mouth));
		}
		std::optional<physics::PortalMouthMotion> ReadMouth(ByteReader &reader) {
			const auto present = reader.ReadUInt8();
			if (present > 1) reader.Fail();
			if (present == 0) return std::nullopt;
			physics::PortalMouthMotion mouth;
			reader.ReadRaw(&mouth, sizeof(mouth));
			return mouth;
		}
		ForwardMove ReadMove(ByteReader &reader) {
			ForwardMove move;
			move.Sequence = reader.ReadUInt64();
			move.JumpSequence = reader.ReadUInt64();
			move.InputTick = reader.ReadUInt64();
			move.StepSeconds = reader.ReadDouble();
			move.Direction.X = reader.ReadFloat();
			move.Direction.Y = reader.ReadFloat();
			move.Direction.Z = reader.ReadFloat();
			if (move.JumpSequence > move.Sequence || !ValidDirection(move.Direction) ||
				!std::isfinite(move.StepSeconds) || move.StepSeconds < 0)
				reader.Fail();
			move.StepSeconds = std::min(move.StepSeconds, MAXIMUM_PLAYER_INPUT_STEP);
			return move;
		}
		void WriteMoveSegment(ByteWriter &writer, std::span<const ForwardMove> moves) {
			writer.WriteUInt32(static_cast<uint32_t>(moves.size()));
			for (const auto &move : moves)
				WriteMove(writer, move);
		}
		bool ReadMoveSegment(ByteReader &reader, std::vector<ForwardMove> &moves) {
			const auto encoded = reader.ReadUInt32();
			if (encoded == 0 || encoded > MAXIMUM_MOVE_SEGMENT) {
				reader.Fail();
				return false;
			}
			moves.resize(encoded);
			uint64_t prior = 0;
			for (auto &move : moves) {
				move = ReadMove(reader);
				if (move.Sequence == 0 || move.Sequence <= prior) reader.Fail();
				prior = move.Sequence;
			}
			return !reader.Failed();
		}
		std::vector<std::byte> Encode(const Message &message) {
			ByteWriter writer;
			writer.WriteUInt32(MAGIC);
			writer.WriteUInt8(static_cast<uint8_t>(message.Kind));
			WriteId(writer, message.Id);
			writer.WriteUInt64(message.DestinationIncarnation);
			WriteThrough(writer, message.Through);
			writer.WriteString(message.Diagnostic);
			WriteFence(writer, message.Fence);
			WriteBytes(writer, message.Body);
			return {writer.Bytes().begin(), writer.Bytes().end()};
		}
		bool Decode(std::span<const std::byte> bytes, Message &out) {
			if (bytes.size() > scene::MAXIMUM_PORTAL_BODY_BYTES + 1024) return false;
			ByteReader reader(bytes);
			if (reader.ReadUInt32() != MAGIC) return false;
			const auto kind = reader.ReadUInt8();
			if (kind > static_cast<uint8_t>(MessageKind::Unknown)) return false;
			Message message;
			message.Kind = static_cast<MessageKind>(kind);
			message.Id = ReadId(reader);
			message.DestinationIncarnation = reader.ReadUInt64();
			message.Through = ReadThrough(reader);
			message.Diagnostic = Text(reader, true);
			message.Fence = ReadFence(reader);
			message.Body = ReadBytes(reader);
			if (reader.Failed() || !reader.AtEnd() ||
				(message.Kind == MessageKind::Offer || message.Kind == MessageKind::Prepare ||
				 message.Kind == MessageKind::SealBaseline || message.Kind == MessageKind::Move ||
				 message.Kind == MessageKind::MoveAck) != !message.Body.empty())
				return false;
			out = std::move(message);
			return true;
		}
		TransferState *State(ecs::Store &store) {
			return ecs::Components::Assigned<TransferState>().IsValid()
					   ? store.ResourceMutable<TransferState>()
					   : nullptr;
		}
		const TransferState *State(const ecs::Store &store) {
			return ecs::Components::Assigned<TransferState>().IsValid() ? store.Resource<TransferState>()
																		: nullptr;
		}
		size_t HeldBytes(const TransferState &state) {
			size_t bytes = 0;
			for (const auto &record : state.In)
				bytes += record.Body.size();
			for (const auto &record : state.Out)
				bytes += record.Body.size();
			return bytes;
		}
		bool Active(const Outgoing &record) {
			return record.Receipt.Stage == PortalTransferStage::Preparing ||
				   record.Receipt.Stage == PortalTransferStage::Prepared ||
				   record.Receipt.Stage == PortalTransferStage::Committing ||
				   record.Receipt.Stage == PortalTransferStage::Cancelling;
		}

		bool Retired(const Outgoing &record) {
			return !Active(record) &&
				   (record.Receipt.Kind != scene::PortalBodyKind::Player || record.InputClosed ||
					record.Receipt.Stage == PortalTransferStage::Refused);
		}

		world::Ticket Send(ecs::Store &store, std::string_view destination, const Message &message) {
			const auto encoded = Encode(message);
			const auto ticket = world::Postbox(store).SendTo(destination, PORTAL_TRANSFER_CHANNEL, encoded);
			if (ticket.Expected()) {
				core::Metrics::Count("world.portal.sent.messages", 1);
				core::Metrics::Count("world.portal.sent.bytes", encoded.size());
			}
			return ticket;
		}
		std::vector<AnimationHold>
		HoldAnimation(const ecs::Store &store, Entity subject, scene::PortalBodyKind kind) {
			std::vector<AnimationHold> holds;
			const auto capture = [&](Entity entity) {
				const auto *animator = store.Get<scene::Animator>(entity);
				const auto *track = store.Get<scene::AnimationTrack>(entity);
				if (!animator && !track) return;
				AnimationHold held;
				held.Owner = entity;
				if (animator) held.Animator = *animator;
				if (track) held.Track = *track;
				holds.push_back(held);
			};
			capture(subject);
			store.EachDescendant(subject, capture);
			if (kind == scene::PortalBodyKind::Player) {
				const Entity character = scene::CharacterOf(store, subject);
				capture(character);
				store.EachDescendant(character, capture);
			}
			return holds;
		}
		template <class T> void WriteAnimationRow(ByteWriter &writer, const T &value) {
			ByteWriter encoded;
			ecs::Components::Describe(ecs::Components::Of<T>()).Write(encoded, &value, 1);
			WriteBytes(writer, encoded.Bytes());
		}
		template <class T> T ReadAnimationRow(ByteReader &reader) {
			T value;
			const auto bytes = ReadBytes(reader, 256);
			const auto &descriptor = ecs::Components::Describe(ecs::Components::Of<T>());
			if (descriptor.RawSerialisation) {
				const auto boolean = [&](size_t offset) {
					return offset < bytes.size() && std::to_integer<unsigned>(bytes[offset]) <= 1;
				};
				bool valid = bytes.size() == sizeof(T);
				if constexpr (std::is_same_v<T, scene::Animator>)
					valid &= boolean(offsetof(T, RootMotion)) && boolean(offsetof(T, EvaluationThrottled));
				else
					valid &= boolean(offsetof(T, Looped)) && boolean(offsetof(T, Playing));
				if (!valid) {
					reader.Fail();
					return value;
				}
			}
			ByteReader input(bytes);
			descriptor.Read(input, &value, 1);
			ByteWriter canonical;
			descriptor.Write(canonical, &value, 1);
			if (input.Failed() || !input.AtEnd() || !std::ranges::equal(bytes, canonical.Bytes()))
				reader.Fail();
			if constexpr (std::is_same_v<T, scene::Animator>) {
				if (!std::isfinite(value.RootMotionWeight) || value.RootMotionWeight < 0 ||
					value.RootMotionWeight > 1)
					reader.Fail();
			} else {
				if (!std::isfinite(value.TimePosition) || !std::isfinite(value.Speed) ||
					!std::isfinite(value.Weight) || !std::isfinite(value.WeightTarget) ||
					!std::isfinite(value.FadeTime) || !std::isfinite(value.FadeRemaining) ||
					value.FadeRemaining < 0 || value.Weight < 0 || value.Weight > 1 ||
					value.WeightTarget < 0 || value.WeightTarget > 1 || value.FadeTime < 0 ||
					value.Priority > scene::AnimationPriority::Override)
					reader.Fail();
			}
			return value;
		}
		void WriteAnimationHolds(ByteWriter &writer, const std::vector<AnimationHold> &holds) {
			writer.WriteUInt32(static_cast<uint32_t>(holds.size()));
			for (const auto &held : holds) {
				writer.WriteUInt64(held.Owner.Id);
				writer.WriteBool(held.Animator.has_value());
				if (held.Animator) WriteAnimationRow(writer, *held.Animator);
				writer.WriteBool(held.Track.has_value());
				if (held.Track) WriteAnimationRow(writer, *held.Track);
			}
		}
		bool ValidMotion(const PortalTransferMotion &motion) {
			const auto finite = [](const core::Vector3 &v) {
				return std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z);
			};
			return motion.DestinationIncarnation != 0 && motion.DestinationTick != 0 &&
				   Similarity({motion.Frame, {}, 1}) && finite(motion.Linear) && finite(motion.Angular) &&
				   std::isfinite(motion.WalkSpeed) && motion.WalkSpeed >= 0 &&
				   std::isfinite(motion.JumpSpeed) && motion.JumpSpeed >= 0 &&
				   std::isfinite(motion.SimulationSeconds) && motion.SimulationSeconds >= 0;
		}
		void WriteMotion(ByteWriter &writer, const std::optional<PortalTransferMotion> &motion) {
			writer.WriteBool(motion.has_value());
			if (!motion) return;
			writer.WriteUInt64(motion->DestinationIncarnation);
			writer.WriteUInt64(motion->DestinationTick);
			writer.WriteUInt64(motion->InputTick);
			const auto vector = [&](const core::Vector3 &v) {
				writer.WriteFloat(v.X);
				writer.WriteFloat(v.Y);
				writer.WriteFloat(v.Z);
			};
			vector(motion->Frame.Position);
			const auto q = motion->Frame.Rotation();
			writer.WriteFloat(q.x);
			writer.WriteFloat(q.y);
			writer.WriteFloat(q.z);
			writer.WriteFloat(q.w);
			vector(motion->Linear);
			vector(motion->Angular);
			writer.WriteFloat(motion->WalkSpeed);
			writer.WriteFloat(motion->JumpSpeed);
			writer.WriteBool(motion->Grounded);
			writer.WriteDouble(motion->SimulationSeconds);
		}
		std::optional<PortalTransferMotion> ReadMotion(ByteReader &reader) {
			const auto present = reader.ReadUInt8();
			if (present > 1) reader.Fail();
			if (present != 1) return std::nullopt;
			PortalTransferMotion motion;
			motion.DestinationIncarnation = reader.ReadUInt64();
			motion.DestinationTick = reader.ReadUInt64();
			motion.InputTick = reader.ReadUInt64();
			const auto vector = [&] {
				const float x = reader.ReadFloat(), y = reader.ReadFloat(), z = reader.ReadFloat();
				return core::Vector3{x, y, z};
			};
			const auto position = vector();
			const float x = reader.ReadFloat(), y = reader.ReadFloat(), z = reader.ReadFloat(),
						w = reader.ReadFloat();
			motion.Frame = core::CFrame(position, glm::quat(w, x, y, z));
			motion.Linear = vector();
			motion.Angular = vector();
			motion.WalkSpeed = reader.ReadFloat();
			motion.JumpSpeed = reader.ReadFloat();
			const auto grounded = reader.ReadUInt8();
			motion.Grounded = grounded != 0;
			motion.SimulationSeconds = reader.ReadDouble();
			if (grounded > 1 || !ValidMotion(motion)) reader.Fail();
			return motion;
		}
		bool SameMotion(const PortalTransferMotion &a, const PortalTransferMotion &b) {
			return a.DestinationIncarnation == b.DestinationIncarnation && a.InputTick == b.InputTick &&
				   a.Frame.Position == b.Frame.Position && a.Frame.Rotation() == b.Frame.Rotation() &&
				   a.Linear == b.Linear && a.Angular == b.Angular && a.WalkSpeed == b.WalkSpeed &&
				   a.JumpSpeed == b.JumpSpeed && a.Grounded == b.Grounded;
		}
		bool StrictBool(ByteReader &reader) {
			const uint8_t value = reader.ReadUInt8();
			if (value > 1) reader.Fail();
			return value == 1;
		}
		std::vector<AnimationHold> ReadAnimationHolds(ByteReader &reader) {
			const uint32_t count = reader.ReadUInt32();
			if (count > scene::MAXIMUM_PORTAL_NODES) {
				reader.Fail();
				return {};
			}
			std::vector<AnimationHold> holds;
			for (uint32_t index = 0; index < count; ++index) {
				AnimationHold held;
				held.Owner = Entity{reader.ReadUInt64()};
				if (StrictBool(reader)) held.Animator = ReadAnimationRow<scene::Animator>(reader);
				if (StrictBool(reader)) held.Track = ReadAnimationRow<scene::AnimationTrack>(reader);
				if ((!held.Animator && !held.Track) || held.Owner == NULL_ENTITY ||
					std::any_of(holds.begin(), holds.end(), [&](const auto &previous) {
						return previous.Owner == held.Owner;
					}))
					reader.Fail();
				if (reader.Failed()) return {};
				holds.push_back(held);
			}
			return holds;
		}

		void Restore(ecs::Store &store, Outgoing &record, std::string diagnostic) {
			// Once commit is queued, no timeout or refusal can recreate source authority.
			if (record.Receipt.Stage != PortalTransferStage::Preparing &&
				record.Receipt.Stage != PortalTransferStage::Prepared &&
				record.Receipt.Stage != PortalTransferStage::Cancelling)
				return;
			// Only the seal takes anything off the body. Until then it is live here,
			// and what it did or suffered since the offer stands.
			const bool frozen = record.Receipt.Fence.BaselineId != 0;
			if (frozen && store.Alive(record.Root)) {
				// A throat rider stays parked: unseal it and the rider step carries on.
				// A journal replay froze a body that is not riding.
				if (auto *rider =
						record.Wormhole ? store.GetMutable<scene::WormholeRider>(record.Root) : nullptr) {
					rider->Sealed = false;
				} else {
					store.Set(record.Root, record.OriginalMotion);
					if (record.WasSimulated) store.Set(record.Root, scene::Simulated{});
					if (record.WasSleeping) (void)physics::SetSleeping(store, record.Root, true);
				}
				if (record.HadOwner) store.Set(record.Root, record.OriginalOwner);
			}
			record.HeldPrepared.reset();
			if (store.Alive(record.Humanoid)) {
				if (auto *humanoid =
						frozen ? store.GetMutableImmediate<scene::Humanoid>(record.Humanoid) : nullptr)
					humanoid->Enabled = record.OriginalHumanoid.Enabled;
				if (record.Move.Sequence != 0) {
					WritePlayerMove(
						store,
						record.Subject,
						record.Humanoid,
						record.Move.Direction,
						record.Move.JumpSequence != 0
					);
				}
			}
			for (const auto &held : record.Animation) {
				if (!frozen || !store.Alive(held.Owner)) continue;
				if (held.Animator) store.Set(held.Owner, *held.Animator);
				if (held.Track) store.Set(held.Owner, *held.Track);
			}
			record.Animation.clear();
			record.Receipt.Stage = PortalTransferStage::Refused;
			portal_observation::Handoff(
				store,
				record.Subject,
				record.Root,
				PortalHandoffEvent::Refused,
				record.Receipt.Id.Sequence,
				0,
				record.Receipt.DestinationWorld
			);
			record.Receipt.Diagnostic = std::move(diagnostic);
			record.Body.clear();
		}
		Message Response(
			const TransferState &state, const Message &request, MessageKind kind, std::string diagnostic = {}
		) {
			Message response;
			response.Id = request.Id;
			response.DestinationIncarnation = state.Incarnation;
			response.Kind = kind;
			response.Through = request.Through;
			response.Diagnostic = std::move(diagnostic);
			response.Fence = request.Fence;
			return response;
		}
		// Removes the frozen source copy once the destination owns the body.
		void RetireSource(ecs::Store &store, Outgoing &record) {
			if (store.Alive(record.Subject)) {
				if (record.Receipt.Kind == scene::PortalBodyKind::Player)
					(void)scene::RemoveCharacter(store, record.Subject);
				store.DestroyInstance(record.Subject);
			}
			record.Animation.clear();
		}
		// Retire source authority only after the sealed handoff has a durable host acknowledgement.
		bool CommitSealed(ecs::Store &store, TransferState &state, Outgoing &record) {
			if (record.Receipt.Stage != PortalTransferStage::Prepared || !record.BaselineSealed ||
				!record.DecisionAccepted)
				return false;
			if (state.RequirePlayerAdmission && record.Receipt.Kind == scene::PortalBodyKind::Player) {
				if (record.AdmittedIncarnation == 0) return false;
				if (record.AdmittedIncarnation != record.DestinationIncarnation) {
					record.Receipt.Diagnostic = "destination changed after player admission";
					return false;
				}
			}
			Message commit;
			commit.Kind = MessageKind::Commit;
			commit.Id = record.Receipt.Id;
			commit.DestinationIncarnation = record.DestinationIncarnation;
			commit.Through = record.Receipt.Through;
			commit.Fence = record.Receipt.Fence;
			const auto ticket = Send(store, record.Receipt.DestinationWorld, commit);
			if (!ticket.Expected()) return false;
			record.Receipt.Stage = PortalTransferStage::Committing;
			record.Ticket = ticket;
			record.RetryAt = store.Time().Tick + RETRY_TICKS;
			portal_observation::Handoff(
				store,
				record.Subject,
				record.Root,
				PortalHandoffEvent::Committing,
				record.Receipt.Id.Sequence,
				0,
				record.Receipt.DestinationWorld
			);
			RetireSource(store, record);
			return true;
		}

		// The body in this world that a sealed baseline already became, or none. An
		// arrival takes the next generation of its identity, so a live body with the
		// baseline's key and a later generation is that body.
		Entity LandedBody(ecs::Store &store, std::span<const std::byte> baseline) {
			scene::PortalBodyCopy body;
			ByteReader sealed(baseline);
			if (baseline.empty() || !scene::ReadPortalBody(sealed, body) || !sealed.AtEnd())
				return NULL_ENTITY;
			for (const auto &node : body.Nodes)
				for (const auto &component : node.Components) {
					if (component.Type != "scene.BodyIdentity") continue;
					scene::BodyIdentity identity;
					ByteReader reader(component.Bytes);
					ecs::Components::Describe(ecs::Components::Of<scene::BodyIdentity>())
						.Read(reader, &identity, 1);
					if (reader.Failed() || !identity.Key.IsValid()) return NULL_ENTITY;
					Entity landed = NULL_ENTITY;
					store.Each<const scene::BodyIdentity>([&](Entity entity,
															  const scene::BodyIdentity &live) {
						if (live.Key == identity.Key && live.Generation > identity.Generation)
							landed = entity;
					});
					return landed;
				}
			return NULL_ENTITY;
		}

		// Ends or renews a handoff whose destination restarted and has no record of
		// it. While the body is still here it goes on here, and may cross again.
		// After the commit the sealed baseline is the only copy: it is offered to the
		// new incarnation until that one takes it, and no refusal ends that. The same
		// goes for a decision replayed from a journal whose body is gone.
		void OutliveDestination(ecs::Store &store, Outgoing &record) {
			if (record.Receipt.Stage != PortalTransferStage::Committing &&
				(!record.BaselineSealed || store.Alive(record.Root))) {
				Restore(store, record, "portal destination restarted during the handoff");
				return;
			}
			if (record.DestinationIncarnation == 0) return;
			core::Metrics::Count("world.portal.reoffered", 1);
			if (LandedBody(store, record.Body) != NULL_ENTITY) {
				// It crossed, and has come back here since.
				record.Receipt.Stage = PortalTransferStage::Committed;
				record.Body.clear();
				return;
			}
			ENGINE_WARN(
				"{} restarted before it took transfer {}; the body is offered again",
				record.Receipt.DestinationWorld,
				record.Receipt.Id.Sequence
			);
			if (record.Receipt.Stage != PortalTransferStage::Committing)
				record.Receipt.Stage = PortalTransferStage::Preparing;
			record.RetryAt = store.Time().Tick;
			record.DestinationIncarnation = 0;
			record.Receipt.Motion.reset();
			// Rows the last incarnation took are gone from here, and the next one
			// takes rows only from the first.
			record.InputClosed |= record.AcknowledgedMove != 0;
		}

		// The generic body codec preserves identity bytes, so admission checks the destination's
		// live key set before it creates any transferred entities.
		bool BodyIdentityAvailable(
			ecs::Store &store, const scene::PortalBodyCopy &body, scene::BodyKey &key, std::string &failure
		) {
			std::optional<scene::BodyIdentity> transferred;
			for (const auto &node : body.Nodes)
				for (const auto &component : node.Components) {
					if (component.Type != "scene.BodyIdentity") continue;
					if (transferred) {
						failure = "portal body has multiple identities";
						return false;
					}
					scene::BodyIdentity identity;
					ByteReader reader(component.Bytes);
					ecs::Components::Describe(ecs::Components::Of<scene::BodyIdentity>())
						.Read(reader, &identity, 1);
					if (reader.Failed() || !reader.AtEnd() || !identity.Key.IsValid() ||
						identity.Generation == 0) {
						failure = "portal body has invalid identity";
						return false;
					}
					transferred = identity;
				}
			if (!transferred) {
				failure = "portal body has no identity";
				return false;
			}
			bool collision = false;
			store.Each<const scene::BodyIdentity>([&](Entity, const scene::BodyIdentity &live) {
				collision = collision || live.Key == transferred->Key;
			});
			if (collision) failure = "portal body identity is already live";
			key = transferred->Key;
			return !collision;
		}

		struct SlideResult {
			core::CFrame End;
			bool Contacted = false;
			// False when the collision index was missing or a query hit its candidate bound.
			bool Complete = true;
		};

		// Moves a collider through this world with a bounded sequence of sliding
		// contacts. A walking body grazes the floor that holds it up; stopping at
		// that contact would strand it.
		// Each blocking contact keeps the continuous step's bite so the solver
		// still reports it.
		SlideResult SlideCollider(
			const ecs::Store &store,
			const scene::Collider &collider,
			const scene::ColliderGeometry &geometry,
			const core::CFrame &from,
			core::Vector3 remaining,
			core::Vector3 angular,
			Entity ignore
		) {
			SlideResult result;
			result.End = from;
			for (int slide = 0; slide < 4 && remaining.MagnitudeSquared() > 1e-12f; ++slide) {
				const auto hit = physics::SweepPlacement(
					store, collider, geometry, result.End, remaining, angular, ignore, true
				);
				if (!hit.Complete) {
					result.Complete = false;
					return result;
				}
				if (!hit.Hit) {
					result.End = physics::Advanced(result.End, remaining, angular, 1);
					break;
				}
				result.Contacted = true;
				const float reach = remaining.Magnitude() + angular.Magnitude() * collider.Extent.Magnitude();
				const float fraction =
					std::min(1.0f, hit.Fraction + physics::CONTINUOUS_BITE / std::max(reach, .001f));
				result.End = physics::Advanced(result.End, remaining, angular, fraction);
				remaining = remaining * (1 - fraction);
				const float into = remaining.Dot(hit.Normal);
				if (into < 0) remaining = remaining - hit.Normal * into;
				angular = {};
				if (hit.ConservativeFallback) break;
			}
			return result;
		}

		bool ResolveSuffix(ecs::Store &store, scene::PortalBodyCopy &body, std::string &failure) {
			if (!body.Sweep) return true;
			scene::Collider collider;
			scene::Transform root;
			scene::Visual drawn;
			scene::Bounds size;
			bool hasCollider = false, hasRoot = false, sized = false;
			for (const auto &node : body.Nodes) {
				if (node.Key != body.Root) continue;
				for (const auto &component : node.Components) {
					ByteReader reader(component.Bytes);
					if (component.Type == "scene.Collider") {
						ecs::Components::Describe(ecs::Components::Of<scene::Collider>())
							.Read(reader, &collider, 1);
						hasCollider = !reader.Failed();
					}
					if (component.Type == "scene.Transform") {
						ecs::Components::Describe(ecs::Components::Of<scene::Transform>())
							.Read(reader, &root, 1);
						hasRoot = !reader.Failed();
					}
					if (component.Type == "scene.Visual")
						ecs::Components::Describe(ecs::Components::Of<scene::Visual>())
							.Read(reader, &drawn, 1);
					if (component.Type == "scene.Bounds") {
						ecs::Components::Describe(ecs::Components::Of<scene::Bounds>())
							.Read(reader, &size, 1);
						sized = !reader.Failed();
					}
				}
			}
			const auto &sweep = *body.Sweep;
			if (!hasCollider || !hasRoot ||
				(sweep.From.Position + sweep.Displacement - root.Frame.Position).Magnitude() > .001f) {
				failure = "portal suffix does not end at the copied root";
				return false;
			}
			physics::SyncBroadphase(store);
			// The body is not a part of this world yet, so its shape is placed here.
			scene::FittedCopy copy;
			scene::ColliderGeometry geometry = scene::ColliderShapes(store).Of(ecs::NULL_ENTITY, collider);
			if (sized)
				geometry = scene::FitGeometry(
					geometry, scene::DrawnFitOf(store, drawn.Mesh, size.HalfExtent * 2.0f), copy
				);
			const auto slid = SlideCollider(
				store,
				collider,
				geometry,
				sweep.From,
				sweep.Displacement,
				sweep.AngularDisplacement,
				ecs::NULL_ENTITY
			);
			if (!slid.Complete) {
				failure = "destination suffix collision query is unavailable or exceeds its candidate bound";
				return false;
			}
			if (!slid.Contacted) return true;
			const auto adjustment = slid.End * root.Frame.Inverse();
			for (auto &node : body.Nodes)
				for (auto &component : node.Components) {
					if (component.Type != "scene.Transform" && component.Type != "scene.PreviousTransform")
						continue;
					const auto adjust = [&]<class T>() {
						const auto &descriptor = ecs::Components::Describe(ecs::Components::Of<T>());
						T pose;
						ByteReader reader(component.Bytes);
						descriptor.Read(reader, &pose, 1);
						pose.Frame = adjustment * pose.Frame;
						ByteWriter writer;
						descriptor.Write(writer, &pose, 1);
						component.Bytes.assign(writer.Bytes().begin(), writer.Bytes().end());
					};
					if (component.Type == "scene.Transform")
						adjust.template operator()<scene::Transform>();
					else
						adjust.template operator()<scene::PreviousTransform>();
				}
			body.Sweep.reset();
			return true;
		}

		bool RoomForIncoming(const ecs::Store &store, TransferState &state) {
			if (state.In.size() < MAXIMUM_RECORDS) return true;
			auto retired = std::find_if(state.In.begin(), state.In.end(), [&](const auto &r) {
				return r.Cancelled || (r.Committed && (r.Kind != scene::PortalBodyKind::Player ||
													   r.InputClosed || !store.Alive(r.Subject)));
			});
			if (retired == state.In.end()) return false;
			auto origin = std::find_if(state.Peers.begin(), state.Peers.end(), [&](const auto &p) {
				return p.World == retired->Id.SourceWorld && p.Incarnation == retired->Id.SourceIncarnation;
			});
			if (origin != state.Peers.end())
				origin->RetiredThrough = std::max(origin->RetiredThrough, retired->Id.Sequence);
			state.In.erase(retired);
			return true;
		}

		// Maps the source's input clock onto this world at the current tick, using the
		// newest applied forwarded row. Native input queued later is timed from here.
		void AnchorForwardClock(ecs::Store &store, const Incoming &record, const scene::Character &rig) {
			if (record.Move.InputTick == 0 || record.Move.StepSeconds <= 0 || store.Time().Delta <= 0) return;
			if (record.Move.StepSeconds <= SPENT_STEP_SECONDS) {
				// It counts as applied, but its step says nothing about the clock.
				auto *spent = store.GetMutable<PlayerInputClock>(record.Subject);
				if (spent && spent->Root == rig.Root && spent->Humanoid == rig.Humanoid) {
					spent->AppliedInputTick = std::max(spent->AppliedInputTick, record.Move.InputTick);
					spent->LastQueuedInputTick = std::max(spent->LastQueuedInputTick, record.Move.InputTick);
				}
				return;
			}
			if (!store.Has<PlayerInputClock>(record.Subject)) store.Set(record.Subject, PlayerInputClock{});
			auto *clock = store.GetMutable<PlayerInputClock>(record.Subject);
			if (clock->Root != rig.Root || clock->Humanoid != rig.Humanoid) *clock = {};
			if (!clock->Native && record.Move.InputTick > clock->AnchorInputTick) {
				clock->Root = rig.Root;
				clock->Humanoid = rig.Humanoid;
				clock->AnchorWorldTick = store.Time().Tick;
				clock->AnchorInputTick = record.Move.InputTick;
				clock->InputStep = record.Move.StepSeconds;
				clock->WorldStep = store.Time().Delta;
				clock->AppliedInputTick = record.Move.InputTick;
				clock->LastQueuedInputTick = record.Move.InputTick;
			} else if (clock->Native && record.Move.InputTick > clock->AppliedInputTick) {
				// Input sent to the previous host before takeover still precedes
				// every queued native tick, so it remains the applied frontier.
				clock->AppliedInputTick = record.Move.InputTick;
			}
		}

		void ApplyForwardMove(ecs::Store &store, Incoming &record) {
			if (!record.Committed || record.InputClosed) return;
			if (!store.Alive(record.Subject)) {
				record.InputClosed = true;
				return;
			}
			if (record.Move.Sequence <= record.AppliedMove) return;
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
			if (!rig) return;
			if (!store.Has<scene::Humanoid>(rig->Humanoid)) return;
			const core::Vector3 direction = record.Through.Rotate(record.Move.Direction);
			WritePlayerMove(
				store, record.Subject, rig->Humanoid, direction, record.Move.JumpSequence > record.AppliedJump
			);
			record.AppliedMove = record.Move.Sequence;
			record.AppliedJump = record.Move.JumpSequence;
			record.AppliedInputTick = record.Move.InputTick;
			AnchorForwardClock(store, record, *rig);
			portal_observation::Input(
				store, record.Subject, PortalInputRoute::Forwarded, record.Move.InputTick, direction
			);
			static const core::LogCategory controlTrace("portal-input");
			if (controlTrace.Enabled(core::LogLevel::Trace)) {
				const auto *root = store.Get<scene::Transform>(rig->Root);
				ENGINE_LOG(
					core::LogLevel::Trace,
					"portal-input",
					"route=forwarded incarnation={} player={} world_tick={} input_tick={} delta={} "
					"input_step={} "
					"direction={},{},{} position={},{},{}",
					PortalTransferIncarnation(store),
					record.Subject.Id,
					store.Time().Tick,
					record.AppliedInputTick,
					store.Time().Delta,
					record.Move.StepSeconds,
					direction.X,
					direction.Y,
					direction.Z,
					root ? root->Frame.Position.X : 0,
					root ? root->Frame.Position.Y : 0,
					root ? root->Frame.Position.Z : 0
				);
			}
			core::Metrics::Count("world.portal.move.applied", 1);
		}
		// Moves the body through its first `count` pending rows at once, the way the
		// client predicted them: walk speed along each direction for its step, with
		// sliding contacts, for as long as `CatchUpSeconds` lasts. Logs each row as
		// caught up. False, with nothing moved, when the body or the collision index
		// cannot support it.
		bool MoveThroughRows(ecs::Store &store, Incoming &record, size_t count) {
			if (!store.Alive(record.Subject)) return false;
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
			if (!rig) return false;
			const auto *humanoid = store.Get<scene::Humanoid>(rig->Humanoid);
			const auto *collider = store.Get<scene::Collider>(rig->Root);
			const auto *transform = store.Get<scene::Transform>(rig->Root);
			if (!humanoid || !collider || !transform) return false;
			core::Vector3 displacement;
			double left = record.CatchUpSeconds;
			for (size_t index = 0; index < count; ++index) {
				const auto &move = record.PendingMoves[index];
				const double seconds = std::min(move.StepSeconds, left);
				left -= seconds;
				displacement = displacement + record.Through.Rotate(move.Direction) *
												  (humanoid->WalkSpeed * static_cast<float>(seconds));
			}
			// Height belongs to gravity and ground contact, which the solver keeps.
			const core::Vector3 up = transform->Frame.UpVector();
			if (up == core::Vector3::YAxis)
				displacement.Y = 0;
			else
				displacement = displacement - up * displacement.Dot(up);
			if (!store.HasResource<physics::PhysicsWorld>()) return false;
			const core::CFrame from = transform->Frame;
			physics::SyncBroadphase(store);
			const scene::ColliderGeometry geometry = scene::ColliderShapes(store).Of(rig->Root, *collider);
			const auto slid = SlideCollider(store, *collider, geometry, from, displacement, {}, rig->Root);
			if (!slid.Complete) return false;
			store.Set(rig->Root, scene::Transform{slid.End});
			record.CatchUpSeconds = left;
			for (size_t index = 0; index < count; ++index) {
				const auto &move = record.PendingMoves[index];
				portal_observation::Input(
					store,
					record.Subject,
					PortalInputRoute::CaughtUp,
					move.InputTick,
					record.Through.Rotate(move.Direction)
				);
			}
			return true;
		}

		// Between the source's seal at H and this world's commit the body stood still
		// while the client kept predicting it. The rows for that window arrive here
		// together after commit. Replaying them one world step at a time would leave
		// this world behind the client for the rest of the session, so all but the
		// newest step's worth are moved through at once: the client's prediction
		// model (walk speed along each direction for its step), resolved against this
		// world with sliding contacts. Returns false and leaves the rows when the
		// body or the collision index cannot support it; they then replay in time.
		//
		// The source holds its consumed input at H while frozen
		// (`FrozenPortalPlayerInput`), so the client predicted every one of these
		// rows and this lands the body where the client showed it. A client keeps a
		// body in a wormhole's throat instead, so there the rows past a short
		// allowance count and move nothing (`THROAT_CATCH_UP_SECONDS`).
		bool CatchUpForwardedMoves(ecs::Store &store, Incoming &record, double step) {
			if (!record.Committed || record.InputClosed || record.PendingMoves.empty() || step <= 0)
				return false;
			double backlog = 0;
			for (const auto &move : record.PendingMoves) {
				if (!(move.StepSeconds > 0)) return false;
				backlog += move.StepSeconds;
			}
			// Up to two steps is ordinary arrival jitter, not a frozen window.
			if (backlog <= 2 * step + 1e-6) return false;
			size_t overdue = 0;
			for (double left = backlog; overdue < record.PendingMoves.size() &&
										left - record.PendingMoves[overdue].StepSeconds >= step - 1e-6;
				 ++overdue)
				left -= record.PendingMoves[overdue].StepSeconds;
			if (overdue == 0 || !MoveThroughRows(store, record, overdue)) return false;
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
			const auto &last = record.PendingMoves[overdue - 1];
			WritePlayerMove(
				store,
				record.Subject,
				rig->Humanoid,
				record.Through.Rotate(last.Direction),
				last.JumpSequence > record.AppliedJump
			);
			record.Move = last;
			record.AppliedMove = last.Sequence;
			record.AppliedJump = last.JumpSequence;
			record.AppliedInputTick = last.InputTick;
			AnchorForwardClock(store, record, *rig);
			record.PendingMoves.erase(record.PendingMoves.begin(), record.PendingMoves.begin() + overdue);
			core::Metrics::Count("world.portal.move.caught-up", overdue);
			return true;
		}

		// Lets a body that came out of a wormhole make up for a tick it stood still
		// in, because none of its input had arrived. One still in the throat, or
		// walking on with its last input, has nothing to make up for.
		void AllowCatchUp(const ecs::Store &store, Incoming &record, double step) {
			if (!record.FromThroat || record.InputClosed || !store.Alive(record.Subject)) return;
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
			if (!rig || !store.Has<scene::Collider>(rig->Root)) return;
			const auto *intent = store.Get<scene::CharacterIntent>(rig->Humanoid);
			if (intent && intent->MoveDirection != core::Vector3{}) return;
			record.CatchUpSeconds = std::min(record.CatchUpSeconds + step, MAXIMUM_MOVE_SECONDS);
		}

		bool AcknowledgeMove(ecs::Store &store, const TransferState &state, const Incoming &record) {
			if (record.Move.Sequence == 0 && !record.InputClosed) return false;
			Message ack;
			ack.Kind = MessageKind::MoveAck;
			ack.Id = record.Id;
			ack.DestinationIncarnation = state.Incarnation;
			ByteWriter writer;
			writer.WriteUInt64(record.AppliedMove);
			writer.WriteUInt64(record.AppliedInputTick);
			writer.WriteBool(record.InputClosed);
			WriteMotion(writer, record.Motion);
			ack.Body.assign(writer.Bytes().begin(), writer.Bytes().end());
			return Send(store, record.Id.SourceWorld, ack).Expected();
		}

		// Once native input drives the body, forwarded rows the client sent the
		// previous host before its first native tick can still arrive. Each is moved
		// through once, without taking the direction from native control; a row at or
		// after that tick is native control's and is dropped. Forwarding closes after
		// one second of native control, which is the reject-through fence: a row that
		// had not arrived by then is never applied.
		//
		// A long move can pass more colliders than one sweep takes, where a shorter
		// one does not, so as many rows as fit go at once and the rest stay for the
		// next tick. A row is acknowledged only when it was moved through.
		void ApplyLateForwardedRows(ecs::Store &store, TransferState &state, Incoming &record) {
			const auto patience = static_cast<uint64_t>(
				std::ceil(1.0 / std::max(static_cast<double>(store.Time().Delta), 1e-3))
			);
			const auto late = static_cast<size_t>(
				std::ranges::find_if(
					record.PendingMoves,
					[&](const ForwardMove &move) {
						return move.InputTick == 0 || move.InputTick >= record.NativeFrom;
					}
				) -
				record.PendingMoves.begin()
			);
			if (store.Time().Tick >= record.NativeSince + patience) {
				record.InputClosed = true;
				if (late != 0) {
					core::Metrics::Count("world.portal.move.unapplied", late);
					ENGINE_WARN(
						"{} inputs from {} were not applied: the body could not be moved through them",
						late,
						record.Id.SourceWorld
					);
				}
				AcknowledgeMove(store, state, record);
				portal_observation::Handoff(
					store,
					record.Subject,
					ecs::NULL_ENTITY,
					PortalHandoffEvent::InputClosed,
					record.Id.Sequence,
					record.AppliedInputTick,
					record.Id.SourceWorld
				);
				return;
			}
			if (record.PendingMoves.empty()) return;
			size_t moved = late;
			while (moved != 0 && !MoveThroughRows(store, record, moved))
				moved /= 2;
			if (late != 0 && moved == 0) return;
			// With every late row moved through, those behind them are native control's.
			const size_t taken = moved == late ? record.PendingMoves.size() : moved;
			if (moved != 0 && record.PendingMoves[moved - 1].JumpSequence > record.AppliedJump) {
				const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
				auto *intent = store.GetMutable<scene::CharacterIntent>(rig->Humanoid);
				if (intent != nullptr && scene::PlayerDriverOf(store, rig->Humanoid, record.Subject) != 0)
					intent->Jump = true;
			}
			const auto last = record.PendingMoves[taken - 1];
			record.Move = last;
			record.AppliedMove = last.Sequence;
			record.AppliedJump = last.JumpSequence;
			record.AppliedInputTick = std::max(record.AppliedInputTick, last.InputTick);
			core::Metrics::Count("world.portal.move.late", moved);
			core::Metrics::Count("world.portal.move.rejected", taken - moved);
			record.PendingMoves.erase(record.PendingMoves.begin(), record.PendingMoves.begin() + taken);
			AcknowledgeMove(store, state, record);
		}
		// Whether this world has a cross-world wormhole pair to `world`.
		bool WormholeTo(const ecs::Store &store, std::string_view world) {
			std::vector<scene::WormholeRoute> routes;
			scene::GatherWormholeRoutes(store, routes);
			return std::any_of(routes.begin(), routes.end(), [&](const scene::WormholeRoute &route) {
				return route.DestinationWorld.Text() == world;
			});
		}

		void Process(ecs::Store &store, TransferState &state, std::string_view from, const Message &message) {
			if (message.Kind == MessageKind::MoveAck) {
				const auto found = std::find_if(state.Out.begin(), state.Out.end(), [&](const auto &record) {
					return record.Receipt.Id == message.Id && record.Receipt.DestinationWorld == from &&
						   record.DestinationIncarnation != 0 &&
						   record.DestinationIncarnation == message.DestinationIncarnation;
				});
				if (found == state.Out.end()) return;
				ByteReader reader(message.Body);
				const auto applied = reader.ReadUInt64();
				const auto inputTick = reader.ReadUInt64();
				const auto closed = reader.ReadUInt8();
				const auto motion = ReadMotion(reader);
				if (reader.Failed() || !reader.AtEnd() || closed > 1 || applied > found->Move.Sequence ||
					inputTick > found->Move.InputTick || (applied == 0 && inputTick != 0) ||
					(applied == found->Move.Sequence && inputTick != found->Move.InputTick))
					return;
				if (motion && (motion->DestinationIncarnation != message.DestinationIncarnation ||
							   motion->InputTick > inputTick))
					return;
				if (motion && (!found->Receipt.Motion ||
							   (motion->DestinationTick > found->Receipt.Motion->DestinationTick &&
								motion->InputTick >= found->Receipt.Motion->InputTick)))
					found->Receipt.Motion = motion;
				found->AcknowledgedMove = std::max(found->AcknowledgedMove, applied);
				std::erase_if(found->PendingMoves, [&](const ForwardMove &move) {
					return move.Sequence <= found->AcknowledgedMove;
				});
				found->Receipt.AcknowledgedInputTick =
					std::max(found->Receipt.AcknowledgedInputTick, inputTick);
				if (closed != 0 && !found->InputClosed)
					portal_observation::Handoff(
						store,
						found->Subject,
						found->Root,
						PortalHandoffEvent::InputClosed,
						found->Receipt.Id.Sequence,
						inputTick,
						found->Receipt.DestinationWorld
					);
				found->InputClosed |= closed != 0;
				return;
			}
			if (message.Kind == MessageKind::Move) {
				if (from != message.Id.SourceWorld || message.DestinationIncarnation != state.Incarnation)
					return;
				const auto found = std::find_if(state.In.begin(), state.In.end(), [&](const auto &record) {
					return record.Id == message.Id && record.Kind == scene::PortalBodyKind::Player &&
						   !record.Cancelled;
				});
				ByteReader reader(message.Body);
				std::vector<ForwardMove> moves;
				if (!ReadMoveSegment(reader, moves) || !reader.AtEnd()) return;
				if (found == state.In.end()) {
					const auto peer =
						std::find_if(state.Peers.begin(), state.Peers.end(), [&](const auto &entry) {
							return entry.World == from && entry.Incarnation == message.Id.SourceIncarnation &&
								   message.Id.Sequence <= entry.RetiredThrough;
						});
					if (peer == state.Peers.end()) return;
					Incoming retired;
					retired.Id = message.Id;
					retired.InputClosed = true;
					AcknowledgeMove(store, state, retired);
					return;
				}
				uint64_t expected = found->AppliedMove + found->PendingMoves.size() + 1;
				for (const auto &move : moves) {
					if (move.Sequence < expected) continue;
					// A packet may be duplicated or reordered, but it may not skip a source input.
					if (move.Sequence != expected || found->PendingMoves.size() == MAXIMUM_FORWARDED_INPUTS)
						break;
					found->PendingMoves.push_back(move);
					++expected;
				}
				found->MotionReplyPending = true;
				if (found->InputClosed) AcknowledgeMove(store, state, *found);
				return;
			}
			if (message.Kind == MessageKind::Ready || message.Kind == MessageKind::Prepared ||
				message.Kind == MessageKind::Sealed || message.Kind == MessageKind::Done ||
				message.Kind == MessageKind::Refuse || message.Kind == MessageKind::Cancelled ||
				message.Kind == MessageKind::Unknown) {
				const auto found = std::find_if(state.Out.begin(), state.Out.end(), [&](const auto &record) {
					return record.Receipt.Id == message.Id && record.Receipt.DestinationWorld == from;
				});
				if (found == state.Out.end()) return;
				auto &record = *found;
				if (message.Kind == MessageKind::Cancelled) {
					if (record.Receipt.Stage == PortalTransferStage::Cancelling)
						Restore(store, record, record.Receipt.Diagnostic);
					return;
				}
				if (record.Receipt.Stage == PortalTransferStage::Cancelling) return;
				if (message.Kind == MessageKind::Unknown) {
					if (message.Fence == record.Receipt.Fence &&
						message.DestinationIncarnation != record.DestinationIncarnation)
						OutliveDestination(store, record);
					return;
				}
				if (message.Kind == MessageKind::Refuse) {
					Restore(store, record, message.Diagnostic);
					return;
				}
				if (message.Kind == MessageKind::Done) {
					if (record.Receipt.Stage == PortalTransferStage::Committing &&
						(record.DestinationIncarnation == 0 ||
						 message.DestinationIncarnation == record.DestinationIncarnation)) {
						record.DestinationIncarnation = message.DestinationIncarnation;
						record.Receipt.Stage = PortalTransferStage::Committed;
						record.Body.clear();
					} else if (record.BaselineSealed && message.DestinationIncarnation != 0 &&
							   (record.Receipt.Stage == PortalTransferStage::Preparing ||
								record.Receipt.Stage == PortalTransferStage::Prepared)) {
						// Only a Commit for this receipt makes a destination answer Done, so a
						// sealed record that sent none is a journal replay whose commit landed
						// before the restart. The frozen copy here is the stale one.
						record.DestinationIncarnation = message.DestinationIncarnation;
						RetireSource(store, record);
						record.Receipt.Stage = PortalTransferStage::Committed;
						record.Body.clear();
					}
					return;
				}
				if (message.DestinationIncarnation == 0 ||
					message.Fence.TopologyRevision != record.Receipt.Fence.TopologyRevision ||
					message.Fence.AuthorityEpoch != record.Receipt.Fence.AuthorityEpoch ||
					message.Fence.PrepareRevision != record.Receipt.Fence.PrepareRevision)
					return;
				if (message.Kind == MessageKind::Ready) {
					if (record.Receipt.Stage == PortalTransferStage::Committing &&
						record.DestinationIncarnation == 0) {
						// The offer held the sealed baseline and its whole fence, so the
						// new incarnation needs nothing more before the commit.
						record.DestinationIncarnation = message.DestinationIncarnation;
						record.RetryAt = store.Time().Tick;
						return;
					}
					if (record.Receipt.Stage != PortalTransferStage::Preparing) return;
					Message prepare = message;
					prepare.Kind = MessageKind::Prepare;
					prepare.Body = record.Body;
					prepare.Fence = record.Receipt.Fence;
					const auto ticket = Send(store, from, prepare);
					if (!ticket.Expected()) return;
					record.DestinationIncarnation = message.DestinationIncarnation;
					record.Ticket = ticket;
					record.RetryAt = store.Time().Tick + RETRY_TICKS;
					return;
				}
				if (message.Kind == MessageKind::Prepared) {
					if (record.Receipt.Stage != PortalTransferStage::Preparing ||
						message.DestinationIncarnation != record.DestinationIncarnation)
						return;
					// Authority moves at the band, not at w = 0: until then the
					// destination stays prepared and the source keeps simulating.
					if (record.Wormhole && !record.WormholeCommitted) {
						record.HeldPrepared = message;
						return;
					}
					record.HeldPrepared.reset();
					// A journal replay already holds its sealed baseline: send that, never a
					// new capture of the frozen body.
					if (record.BaselineSealed) {
						record.Receipt.Stage = PortalTransferStage::Prepared;
						Message seal = message;
						seal.Kind = MessageKind::SealBaseline;
						seal.Fence = record.Receipt.Fence;
						seal.Body = record.Body;
						const auto ticket = Send(store, from, seal);
						if (ticket.Expected()) record.Ticket = ticket;
						record.RetryAt = store.Time().Tick + RETRY_TICKS;
						return;
					}
					// Preparation reserves only the initial body. Capture H while this world
					// still owns simulation, then replace the reservation with that immutable baseline.
					scene::PortalBodyCopy baseline;
					const ecs::ComponentId localComponents[]{ecs::Components::Assigned<PlayerInputClock>()};
					std::string failure;
					const bool captured =
						record.Receipt.Kind == scene::PortalBodyKind::Player
							? scene::CapturePortalBody(
								  store, record.Subject, baseline, failure, localComponents
							  )
							: scene::CapturePortalObject(store, record.Subject, baseline, failure);
					if (!captured) {
						Restore(store, record, "portal cannot capture handoff baseline: " + failure);
						return;
					}
					baseline.Sweep = record.Sweep;
					if (record.Wormhole) {
						scene::WormholeCarry carry;
						if (!scene::CaptureWormholeCarry(store, record.Root, carry)) {
							Restore(store, record, "wormhole rider left its throat before the seal");
							return;
						}
						baseline.Wormhole = std::move(carry);
					}
					// The source kept simulating with input it also forwarded since Begin, so
					// H already contains every move it applied: scheduled ones through its
					// clock, immediate ones through `NotePortalPlayerInputApplied`.
					if (record.Receipt.Kind == scene::PortalBodyKind::Player) {
						baseline.AppliedInputTick = std::max(
							AppliedPortalPlayerInput(store, record.Subject).value_or(0), record.LocalInputTick
						);
						// From here the body is frozen and holds exactly this input.
						record.LocalInputTick = baseline.AppliedInputTick;
					}
					portal_observation::Handoff(
						store,
						record.Subject,
						record.Root,
						PortalHandoffEvent::Sealed,
						record.Receipt.Id.Sequence,
						baseline.AppliedInputTick,
						record.Receipt.DestinationWorld
					);
					if (baseline.Sweep) {
						const auto *root = store.Get<scene::Transform>(record.Root);
						if (root == nullptr) {
							Restore(store, record, "portal handoff root has no baseline pose");
							return;
						}
						// H is captured after the initial aperture crossing. Keep the suffix
						// rooted at that crossing, then extend it to H so its endpoint still
						// names the newly captured body rather than the stale offer pose.
						baseline.Sweep->Displacement = root->Frame.Position - baseline.Sweep->From.Position;
					}
					if (!scene::MapPortalBody(baseline, record.Receipt.Through, failure)) {
						Restore(store, record, "portal cannot map handoff baseline: " + failure);
						return;
					}
					if (record.SourceMouth) {
						const auto *transform = store.Get<scene::Transform>(record.Root);
						const auto *motion = store.Get<scene::Motion>(record.Root);
						if (!transform || !motion) {
							Restore(store, record, "portal handoff root stopped before baseline");
							return;
						}
						const auto mapped = physics::MapPortalMotion(
							record.Receipt.Through,
							transform->Frame.Position,
							*motion,
							*record.SourceMouth,
							*record.DestinationMouth
						);
						for (auto &node : baseline.Nodes)
							if (node.Key == baseline.Root)
								for (auto &component : node.Components)
									if (component.Type == "scene.Motion") {
										ByteWriter encoded;
										ecs::Components::Describe(ecs::Components::Of<scene::Motion>())
											.Write(encoded, &mapped, 1);
										component.Bytes.assign(
											encoded.Bytes().begin(), encoded.Bytes().end()
										);
									}
					}
					ByteWriter writer;
					if (!scene::WritePortalBody(writer, baseline) ||
						writer.Size() > MAXIMUM_BYTES - std::min(MAXIMUM_BYTES, HeldBytes(state))) {
						Restore(store, record, "portal handoff baseline exceeds source byte bound");
						return;
					}
					record.Body.assign(writer.Bytes().begin(), writer.Bytes().end());
					record.Receipt.Stage = PortalTransferStage::Prepared;
					record.Receipt.Fence.BaselineId = record.Receipt.Fence.PrepareRevision;
					record.Receipt.Fence.BaselineHash = assets::Hasher::Of(record.Body);
					record.Receipt.Fence.H = {
						std::string(store.Name()), store.Time().Tick, message.Fence.H.DestinationTick
					};
					Message seal = message;
					seal.Kind = MessageKind::SealBaseline;
					seal.Fence = record.Receipt.Fence;
					seal.Body = record.Body;
					record.Animation = HoldAnimation(store, record.Subject, record.Receipt.Kind);
					record.OriginalMotion = store.Get<scene::Motion>(record.Root)
												? *store.Get<scene::Motion>(record.Root)
												: scene::Motion{};
					record.WasSimulated = store.Has<scene::Simulated>(record.Root);
					record.WasSleeping = !store.Has<scene::Motion>(record.Root);
					if (const auto *owner = store.Get<scene::NetworkOwner>(record.Root)) {
						record.HadOwner = true;
						record.OriginalOwner = *owner;
					}
					for (const auto &animation : record.Animation) {
						if (animation.Animator) store.Remove<scene::Animator>(animation.Owner);
						if (animation.Track) store.Remove<scene::AnimationTrack>(animation.Owner);
					}
					store.Remove<scene::Motion>(record.Root);
					store.Remove<scene::Simulated>(record.Root);
					store.Remove<scene::NetworkOwner>(record.Root);
					if (auto *steering = store.GetMutableImmediate<scene::Humanoid>(record.Humanoid)) {
						record.OriginalHumanoid = *steering;
						steering->Enabled = false;
					}
					// The rider is H too: it stops where the baseline says it is.
					if (auto *rider = store.GetMutable<scene::WormholeRider>(record.Root))
						rider->Sealed = true;
					// The final baseline is H even when the bus is full. Stop the source
					// before attempting delivery so a retry cannot describe an older body.
					const auto ticket = Send(store, from, seal);
					if (!ticket.Expected()) {
						record.RetryAt = store.Time().Tick + RETRY_TICKS;
						return;
					}
					record.Ticket = ticket;
					record.RetryAt = store.Time().Tick + RETRY_TICKS;
					if (state.RequirePlayerAdmission &&
						record.Receipt.Kind == scene::PortalBodyKind::Player) {
						if (record.AdmittedIncarnation == 0) {
							record.Receipt.Stage = PortalTransferStage::Prepared;
							record.Ticket = ticket;
							record.RetryAt = store.Time().Tick + RETRY_TICKS;
							return;
						}
						if (record.AdmittedIncarnation != message.DestinationIncarnation) return;
					}
					return;
				}
				if (message.Kind != MessageKind::Sealed ||
					record.Receipt.Stage != PortalTransferStage::Prepared ||
					message.DestinationIncarnation != record.DestinationIncarnation ||
					message.Fence != record.Receipt.Fence)
					return;
				record.BaselineSealed = true;
				if (state.Durability == PortalTransferDurability::InMemoryOnly)
					record.DecisionAccepted = true;
				return;
			}
			if (from != message.Id.SourceWorld) return;
			auto peer = std::find_if(state.Peers.begin(), state.Peers.end(), [&](const auto &p) {
				return p.World == from;
			});
			if (peer == state.Peers.end()) {
				if (state.Peers.size() == MAXIMUM_RECORDS) {
					// The one heard from longest ago makes room, unless something it sent
					// is still open here.
					const auto idle =
						std::find_if(state.Peers.begin(), state.Peers.end(), [&](const auto &p) {
							return std::none_of(state.In.begin(), state.In.end(), [&](const auto &r) {
								return r.Id.SourceWorld == p.World && !r.Committed && !r.Cancelled;
							});
						});
					if (idle != state.Peers.end()) state.Peers.erase(idle);
				}
				if (state.Peers.size() == MAXIMUM_RECORDS) {
					Send(
						store,
						from,
						Response(state, message, MessageKind::Refuse, "portal peer bound reached")
					);
					return;
				}
				state.Peers.push_back({std::string(from), message.Id.SourceIncarnation, 0, {}});
			} else {
				// Kept in the order they were last heard from.
				std::rotate(peer, peer + 1, state.Peers.end());
			}
			peer = state.Peers.end() - 1;
			if (message.Id.SourceIncarnation != peer->Incarnation) {
				// A retired incarnation, or a sealed fence from one never current here, is a
				// journal replay from an earlier process of that world. It may not retire the
				// current incarnation; it learns the outcome instead, so its frozen body does
				// not wait forever: Done when this world committed it, refused otherwise.
				if (std::ranges::find(peer->RetiredIncarnations, message.Id.SourceIncarnation) !=
						peer->RetiredIncarnations.end() ||
					message.Fence.BaselineId != 0) {
					const auto committed = std::find_if(state.In.begin(), state.In.end(), [&](const auto &r) {
						return r.Id == message.Id && r.Committed;
					});
					if (committed != state.In.end())
						Send(store, from, Response(state, message, MessageKind::Done));
					else if (message.Kind == MessageKind::Cancel)
						Send(store, from, Response(state, message, MessageKind::Cancelled));
					else
						Send(
							store,
							from,
							Response(
								state, message, MessageKind::Refuse, "portal source incarnation replaced"
							)
						);
					return;
				}
				// The oldest is forgotten: nothing that process sent is still on its way
				// after the world restarted this many times.
				if (peer->RetiredIncarnations.size() == MAXIMUM_RECORDS)
					peer->RetiredIncarnations.erase(peer->RetiredIncarnations.begin());
				peer->RetiredIncarnations.push_back(peer->Incarnation);
				state.In.erase(
					std::remove_if(
						state.In.begin(),
						state.In.end(),
						[&](const auto &r) { return !r.Committed && r.Id.SourceWorld == from; }
					),
					state.In.end()
				);
				peer->Incarnation = message.Id.SourceIncarnation;
				peer->RetiredThrough = 0;
			}
			auto found = std::find_if(state.In.begin(), state.In.end(), [&](const auto &r) {
				return r.Id == message.Id;
			});
			if (message.Kind == MessageKind::Cancel) {
				if (found != state.In.end() && found->Committed) {
					Send(store, from, Response(state, message, MessageKind::Done));
					return;
				}
				if (found == state.In.end()) {
					// Retired history no longer proves whether this receipt committed.
					if (message.Id.Sequence <= peer->RetiredThrough) return;
					if (!RoomForIncoming(store, state)) return;
					Incoming cancelled;
					cancelled.Id = message.Id;
					cancelled.Cancelled = true;
					state.In.push_back(std::move(cancelled));
				} else {
					found->Cancelled = true;
					found->Body = std::vector<std::byte>{};
				}
				Send(store, from, Response(state, message, MessageKind::Cancelled));
				return;
			}
			if (found != state.In.end()) {
				if (found->Cancelled) {
					Send(store, from, Response(state, message, MessageKind::Cancelled));
					return;
				}
				if (message.Kind == MessageKind::Offer) {
					if (!found->Committed && (found->Body != message.Body || found->Fence != message.Fence)) {
						Send(
							store,
							from,
							Response(state, message, MessageKind::Refuse, "portal receipt payload changed")
						);
						return;
					}
					Send(
						store,
						from,
						Response(state, message, found->Committed ? MessageKind::Done : MessageKind::Ready)
					);
					return;
				}
				if (message.Kind == MessageKind::Prepare) {
					// A late duplicate of the Prepare a sealed baseline already
					// replaced: it still carries the offered body, not the baseline.
					if (!found->Committed && found->Fence.BaselineId != 0 && message.Body != found->Body &&
						message.Fence.PrepareRevision <= found->Fence.PrepareRevision)
						return;
					if (found->Committed || found->Fence.TopologyRevision != message.Fence.TopologyRevision ||
						found->Fence.AuthorityEpoch != message.Fence.AuthorityEpoch ||
						message.Fence.PrepareRevision < found->Fence.PrepareRevision ||
						message.Body != found->Body) {
						Send(
							store,
							from,
							Response(state, message, MessageKind::Refuse, "portal prepare fence changed")
						);
						return;
					}
					found->Fence.PrepareRevision = message.Fence.PrepareRevision;
					Message prepared = Response(state, message, MessageKind::Prepared);
					prepared.Fence.H.Domain = std::string(store.Name());
					prepared.Fence.H.DestinationTick = store.Time().Tick;
					Send(store, from, prepared);
					return;
				}
				if (message.Kind == MessageKind::SealBaseline) {
					scene::PortalBodyCopy baseline;
					ByteReader reader(message.Body);
					std::string failure;
					if (found->Committed || message.Fence.PrepareRevision != found->Fence.PrepareRevision ||
						!ValidFence(message.Fence, true) || !scene::ReadPortalBody(reader, baseline) ||
						!reader.AtEnd() || baseline.Kind != found->Kind ||
						!ResolveSuffix(store, baseline, failure) ||
						assets::Hasher::Of(message.Body) != message.Fence.BaselineHash) {
						Send(
							store,
							from,
							Response(state, message, MessageKind::Refuse, "portal sealed baseline changed")
						);
						return;
					}
					found->Body = message.Body;
					found->Fence = message.Fence;
					if (found->SealedAt == 0) found->SealedAt = store.Time().Tick;
					Send(store, from, Response(state, message, MessageKind::Sealed));
					return;
				}
				if (message.Kind != MessageKind::Commit ||
					message.DestinationIncarnation != state.Incarnation || message.Fence != found->Fence ||
					!ValidFence(message.Fence, true))
					return;
				if (found->Committed) {
					Send(store, from, Response(state, message, MessageKind::Done));
					return;
				}
				scene::PortalBodyCopy body;
				ByteReader reader(found->Body);
				std::string failure;
				scene::PortalBodyArrival arrival;
				scene::BodyKey key;
				if (LandedBody(store, found->Body) != NULL_ENTITY) {
					// This world took the body before it was brought back from a
					// checkpoint, and the answer was lost. Its input is native by now.
					found->Committed = true;
					found->InputClosed = true;
					found->Body.clear();
					Send(store, from, Response(state, message, MessageKind::Done));
					return;
				}
				if (!scene::ReadPortalBody(reader, body) || !reader.AtEnd() ||
					!ResolveSuffix(store, body, failure) ||
					!BodyIdentityAvailable(store, body, key, failure) ||
					!scene::AdmitPortalBody(store, body, arrival, failure)) {
					ENGINE_WARN("portal commit remains pending: {}", failure);
					return;
				}
				if (body.Wormhole) {
					// It continues as a rider of this world's pair from the sealed w.
					if (!scene::AdmitWormholeCarry(store, arrival.Root, *body.Wormhole, core::Name(from))) {
						if (body.Kind == scene::PortalBodyKind::Player) {
							(void)scene::RemoveCharacter(store, arrival.Player);
							store.DestroyInstance(arrival.Player);
						} else
							store.DestroyInstance(arrival.Root);
						ENGINE_WARN("portal commit remains pending: no wormhole pair to {}", from);
						return;
					}
				} else if (body.RootSleeping && store.HasResource<physics::PhysicsWorld>() &&
						   !physics::SetSleeping(store, arrival.Root, true)) {
					if (body.Kind == scene::PortalBodyKind::Player) {
						(void)scene::RemoveCharacter(store, arrival.Player);
						store.DestroyInstance(arrival.Player);
					} else
						store.DestroyInstance(arrival.Root);
					ENGINE_WARN("portal commit remains pending: destination cannot restore sleep state");
					return;
				}
				if (body.RootSleeping && !body.Wormhole && !store.HasResource<physics::PhysicsWorld>())
					store.Remove<scene::Motion>(arrival.Root);
				// Each arrival is a new incarnation of the body, so a stale record of an
				// earlier one, such as a replayed journal decision, cannot name it.
				Entity carrier = NULL_ENTITY;
				store.Each<const scene::BodyIdentity>([&](Entity entity,
														  const scene::BodyIdentity &identity) {
					if (identity.Key == key) carrier = entity;
				});
				if (carrier != NULL_ENTITY) {
					auto identity = *store.Get<scene::BodyIdentity>(carrier);
					++identity.Generation;
					store.Set(carrier, identity);
				}
				found->Subject = body.Kind == scene::PortalBodyKind::Player ? arrival.Player : arrival.Root;
				found->ArrivalFrame = store.Get<scene::Transform>(arrival.Root)->Frame;
				found->BaselineInputTick = body.AppliedInputTick;
				{
					PortalArrivalRecord arrived;
					if (auto *log =
							portal_observation::Begin(store, found->Subject, arrival.Root, arrived.Stamp)) {
						arrived.Transfer = found->Id.Sequence;
						arrived.Position = found->ArrivalFrame->Position;
						arrived.BaselineInputTick = found->BaselineInputTick;
						arrived.Source.Assign(found->Id.SourceWorld);
						log->Arrivals.Append(arrived);
					}
					portal_observation::Handoff(
						store,
						found->Subject,
						arrival.Root,
						PortalHandoffEvent::Committed,
						found->Id.Sequence,
						found->BaselineInputTick,
						found->Id.SourceWorld
					);
				}
				found->Committed = true;
				found->Body.clear();
				if (body.Wormhole) {
					found->FromThroat = true;
					found->CatchUpSeconds = THROAT_CATCH_UP_SECONDS;
				} else if (found->SealedAt != 0)
					found->CatchUpSeconds +=
						static_cast<double>(store.Time().Tick - found->SealedAt) * store.Time().Delta;
				ApplyForwardMove(store, *found);
				AcknowledgeMove(store, state, *found);
				Send(store, from, Response(state, message, MessageKind::Done));
				return;
			}
			if (message.Id.Sequence <= peer->RetiredThrough) return;
			if ((message.Kind == MessageKind::Prepare || message.Kind == MessageKind::SealBaseline ||
				 message.Kind == MessageKind::Commit) &&
				message.DestinationIncarnation != state.Incarnation) {
				// Sent to an earlier process of this world, which took what it knew of
				// the receipt with it. Without an answer the source would wait forever.
				Send(store, from, Response(state, message, MessageKind::Unknown));
				return;
			}
			if (message.Kind != MessageKind::Offer || !ValidFence(message.Fence)) return;
			if (std::count_if(
					state.In.begin(),
					state.In.end(),
					[](const auto &r) { return !r.Committed && !r.Cancelled; }
				) >= static_cast<std::ptrdiff_t>(MAXIMUM_ACTIVE) ||
				message.Body.size() > MAXIMUM_BYTES - std::min(MAXIMUM_BYTES, HeldBytes(state))) {
				Send(
					store,
					from,
					Response(state, message, MessageKind::Refuse, "portal reservation bound reached")
				);
				return;
			}
			scene::PortalBodyCopy body;
			ByteReader reader(message.Body);
			std::string failure;
			if (!scene::ReadPortalBody(reader, body) || !reader.AtEnd() ||
				(body.Kind == scene::PortalBodyKind::Player && scene::PlayersOf(store) == NULL_ENTITY) ||
				scene::WorkspaceOf(store) == NULL_ENTITY || !ResolveSuffix(store, body, failure) ||
				(body.Wormhole && !WormholeTo(store, from))) {
				Send(
					store,
					from,
					Response(
						state,
						message,
						MessageKind::Refuse,
						"destination refuses malformed rig or missing services"
					)
				);
				return;
			}
			const auto *settings = store.Get<scene::PlayersServiceComponent>(scene::PlayersOf(store));
			const auto reservations =
				static_cast<size_t>(std::count_if(state.In.begin(), state.In.end(), [](const auto &r) {
					return !r.Committed && !r.Cancelled && r.Kind == scene::PortalBodyKind::Player;
				}));
			if (body.Kind == scene::PortalBodyKind::Player && settings != nullptr &&
				scene::PlayerCount(store) + reservations >=
					static_cast<size_t>(std::max(0, settings->MaxPlayers))) {
				Send(
					store,
					from,
					Response(state, message, MessageKind::Refuse, "destination player capacity reached")
				);
				return;
			}
			if (!RoomForIncoming(store, state)) return;
			Incoming incoming;
			incoming.Kind = body.Kind;
			incoming.Id = message.Id;
			incoming.Body = message.Body;
			incoming.Through = message.Through;
			incoming.Fence = message.Fence;
			state.In.push_back(std::move(incoming));
			Send(store, from, Response(state, message, MessageKind::Ready));
		}

		void PumpNativeMoves(ecs::Store &store) {
			ENGINE_PROFILE("portal native input");
			if (store.AdoptOnly()) return;
			// Recorded after the walk: a log row is a resource write, not a row move,
			// but keeping every write outside `Each` matches the rest of this pass.
			struct Applied {
				Entity Player;
				uint64_t InputTick;
				core::Vector3 Direction;
			};
			std::vector<Applied> observed;
			store.Each<PlayerInputClock>([&](Entity player, PlayerInputClock &clock) {
				if (!clock.Native) return;
				const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
				if (!rig || rig->Root != clock.Root || rig->Humanoid != clock.Humanoid) {
					clock = {};
					return;
				}
				if (!store.Has<scene::Humanoid>(clock.Humanoid)) return;
				while (clock.Count != 0) {
					const auto &move = clock.Pending[clock.Begin];
					if (move.PhysicsTick > store.Time().Tick) break;
					const auto previousDirection = scene::CommandOf(store, clock.Humanoid).Move;
					WritePlayerMove(store, player, clock.Humanoid, move.Direction, move.Jump);
					clock.AppliedInputTick = move.InputTick;
					observed.push_back({player, move.InputTick, move.Direction});
					clock.Begin = (clock.Begin + 1) % MAXIMUM_NATIVE_INPUTS;
					--clock.Count;
					if (previousDirection != core::Vector3{} && move.Direction == core::Vector3{}) {
						ENGINE_LOG(
							core::LogLevel::Trace,
							"portal-input-stop",
							"route=scheduled incarnation={} player={} humanoid={} world_tick={} "
							"input_tick={} direction=0,0,0",
							PortalTransferIncarnation(store),
							player.Id,
							clock.Humanoid.Id,
							store.Time().Tick,
							clock.AppliedInputTick
						);
					}
					ENGINE_LOG(
						core::LogLevel::Trace,
						"portal-input",
						"route=scheduled incarnation={} player={} world_tick={} input_tick={} delta={} "
						"input_step={} humanoid={} direction={},{},{}",
						PortalTransferIncarnation(store),
						player.Id,
						store.Time().Tick,
						clock.AppliedInputTick,
						store.Time().Delta,
						clock.InputStep,
						clock.Humanoid.Id,
						move.Direction.X,
						move.Direction.Y,
						move.Direction.Z
					);
					core::Metrics::Count("world.portal.native.applied", 1);
				}
			});
			for (const auto &applied : observed)
				portal_observation::Input(
					store, applied.Player, PortalInputRoute::Scheduled, applied.InputTick, applied.Direction
				);
			// Native control starts here. Forwarded rows from before it may still
			// arrive; `ApplyLateForwardedRows` takes them, then closes forwarding.
			for (const auto &applied : observed)
				ClosePortalPlayerMoveForwarding(store, applied.Player, applied.InputTick);
		}

		// Makes every queued move play `ticks` world ticks sooner, the next tick at the
		// soonest. Moves that then share a tick become one, as when they are queued.
		void PlaySooner(PlayerInputClock &clock, uint64_t now, uint64_t ticks) {
			std::array<ScheduledMove, MAXIMUM_NATIVE_INPUTS> kept{};
			size_t count = 0;
			for (size_t index = 0; index < clock.Count; ++index) {
				ScheduledMove move = clock.Pending[(clock.Begin + index) % MAXIMUM_NATIVE_INPUTS];
				move.PhysicsTick = std::max(now + 1, move.PhysicsTick - std::min(move.PhysicsTick, ticks));
				if (count != 0 && kept[count - 1].PhysicsTick == move.PhysicsTick) {
					move.Jump |= kept[count - 1].Jump;
					kept[count - 1] = move;
					core::Metrics::Count("world.portal.native.coalesced", 1);
				} else {
					kept[count++] = move;
				}
			}
			clock.Pending = kept;
			clock.Begin = 0;
			clock.Count = count;
		}

		void WriteInputClocks(ByteWriter &writer, const void *values, size_t count) {
			const auto *clocks = static_cast<const PlayerInputClock *>(values);
			for (size_t index = 0; index < count; ++index) {
				const auto &clock = clocks[index];
				writer.WriteUInt64(clock.Root.Id);
				writer.WriteUInt64(clock.Humanoid.Id);
				writer.WriteUInt64(clock.AnchorWorldTick);
				writer.WriteUInt64(clock.AnchorInputTick);
				writer.WriteDouble(clock.InputStep);
				writer.WriteDouble(clock.WorldStep);
				writer.WriteUInt64(clock.AppliedInputTick);
				writer.WriteUInt64(clock.LastQueuedInputTick);
				writer.WriteUInt64(clock.Heard);
				writer.WriteUInt64(clock.LeastWait);
				writer.WriteUInt64(clock.FirstWait);
				writer.WriteBool(clock.Native);
				writer.WriteUInt32(static_cast<uint32_t>(clock.Count));
				for (size_t offset = 0; offset < clock.Count; ++offset) {
					const auto &move = clock.Pending[(clock.Begin + offset) % MAXIMUM_NATIVE_INPUTS];
					writer.WriteUInt64(move.InputTick);
					writer.WriteUInt64(move.PhysicsTick);
					writer.WriteFloat(move.Direction.X);
					writer.WriteFloat(move.Direction.Y);
					writer.WriteFloat(move.Direction.Z);
					writer.WriteBool(move.Jump);
				}
			}
		}
		void ReadInputClocks(ByteReader &reader, void *values, size_t count) {
			auto *clocks = static_cast<PlayerInputClock *>(values);
			for (size_t index = 0; index < count; ++index) {
				PlayerInputClock clock;
				clock.Root = Entity(reader.ReadUInt64());
				clock.Humanoid = Entity(reader.ReadUInt64());
				clock.AnchorWorldTick = reader.ReadUInt64();
				clock.AnchorInputTick = reader.ReadUInt64();
				clock.InputStep = reader.ReadDouble();
				clock.WorldStep = reader.ReadDouble();
				clock.AppliedInputTick = reader.ReadUInt64();
				clock.LastQueuedInputTick = reader.ReadUInt64();
				clock.Heard = reader.ReadUInt64();
				clock.LeastWait = reader.ReadUInt64();
				clock.FirstWait = reader.ReadUInt64();
				clock.Native = StrictBool(reader);
				clock.Count = reader.ReadUInt32();
				if (clock.Count > MAXIMUM_NATIVE_INPUTS || !std::isfinite(clock.InputStep) ||
					!std::isfinite(clock.WorldStep) || clock.InputStep < 0 || clock.WorldStep < 0 ||
					(clock.Root != NULL_ENTITY &&
					 (clock.Humanoid == NULL_ENTITY || clock.InputStep == 0 || clock.WorldStep == 0)) ||
					(clock.Native && clock.Root == NULL_ENTITY) ||
					clock.AppliedInputTick > clock.LastQueuedInputTick) {
					reader.Fail();
					return;
				}
				uint64_t previousInput = clock.AppliedInputTick, previousPhysics = 0;
				for (size_t offset = 0; offset < clock.Count; ++offset) {
					auto &move = clock.Pending[offset];
					move.InputTick = reader.ReadUInt64();
					move.PhysicsTick = reader.ReadUInt64();
					move.Direction = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
					move.Jump = StrictBool(reader);
					if (!clock.Native || move.InputTick <= previousInput ||
						move.InputTick > clock.LastQueuedInputTick || move.PhysicsTick < previousPhysics ||
						!ValidDirection(move.Direction))
						reader.Fail();
					previousInput = move.InputTick;
					previousPhysics = move.PhysicsTick;
				}
				if (reader.Failed()) return;
				clocks[index] = clock;
			}
		}

		void WriteStates(ByteWriter &writer, const void *values, size_t count) {
			const auto *states = static_cast<const TransferState *>(values);
			for (size_t index = 0; index < count; ++index) {
				const auto &state = states[index];
				writer.WriteUInt64(state.Incarnation);
				writer.WriteUInt64(state.NextSequence);
				writer.WriteUInt64(state.Opening.Value);
				writer.WriteBool(state.Open);
				writer.WriteBool(state.RequirePlayerAdmission);
				writer.WriteUInt8(static_cast<uint8_t>(state.Durability));
				writer.WriteUInt32(static_cast<uint32_t>(state.Out.size()));
				for (const auto &record : state.Out) {
					WriteAnimationHolds(writer, record.Animation);
					writer.WriteString(scene::Describe(record.Receipt.Kind));
					WriteId(writer, record.Receipt.Id);
					writer.WriteString(record.Receipt.DestinationWorld);
					writer.WriteUInt8(static_cast<uint8_t>(record.Receipt.Stage));
					WriteThrough(writer, record.Receipt.Through);
					writer.WriteString(record.Receipt.Diagnostic);
					WriteFence(writer, record.Receipt.Fence);
					writer.WriteUInt64(record.Receipt.AcknowledgedInputTick);
					WriteMotion(writer, record.Receipt.Motion);
					writer.WriteUInt64(record.Subject.Id);
					writer.WriteUInt64(record.Root.Id);
					writer.WriteUInt64(record.Humanoid.Id);
					writer.WriteRaw(&record.OriginalMotion, sizeof(record.OriginalMotion));
					writer.WriteRaw(&record.OriginalHumanoid, sizeof(record.OriginalHumanoid));
					writer.WriteBool(record.WasSimulated);
					writer.WriteBool(record.WasSleeping);
					writer.WriteBool(record.HadOwner);
					writer.WriteUInt64(record.OriginalOwner.Player.Id);
					writer.WriteUInt64(record.DestinationIncarnation);
					writer.WriteUInt64(record.RetryAt);
					writer.WriteUInt64(record.AdmittedIncarnation);
					writer.WriteUInt64(record.Ticket.Value);
					WriteMove(writer, record.Move);
					writer.WriteUInt32(static_cast<uint32_t>(record.PendingMoves.size()));
					for (const auto &move : record.PendingMoves)
						WriteMove(writer, move);
					writer.WriteUInt64(record.AcknowledgedMove);
					writer.WriteUInt64(record.SentMove);
					writer.WriteUInt64(record.MoveRetryAt);
					writer.WriteUInt64(record.LocalInputTick);
					writer.WriteBool(record.InputClosed);
					WriteSweep(writer, record.Sweep);
					WriteMouth(writer, record.SourceMouth);
					WriteMouth(writer, record.DestinationMouth);
					writer.WriteBool(record.BaselineSealed);
					writer.WriteBool(record.DecisionAccepted);
					WriteBytes(writer, record.Body);
					writer.WriteBool(record.Wormhole);
					writer.WriteBool(record.WormholeCommitted);
					writer.WriteBool(record.HeldPrepared.has_value());
					if (record.HeldPrepared) WriteBytes(writer, Encode(*record.HeldPrepared));
				}
				writer.WriteUInt32(static_cast<uint32_t>(state.In.size()));
				for (const auto &record : state.In) {
					writer.WriteString(scene::Describe(record.Kind));
					WriteId(writer, record.Id);
					WriteBytes(writer, record.Body);
					WriteThrough(writer, record.Through);
					writer.WriteUInt64(record.Subject.Id);
					writer.WriteBool(record.ArrivalFrame.has_value());
					if (record.ArrivalFrame)
						writer.WriteRaw(&*record.ArrivalFrame, sizeof(*record.ArrivalFrame));
					writer.WriteBool(record.Committed);
					writer.WriteBool(record.Cancelled);
					WriteMove(writer, record.Move);
					writer.WriteUInt32(static_cast<uint32_t>(record.PendingMoves.size()));
					for (const auto &move : record.PendingMoves)
						WriteMove(writer, move);
					writer.WriteUInt64(record.AppliedMove);
					writer.WriteUInt64(record.AppliedJump);
					writer.WriteUInt64(record.AppliedInputTick);
					writer.WriteUInt64(record.BaselineInputTick);
					writer.WriteUInt64(record.NativeSince);
					writer.WriteUInt64(record.NativeFrom);
					WriteMotion(writer, record.Motion);
					writer.WriteBool(record.MotionReplyPending);
					writer.WriteBool(record.InputClosed);
					WriteFence(writer, record.Fence);
				}
				writer.WriteUInt32(static_cast<uint32_t>(state.Peers.size()));
				for (const auto &peer : state.Peers) {
					writer.WriteString(peer.World);
					writer.WriteUInt64(peer.Incarnation);
					writer.WriteUInt64(peer.RetiredThrough);
					writer.WriteUInt32(static_cast<uint32_t>(peer.RetiredIncarnations.size()));
					for (const auto incarnation : peer.RetiredIncarnations)
						writer.WriteUInt64(incarnation);
				}
			}
		}
		void ReadStates(ByteReader &reader, void *values, size_t count) {
			auto *states = static_cast<TransferState *>(values);
			for (size_t index = 0; index < count; ++index) {
				TransferState state;
				size_t remainingBytes = MAXIMUM_BYTES;
				state.Incarnation = reader.ReadUInt64();
				state.NextSequence = reader.ReadUInt64();
				state.Opening = world::Ticket{reader.ReadUInt64()};
				state.Open = reader.ReadBool();
				state.RequirePlayerAdmission = reader.ReadBool();
				const uint8_t durability = reader.ReadUInt8();
				if (durability > static_cast<uint8_t>(PortalTransferDurability::Disabled)) {
					reader.Fail();
					return;
				}
				state.Durability = static_cast<PortalTransferDurability>(durability);
				const uint32_t outgoing = reader.ReadUInt32();
				if (outgoing > MAXIMUM_RECORDS) {
					reader.Fail();
					return;
				}
				for (uint32_t at = 0; at < outgoing; ++at) {
					Outgoing record;
					record.Animation = ReadAnimationHolds(reader);
					const auto kind = scene::PortalBodyKindOf(Text(reader));
					if (!kind) {
						reader.Fail();
						return;
					}
					record.Receipt.Kind = *kind;
					record.Receipt.Id = ReadId(reader);
					record.Receipt.DestinationWorld = Text(reader);
					const auto stage = reader.ReadUInt8();
					if (stage > static_cast<uint8_t>(PortalTransferStage::Cancelling)) {
						reader.Fail();
						return;
					}
					record.Receipt.Stage = static_cast<PortalTransferStage>(stage);
					record.Receipt.Through = ReadThrough(reader);
					record.Receipt.Diagnostic = Text(reader, true);
					record.Receipt.Fence = ReadFence(reader);
					record.Receipt.AcknowledgedInputTick = reader.ReadUInt64();
					record.Receipt.Motion = ReadMotion(reader);
					record.Subject = Entity{reader.ReadUInt64()};
					record.Root = Entity{reader.ReadUInt64()};
					record.Humanoid = Entity{reader.ReadUInt64()};
					reader.ReadRaw(&record.OriginalMotion, sizeof(record.OriginalMotion));
					reader.ReadRaw(&record.OriginalHumanoid, sizeof(record.OriginalHumanoid));
					record.WasSimulated = reader.ReadBool();
					record.WasSleeping = reader.ReadBool();
					record.HadOwner = reader.ReadBool();
					record.OriginalOwner.Player = Entity{reader.ReadUInt64()};
					record.DestinationIncarnation = reader.ReadUInt64();
					record.RetryAt = reader.ReadUInt64();
					record.AdmittedIncarnation = reader.ReadUInt64();
					record.Ticket = world::Ticket{reader.ReadUInt64()};
					record.Move = ReadMove(reader);
					const auto pendingMoves = reader.ReadUInt32();
					if (pendingMoves > MAXIMUM_FORWARDED_INPUTS) reader.Fail();
					record.PendingMoves.resize(reader.Failed() ? 0 : pendingMoves);
					for (auto &move : record.PendingMoves)
						move = ReadMove(reader);
					record.AcknowledgedMove = reader.ReadUInt64();
					record.SentMove = reader.ReadUInt64();
					record.MoveRetryAt = reader.ReadUInt64();
					record.LocalInputTick = reader.ReadUInt64();
					record.InputClosed = StrictBool(reader);
					record.Sweep = ReadSweep(reader);
					record.SourceMouth = ReadMouth(reader);
					record.DestinationMouth = ReadMouth(reader);
					if (record.SourceMouth.has_value() != record.DestinationMouth.has_value()) reader.Fail();
					record.BaselineSealed = StrictBool(reader);
					record.DecisionAccepted = StrictBool(reader);
					if (state.Durability == PortalTransferDurability::RequirePrepareCommit)
						record.DecisionAccepted = false;
					if (record.AcknowledgedMove > record.Move.Sequence ||
						record.Receipt.AcknowledgedInputTick > record.Move.InputTick ||
						(record.Receipt.Motion &&
						 (record.Receipt.Motion->DestinationIncarnation != record.DestinationIncarnation ||
						  record.Receipt.Motion->InputTick > record.Receipt.AcknowledgedInputTick)))
						reader.Fail();
					record.Body = ReadBytes(reader, remainingBytes);
					remainingBytes -= record.Body.size();
					record.Wormhole = StrictBool(reader);
					record.WormholeCommitted = StrictBool(reader);
					if (StrictBool(reader)) {
						Message held;
						if (!Decode(ReadBytes(reader), held) || held.Kind != MessageKind::Prepared)
							reader.Fail();
						record.HeldPrepared = std::move(held);
					}
					state.Out.push_back(std::move(record));
				}
				const uint32_t incoming = reader.ReadUInt32();
				if (incoming > MAXIMUM_RECORDS) {
					reader.Fail();
					return;
				}
				for (uint32_t at = 0; at < incoming; ++at) {
					Incoming record;
					const auto kind = scene::PortalBodyKindOf(Text(reader));
					if (!kind) {
						reader.Fail();
						return;
					}
					record.Kind = *kind;
					record.Id = ReadId(reader);
					record.Body = ReadBytes(reader, remainingBytes);
					remainingBytes -= record.Body.size();
					record.Through = ReadThrough(reader);
					record.Subject = Entity{reader.ReadUInt64()};
					const bool hasArrivalFrame = StrictBool(reader);
					if (hasArrivalFrame) {
						core::CFrame arrivalFrame;
						reader.ReadRaw(&arrivalFrame, sizeof(arrivalFrame));
						if (!ValidFrame(arrivalFrame)) reader.Fail();
						record.ArrivalFrame = arrivalFrame;
					}
					record.Committed = reader.ReadBool();
					record.Cancelled = reader.ReadBool();
					record.Move = ReadMove(reader);
					const auto pendingMoves = reader.ReadUInt32();
					if (pendingMoves > MAXIMUM_FORWARDED_INPUTS) reader.Fail();
					record.PendingMoves.resize(reader.Failed() ? 0 : pendingMoves);
					for (auto &move : record.PendingMoves)
						move = ReadMove(reader);
					record.AppliedMove = reader.ReadUInt64();
					record.AppliedJump = reader.ReadUInt64();
					record.AppliedInputTick = reader.ReadUInt64();
					record.BaselineInputTick = reader.ReadUInt64();
					record.NativeSince = reader.ReadUInt64();
					record.NativeFrom = reader.ReadUInt64();
					record.Motion = ReadMotion(reader);
					record.MotionReplyPending = StrictBool(reader);
					record.InputClosed = StrictBool(reader);
					record.Fence = ReadFence(reader);
					if (record.AppliedMove > record.Move.Sequence ||
						record.AppliedJump > record.Move.JumpSequence ||
						record.AppliedJump > record.AppliedMove ||
						record.AppliedInputTick > record.Move.InputTick ||
						(record.Motion && (record.Motion->DestinationIncarnation != state.Incarnation ||
										   record.Motion->InputTick > record.AppliedInputTick)))
						reader.Fail();
					if (record.Cancelled &&
						(record.Committed || record.Subject != NULL_ENTITY || !record.Body.empty())) {
						reader.Fail();
						return;
					}
					state.In.push_back(std::move(record));
				}
				const uint32_t peers = reader.ReadUInt32();
				if (peers > MAXIMUM_RECORDS) {
					reader.Fail();
					return;
				}
				for (uint32_t at = 0; at < peers; ++at) {
					Peer peer;
					peer.World = Text(reader);
					peer.Incarnation = reader.ReadUInt64();
					peer.RetiredThrough = reader.ReadUInt64();
					const uint32_t retired = reader.ReadUInt32();
					if (retired > MAXIMUM_RECORDS) {
						reader.Fail();
						return;
					}
					for (uint32_t previous = 0; previous < retired; ++previous) {
						const auto incarnation = reader.ReadUInt64();
						if (incarnation == 0 || incarnation == peer.Incarnation ||
							std::ranges::find(peer.RetiredIncarnations, incarnation) !=
								peer.RetiredIncarnations.end()) {
							reader.Fail();
							return;
						}
						peer.RetiredIncarnations.push_back(incarnation);
					}
					state.Peers.push_back(std::move(peer));
				}
				// An unconfigured resource is a valid empty snapshot, but cannot own
				// transfers or an open channel until the host assigns its incarnation.
				const bool unconfigured = state.Incarnation == 0 && state.NextSequence == 1 &&
										  state.Opening.Value == 0 && !state.Open && state.Out.empty() &&
										  state.In.empty() && state.Peers.empty();
				if (reader.Failed() || HeldBytes(state) > MAXIMUM_BYTES ||
					(state.Incarnation == 0 && !unconfigured) || state.NextSequence == 0) {
					reader.Fail();
					return;
				}
				states[index] = std::move(state);
			}
		}
	}

	bool ValidPortalTransferMotion(const PortalTransferMotion &motion) {
		return ValidMotion(motion);
	}
	bool WritePortalTransferMotion(core::ByteWriter &writer, const PortalTransferMotion &motion) {
		if (!ValidMotion(motion)) return false;
		WriteMotion(writer, motion);
		return true;
	}
	bool ReadPortalTransferMotion(core::ByteReader &reader, PortalTransferMotion &motion) {
		const auto decoded = ReadMotion(reader);
		if (reader.Failed() || !decoded) return false;
		motion = *decoded;
		return true;
	}

	void RegisterPortalTransferComponents() {
		// Snapshot restoration needs the codecs before a configured world's
		// state is read.
		portal_observation::Register();
		ecs::Components::Register<TransferState>("script.PortalTransfers", WriteStates, ReadStates);
		ecs::Components::Register<PlayerInputClock>(
			"script.PortalPlayerInput", WriteInputClocks, ReadInputClocks
		);
	}
	std::vector<PortalTransferDecision> PortalTransferPendingDecisions(const ecs::Store &store) {
		std::vector<PortalTransferDecision> pending;
		const auto *state = State(store);
		if (state == nullptr || state->Durability != PortalTransferDurability::RequirePrepareCommit)
			return pending;
		for (const auto &record : state->Out) {
			if (record.Receipt.Stage != PortalTransferStage::Prepared || !record.BaselineSealed ||
				record.DecisionAccepted)
				continue;
			const auto *identity = store.Get<scene::BodyIdentity>(record.Root);
			if (identity == nullptr || !identity->Key.IsValid()) continue;
			pending.push_back({record.Receipt, *identity, record.Body});
		}
		return pending;
	}
	bool MarkPortalTransferDurable(
		ecs::Store &store, const PortalTransferId &id, const assets::ContentHash &baselineHash
	) {
		auto *state = State(store);
		if (state == nullptr || store.AdoptOnly() || world::Postbox(store).IsReplica() ||
			state->Durability != PortalTransferDurability::RequirePrepareCommit || baselineHash.IsZero())
			return false;
		for (auto &record : state->Out) {
			if (record.Receipt.Id != id) continue;
			if ((record.Receipt.Stage != PortalTransferStage::Prepared &&
				 record.Receipt.Stage != PortalTransferStage::Preparing) ||
				!record.BaselineSealed || record.Receipt.Fence.BaselineHash != baselineHash)
				return false;
			record.DecisionAccepted = true;
			return true;
		}
		return false;
	}
	bool RestorePortalTransferDecision(ecs::Store &store, const PortalTransferDecision &decision) {
		auto *state = State(store);
		if (state == nullptr || store.AdoptOnly() || world::Postbox(store).IsReplica() ||
			state->Durability != PortalTransferDurability::RequirePrepareCommit ||
			decision.Receipt.Stage != PortalTransferStage::Prepared ||
			!ValidFence(decision.Receipt.Fence, true) || !decision.Body.Key.IsValid() ||
			decision.Body.Generation == 0 || decision.Baseline.empty() ||
			assets::Hasher::Of(decision.Baseline) != decision.Receipt.Fence.BaselineHash)
			return false;
		if (decision.Body.Key.Low == std::numeric_limits<uint64_t>::max()) return false;
		// A body keeps the key of the world that named it first. Only a key of this
		// world's own namespace could be given again.
		const auto *names = store.Resource<scene::BodyIdentityAuthority>();
		if (names != nullptr && names->Namespace == decision.Body.Key.High &&
			!scene::ConfigureBodyIdentityAuthority(store, decision.Body.Key.High, decision.Body.Key.Low + 1))
			return false;
		for (const auto &record : state->Out)
			if (record.Receipt.Id == decision.Receipt.Id)
				return record.Receipt.Fence == decision.Receipt.Fence &&
					   (record.Receipt.Stage == PortalTransferStage::Committed ||
						record.Body == decision.Baseline);
		if (state->Out.size() == MAXIMUM_RECORDS ||
			HeldBytes(*state) > MAXIMUM_BYTES - decision.Baseline.size())
			return false;
		Outgoing record;
		record.Receipt = decision.Receipt;
		record.Receipt.Stage = PortalTransferStage::Preparing;
		record.Body = decision.Baseline;
		record.BaselineSealed = true;
		{
			// A sealed wormhole baseline already holds the rider's state at H.
			scene::PortalBodyCopy baseline;
			ByteReader reader(decision.Baseline);
			if (scene::ReadPortalBody(reader, baseline) && baseline.Wormhole) {
				record.Wormhole = true;
				record.WormholeCommitted = true;
			}
		}
		store.Each<const scene::BodyIdentity>([&](Entity entity, const scene::BodyIdentity &identity) {
			if (identity.Key == decision.Body.Key && identity.Generation == decision.Body.Generation)
				record.Root = entity;
		});
		if (record.Receipt.Kind == scene::PortalBodyKind::Player && record.Root != NULL_ENTITY)
			store.Each<const scene::Character>([&](Entity model, const scene::Character &rig) {
				if (rig.Root == record.Root) {
					record.Subject = scene::PossessorOf(store, model);
					record.Humanoid = rig.Humanoid;
				}
			});
		else
			record.Subject = record.Root;
		if (store.Alive(record.Root)) {
			if (const auto *motion = store.Get<scene::Motion>(record.Root)) record.OriginalMotion = *motion;
			record.WasSimulated = store.Has<scene::Simulated>(record.Root);
			record.WasSleeping = !store.Has<scene::Motion>(record.Root);
			if (const auto *owner = store.Get<scene::NetworkOwner>(record.Root)) {
				record.HadOwner = true;
				record.OriginalOwner = *owner;
			}
			store.Remove<scene::Motion>(record.Root);
			store.Remove<scene::Simulated>(record.Root);
			store.Remove<scene::NetworkOwner>(record.Root);
			if (auto *rider = store.GetMutable<scene::WormholeRider>(record.Root)) rider->Sealed = true;
		}
		if (store.Alive(record.Humanoid)) {
			record.OriginalHumanoid = *store.Get<scene::Humanoid>(record.Humanoid);
			auto held = record.OriginalHumanoid;
			held.Enabled = false;
			store.Set(record.Humanoid, held);
		}
		record.Animation = HoldAnimation(store, record.Subject, record.Receipt.Kind);
		state->NextSequence = std::max(state->NextSequence, decision.Receipt.Id.Sequence + 1);
		state->Out.push_back(std::move(record));
		return true;
	}

	bool ConfigurePortalTransfers(
		ecs::Store &store,
		uint64_t incarnation,
		bool requirePlayerAdmission,
		PortalTransferDurability durability
	) {
		if (incarnation == 0 || store.AdoptOnly() || world::Postbox(store).IsReplica()) return false;
		RegisterPortalTransferComponents();
		if (!scene::ConfigureBodyIdentityAuthority(store, incarnation)) return false;
		portal_observation::Prepare(store);
		if (const auto *previous = State(store); previous != nullptr)
			return previous->Incarnation == incarnation &&
				   previous->RequirePlayerAdmission == requirePlayerAdmission &&
				   previous->Durability == durability;
		TransferState state;
		state.Incarnation = incarnation;
		state.RequirePlayerAdmission = requirePlayerAdmission;
		state.Durability = durability;
		store.SetResource(state);
		return true;
	}
	void AbandonPortalTransfers(ecs::Store &store) {
		if (auto *state = State(store)) {
			for (auto &record : state->Out) {
				if (record.Receipt.Stage == PortalTransferStage::Committing)
					RetireSource(store, record);
				else
					Restore(store, record, "the world was brought back on another host");
			}
			store.RemoveResource<TransferState>();
		}
		store.SetResource(scene::BodyIdentityAuthority{});
	}
	uint64_t PortalTransferIncarnation(const ecs::Store &store) {
		const auto *state = State(store);
		return state == nullptr ? 0 : state->Incarnation;
	}
	bool AdmitPortalPlayerTransfer(
		ecs::Store &store, const PortalTransferId &id, uint64_t destinationIncarnation
	) {
		auto *state = State(store);
		if (!state || store.AdoptOnly() || world::Postbox(store).IsReplica() || destinationIncarnation == 0)
			return false;
		for (auto &record : state->Out) {
			if (record.Receipt.Id != id || record.Receipt.Kind != scene::PortalBodyKind::Player ||
				(record.Receipt.Stage != PortalTransferStage::Preparing &&
				 record.Receipt.Stage != PortalTransferStage::Prepared))
				continue;
			if (record.AdmittedIncarnation != 0 && record.AdmittedIncarnation != destinationIncarnation)
				return false;
			record.AdmittedIncarnation = destinationIncarnation;
			record.RetryAt = store.Time().Tick;
			return true;
		}
		return false;
	}
	bool
	CancelPortalPlayerTransfer(ecs::Store &store, const PortalTransferId &id, std::string_view diagnostic) {
		auto *state = State(store);
		if (!state || store.AdoptOnly() || world::Postbox(store).IsReplica() || !ValidText(diagnostic))
			return false;
		for (auto &record : state->Out) {
			if (record.Receipt.Id != id || record.Receipt.Kind != scene::PortalBodyKind::Player) continue;
			if (record.Receipt.Stage == PortalTransferStage::Cancelling) return true;
			if (record.Receipt.Stage != PortalTransferStage::Preparing &&
				record.Receipt.Stage != PortalTransferStage::Prepared)
				return false;
			record.Receipt.Stage = PortalTransferStage::Cancelling;
			record.Receipt.Diagnostic = diagnostic;
			record.Body = std::vector<std::byte>{};
			record.RetryAt = store.Time().Tick;
			return true;
		}
		return false;
	}

	namespace {
		bool BeginTransfer(
			ecs::Store &store,
			Entity subject,
			scene::PortalBodyKind kind,
			std::string_view destination,
			const scene::PortalTransform &through,
			PortalTransferId &out,
			std::string &failure,
			std::optional<scene::PortalBodySweep> sweep,
			std::optional<physics::PortalMouthMotion> sourceMouth = std::nullopt,
			std::optional<physics::PortalMouthMotion> destinationMouth = std::nullopt,
			std::optional<scene::WormholeCarry> carry = std::nullopt
		) {
			ENGINE_PROFILE("begin portal transfer");
			auto *state = State(store);
			if (state == nullptr || state->Durability == PortalTransferDurability::Disabled || !state->Open ||
				store.AdoptOnly() || world::Postbox(store).IsReplica() || !ValidText(destination) ||
				destination == store.Name() || !Similarity(through)) {
				failure = "portal transfer endpoint is not ready or is not authoritative";
				return false;
			}
			if ((state->Out.size() == MAXIMUM_RECORDS &&
				 std::none_of(state->Out.begin(), state->Out.end(), Retired)) ||
				state->NextSequence == std::numeric_limits<uint64_t>::max() ||
				std::count_if(state->Out.begin(), state->Out.end(), Active) >=
					static_cast<std::ptrdiff_t>(MAXIMUM_ACTIVE) ||
				std::any_of(state->Out.begin(), state->Out.end(), [&](const auto &r) {
					return r.Subject == subject && Active(r);
				})) {
				if (world::Traced(world::PortalTrace::Transfer)) {
					static std::atomic<uint32_t> emitted{0};
					if (emitted.fetch_add(1, std::memory_order_relaxed) < 12) {
						const auto active = std::count_if(state->Out.begin(), state->Out.end(), Active);
						const auto existing =
							std::find_if(state->Out.begin(), state->Out.end(), [&](const auto &record) {
								return record.Subject == subject && Active(record);
							});
						ENGINE_INFO(
							"portal transfer refused: world={} tick={} subject={} kind={} destination={} "
							"out={} active={} next_sequence={} duplicate={} prior_destination={} stage={} "
							"sequence={}",
							store.Name(),
							store.Time().Tick,
							subject.Id,
							static_cast<int>(kind),
							destination,
							state->Out.size(),
							active,
							state->NextSequence,
							existing != state->Out.end(),
							existing != state->Out.end() ? existing->Receipt.DestinationWorld : std::string{},
							existing != state->Out.end() ? static_cast<int>(existing->Receipt.Stage) : -1,
							existing != state->Out.end() ? existing->Receipt.Id.Sequence : uint64_t{0}
						);
					}
				}
				failure = "portal source transfer bound reached";
				return false;
			}
			const auto *rig = kind == scene::PortalBodyKind::Player
								  ? store.Get<scene::Character>(scene::CharacterOf(store, subject))
								  : nullptr;
			const Entity root =
				kind == scene::PortalBodyKind::Object ? subject : (rig != nullptr ? rig->Root : NULL_ENTITY);
			scene::BodyIdentity identity;
			if (!scene::EnsureBodyIdentity(store, root, identity)) {
				failure = "portal body has no stable identity";
				return false;
			}
			scene::PortalBodyCopy copy;
			const ecs::ComponentId localComponents[]{ecs::Components::Assigned<PlayerInputClock>()};
			const bool captured =
				kind == scene::PortalBodyKind::Player
					? scene::CapturePortalBody(store, subject, copy, failure, localComponents)
					: scene::CapturePortalObject(store, subject, copy, failure);
			if (!captured) return false;
			copy.Sweep = sweep;
			copy.Wormhole = carry;
			const Entity humanoid = rig ? rig->Humanoid : NULL_ENTITY;
			const auto *sourceMotion = store.Get<scene::Motion>(root);
			const auto *sourceTransform = store.Get<scene::Transform>(root);
			const bool sleeping = copy.RootSleeping;
			if (sourceMouth.has_value() != destinationMouth.has_value() ||
				(!sleeping && sourceMotion == nullptr) ||
				(kind == scene::PortalBodyKind::Player && store.Get<scene::Humanoid>(humanoid) == nullptr)) {
				failure = "portal body has no moving root or incomplete mouth kinematics";
				return false;
			}
			const scene::Motion sourceVelocity = sourceMotion ? *sourceMotion : scene::Motion{};
			const std::optional<scene::Motion> mappedMotion =
				sourceMouth ? std::optional(
								  physics::MapPortalMotion(
									  through,
									  sourceTransform ? sourceTransform->Frame.Position : core::Vector3{},
									  sourceVelocity,
									  *sourceMouth,
									  *destinationMouth
								  )
							  )
							: std::nullopt;
			if (!scene::MapPortalBody(copy, through, failure)) return false;
			if (mappedMotion) {
				for (auto &node : copy.Nodes)
					if (node.Key == copy.Root)
						for (auto &component : node.Components)
							if (component.Type == "scene.Motion") {
								ByteWriter encoded;
								ecs::Components::Describe(ecs::Components::Of<scene::Motion>())
									.Write(encoded, &*mappedMotion, 1);
								component.Bytes.assign(encoded.Bytes().begin(), encoded.Bytes().end());
							}
			}
			ByteWriter writer;
			if (!scene::WritePortalBody(writer, copy) ||
				writer.Size() > MAXIMUM_BYTES - std::min(MAXIMUM_BYTES, HeldBytes(*state))) {
				failure = "portal source byte bound reached";
				return false;
			}
			Outgoing record;
			record.Receipt.Id = {std::string(store.Name()), state->Incarnation, state->NextSequence};
			record.Receipt.DestinationWorld = destination;
			record.Receipt.Through = through;
			record.Receipt.Kind = kind;
			record.Receipt.Fence.TopologyRevision = 1;
			record.Receipt.Fence.AuthorityEpoch = state->Incarnation;
			record.Receipt.Fence.PrepareRevision = 1;
			record.Animation = HoldAnimation(store, subject, kind);
			record.Subject = subject;
			record.Root = root;
			record.Humanoid = humanoid;
			record.OriginalMotion = sourceVelocity;
			if (humanoid != NULL_ENTITY) record.OriginalHumanoid = *store.Get<scene::Humanoid>(humanoid);
			record.WasSimulated = store.Has<scene::Simulated>(record.Root);
			record.WasSleeping = sleeping;
			if (const auto *owner = store.Get<scene::NetworkOwner>(record.Root)) {
				record.HadOwner = true;
				record.OriginalOwner = *owner;
			}
			record.Body.assign(writer.Bytes().begin(), writer.Bytes().end());
			record.Sweep = sweep;
			record.SourceMouth = sourceMouth;
			record.DestinationMouth = destinationMouth;
			record.Wormhole = carry.has_value();
			Message offer;
			offer.Id = record.Receipt.Id;
			offer.Body = record.Body;
			offer.Through = through;
			offer.Fence = record.Receipt.Fence;
			record.Ticket = Send(store, destination, offer);
			if (!record.Ticket.Expected()) {
				failure = "portal offer exceeds the world's bus budget";
				return false;
			}
			record.RetryAt = store.Time().Tick + RETRY_TICKS;
			record.MoveSecondsAt = store.Time().Tick;
			if (state->Out.size() == MAXIMUM_RECORDS) {
				const auto old = std::find_if(state->Out.begin(), state->Out.end(), Retired);
				state->Out.erase(old);
			}
			out = record.Receipt.Id;
			state->NextSequence++;
			portal_observation::Handoff(
				store, subject, root, PortalHandoffEvent::Offered, out.Sequence, 0, destination
			);
			state->Out.push_back(std::move(record));
			// Source authority remains live until H. Prepared seals the final capture and
			// CommitSealed retires it after the destination has acknowledged that baseline.
			return true;
		}
	}

	bool BeginPortalTransfer(
		ecs::Store &store,
		Entity subject,
		std::string_view destination,
		const scene::PortalTransform &through,
		PortalTransferId &out,
		std::string &failure,
		std::optional<scene::PortalBodySweep> sweep
	) {
		return BeginTransfer(
			store, subject, scene::PortalBodyKind::Player, destination, through, out, failure, sweep
		);
	}

	bool BeginPortalObjectTransfer(
		ecs::Store &store,
		Entity subject,
		std::string_view destination,
		const scene::PortalTransform &through,
		PortalTransferId &out,
		std::string &failure,
		std::optional<scene::PortalBodySweep> sweep
	) {
		return BeginTransfer(
			store, subject, scene::PortalBodyKind::Object, destination, through, out, failure, sweep
		);
	}

	namespace {
		// The transfer subject of a rider body: its player for a player's
		// character root, the body itself for a free object, nothing otherwise.
		std::optional<std::pair<Entity, scene::PortalBodyKind>>
		WormholeSubject(const ecs::Store &store, Entity body) {
			std::optional<std::pair<Entity, scene::PortalBodyKind>> subject;
			auto &mutableStore = const_cast<ecs::Store &>(store);
			mutableStore.Each<const scene::Character>([&](Entity model, const scene::Character &rig) {
				if (rig.Root != body) return;
				const Entity possessor = scene::PossessorOf(store, model);
				subject = possessor != NULL_ENTITY
							  ? std::optional(std::pair{possessor, scene::PortalBodyKind::Player})
							  : std::nullopt;
			});
			if (subject || store.Has<scene::Humanoid>(body) || store.Has<scene::CharacterLimb>(body))
				return subject;
			return std::pair{body, scene::PortalBodyKind::Object};
		}

		// The world a rider's pair leads to, when the rider is on a cross-world
		// pair; also which side is remote.
		std::optional<std::pair<std::string, uint8_t>>
		WormholeDestination(const ecs::Store &store, const scene::WormholeRider &rider) {
			std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> pairs;
			const size_t count = scene::ResolveWormholes(store, pairs);
			for (size_t index = 0; index < count; ++index) {
				const auto &pair = pairs[index];
				if (pair.EntityA != rider.MouthA.Id || pair.EntityB != rider.MouthB.Id) continue;
				if (pair.RemoteSide == scene::WORMHOLE_LOCAL_PAIR) return std::nullopt;
				return std::pair{std::string(pair.RemoteWorld.Text()), pair.RemoteSide};
			}
			return std::nullopt;
		}

		// Withdraws an offer whose rider came back out before the band. A sealed
		// one is past turning back, and a journal replay has no rider to ask.
		void TurnBack(const ecs::Store &store, Outgoing &record) {
			if (!Active(record) || record.Receipt.Stage == PortalTransferStage::Cancelling ||
				record.Receipt.Fence.BaselineId != 0)
				return;
			record.Receipt.Stage = PortalTransferStage::Cancelling;
			record.Receipt.Diagnostic = WORMHOLE_TURNED_BACK;
			record.HeldPrepared.reset();
			record.RetryAt = store.Time().Tick;
		}
	}

	bool BeginWormholeTransfer(ecs::Store &store, Entity rider, PortalTransferId &out, std::string &failure) {
		const auto *stored = store.Get<scene::WormholeRider>(rider);
		const auto destination = stored ? WormholeDestination(store, *stored) : std::nullopt;
		const auto subject = WormholeSubject(store, rider);
		scene::WormholeCarry carry;
		if (!destination || !subject || !scene::CaptureWormholeCarry(store, rider, carry)) {
			failure = "wormhole rider is not on a cross-world pair or has no transfer subject";
			return false;
		}
		// Identity: the stand-in is where the far mouth is, and the rider's own
		// state is mouth-local, so nothing is moved on the way.
		return BeginTransfer(
			store,
			subject->first,
			subject->second,
			destination->first,
			scene::PortalTransform{},
			out,
			failure,
			std::nullopt,
			std::nullopt,
			std::nullopt,
			std::move(carry)
		);
	}

	void PumpWormholeTransfers(ecs::Store &store) {
		auto *state = State(store);
		if (state == nullptr || !state->Open || store.AdoptOnly() || world::Postbox(store).IsReplica())
			return;
		std::vector<Entity> riders;
		store.Each<const scene::WormholeRider>([&](Entity entity, const scene::WormholeRider &rider) {
			if (rider.Kind == scene::WormholeRiderKind::Body ||
				rider.Kind == scene::WormholeRiderKind::Character)
				riders.push_back(entity);
		});
		// A body can be out of the throat, or into another one, within the tick
		// that turned it. Left alone its offer would wait for a band it is not
		// going to reach, and hold off every later crossing of that body.
		for (auto &record : state->Out) {
			if (!record.Wormhole || !Active(record)) continue;
			const auto *rider = store.Get<scene::WormholeRider>(record.Root);
			const auto destination = rider != nullptr ? WormholeDestination(store, *rider) : std::nullopt;
			if (!destination || destination->first != record.Receipt.DestinationWorld)
				TurnBack(store, record);
		}
		for (const Entity entity : riders) {
			const scene::WormholeRider rider = *store.Get<scene::WormholeRider>(entity);
			const auto destination = WormholeDestination(store, rider);
			if (!destination || rider.Sealed) continue;
			const uint8_t remote = destination->second;
			// Offer: w is past 0 toward the stand-in. Commit: past the band.
			const bool committed = rider.AuthoritySide == remote;
			const bool wanted = committed || rider.Offered;
			const auto record =
				std::find_if(state->Out.begin(), state->Out.end(), [&](const Outgoing &candidate) {
					return candidate.Root == entity && candidate.Wormhole && Active(candidate);
				});
			if (record == state->Out.end()) {
				if (!wanted) continue;
				// A refusal is retried at the protocol's own retry rate, not every tick.
				const bool backingOff =
					std::any_of(state->Out.begin(), state->Out.end(), [&](const Outgoing &old) {
						return old.Root == entity && old.Wormhole &&
							   old.Receipt.Stage == PortalTransferStage::Refused &&
							   old.Receipt.Diagnostic != WORMHOLE_TURNED_BACK &&
							   store.Time().Tick < old.RetryAt + RETRY_TICKS;
					});
				if (backingOff) continue;
				PortalTransferId id;
				std::string failure;
				if (!BeginWormholeTransfer(store, entity, id, failure))
					ENGINE_LOG(core::LogLevel::Debug, "script", "wormhole offer refused: {}", failure);
				continue;
			}
			if (!wanted) {
				// Back across w = 0 before the band.
				TurnBack(store, *record);
				continue;
			}
			if (committed && !record->WormholeCommitted) {
				record->WormholeCommitted = true;
				if (record->HeldPrepared) {
					const Message held = *record->HeldPrepared;
					Process(store, *state, record->Receipt.DestinationWorld, held);
				}
			}
		}
	}

	void PumpPortalTransfers(ecs::Store &store) {
		ENGINE_PROFILE("pump portal transfers");
		auto *state = State(store);
		if (state == nullptr || store.AdoptOnly() || world::Postbox(store).IsReplica()) return;
		if (!state->Open && !state->Opening.Expected())
			state->Opening = world::Postbox(store).OpenChannel(PORTAL_TRANSFER_CHANNEL);
		std::vector<world::Delivery> deliveries;
		if (auto *inbox = store.ResourceMutable<world::Inbox>()) {
			for (auto it = inbox->Arrived.begin(); it != inbox->Arrived.end();) {
				bool owned = it->Bus == world::BusKind::Channel &&
							 it->Key.Text() == PORTAL_TRANSFER_CHANNEL && !it->Reply.Expected();
				owned |= it->Reply.Expected() &&
						 (it->Reply == state->Opening ||
						  std::any_of(state->Out.begin(), state->Out.end(), [&](const auto &r) {
							  return r.Ticket == it->Reply;
						  }));
				if (owned) {
					deliveries.push_back(std::move(*it));
					it = inbox->Arrived.erase(it);
				} else {
					++it;
				}
			}
		}
		for (const auto &delivery : deliveries) {
			if (delivery.Reply.Expected()) {
				if (world::Traced(world::PortalTrace::Transfer))
					ENGINE_INFO(
						"portal transfer bus reply: world={} tick={} status={} ticket={}",
						store.Name(),
						store.Time().Tick,
						static_cast<int>(delivery.Status),
						delivery.Reply.Value
					);
				if (delivery.Reply == state->Opening) {
					state->Open = delivery.Status == world::BusStatus::Ok;
					state->Opening = {};
					continue;
				}
				if (delivery.Status != world::BusStatus::Ok)
					for (auto &record : state->Out)
						if (record.Ticket == delivery.Reply)
							if (record.Receipt.Stage != PortalTransferStage::Cancelling)
								Restore(store, record, std::string(world::Describe(delivery.Status)));
				continue;
			}
			Message message;
			core::Metrics::Count("world.portal.received.messages", 1);
			core::Metrics::Count("world.portal.received.bytes", delivery.Payload.size());
			if (Decode(delivery.Payload, message)) {
				if (world::Traced(world::PortalTrace::Transfer) && message.Id.Sequence == 1)
					ENGINE_INFO(
						"portal transfer received: world={} tick={} from={} kind={} incarnation={} "
						"destination_incarnation={} bytes={}",
						store.Name(),
						store.Time().Tick,
						delivery.From.Text(),
						static_cast<int>(message.Kind),
						message.Id.SourceIncarnation,
						message.DestinationIncarnation,
						message.Body.size()
					);
				Process(store, *state, delivery.From.Text(), message);
			}
		}
		// Consume one world step of queued control at this fixed tick boundary. A
		// batched packet must not collapse several ticks of turns, stops or jumps
		// into its final row, but a client stepping faster than this world has to
		// drain at its own rate: one row per tick falls further behind the client
		// every tick, and native takeover then schedules against that stale input.
		// Rows inside one step coalesce as native input does. The last direction
		// wins and the cumulative JumpSequence keeps any jump among them.
		const double step = store.Time().Delta;
		for (auto &record : state->In) {
			// Rows can arrive before the Commit they follow. They wait for it, so the
			// baseline decides which of them this world skips.
			if (!record.Committed) continue;
			// Rows the committed baseline already contains were applied by the source.
			// Count them as applied without replaying them, which would repeat their
			// motion and start this world's input clock behind the client's.
			if (record.Committed && record.BaselineInputTick != 0) {
				size_t included = 0;
				while (included < record.PendingMoves.size() &&
					   record.PendingMoves[included].InputTick != 0 &&
					   record.PendingMoves[included].InputTick <= record.BaselineInputTick) {
					const auto &move = record.PendingMoves[included++];
					portal_observation::Input(
						store,
						record.Subject,
						PortalInputRoute::Included,
						move.InputTick,
						record.Through.Rotate(move.Direction)
					);
					record.Move = move;
					record.AppliedMove = move.Sequence;
					record.AppliedJump = move.JumpSequence;
					record.AppliedInputTick = move.InputTick;
				}
				if (included != 0) {
					if (!record.InputClosed && store.Alive(record.Subject))
						if (const auto *rig =
								store.Get<scene::Character>(scene::CharacterOf(store, record.Subject)))
							AnchorForwardClock(store, record, *rig);
					record.PendingMoves.erase(
						record.PendingMoves.begin(), record.PendingMoves.begin() + included
					);
					core::Metrics::Count("world.portal.move.included", included);
				}
			}
			if (record.NativeSince != 0) {
				if (!record.InputClosed) ApplyLateForwardedRows(store, *state, record);
				continue;
			}
			const bool caughtUp = CatchUpForwardedMoves(store, record, step);
			if (record.PendingMoves.empty()) {
				if (caughtUp)
					AcknowledgeMove(store, *state, record);
				else
					AllowCatchUp(store, record, step);
				continue;
			}
			size_t consumed = 0;
			double seconds = 0;
			do {
				record.Move = record.PendingMoves[consumed++];
				seconds += record.Move.StepSeconds;
			} while (consumed < record.PendingMoves.size() && record.Move.StepSeconds > 0 &&
					 record.PendingMoves[consumed].StepSeconds > 0 &&
					 seconds + record.PendingMoves[consumed].StepSeconds <= step + 1e-6);
			record.PendingMoves.erase(record.PendingMoves.begin(), record.PendingMoves.begin() + consumed);
			ApplyForwardMove(store, record);
			if (record.Committed) AcknowledgeMove(store, *state, record);
		}
		for (auto &record : state->Out) {
			if (record.Receipt.Stage == PortalTransferStage::Prepared && record.BaselineSealed) {
				(void)CommitSealed(store, *state, record);
				continue;
			}
			// A held wormhole preparation is answered; resending Prepare only races the seal.
			if (!Active(record) || store.Time().Tick < record.RetryAt || record.HeldPrepared) continue;
			Message message;
			message.Id = record.Receipt.Id;
			message.Through = record.Receipt.Through;
			message.DestinationIncarnation = record.DestinationIncarnation;
			message.Fence = record.Receipt.Fence;
			message.Kind =
				record.Receipt.Stage == PortalTransferStage::Cancelling
					? MessageKind::Cancel
					: (record.Receipt.Stage == PortalTransferStage::Preparing
						   ? (record.DestinationIncarnation == 0 ? MessageKind::Offer : MessageKind::Prepare)
						   : (record.Receipt.Stage == PortalTransferStage::Prepared
								  ? MessageKind::SealBaseline
								  : (record.DestinationIncarnation == 0 ? MessageKind::Offer
																		: MessageKind::Commit)));
			if (message.Kind == MessageKind::Offer || message.Kind == MessageKind::Prepare ||
				message.Kind == MessageKind::SealBaseline)
				message.Body = record.Body;
			const auto sent = Send(store, record.Receipt.DestinationWorld, message);
			if (sent.Expected()) {
				record.Ticket = sent;
				record.RetryAt = store.Time().Tick + RETRY_TICKS;
			}
		}
		for (auto &record : state->Out) {
			if (record.InputClosed || record.Move.Sequence <= record.AcknowledgedMove ||
				record.DestinationIncarnation == 0 ||
				(record.Receipt.Stage != PortalTransferStage::Committing &&
				 record.Receipt.Stage != PortalTransferStage::Committed))
				continue;
			Message message;
			message.Kind = MessageKind::Move;
			message.Id = record.Receipt.Id;
			message.DestinationIncarnation = record.DestinationIncarnation;
			ByteWriter writer;
			// New rows go out once as they come. Every retry period the next stretch of
			// unacknowledged rows goes again, back to the oldest after the newest. An
			// acknowledgement takes a round trip, so sending only the oldest stretch
			// until it comes would move fewer rows than a fast client makes.
			const bool retry = store.Time().Tick >= record.MoveRetryAt;
			const uint64_t from =
				std::max(record.AcknowledgedMove, retry ? record.ResentMove : record.SentMove);
			if (retry) record.MoveRetryAt = store.Time().Tick + MOVE_RETRY_TICKS;
			const auto first = std::lower_bound(
				record.PendingMoves.begin(),
				record.PendingMoves.end(),
				from + 1,
				[](const ForwardMove &move, uint64_t sequence) { return move.Sequence < sequence; }
			);
			if (first == record.PendingMoves.end()) continue;
			const auto last =
				first + std::min<std::ptrdiff_t>(record.PendingMoves.end() - first, MAXIMUM_MOVE_SEGMENT);
			WriteMoveSegment(writer, std::span(first, last));
			record.SentMove = std::max(record.SentMove, (last - 1)->Sequence);
			if (retry) record.ResentMove = last == record.PendingMoves.end() ? 0 : (last - 1)->Sequence;
			message.Body.assign(writer.Bytes().begin(), writer.Bytes().end());
			Send(store, record.Receipt.DestinationWorld, message);
		}
	}
	void RegisterPortalTransferSystems(ecs::Scheduler &scheduler) {
		RegisterPortalTransferComponents();
		if (!scheduler.HasSystem("portal.transfer.pump", ecs::Phase::PreSimulation))
			scheduler.Add("portal.transfer.pump", ecs::Phase::PreSimulation, [](ecs::Store &store) {
				PumpPortalTransfers(store);
				PumpNativeMoves(store);
			});
		scheduler.SetCategory("portal.transfer.pump", core::ProfileCategory::Portals);
		// After the rider step, so the rider's authority state is this tick's.
		if (!scheduler.HasSystem("wormhole.transfer", ecs::Phase::PostSimulation))
			scheduler.Add(
				"wormhole.transfer",
				ecs::Phase::PostSimulation,
				[](ecs::Store &store) { PumpWormholeTransfers(store); },
				ecs::SystemOrder{{}, {}, {}, {"wormhole.ride"}}
			);
		scheduler.SetCategory("wormhole.transfer", core::ProfileCategory::Portals);
		if (!scheduler.HasSystem("portal.transfer.motion", ecs::Phase::Replication))
			scheduler.Add("portal.transfer.motion", ecs::Phase::Replication, [](ecs::Store &store) {
				auto *state = State(store);
				if (!state || store.AdoptOnly() || world::Postbox(store).IsReplica()) return;
				ENGINE_PROFILE("portal completed motion");
				for (auto &record : state->In) {
					if (!record.Committed || record.InputClosed || record.AppliedMove == 0) continue;
					const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, record.Subject));
					if (!rig) continue;
					const auto *root = store.Get<scene::Transform>(rig->Root);
					const auto *velocity = store.Get<scene::Motion>(rig->Root);
					const auto *humanoid = store.Get<scene::Humanoid>(rig->Humanoid);
					if (!root || !velocity || !humanoid) continue;
					PortalTransferMotion motion{
						state->Incarnation,
						store.Time().Tick,
						record.AppliedInputTick,
						root->Frame,
						velocity->Linear,
						velocity->Angular,
						humanoid->WalkSpeed,
						humanoid->JumpSpeed,
						humanoid->Grounded,
						store.Time().Elapsed
					};
					if (!ValidMotion(motion)) continue;
					if (!record.MotionReplyPending && record.Motion && SameMotion(*record.Motion, motion))
						continue;
					record.Motion = motion;
					record.MotionReplyPending = false;
					AcknowledgeMove(store, *state, record);
					core::Metrics::Count("world.portal.motion.samples", 1);
				}
			});
		scheduler.SetCategory("portal.transfer.motion", core::ProfileCategory::Portals);
	}
	std::vector<PortalTransferReceipt> PortalTransferReceipts(const ecs::Store &store) {
		std::vector<PortalTransferReceipt> receipts;
		if (const auto *state = State(store))
			for (const auto &record : state->Out)
				receipts.push_back(record.Receipt);
		return receipts;
	}
	std::optional<PortalTransferReceipt>
	PortalTransferOfPlayer(const ecs::Store &store, Entity sourcePlayer) {
		if (const auto *state = State(store))
			for (auto it = state->Out.rbegin(); it != state->Out.rend(); ++it)
				if (it->Receipt.Kind == scene::PortalBodyKind::Player && it->Subject == sourcePlayer)
					return it->Receipt;
		return std::nullopt;
	}
	Entity PortalTransferPlayer(const ecs::Store &store, const PortalTransferId &id) {
		if (const auto *state = State(store))
			for (const auto &record : state->In)
				if (record.Kind == scene::PortalBodyKind::Player && record.Id == id && record.Committed &&
					store.Alive(record.Subject))
					return record.Subject;
		return NULL_ENTITY;
	}
	std::optional<PortalTransferFence>
	PortalTransferDestinationFence(const ecs::Store &store, const PortalTransferId &id) {
		if (const auto *state = State(store))
			for (const auto &record : state->In)
				if (record.Id == id && ValidFence(record.Fence, true)) return record.Fence;
		return std::nullopt;
	}
	bool ForwardPortalPlayerMove(
		ecs::Store &store,
		Entity sourcePlayer,
		const core::Vector3 &direction,
		bool jump,
		uint64_t inputTick,
		double stepSeconds
	) {
		if (store.AdoptOnly() || world::Postbox(store).IsReplica() || !ValidDirection(direction) ||
			!std::isfinite(stepSeconds) || stepSeconds < 0)
			return false;
		auto *state = State(store);
		if (!state) return false;
		for (auto it = state->Out.rbegin(); it != state->Out.rend(); ++it) {
			if (it->Subject != sourcePlayer || it->Receipt.Kind != scene::PortalBodyKind::Player) continue;
			if (it->InputClosed || (it->Receipt.Stage != PortalTransferStage::Preparing &&
									it->Receipt.Stage != PortalTransferStage::Prepared &&
									it->Receipt.Stage != PortalTransferStage::Committing &&
									it->Receipt.Stage != PortalTransferStage::Committed))
				return false;
			if (inputTick != 0 && inputTick <= it->Move.InputTick) return true;
			if (it->Move.Sequence != 0 && it->Move.Direction == direction && !jump && inputTick == 0)
				return true;
			if (it->Move.Sequence == std::numeric_limits<uint64_t>::max() ||
				it->PendingMoves.size() == MAXIMUM_FORWARDED_INPUTS)
				return false;
			++it->Move.Sequence;
			it->Move.JumpSequence += jump;
			it->Move.Direction = direction;
			it->Move.InputTick = std::max(it->Move.InputTick, inputTick);
			const auto now = store.Time().Tick;
			it->MoveSeconds = std::min(
				it->MoveSeconds + static_cast<double>(now - std::min(now, it->MoveSecondsAt)) *
									  static_cast<double>(store.Time().Delta),
				MAXIMUM_MOVE_SECONDS
			);
			it->MoveSecondsAt = now;
			it->Move.StepSeconds = std::min(stepSeconds, MAXIMUM_PLAYER_INPUT_STEP);
			// Whole or not at all: the step also sets the clock native input is timed
			// by, and a part of one would set a wrong clock.
			if (it->Move.StepSeconds > it->MoveSeconds) {
				it->Move.StepSeconds = SPENT_STEP_SECONDS;
				core::Metrics::Count("world.portal.move.overspent", 1);
			} else {
				it->MoveSeconds -= it->Move.StepSeconds;
			}
			it->PendingMoves.push_back(it->Move);
			return true;
		}
		return false;
	}
	PortalInputDisposition SchedulePortalPlayerMove(
		ecs::Store &store,
		Entity player,
		const core::Vector3 &direction,
		bool jump,
		uint64_t inputTick,
		double stepSeconds
	) {
		using Result = PortalInputDisposition;
		if (store.AdoptOnly() || !ValidDirection(direction) || !std::isfinite(stepSeconds) || stepSeconds < 0)
			return Result::Refused;
		if (!ecs::Components::Assigned<PlayerInputClock>().IsValid()) return Result::Immediate;
		auto *clock = store.GetMutable<PlayerInputClock>(player);
		if (!clock) return Result::Immediate;
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		if (!rig || clock->Root != rig->Root || clock->Humanoid != rig->Humanoid || inputTick == 0) {
			*clock = {};
			return Result::Immediate;
		}
		if (clock->AnchorInputTick == 0 || clock->InputStep <= 0 || clock->WorldStep <= 0)
			return Result::Immediate;
		auto refuse = [](std::string_view reason) {
			core::Metrics::Count("world.portal.native.refused", 1);
			core::Metrics::Count(reason, 1);
			return Result::Refused;
		};
		if (stepSeconds != clock->InputStep || store.Time().Delta != clock->WorldStep)
			return refuse("world.portal.native.refused.step");
		if (inputTick <= clock->LastQueuedInputTick)
			return clock->Native ? Result::Queued : refuse("world.portal.native.refused.stale");
		const auto now = store.Time().Tick;
		if (now == std::numeric_limits<uint64_t>::max())
			return refuse("world.portal.native.refused.tick-overflow");
		// Subtract integer epochs before converting, preserving precision on long sessions.
		const long double offset = std::ceil(
			static_cast<long double>(inputTick - clock->AnchorInputTick) * clock->InputStep /
				clock->WorldStep -
			1e-6L
		);
		if (!std::isfinite(offset) || offset < 0 ||
			offset >= static_cast<long double>(std::numeric_limits<uint64_t>::max() - clock->AnchorWorldTick))
			return refuse("world.portal.native.refused.offset");
		uint64_t due = std::max(now + 1, clock->AnchorWorldTick + static_cast<uint64_t>(offset));
		// Taken, it would be the last input tick heard, and every honest move after it stale.
		if (static_cast<long double>(due - now) * clock->WorldStep > NATIVE_LEAP_SECONDS)
			return refuse("world.portal.native.refused.leap");
		// The two clocks drift: a world that loses ticks on a busy machine falls behind
		// a client that does not, so each move would wait longer than the last. A second
		// of moves that all waited longer than those of the first shows it, and half of
		// what was added is taken off. The first wait stays: it is how much sooner the
		// client reaches this world than the forwarded moves did.
		uint64_t sooner = 0;
		clock->LeastWait = clock->Heard == 0 ? due - now : std::min(clock->LeastWait, due - now);
		if (static_cast<double>(++clock->Heard) * clock->InputStep >= 1.0) {
			if (clock->FirstWait == 0) clock->FirstWait = clock->LeastWait;
			const uint64_t added = clock->LeastWait - std::min(clock->LeastWait, clock->FirstWait);
			if (static_cast<double>(added) * clock->WorldStep > NATIVE_DRIFT_SECONDS)
				sooner = (added + 1) / 2;
			clock->Heard = 0;
		}
		// No input clock reserves more than a second of the future. A move past that
		// plays next tick: refused, every later one would be too, and the body would
		// walk on with the last it took. Forwarded input that lags the client's own
		// clock at takeover ends here as well.
		if (static_cast<long double>(due - now) * clock->WorldStep >
			std::max(1.0L, static_cast<long double>(clock->WorldStep)) + 1e-6L) {
			sooner = due - now - 1;
			clock->FirstWait = 1;
		}
		if (sooner != 0) {
			due -= sooner;
			PlaySooner(*clock, now, sooner);
			clock->Heard = 0;
			clock->AnchorWorldTick = due;
			clock->AnchorInputTick = inputTick;
			core::Metrics::Count("world.portal.native.reanchored", 1);
		}
		if (clock->Count != 0 &&
			clock->Pending[(clock->Begin + clock->Count - 1) % MAXIMUM_NATIVE_INPUTS].PhysicsTick == due) {
			auto &pending = clock->Pending[(clock->Begin + clock->Count - 1) % MAXIMUM_NATIVE_INPUTS];
			pending.InputTick = inputTick;
			pending.Direction = direction;
			pending.Jump |= jump;
			core::Metrics::Count("world.portal.native.coalesced", 1);
		} else {
			if (clock->Count == MAXIMUM_NATIVE_INPUTS) return refuse("world.portal.native.refused.capacity");
			clock->Pending[(clock->Begin + clock->Count) % MAXIMUM_NATIVE_INPUTS] = {
				inputTick, due, direction, jump
			};
			++clock->Count;
		}
		clock->LastQueuedInputTick = inputTick;
		clock->Native = true;
		core::Metrics::Count("world.portal.native.queued", 1);
		return Result::Queued;
	}

	std::optional<uint64_t> AppliedPortalPlayerInput(const ecs::Store &store, Entity player) {
		if (!ecs::Components::Assigned<PlayerInputClock>().IsValid()) return {};
		const auto *clock = store.Get<PlayerInputClock>(player);
		if (!clock || clock->AppliedInputTick == 0) return {};
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		if (!rig || rig->Root != clock->Root || rig->Humanoid != clock->Humanoid) return {};
		return clock->AppliedInputTick;
	}

	void NotePortalPlayerInputApplied(ecs::Store &store, Entity sourcePlayer, uint64_t inputTick) {
		if (inputTick == 0 || store.AdoptOnly()) return;
		auto *state = State(store);
		if (!state) return;
		for (auto it = state->Out.rbegin(); it != state->Out.rend(); ++it) {
			if (it->Subject != sourcePlayer || it->Receipt.Kind != scene::PortalBodyKind::Player) continue;
			// Only a live source body takes input; H is sealed when Preparing ends.
			if (it->Receipt.Stage == PortalTransferStage::Preparing)
				it->LocalInputTick = std::max(it->LocalInputTick, inputTick);
			return;
		}
	}
	std::optional<uint64_t> FrozenPortalPlayerInput(const ecs::Store &store, Entity sourcePlayer) {
		const auto *state = State(store);
		if (!state) return std::nullopt;
		for (auto it = state->Out.rbegin(); it != state->Out.rend(); ++it) {
			if (it->Subject != sourcePlayer || it->Receipt.Kind != scene::PortalBodyKind::Player) continue;
			const auto stage = it->Receipt.Stage;
			// Frozen from the capture of H, before the destination confirms the seal,
			// and for a journal replay from the start.
			const bool frozen = stage == PortalTransferStage::Prepared ||
								stage == PortalTransferStage::Committing ||
								stage == PortalTransferStage::Committed ||
								(stage == PortalTransferStage::Preparing && it->BaselineSealed);
			if (!frozen || it->InputClosed) return std::nullopt;
			return it->LocalInputTick;
		}
		return std::nullopt;
	}
	void
	ClosePortalPlayerMoveForwarding(ecs::Store &store, Entity destinationPlayer, uint64_t nativeInputTick) {
		if (store.AdoptOnly() || world::Postbox(store).IsReplica()) return;
		auto *state = State(store);
		if (!state) return;
		for (auto &record : state->In) {
			if (record.Subject != destinationPlayer || !record.Committed || record.InputClosed ||
				record.Kind != scene::PortalBodyKind::Player)
				continue;
			if (nativeInputTick != 0) {
				if (record.NativeSince == 0) {
					record.NativeSince = store.Time().Tick;
					record.NativeFrom = nativeInputTick;
				}
				continue;
			}
			record.InputClosed = true;
			AcknowledgeMove(store, *state, record);
			portal_observation::Handoff(
				store,
				record.Subject,
				ecs::NULL_ENTITY,
				PortalHandoffEvent::InputClosed,
				record.Id.Sequence,
				record.AppliedInputTick,
				record.Id.SourceWorld
			);
		}
	}
	std::optional<PortalTransferReceipt>
	PortalTransferOfObject(const ecs::Store &store, Entity sourceObject) {
		if (const auto *state = State(store))
			for (auto it = state->Out.rbegin(); it != state->Out.rend(); ++it)
				if (it->Receipt.Kind == scene::PortalBodyKind::Object && it->Subject == sourceObject)
					return it->Receipt;
		return std::nullopt;
	}
	Entity PortalTransferObject(const ecs::Store &store, const PortalTransferId &id) {
		if (const auto *state = State(store))
			for (const auto &record : state->In)
				if (record.Kind == scene::PortalBodyKind::Object && record.Id == id && record.Committed &&
					store.Alive(record.Subject))
					return record.Subject;
		return NULL_ENTITY;
	}

}
