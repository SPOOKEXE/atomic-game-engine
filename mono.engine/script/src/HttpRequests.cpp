// `HttpService`'s requests: what a script may write, and who waits for what.
// `HttpService.cpp` carries the decision about what a script may reach.

#include "HttpRequestMethods.hpp"
#include "Url.hpp"

#include <engine/script/HttpRequests.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		// What reading one field of the options may cost, headers included.
		constexpr size_t FIELD_READ_BYTES = 256 * 1024;

		constexpr double LONGEST_TIMEOUT_SECONDS = 3600.0;

		constexpr std::array<std::string_view, 6> REQUEST_FIELDS{
			"Url", "Method", "Headers", "Body", "Binary", "Timeout"
		};

		[[noreturn]] void RefuseRequest(ScriptCall &call, const char *method, const std::string &message) {
			call.Raise((std::string(method) + ": " + message).c_str());
			std::abort();
		}

		HttpRequestBridge &RequireRequests(ScriptCall &call, const char *method) {
			if (call.Role().Client || !call.Role().Server)
				RefuseRequest(
					call,
					method,
					"only a server's scripts make requests, and this is a client. Use a RemoteFunction to "
					"have the server do it"
				);
			HttpRequestBridge *bridge = call.Requests().Bridge();
			if (bridge == nullptr)
				RefuseRequest(
					call,
					method,
					"this host allows no requests. The person running it allows them with --http-request "
					"HOST:PORT"
				);
			return *bridge;
		}

		void ReadRequestUrl(ScriptCall &call, const char *method, std::string_view url, HttpRequest &out) {
			if (url.size() > MAXIMUM_URL_BYTES)
				RefuseRequest(
					call, method, "the URL is over " + std::to_string(MAXIMUM_URL_BYTES) + " bytes"
				);
			SplitUrl split;
			if (const std::string wrong = ReadUrl(url, "http", "https", split); !wrong.empty())
				RefuseRequest(call, method, wrong);
			out.Secure = split.Secure;
			out.Host = std::move(split.Host);
			out.Port = split.Port;
			out.Target = std::move(split.Target);
		}

		// Starts the request and suspends the caller until it ends.
		void AwaitResponse(ScriptCall &call, HttpRequest request, HttpAnswerShape shape) {
			std::string error;
			const HttpRequestHandle handle =
				RequireRequests(call, shape.Method).Start(std::move(request), error);
			if (handle == 0) RefuseRequest(call, shape.Method, error);
			call.Requests().Keep(handle, call.Source(), shape);
			call.AwaitRequest(handle);
		}

		ScriptValue Text(std::string text, ValueTag tag = ValueTag::String) {
			ScriptValue value(tag);
			value.Text = std::move(text);
			return value;
		}

		ScriptValue Truth(bool truth) {
			ScriptValue value(truth ? ValueTag::True : ValueTag::False);
			value.Boolean = truth;
			return value;
		}

		// One entry a name, with what the server repeated joined as RFC 9110
		// section 5.3 allows. `set-cookie` is the exception it names: its values
		// have commas in them, so they are one a line.
		ScriptValue HeaderTable(HttpHeaders headers) {
			ScriptValue table(ValueTag::Map);
			for (auto &[name, value] : headers) {
				const auto same =
					std::ranges::find(table.Entries, name, &std::pair<std::string, ScriptValue>::first);
				if (same == table.Entries.end())
					table.Entries.emplace_back(std::move(name), Text(std::move(value)));
				else
					same->second.Text += (name == "set-cookie" ? "\n" : ", ") + value;
			}
			return table;
		}
	}

	void HttpRequests::SetFactory(HttpRequestBridgeFactory factory, const HostRole &role) {
		Factory = role.Server && !role.Client ? std::move(factory) : HttpRequestBridgeFactory{};
	}

	HttpRequestBridge *HttpRequests::Bridge() {
		if (Requests == nullptr && Factory) Requests = Factory();
		return Requests.get();
	}

	void HttpRequests::Keep(HttpRequestHandle request, ecs::Entity source, HttpAnswerShape shape) {
		Records.emplace(request, Record{source, shape});
	}

	void HttpRequests::CancelOwned(const std::function<bool(ecs::Entity)> &stopped) {
		std::erase_if(Records, [&](const auto &entry) {
			if (!stopped(entry.second.Source)) return false;
			Requests->Cancel(entry.first);
			return true;
		});
	}

	bool HttpRequests::Next(HttpDelivery &out) {
		HttpResponse response;
		while (Requests != nullptr && Requests->Take(response)) {
			const auto found = Records.find(response.Request);
			if (found == Records.end()) continue;
			const HttpAnswerShape shape = found->second.Shape;
			Records.erase(found);

			out = {};
			out.Request = response.Request;
			const bool success = response.Status >= 200 && response.Status <= 299;
			if (response.Error.empty() && shape.BodyOnly && !success)
				response.Error = "HTTP " + std::to_string(response.Status) +
								 (response.Reason.empty() ? "" : " (" + response.Reason + ")");
			if (!response.Error.empty()) {
				out.Failure = std::string(shape.Method) + ": " + response.Error;
				return true;
			}
			ScriptValue body =
				Text(std::move(response.Body), shape.Binary ? ValueTag::Buffer : ValueTag::String);
			if (shape.BodyOnly) {
				out.Value = std::move(body);
				return true;
			}
			ScriptValue status(ValueTag::Number);
			status.Number = response.Status;
			out.Value = ScriptValue(ValueTag::Map);
			out.Value.Entries.emplace_back("Success", Truth(success));
			out.Value.Entries.emplace_back("StatusCode", std::move(status));
			out.Value.Entries.emplace_back("StatusMessage", Text(std::move(response.Reason)));
			out.Value.Entries.emplace_back("Headers", HeaderTable(std::move(response.Headers)));
			out.Value.Entries.emplace_back("Body", std::move(body));
			return true;
		}
		return false;
	}

	void HttpRequestAsync(ScriptCall &call) {
		HttpAnswerShape shape;
		std::vector<std::string> names;
		call.ReadFieldNames(0, names);
		// Refused rather than ignored: a misspelt `Header` would send the request
		// without the key its author thinks is there.
		for (const std::string &name : names)
			if (std::ranges::find(REQUEST_FIELDS, name) == REQUEST_FIELDS.end())
				RefuseRequest(call, shape.Method, "the options have no field '" + name + "'");

		// One field, nil when it is not there.
		const auto read = [&](const char *name, std::string_view shapeOf, auto fits) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadField(0, name, value, why, FIELD_READ_BYTES) ||
				(value.Tag != ValueTag::Nil && !fits(value.Tag)))
				RefuseRequest(call, shape.Method, std::string(name) + " is " + std::string(shapeOf));
			return value;
		};
		const auto isText = [](ValueTag tag) { return tag == ValueTag::String; };

		HttpRequest request;
		const ScriptValue url = read("Url", "a string", isText);
		if (url.Tag == ValueTag::Nil) RefuseRequest(call, shape.Method, "the options need a Url");
		ReadRequestUrl(call, shape.Method, url.Text, request);
		if (ScriptValue method = read("Method", "a string", isText); method.Tag != ValueTag::Nil)
			request.Method = std::move(method.Text);
		ScriptValue headers = read("Headers", "a table of strings by header name", [](ValueTag tag) {
			return tag == ValueTag::Map || tag == ValueTag::Array;
		});
		// An empty table reads as an empty array.
		if (!headers.Items.empty())
			RefuseRequest(call, shape.Method, "Headers is a table of strings by header name");
		for (auto &[name, value] : headers.Entries) {
			if (value.Tag == ValueTag::Nil) continue;
			if (value.Tag != ValueTag::String)
				RefuseRequest(call, shape.Method, "the header '" + name + "' is not a string");
			request.Headers.emplace_back(std::move(name), std::move(value.Text));
		}
		shape.Binary = read("Binary", "true or false", [](ValueTag tag) {
						   return tag == ValueTag::True || tag == ValueTag::False;
					   }).Tag == ValueTag::True;
		if (const ScriptValue timeout =
				read("Timeout", "a number of seconds", [](ValueTag tag) { return tag == ValueTag::Number; });
			timeout.Tag != ValueTag::Nil) {
			if (!(timeout.Number > 0.0 && timeout.Number <= LONGEST_TIMEOUT_SECONDS))
				RefuseRequest(call, shape.Method, "Timeout is in seconds, above 0 and at most 3600");
			request.TimeoutSeconds = timeout.Number;
		}

		request.Body = call.ReadFieldBytes(0, "Body", RequireRequests(call, shape.Method).MaximumBodyBytes());
		AwaitResponse(call, std::move(request), shape);
	}

	void HttpGetAsync(ScriptCall &call) {
		constexpr HttpAnswerShape SHAPE{.Method = "HttpService:GetAsync", .BodyOnly = true};
		if (call.Arguments() > 1)
			RefuseRequest(call, SHAPE.Method, "it takes a URL only. Use RequestAsync for the rest");
		HttpRequest request;
		ReadRequestUrl(call, SHAPE.Method, call.AsBoundedString(0, MAXIMUM_URL_BYTES), request);
		AwaitResponse(call, std::move(request), SHAPE);
	}

	void HttpPostAsync(ScriptCall &call) {
		constexpr HttpAnswerShape SHAPE{.Method = "HttpService:PostAsync", .BodyOnly = true};
		if (call.Arguments() > 3)
			RefuseRequest(
				call,
				SHAPE.Method,
				"it takes a URL, the data and its type only. Use RequestAsync for the rest"
			);
		HttpRequest request;
		request.Method = "POST";
		ReadRequestUrl(call, SHAPE.Method, call.AsBoundedString(0, MAXIMUM_URL_BYTES), request);
		request.Headers.emplace_back(
			"Content-Type", call.IsNil(2) ? "application/json" : call.AsBoundedString(2, FIELD_READ_BYTES)
		);
		const size_t maximum = RequireRequests(call, SHAPE.Method).MaximumBodyBytes();
		if (call.IsString(1)) {
			const std::string text = call.AsBoundedString(1, maximum);
			const auto bytes = std::as_bytes(std::span(text));
			request.Body.assign(bytes.begin(), bytes.end());
		} else {
			request.Body = call.AsBytes(1, maximum);
		}
		AwaitResponse(call, std::move(request), SHAPE);
	}
}
