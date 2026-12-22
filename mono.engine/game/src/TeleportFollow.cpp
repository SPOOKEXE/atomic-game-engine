#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/TeleportRequest.hpp>

#include <array>

namespace engine::game {

	namespace {
		// Runs the policy and, when it agrees, the teleport.
		void Decide(
			script::Runtime *runtime,
			ecs::Store &store,
			ecs::Entity player,
			const TeleportRequest &request,
			TeleportRequestResult &result
		) {
			result.Decision = TeleportRequestDecision::Denied;
			if (!store.Alive(player)) {
				result.Message = "teleport request arrived without an assigned player";
				return;
			}
			script::ScriptValue data;
			if (!request.Data.empty() && script::Decode(request.Data, data) != script::CodecStatus::Ok) {
				result.Message = "teleport request data is malformed";
				return;
			}
			if (runtime == nullptr) {
				result.Decision = TeleportRequestDecision::NotProcessed;
				result.Message = "TeleportService.TeleportRequested has no runtime";
				return;
			}

			const script::TeleportRequestResult decision = script::DispatchTeleportRequest(
				*runtime, store, {player, request.Place, data, request.Spawn, request.Instance}
			);
			result.Decision = static_cast<TeleportRequestDecision>(decision.Decision);
			result.Message = decision.Message;
			if (decision.Decision != script::TeleportRequestDecision::Processed) return;

			script::TeleportTarget target;
			target.Place = request.Place;
			target.Instance = request.Instance;
			target.Spawn = request.Spawn;
			script::TeleportRefusal refusal;
			if (script::TeleportPlayers(store, target, std::array{player}, &data, refusal)) return;
			result.Decision = TeleportRequestDecision::Denied;
			result.Message = std::move(refusal.Message);
		}
	}

	std::optional<std::vector<std::byte>> AnswerTeleportRequest(
		script::Runtime *runtime, ecs::Store &store, ecs::Entity player, std::span<const std::byte> payload
	) {
		TeleportRequest request;
		if (!DecodeTeleportRequest(payload, request)) return std::nullopt;
		TeleportRequestResult result;
		result.Id = request.Id;
		Decide(runtime, store, player, request, result);
		std::vector<std::byte> reply = EncodeTeleportResult(result);
		if (reply.empty()) {
			// The handler's message was too long to send. The decision still is.
			result.Message.clear();
			reply = EncodeTeleportResult(result);
		}
		return reply;
	}

	std::vector<std::pair<ecs::Entity, std::vector<std::byte>>>
	TeleportNoticeMessages(const ecs::Store &store, uint64_t &cursor) {
		std::vector<std::pair<ecs::Entity, std::vector<std::byte>>> messages;
		for (const script::TeleportNotice &notice : script::TakeTeleportNotices(store, cursor)) {
			std::vector<std::byte> bytes = EncodeTeleportNotice(notice);
			if (!bytes.empty()) messages.emplace_back(notice.Player, std::move(bytes));
		}
		return messages;
	}

	void
	SubmitTeleportRequests(ecs::Store &store, const std::function<bool(std::span<const std::byte>)> &send) {
		while (true) {
			const auto pending = script::PendingTeleportRequests(store);
			if (pending.empty()) return;
			const script::PendingTeleportRequest &request = pending.front();
			if (!send(EncodeTeleportRequest(
					{request.Id, request.Place, request.Data, request.Spawn, request.Instance}
				)))
				return;
			script::MarkTeleportRequestSent(store);
		}
	}

	bool
	AcceptTeleportMessage(script::Runtime *runtime, ecs::Store &store, std::span<const std::byte> payload) {
		script::TeleportNotice notice;
		if (DecodeTeleportNotice(payload, notice)) {
			const auto *local = store.Resource<scene::LocalPlayer>();
			if (local == nullptr || !store.Alive(local->Instance)) return true;
			notice.Player = local->Instance;
			ENGINE_INFO(
				"teleport to '{}': {}{}",
				notice.Place,
				script::TeleportStateName(notice.State),
				notice.Message.empty() ? "" : " (" + notice.Message + ")"
			);
			script::LogTeleportNotice(store, std::move(notice));
			return true;
		}

		TeleportRequestResult result;
		if (!DecodeTeleportResult(payload, result)) return false;
		// A repeated or unasked-for answer calls no script.
		if (!script::AcceptTeleportResult(store, result.Id)) return true;
		const auto decision = static_cast<script::TeleportRequestDecision>(result.Decision);
		ENGINE_INFO(
			"teleport request {}: {}{}",
			result.Id,
			script::TeleportRequestDecisionName(decision),
			result.Message.empty() ? "" : " (" + result.Message + ")"
		);
		if (runtime != nullptr) runtime->DeliverTeleportResult({result.Id, decision, result.Message});
		return true;
	}

