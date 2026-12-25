// The three services that send and store values, in neither language.
//
// **`MessagingService` fans out and the two stores answer a key.** All three sit
// on `world::Postbox`, which is the only crossing: nothing crossing a world
// boundary is a pointer, so what goes is bytes and the far side gets a copy.
// `TeleportService` sits on the same crossing and is `TeleportService.cpp`.
//
// **What makes the stores describable is `ScriptCall::Await`.** A `Get` returns a
// `Ticket`, the reply lands at a later barrier applied in sorted order, and the
// two languages suspend on it completely differently - a yielded coroutine and a
// `Promise`. That is one member on the interface rather than four methods
// written twice, and it is the last thing about these services that a VM
// decides.
//
// @tier L9 · shared

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Bus.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/world/Postbox.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		namespace scene = engine::scene;
		using ecs::Store;
		using world::BusKind;
		using world::Delivery;
		using world::Postbox;
		using world::Ticket;

		// Whether this world's writes belong to somebody else.
		//
		// **Two flags, and checking one would have been checking half.**
		// `Postbox::IsReplica` reads the bus's own `Replica` resource, and
		// `Store::AdoptOnly` is what `SetProperty` refuses on - the same fact
		// recorded in two places, which is a rule-2 smell in `world` rather than
		// here. A script guard that consulted only one would let a write through
		// on a world the other had already disowned, so this consults both and
		// the reason is written down rather than left to whoever finds it.
		bool WritesBelongElsewhere(const Postbox &box, const Store &store) {
			return box.IsReplica() || store.AdoptOnly();
		}

		// Reads an argument and encodes it, raising a named refusal.
		//
		// **One helper for all three services**, because "the value cannot cross a
		// world boundary" is one sentence and it was three copies of it.
		std::vector<std::byte> EncodeArgument(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;

			if (!call.ReadValue(index, value, why)) {
				call.Raise(("the value cannot cross a world boundary: " + call.Refused(why)).c_str());
			}

			std::vector<std::byte> bytes;
			if (const CodecStatus status = Encode(value, bytes); status != CodecStatus::Ok) {
				call.Raise(
					(std::string("the value cannot cross a world boundary: ") + Describe(status)).c_str()
				);
			}
			return bytes;
		}

		// Suspends on a ticket, refusing by name when the bus took nothing.
		//
		// **The refusal is here and the suspension is the adapter's**, which is
		// the split `ScriptCall::Await` describes: an unexpected ticket means the
		// world spent its allowance, and only the caller knows which method to
		// name in the message.
		void AwaitTicket(ScriptCall &call, Ticket ticket, const char *what) {
			if (!ticket.Expected()) {
				call.Raise((std::string(what) + ": over this world's budget").c_str());
			}
			call.Await(ticket.Value);
		}

		// --- MessagingService -------------------------------------------------

		// `MessagingService:PublishAsync(topic, message)`
		//
		// **The only way out of a world to *everybody*.** A script holds one
		// `Store` and there is no binding anywhere that hands it another, so this
		// bus is the crossing.
		//
		// **A table, not only a string.** v0.5 took strings because the codec did
		// not exist; it does, so Roblox's actual signature works and the bytes
		// are the same from either VM.
		void PublishAsync(ScriptCall &call) {
			const std::string topic = ReadBusName(call, 0, "PublishAsync");
			const std::vector<std::byte> payload = EncodeArgument(call, 1);

			if (!Postbox(call.World()).Publish(topic.c_str(), payload)) {
				// Over budget. Named rather than silent: each bus gives a world
				// an allowance per tick, and a publish that vanished would look
				// like a subscriber that never fired.
				call.Raise(("PublishAsync: over this world's budget for '" + topic + "'").c_str());
			}
		}

		// `MessagingService:SubscribeAsync(topic, callback)`
		//
		// The callback fires when the barrier delivers, which is a deterministic
		// point in a deterministic order - so this needs no suspension and is
		// legal under `docs/retired/SCRIPT_CONCURRENCY.md` §1.
		//
		// **The handler is read before the bus is told, and released if the bus
		// refuses.** `RetainCallback` is what checks the argument is a function
		// at all, so subscribing first would register this world's interest in a
		// topic on the way to raising about the second argument - a subscription
		// nothing can ever withdraw. Retaining first costs one release on the
		// budget path and nothing on the ordinary one.
		void SubscribeAsync(ScriptCall &call) {
			const std::string topic = ReadBusName(call, 0, "SubscribeAsync");
			const CallbackRef callback = call.RetainCallback(1);

			if (!Postbox(call.World()).Subscribe(topic.c_str())) {
				call.ReleaseCallback(callback);
				call.Raise(("SubscribeAsync: over this world's budget for '" + topic + "'").c_str());
			}

			call.Subscriptions().Add(topic, callback);
		}

		constexpr std::array<ServiceMethod, 2> MESSAGING{{
			{"PublishAsync", PublishAsync},
			{"SubscribeAsync", SubscribeAsync},
		}};

		// --- the stores, and the suspension -----------------------------------
		//
		// **These are the calls a script genuinely suspends on, and they are the
		// reason `task` had to come first.** A `Get` returns a `Ticket`; the reply
		// lands in the inbox at a later tick, applied sorted at the barrier. So
		// the resume source is §1's *first* legal case - a `Ticket` reply the
		// barrier applied.
		//
		// §5's three refusals are part of the contract rather than an
		// afterthought: `OverBudget` when the world has spent its allowance, a
		// replica refusing a write, and `NotFound` / `Conflict` from the bus
		// itself. Each arrives as a value the script can test - see
		// `DescribeStatus`.

		// Both stores' `GetAsync`, `SetAsync` and `RemoveAsync`.
		//
		// **A template over the kind rather than six functions**, because the only
		// difference between a memory store and a data store is how long an entry
		// lives; the JavaScript half already shared its three through a magic
		// number and the Luau half had six copies.
		template <BusKind KIND> void StoreGetAsync(ScriptCall &call) {
			const std::string key = ReadBusName(call, 0, "GetAsync");
			AwaitTicket(call, Postbox(call.World()).Get(KIND, key), "GetAsync");
		}

		template <BusKind KIND> void StoreSetAsync(ScriptCall &call) {
			const std::string key = ReadBusName(call, 0, "SetAsync");
			const std::vector<std::byte> payload = EncodeArgument(call, 1);

			Postbox box(call.World());
			if (WritesBelongElsewhere(box, call.World())) {
				// **`RunService`'s `IsReplica` without a call syntax**, because
				// this sentence is read in two languages and `:` is one of them:
				// a JavaScript author told to write `RunService:IsReplica()` is
				// being told to write a syntax error.
				call.Raise(
					"SetAsync: this world is a replica, and a store write here would be applied and then "
					"overwritten by the next delta. Ask RunService's IsReplica first"
				);
			}
			AwaitTicket(call, box.Set(KIND, key.c_str(), payload), "SetAsync");
		}

		template <BusKind KIND> void StoreRemoveAsync(ScriptCall &call) {
			const std::string key = ReadBusName(call, 0, "RemoveAsync");
			AwaitTicket(call, Postbox(call.World()).Remove(KIND, key), "RemoveAsync");
		}

		// `MemoryStoreService:UpdateAsync(key, version, value)`
		//
		// **The compare-and-swap, which is the cross-world lock.**
		// `docs/retired/SCRIPT_CONCURRENCY.md` §4: a lock in the shape an author
		// expects cannot exist here, because rule 3 leaves no shared memory to
		// guard. What they actually want is this - the version the caller read
		// goes in, and `Conflict` comes back when it has moved on.
		void MemoryStoreUpdateAsync(ScriptCall &call) {
			const std::string key = ReadBusName(call, 0, "UpdateAsync");
			const double read = call.AsNumber(1);
			if (!(read >= 0.0 && read <= 9007199254740992.0)) {
				call.Raise("UpdateAsync: the version is the number a read answered with");
			}
			const auto version = static_cast<uint64_t>(read);
			const std::vector<std::byte> payload = EncodeArgument(call, 2);

			AwaitTicket(call, Postbox(call.World()).Update(key.c_str(), version, payload), "UpdateAsync");
		}

		constexpr std::array<ServiceMethod, 4> MEMORY_STORE{{
			{"GetAsync", StoreGetAsync<BusKind::MemoryStore>},
			{"SetAsync", StoreSetAsync<BusKind::MemoryStore>},
			{"UpdateAsync", MemoryStoreUpdateAsync},
			{"RemoveAsync", StoreRemoveAsync<BusKind::MemoryStore>},
		}};

		// **No `UpdateAsync`, unlike the memory store.** A compare-and-set needs a
		// version and a durable store has none.
		constexpr std::array<ServiceMethod, 3> DATA_STORE{{
			{"GetAsync", StoreGetAsync<BusKind::DataStore>},
			{"SetAsync", StoreSetAsync<BusKind::DataStore>},
			{"RemoveAsync", StoreRemoveAsync<BusKind::DataStore>},
		}};
	}

	const ServiceSurface &MessagingServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "MessagingService";
			surface.Methods = MESSAGING;
			return surface;
		}();
		return SURFACE;
	}

	const ServiceSurface &MemoryStoreServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "MemoryStoreService";
			surface.Methods = MEMORY_STORE;
			return surface;
		}();
		return SURFACE;
	}

	const ServiceSurface &DataStoreServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "DataStoreService";
			surface.Methods = DATA_STORE;
			return surface;
		}();
		return SURFACE;
	}
}
