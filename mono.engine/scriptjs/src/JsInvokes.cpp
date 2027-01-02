// `BindableEvent`, `BindableFunction` and the callbacks of `RemoteFunction`, in
// JavaScript.
//
// The twin of `LuauInvokes.cpp`. A callback may return a promise, so every one
// that is called is an `Invocation` until it settles, and `Invoke` answers with
// a promise whether or not the callback waited.
//
// @tier L9 · shared

#include "JsBindings.hpp"

#include <engine/core/Log.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/RemoteEvent.hpp>

#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		// How deep a value may nest inside one bindable argument.
		constexpr uint32_t MAXIMUM_DEPTH = 64;
		// How many `Fire` calls may run inside each other's handlers.
		constexpr uint32_t MAXIMUM_NESTED_FIRES = 64;

		std::string TextOf(JSContext *context, JSValueConst value) {
			const char *text = JS_ToCString(context, value);
			if (text == nullptr) {
				JS_FreeValue(context, JS_GetException(context));
				return "the callback threw";
			}
			std::string copy(text);
			JS_FreeCString(context, text);
			return copy;
		}

		JSValue ErrorOf(JSContext *context, const std::string &why) {
			JSValue error = JS_NewError(context);
			JS_DefinePropertyValueStr(
				context,
				error,
				"message",
				JS_NewStringLen(context, why.data(), why.size()),
				JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE
			);
			return error;
		}

		// A copy of an array or of an object written as one, down every level, and
		// anything else as itself. Answers `JS_EXCEPTION` with `why` set.
		JSValue CopyOf(JSContext *context, JSValueConst value, uint32_t depth, ValueRefusal &why) {
			const bool array = JS_IsArray(value);
			const JSValue plain = JS_NewObject(context);
			const bool record = JS_IsObject(value) && JS_GetClassID(value) == JS_GetClassID(plain);
			JS_FreeValue(context, plain);
			if (!array && !record) return JS_DupValue(context, value);
			if (depth > MAXIMUM_DEPTH) {
				why.Because(CodecStatus::TooDeep);
				return JS_EXCEPTION;
			}
			JSPropertyEnum *properties = nullptr;
			uint32_t count = 0;
			if (JS_GetOwnPropertyNames(
					context, &properties, &count, value, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY
				) != 0) {
				JS_FreeValue(context, JS_GetException(context));
				why.Unsupported("object");
				return JS_EXCEPTION;
			}
			JSValue copy = array ? JS_NewArray(context) : JS_NewObject(context);
			bool ok = true;
			for (uint32_t index = 0; index < count; index++) {
				const JSAtom key = properties[index].atom;
				if (ok) {
					JSValue held = JS_GetProperty(context, value, key);
					if (JS_IsException(held)) {
						JS_FreeValue(context, JS_GetException(context));
						ok = why.Unsupported("exception");
					} else {
						JSValue item = CopyOf(context, held, depth + 1, why);
						JS_FreeValue(context, held);
						ok = !JS_IsException(item);
						if (ok) JS_DefinePropertyValue(context, copy, key, item, JS_PROP_C_W_E);
					}
					if (!ok) {
						const char *text = JS_AtomToCString(context, key);
						if (text != nullptr) why.Under(std::string_view(text));
						JS_FreeCString(context, text);
					}
				}
				JS_FreeAtom(context, key);
			}
			js_free(context, properties);
			if (ok) return copy;
			JS_FreeValue(context, copy);
			return JS_EXCEPTION;
		}

		// Copies every argument, or leaves a thrown refusal on the context.
		bool CopyArguments(
			JSContext *context, const char *method, int count, JSValueConst *values, std::vector<JSValue> &out
		) {
			for (int index = 0; index < count; index++) {
				ValueRefusal why;
				const JSValue copy = CopyOf(context, values[index], 0, why);
				if (!JS_IsException(copy)) {
					out.push_back(copy);
					continue;
				}
				for (const JSValue held : out)
					JS_FreeValue(context, held);
				out.clear();
				JS_ThrowTypeError(
					context, "%s: argument %d is refused: %s", method, index + 1, Describe(why).c_str()
				);
				return false;
			}
			return true;
		}

		// Settles one waiting caller, and lets its settlers go.
		void
		SettlePromise(JSContext *context, const JsContext::HostAwait &await, bool ok, JSValueConst value) {
			JSValue argument = JS_DupValue(context, value);
			JSValue result = InvokeJsCallback(context, ok ? await.Resolve : await.Reject, 1, &argument);
			if (JS_IsException(result)) JS_FreeValue(context, JS_GetException(context));
			JS_FreeValue(context, result);
			JS_FreeValue(context, argument);
			Release(context, await.Resolve);
			Release(context, await.Reject);
		}

		// Sends what a callback returned, or what it threw, to whoever waits for it.
		void Settle(JSContext *context, uint64_t token, bool ok, JSValueConst value) {
			JsContext &bound = JsOf(context);
			const auto held = bound.Invocations.find(token);
			if (held == bound.Invocations.end()) return;
			const JsContext::Invocation invocation = std::move(held->second);
			bound.Invocations.erase(held);

			if (!invocation.Question.has_value()) {
				ValueRefusal why;
				JSValue copy = ok ? CopyOf(context, value, 0, why) : JS_DupValue(context, value);
				if (JS_IsException(copy)) {
					ok = false;
					copy = ErrorOf(context, "the answer is refused: " + Describe(why));
				}
				SettlePromise(context, invocation.Caller, ok, copy);
				JS_FreeValue(context, copy);
				return;
			}

			ScriptValue values(ValueTag::Array);
			std::string failure;
			if (!ok) {
				failure = TextOf(context, value);
				ENGINE_ERROR("a RemoteFunction callback failed: {}", failure);
				if (bound.SpawnFailure.empty()) bound.SpawnFailure = failure;
			} else if (!JS_IsUndefined(value)) {
				ValueRefusal why;
				ValueReadBudget budget{REMOTE_VALUE_READ_BYTES, true};
				if (!ToScriptValue(context, value, values.Items.emplace_back(), 0, why, &budget))
					failure = "the answer is refused: " + Describe(why);
			}
			if (!failure.empty()) {
				ok = false;
				values = ScriptValue(ValueTag::Array);
				values.Items.emplace_back(ValueTag::String).Text = failure;
			}
			AnswerRemoteFunction(*bound.World, *invocation.Question, ok, values);
		}

		JSValue CallbackSettled(
			JSContext *context, JSValueConst, int argc, JSValueConst *argv, int ok, JSValueConst *data
		) {
			int64_t token = 0;
			JS_ToInt64(context, &token, data[0]);
			Settle(context, static_cast<uint64_t>(token), ok != 0, argc > 0 ? argv[0] : JS_UNDEFINED);
			return JS_UNDEFINED;
		}

		// Calls a callback and settles its invocation, now or when its promise does.
		void StartCallback(
			JSContext *context,
			CallbackRef callback,
			std::vector<JSValue> &arguments,
			JsContext::Invocation invocation
		) {
			JsContext &bound = JsOf(context);
			const uint64_t token = ++bound.LastInvocation;
			invocation.Source = bound.Callables[static_cast<size_t>(callback)].Source;
			bound.Invocations.emplace(token, std::move(invocation));
			JSValue result =
				InvokeJsCallback(context, callback, static_cast<int>(arguments.size()), arguments.data());
			for (const JSValue argument : arguments)
				JS_FreeValue(context, argument);
			if (JS_IsException(result)) {
				const JSValue thrown = JS_GetException(context);
				Settle(context, token, false, thrown);
				JS_FreeValue(context, thrown);
				return;
			}
			if (!JS_IsPromise(result)) {
				Settle(context, token, true, result);
				JS_FreeValue(context, result);
				return;
			}
			JSValueConst data[] = {JS_NewInt64(context, static_cast<int64_t>(token))};
			JSValue settlers[] = {
				JS_NewCFunctionData(context, CallbackSettled, 1, 1, 1, data),
				JS_NewCFunctionData(context, CallbackSettled, 1, 0, 1, data),
			};
			JSValue then = JS_GetPropertyStr(context, result, "then");
			JSValue chained = JS_Call(context, then, result, 2, settlers);
			if (JS_IsException(chained)) {
				const JSValue thrown = JS_GetException(context);
				Settle(context, token, false, thrown);
				JS_FreeValue(context, thrown);
			}
			JS_FreeValue(context, chained);
			JS_FreeValue(context, then);
			for (const JSValue settler : settlers)
				JS_FreeValue(context, settler);
			JS_FreeValue(context, result);
		}

		constexpr const char *CALLBACK_NAMES[] = {"OnInvoke", "OnServerInvoke", "OnClientInvoke"};

		JSValue CallbackGet(JSContext *context, JSValueConst, int kind) {
			return JS_ThrowTypeError(context, "%s can only be assigned, not read", CALLBACK_NAMES[kind]);
		}

		JSValue CallbackSet(JSContext *context, JSValueConst self, JSValueConst value, int kind) {
			JsContext &bound = JsOf(context);
			const ecs::Entity instance = JsEntityOf(context, self);
			const auto member = InvokeKindNamed(*bound.World, instance, CALLBACK_NAMES[kind]);
			if (!member.has_value())
				return JS_ThrowTypeError(
					context, "%s is not a member of this instance", CALLBACK_NAMES[kind]
				);
			if (const char *why = WhyNotAssignable(*member, JsExecutionRole(context)))
				return JS_ThrowTypeError(context, "%s", why);
			const bool clears = JS_IsNull(value) || JS_IsUndefined(value);
			if (!clears && !JS_IsFunction(context, value))
				return JS_ThrowTypeError(context, "%s takes a function or null", CALLBACK_NAMES[kind]);
			const auto release = [&](CallbackRef held) { Release(context, held); };
			bound.InvokeHandlers.Sweep(*bound.World, release);
			std::optional<CallbackRef> callback;
			if (!clears) callback = Retain(context, value);
			if (const auto previous = bound.InvokeHandlers.Set(instance, *member, callback))
				release(*previous);
			return JS_UNDEFINED;
		}

		JSValue BindableEventSignal(JSContext *context, JSValueConst self) {
			return MakeJsSignal(context, SignalKind::BindableEvent, JsEntityOf(context, self));
		}
	}

	JsContext::HostAwait MakeJsAwait(JSContext *context, JSValue &promise) {
		JSValue settle[2];
		promise = JS_NewPromiseCapability(context, settle);
		if (JS_IsException(promise)) return {};
		const JsContext::HostAwait await{Retain(context, settle[0]), Retain(context, settle[1])};
		JS_FreeValue(context, settle[0]);
		JS_FreeValue(context, settle[1]);
		return await;
	}

	void InstallJsCallbackMembers(JSContext *context, JSValueConst prototype, ecs::Entity sample) {
		const ecs::Store &store = *JsOf(context).World;
		static const JSCFunctionListEntry entries[] = {
			JS_CGETSET_MAGIC_DEF("OnInvoke", CallbackGet, CallbackSet, 0),
			JS_CGETSET_MAGIC_DEF("OnServerInvoke", CallbackGet, CallbackSet, 1),
			JS_CGETSET_MAGIC_DEF("OnClientInvoke", CallbackGet, CallbackSet, 2),
		};
		static const JSCFunctionListEntry event[] = {JS_CGETSET_DEF("Event", BindableEventSignal, nullptr)};
		if (store.IsA(sample, ecs::Classes::Find(core::Name("BindableEvent"))))
			JS_SetPropertyFunctionList(context, prototype, event, 1);
		if (store.IsA(sample, ecs::Classes::Find(core::Name("BindableFunction"))))
			JS_SetPropertyFunctionList(context, prototype, entries, 1);
		if (store.IsA(sample, ecs::Classes::Find(core::Name("RemoteFunction"))))
			JS_SetPropertyFunctionList(context, prototype, entries + 1, 2);
	}

	bool FireJsBindable(JSContext *context, ecs::Entity event, int count, JSValueConst *values) {
		JsContext &bound = JsOf(context);
		if (bound.BindableDepth >= MAXIMUM_NESTED_FIRES) {
			JS_ThrowRangeError(
				context, "Fire: %u events are already firing inside each other", MAXIMUM_NESTED_FIRES
			);
			return false;
		}
		std::vector<JSValue> arguments;
		if (!CopyArguments(context, "Fire", count, values, arguments)) return false;
		bound.BindableDepth++;
		const std::string failure = FireJsSignal(
			context, SignalKind::BindableEvent, event, static_cast<int>(arguments.size()), arguments.data()
		);
		bound.BindableDepth--;
		for (const JSValue argument : arguments)
			JS_FreeValue(context, argument);
		if (!failure.empty() && bound.SpawnFailure.empty()) bound.SpawnFailure = failure;
		return true;
	}

	JSValue InvokeJsBindable(JSContext *context, ecs::Entity function, int count, JSValueConst *values) {
		JsContext &bound = JsOf(context);
		const auto callback = bound.InvokeHandlers.Find(function, InvokeKind::Bindable);
		if (!callback.has_value())
			return JS_ThrowTypeError(
				context, "Invoke: '%s' has no OnInvoke callback", bound.World->GetFullName(function).c_str()
			);
		std::vector<JSValue> arguments;
		if (!CopyArguments(context, "Invoke", count, values, arguments)) return JS_EXCEPTION;
		JSValue promise = JS_UNDEFINED;
		JsContext::Invocation invocation;
		invocation.Caller = MakeJsAwait(context, promise);
		if (JS_IsException(promise)) {
			for (const JSValue argument : arguments)
				JS_FreeValue(context, argument);
			return promise;
		}
		StartCallback(context, *callback, arguments, std::move(invocation));
		return promise;
	}

	void AnswerJsQuestion(JSContext *context, const RemoteEventArrival &question) {
		JsContext &bound = JsOf(context);
		const InvokeKind kind = question.ToServer ? InvokeKind::Server : InvokeKind::Client;
		const auto callback = bound.InvokeHandlers.Find(question.Event, kind);
		if (!callback.has_value()) return;
		std::vector<JSValue> arguments;
		if (question.ToServer) arguments.push_back(MakeJsInstance(context, question.Sender));
		for (const ScriptValue &argument : question.Arguments.Items)
			arguments.push_back(FromScriptValue(context, argument));
		JsContext::Invocation invocation;
		invocation.Question = question;
		invocation.Question->Arguments = {};
		StartCallback(context, *callback, arguments, std::move(invocation));
	}

	void ResumeJsAnswer(JSContext *context, const RemoteEventArrival &answer) {
		JsContext &bound = JsOf(context);
		const auto waiting = bound.AwaitedAnswers.find(answer.Question);
		if (waiting == bound.AwaitedAnswers.end()) return;
		const JsContext::HostAwait await = waiting->second;
		bound.AwaitedAnswers.erase(waiting);

		const std::vector<ScriptValue> &items = answer.Arguments.Items;
		const bool ok = answer.Kind == RemoteCallKind::Answer;
		// A promise settles with one value, so several results arrive as an array.
		JSValue value =
			!ok ? ErrorOf(
					  context,
					  items.empty() || items[0].Tag != ValueTag::String ? "the RemoteFunction gave no answer"
																		: items[0].Text
				  )
			: items.empty()		? JS_UNDEFINED
			: items.size() == 1 ? FromScriptValue(context, items[0])
								: FromScriptValue(context, answer.Arguments);
		SettlePromise(context, await, ok, value);
		JS_FreeValue(context, value);
	}

	void ResumeJsRequest(JSContext *context, const HttpDelivery &delivery) {
		JsContext &bound = JsOf(context);
		const auto waiting = bound.AwaitedRequests.find(delivery.Request);
		if (waiting == bound.AwaitedRequests.end()) return;
		const JsContext::HostAwait await = waiting->second;
		bound.AwaitedRequests.erase(waiting);

		const bool ok = delivery.Failure.empty();
		JSValue value = ok ? FromScriptValue(context, delivery.Value) : ErrorOf(context, delivery.Failure);
		SettlePromise(context, await, ok, value);
		JS_FreeValue(context, value);
	}

	void DropJsInvocations(JSContext *context, ecs::Entity source) {
		JsContext &bound = JsOf(context);
		std::vector<uint64_t> lost;
		for (const auto &[token, invocation] : bound.Invocations)
			if (invocation.Source == source) lost.push_back(token);
		if (lost.empty()) return;
		JSValue why = ErrorOf(context, "the script that was answering stopped");
		for (const uint64_t token : lost)
			Settle(context, token, false, why);
		JS_FreeValue(context, why);
	}
}