	TeleportLuggage PackTeleportLuggage(ecs::Store &leaving) {
		TeleportLuggage luggage;
		const auto *baggage = leaving.Resource<script::TeleportBaggage>();
		if (baggage == nullptr) return luggage;
		luggage.Settings = baggage->Settings;
		const ecs::Entity gui = baggage->LeavingGui;
		if (leaving.Alive(gui)) luggage.Gui = WriteInstanceDocument(leaving, gui, nullptr, true);
		return luggage;
	}

	void UnpackTeleportLuggage(ecs::Store &arriving, const TeleportLuggage &luggage) {
		if (luggage.Gui.empty() && luggage.Settings.empty()) return;
		script::TeleportBaggage baggage;
		baggage.Settings = luggage.Settings;
		if (!luggage.Gui.empty()) {
			// A viewer-local parent is what makes the reader build viewer-local
			// instances, whose handles the server's can never collide with.
			const ecs::Entity holder =
				arriving.CreatePredictedInstance(ecs::Classes::Find(core::Name("Folder")), "TeleportGui");
			arriving.Set(holder, ecs::ClientLocal{});
			std::string error;
			baggage.ArrivedGui = ReadInstanceDocument(arriving, luggage.Gui, holder, error);
			if (baggage.ArrivedGui == ecs::NULL_ENTITY)
				ENGINE_WARN("the teleport gui could not be rebuilt: {}", error);
			else
				arriving.SetParent(baggage.ArrivedGui, ecs::NULL_ENTITY);
			arriving.DestroyInstance(holder);
		}
		arriving.SetResource(std::move(baggage));
	}

	void TeleportFollow::Offer(
		const TeleportHandoff &handoff, PlayRoute destination, PlayRoute back, double nowSeconds
	) {
		if (Active()) {
			ENGINE_WARN("teleport to '{}' ignored: one to '{}' is running", handoff.Place, Place);
			return;
		}
		Step = Phase::Leaving;
		Place = handoff.Place;
		Token = handoff.Token;
		Destination = std::move(destination);
		Back = std::move(back);
		Until = nowSeconds + LEAVING_SECONDS;
		FailedWith.clear();
		Failure.reset();
	}

	std::optional<PlayRoute> TeleportFollow::Next(double nowSeconds) {
		if (Step == Phase::Leaving && nowSeconds >= Until) {
			Step = Phase::Claiming;
			Until = nowSeconds + CLAIM_SECONDS;
			return Destination;
		}
		if (Step != Phase::Claiming) return std::nullopt;
		if (FailedWith.empty() && nowSeconds >= Until) FailedWith = "the destination did not answer";
		if (FailedWith.empty()) return std::nullopt;

		ENGINE_WARN("teleport to '{}' failed ({}); rejoining {}", Place, FailedWith, Back.Address);
		script::TeleportNotice notice;
		notice.State = script::TeleportState::Failed;
		notice.Outcome = script::TeleportOutcome::Failure;
		notice.Place = Place;
		notice.Message = std::move(FailedWith);
		FailedWith.clear();
		Failure = std::move(notice);
		Step = Phase::Returning;
		return Back;
	}

	void TeleportFollow::Fail(std::string_view why) {
		if (Step == Phase::Claiming) {
			if (FailedWith.empty()) FailedWith = why;
			return;
		}
		// The way back is gone too, so the host's ordinary redial takes over and
		// the failure is reported wherever that ends up.
		if (Step == Phase::Returning) Step = Phase::Idle;
	}

	std::vector<std::byte> TeleportFollow::Admission() const {
		if (Step == Phase::Claiming) return EncodeTeleportClaim({Token});
		PortalSessionMessage fresh;
		fresh.Kind = PortalSessionKind::Fresh;
		fresh.Attempt = 1;
		return EncodePortalSession(fresh);
	}

	void TeleportFollow::Admitted() {
		// A `Ready` from the world being left is about the last admission, not
		// about this teleport.
		if (Step != Phase::Leaving) Step = Phase::Idle;
	}

	void TeleportFollow::Cancel() {
		Step = Phase::Idle;
		FailedWith.clear();
		Failure.reset();
	}

	std::optional<script::TeleportNotice> TeleportFollow::TakeFailure() {
		if (Active()) return std::nullopt;
		return std::exchange(Failure, std::nullopt);
	}
}
