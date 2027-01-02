#include <engine/core/Log.hpp>
#include <engine/game/HttpRequests.hpp>

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace engine::game {
	namespace {
		class RequestBridge final : public script::HttpRequestBridge {
		  public:
			RequestBridge(std::vector<Destination> allowed, const net::fetch::ClientSettings &limits)
				: Allowed(std::move(allowed)), Limits(limits), Requests(net::fetch::MakeClient(limits)) {}

			size_t MaximumBodyBytes() const override {
				return Limits.MaximumRequestBodyBytes;
			}

			script::HttpRequestHandle Start(script::HttpRequest request, std::string &error) override {
				const Destination wanted{request.Host, request.Port};
				if (!Allows(Allowed, wanted)) {
					error = "this host does not allow a request to " + wanted.Text() +
							". The person running it allows it with --http-request " + wanted.Text();
					return 0;
				}
				net::fetch::Request sent{
					.Method = std::move(request.Method),
					.Host = std::move(request.Host),
					.Port = request.Port,
					.Secure = request.Secure,
					.Target = std::move(request.Target),
					.Headers = {},
					.Body = std::move(request.Body),
				};
				for (auto &[name, value] : request.Headers)
					sent.Headers.push_back({std::move(name), std::move(value)});
				if (request.TimeoutSeconds > 0.0)
					sent.Timeout = std::chrono::ceil<std::chrono::milliseconds>(
						std::chrono::duration<double>(request.TimeoutSeconds)
					);
				const net::fetch::RequestId id = Requests->Start(std::move(sent), &error);
				if (id != 0) Hosts.emplace(id, wanted.Text());
				return id;
			}

			void Cancel(script::HttpRequestHandle request) override {
				Requests->Cancel(request);
				Hosts.erase(request);
			}

			bool Take(script::HttpResponse &out) override {
				net::fetch::Outcome outcome;
				if (!Requests->Take(outcome)) return false;
				const auto host = Hosts.extract(outcome.Id);
				// The place and the status, never a path, a field or a body: they
				// carry keys and players' data.
				ENGINE_DEBUG(
					"a script's request to {} ended: {}",
					host.empty() ? "a cancelled place" : host.mapped(),
					outcome.Error.empty() ? std::to_string(outcome.Got.Status) : outcome.Error
				);
				out = {
					.Request = outcome.Id,
					.Error = std::move(outcome.Error),
					.Status = outcome.Got.Status,
					.Reason = std::move(outcome.Got.Reason),
					.Body = {
						reinterpret_cast<const char *>(outcome.Got.Body.data()), outcome.Got.Body.size()
					},
				};
				for (net::http::Header &one : outcome.Got.Headers)
					out.Headers.emplace_back(std::move(one.Name), std::move(one.Value));
				return true;
			}

		  private:
			const std::vector<Destination> Allowed;
			const net::fetch::ClientSettings Limits;
			std::unique_ptr<net::fetch::Client> Requests;
			// Where each unfinished request went, for the log.
			std::map<script::HttpRequestHandle, std::string> Hosts;
		};
	}

	script::HttpRequestBridgeFactory
	MakeHttpRequestFactory(std::vector<Destination> allowed, net::fetch::ClientSettings limits) {
		if (allowed.empty()) return {};
		return [allowed = std::move(allowed), limits = std::move(limits)] {
			return std::make_unique<RequestBridge>(allowed, limits);
		};
	}
}
