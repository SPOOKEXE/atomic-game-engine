// `HttpService`'s requests in both languages over a bridge this file plays by
// hand, so that what ends and when is the test's choice. The real requests behind
// the real policy are `engine.game.httprequests`.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/HttpRequests.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scripthost.httprequests")
TEST_DEPENDS("engine.scripthost.httpservice")

namespace {
	using namespace engine;
	using script::HttpRequestHandle;
	using script::HttpResponse;
	using script::Language;

	// What scripts asked of the bridge, and what it will say next.
	struct Desk {
		std::vector<script::HttpRequest> Started;
		std::vector<HttpRequestHandle> Cancelled;
		std::deque<HttpResponse> Ended;
		HttpRequestHandle Next = 1;
		int Alive = 0;
	};

	class PlayedRequests final : public script::HttpRequestBridge {
	  public:
		explicit PlayedRequests(std::shared_ptr<Desk> desk) : Held(std::move(desk)) {
			Held->Alive++;
		}
		~PlayedRequests() override {
			Held->Alive--;
		}

		size_t MaximumBodyBytes() const override {
			return 200'000;
		}

		HttpRequestHandle Start(script::HttpRequest request, std::string &error) override {
			if (request.Host == "forbidden") {
				error = "'forbidden:80' is not on the list";
				return 0;
			}
			Held->Started.push_back(std::move(request));
			return Held->Next++;
		}

		void Cancel(HttpRequestHandle request) override {
			Held->Cancelled.push_back(request);
		}

		bool Take(HttpResponse &out) override {
			if (Held->Ended.empty()) return false;
			out = std::move(Held->Ended.front());
			Held->Ended.pop_front();
			return true;
		}

	  private:
		std::shared_ptr<Desk> Held;
	};

	struct World {
		std::shared_ptr<Desk> Requests = std::make_shared<Desk>();
		ecs::Store Store{"requests"};
		std::unique_ptr<script::Runtime> Runtime;
		Language Which;

		explicit World(
			Language language, bool allowed = true, script::HostRole role = script::HostRole::OfServer()
		)
			: Which(language) {
			// Each Luau chunk has its own globals, so what these share is in a
			// module's table.
			scene::InstallServices(Store);
			script::SourceCache sources;
			sources.Set(core::Name("Kit.luau"), "return { heard = {} }");
			Store.SetResource(std::move(sources));
			const ecs::Entity kit = script::MakeModule(Store, "Kit.luau", "Kit");
			REQUIRE(Store.SetParent(kit, scene::WorkspaceOf(Store)));

			script::RuntimeLimits limits;
			limits.Role = role;
			if (allowed)
				limits.HttpRequests = [desk = Requests] { return std::make_unique<PlayedRequests>(desk); };
			Runtime = script::MakeRuntime(Store, language, limits);
			REQUIRE(Runtime != nullptr);
			if (language == Language::JavaScript) {
				const bool ran = Runtime->Run("globalThis.heard = []");
				REQUIRE(ran);
			}
		}

		// `http` is the service and `note` writes a line down, in either language.
		std::string Whole(const std::string &luau, const std::string &js) const {
			return Which == Language::JavaScript
					   ? "{ const http = game.GetService('HttpService'); "
						 "const note = (...words) => heard.push(words.join(' ')); " +
							 js + "\n}"
					   : "local http = game:GetService('HttpService') local heard = "
						 "require(workspace.Kit).heard local function note(...) local words = {...} for i, "
						 "word in words do words[i] = tostring(word) end table.insert(heard, "
						 "table.concat(words, ' ')) end " +
							 luau;
		}

		void Run(const std::string &luau, const std::string &js) {
			const std::string source = Whole(luau, js);
			INFO(source);
			const bool ran = Runtime->Run(source);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}

		void Beat() {
			const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
			INFO(Runtime->LastError());
			REQUIRE(beat);
		}

		// Checks what the scripts noted, in order, and forgets it.
		void Expect(const std::string &lines) {
			Run("local all = table.concat(heard, '\\n'); table.clear(heard) assert(all == [==[" + lines +
					"]==], all)",
				"const all = heard.join('\\n'); heard.length = 0; if (all !== `" + lines +
					"`) throw new Error(all);");
		}

		// Runs a call that has to raise, and answers what it said.
		std::string Refusal(const std::string &luau, const std::string &js) {
			Run("task.spawn(function() local ok, why = pcall(function() return " + luau +
					" end) note(ok, why) end)",
				"(async () => { try { await " + js +
					"; note(true); } catch (error) { note(false, "
					"error.message); } })();");
			Beat();
			if (Which == Language::JavaScript) {
				CHECK_FALSE(
					Runtime->Run("{ const said = heard.join(); heard.length = 0; throw new Error(said); }")
				);
			} else {
				CHECK_FALSE(Runtime->Run(
					"local heard = require(workspace.Kit).heard local said = table.concat(heard) "
					"table.clear(heard) error(said)"
				));
			}
			return Runtime->LastError();
		}
	};

	std::string BodyOf(const script::HttpRequest &request) {
		return {reinterpret_cast<const char *>(request.Body.data()), request.Body.size()};
	}

	// A zero, a byte that is not UTF-8, and a line break.
	const std::string BINARY("\0\xFF\r\n", 4);
}

TEST_CASE("a script waits for its requests, in either language", "[script][http]") {
	World world(GENERATE(Language::Luau, Language::JavaScript));
	Desk &desk = *world.Requests;

	world.Run(
		R"(
		local function ask(name, options)
			task.spawn(function()
				local answer = http:RequestAsync(options)
				note(name, answer.Success, answer.StatusCode, answer.StatusMessage, answer.Body)
				if name == "first" then
					note(answer.Headers["content-type"], answer.Headers["x-twice"])
					note((string.gsub(answer.Headers["set-cookie"], "\n", "|")))
				end
			end)
		end
		ask("first", { Url = "HTTPS://api.example.com/v1/scores?top=3" })
		ask("second", {
			Url = "http://[::1]:8080", Method = "PATCH", Timeout = 2.5,
			Headers = { ["X-Key"] = "secret", Accept = "text/plain" }, Body = "caf\195\169",
		})
		local bytes = buffer.create(4) buffer.writeu8(bytes, 1, 255)
		buffer.writeu8(bytes, 2, 13) buffer.writeu8(bytes, 3, 10)
		task.spawn(function()
			local answer = http:RequestAsync({
				Url = "http://a/", Method = "POST", Headers = {}, Body = bytes, Binary = true,
			})
			note("third", typeof(answer.Body), buffer.len(answer.Body), buffer.readu8(answer.Body, 1))
		end)
		note("asked")
	)",
		R"(
		const ask = async (name, options) => {
			const answer = await http.RequestAsync(options);
			note(name, answer.Success, answer.StatusCode, answer.StatusMessage, answer.Body);
			if (name === "first") {
				note(answer.Headers["content-type"], answer.Headers["x-twice"]);
				note(answer.Headers["set-cookie"].replace("\n", "|"));
			}
		};
		ask("first", { Url: "HTTPS://api.example.com/v1/scores?top=3" });
		ask("second", {
			Url: "http://[::1]:8080", Method: "PATCH", Timeout: 2.5,
			Headers: { "X-Key": "secret", Accept: "text/plain" }, Body: "caf\u00e9",
		});
		(async () => {
			const answer = await http.RequestAsync({
				Url: "http://a/", Method: "POST", Headers: {}, Body: new Uint8Array([0, 255, 13, 10]),
				Binary: true,
			});
			note("third", answer.Body instanceof ArrayBuffer ? "buffer" : "no", answer.Body.byteLength,
				new Uint8Array(answer.Body)[1]);
		})();
		note("asked");
	)"
	);
	world.Expect("asked");
	REQUIRE(desk.Started.size() == 3);
	const script::HttpRequest &first = desk.Started[0];
	CHECK((first.Method == "GET" && first.Secure && first.Host == "api.example.com" && first.Port == 443));
	CHECK((first.Target == "/v1/scores?top=3" && first.Headers.empty() && first.Body.empty()));
	CHECK(first.TimeoutSeconds == 0.0);
	const script::HttpRequest &second = desk.Started[1];
	CHECK((second.Method == "PATCH" && !second.Secure && second.Host == "::1" && second.Port == 8080));
	CHECK((second.Target == "/" && second.TimeoutSeconds == 2.5 && BodyOf(second) == "caf\xC3\xA9"));
	CHECK(second.Headers.size() == 2);
	CHECK((desk.Started[2].Port == 80 && BodyOf(desk.Started[2]) == BINARY));

	// Nothing ended, so nothing resumes.
	world.Beat();
	world.Expect("");

	// The order they ended in decides, not the order they were asked in.
	desk.Ended.push_back({.Request = 3, .Status = 200, .Body = BINARY});
	desk.Ended.push_back({.Request = 2, .Status = 404, .Reason = "Not Found", .Body = "gone"});
	desk.Ended.push_back(
		{.Request = 1,
		 .Status = 204,
		 .Reason = "No Content",
		 .Headers = {
			 {"content-type", "text/plain"},
			 {"x-twice", "a"},
			 {"set-cookie", "a=1, 2"},
			 {"x-twice", "b"},
			 {"set-cookie", "b=2"}
		 }}
	);
	world.Beat();
	world.Expect(
		"third buffer 4 255\n"
		"second false 404 Not Found gone\n"
		"first true 204 No Content \n"
		"text/plain a, b\n"
		"a=1, 2|b=2"
	);

	// The two short forms give the body, and raise for a status that is a failure.
	// A request that never got a response raises in every form.
	world.Run(
		R"(
		task.spawn(function() note(http:GetAsync("http://a/one")) end)
		task.spawn(function() note(http:PostAsync("http://a/two", '{"a":1}')) end)
		task.spawn(function() note(http:PostAsync("http://a/three", "a,b", "text/csv")) end)
		task.spawn(function() note(pcall(function() return http:GetAsync("http://a/four") end)) end)
		task.spawn(function() note(pcall(function() return http:RequestAsync({ Url = "http://a/five" }) end)) end)
	)",
		R"(
		(async () => note(await http.GetAsync("http://a/one")))();
		(async () => note(await http.PostAsync("http://a/two", '{"a":1}')))();
		(async () => note(await http.PostAsync("http://a/three", "a,b", "text/csv")))();
		(async () => { try { await http.GetAsync("http://a/four"); } catch (e) { note(false, e.message); } })();
		(async () => { try { await http.RequestAsync({ Url: "http://a/five" }); }
			catch (e) { note(false, e.message); } })();
	)"
	);
	REQUIRE(desk.Started.size() == 8);
	CHECK(desk.Started[4].Method == "POST");
	CHECK(desk.Started[4].Headers == script::HttpHeaders{{"Content-Type", "application/json"}});
	CHECK(BodyOf(desk.Started[4]) == R"({"a":1})");
	CHECK(desk.Started[5].Headers == script::HttpHeaders{{"Content-Type", "text/csv"}});
	desk.Ended.push_back({.Request = 4, .Status = 200, .Body = "one"});
	desk.Ended.push_back({.Request = 5, .Status = 201, .Body = "two"});
	desk.Ended.push_back({.Request = 6, .Status = 200, .Body = "three"});
	desk.Ended.push_back({.Request = 7, .Status = 503, .Reason = "Busy", .Body = "x"});
	desk.Ended.push_back({.Request = 8, .Error = "the request took too long"});
	world.Beat();
	world.Expect(
		"one\ntwo\nthree\n"
		"false HttpService:GetAsync: HTTP 503 (Busy)\n"
		"false HttpService:RequestAsync: the request took too long"
	);

	// A failure nobody catches is the script's error, like any other. JavaScript
	// logs it as an unhandled rejection and the beat goes on.
	world.Run(
		"task.spawn(function() http:GetAsync('http://a/') end)",
		"(async () => { await http.GetAsync('http://a/'); })();"
	);
	desk.Ended.push_back({.Request = 9, .Error = "could not connect"});
	CHECK(world.Runtime->Heartbeat(1.0f / 60.0f) == (world.Which == Language::JavaScript));
	if (world.Which == Language::Luau)
		CHECK(world.Runtime->LastError().find("could not connect") != std::string::npos);

	CHECK(desk.Alive == 1);
	world.Runtime.reset();
	CHECK(desk.Alive == 0);
}

TEST_CASE("a request ends with the script that waits for it", "[script][http]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	World world(language);
	Desk &desk = *world.Requests;
	const bool luau = language == Language::Luau;
	const auto start = [&](const char *name) {
		const ecs::Entity instance = world.Store.CreateInstance(script::ScriptClass(), name);
		const std::string path = std::string(name) + (luau ? ".luau" : ".js");
		world.Store.ResourceMutable<script::SourceCache>()->Set(
			core::Name(path),
			luau ? "game:GetService('HttpService'):GetAsync('http://a/') workspace:SetAttribute('" +
					   std::string(name) + "', true)"
				 : "(async () => { await game.GetService('HttpService').GetAsync('http://a/'); "
				   "workspace.SetAttribute('" +
					   std::string(name) + "', true); })();"
		);
		script::SetSourcePath(world.Store, instance, core::Name(path));
		const bool ran = world.Runtime->RunInstance(instance);
		INFO(world.Runtime->LastError());
		REQUIRE(ran);
		return instance;
	};
	const ecs::Entity stopped = start("Stopped");
	const ecs::Entity destroyed = start("Destroyed");
	(void)start("Kept");
	world.Beat();
	CHECK(desk.Cancelled.empty());
	world.Runtime->StopScript(stopped);
	CHECK(desk.Cancelled == std::vector<HttpRequestHandle>{1});
	world.Store.DestroyInstance(destroyed);
	world.Beat();
	CHECK(desk.Cancelled == std::vector<HttpRequestHandle>{1, 2});

	// A response that crossed the cancellation resumes nobody.
	desk.Ended.push_back({.Request = 1, .Status = 200});
	desk.Ended.push_back({.Request = 2, .Status = 200});
	world.Beat();
	desk.Ended.push_back({.Request = 3, .Status = 200});
	world.Beat();
	const auto resumed = [&](const char *name) {
		ecs::AttributeValue value;
		return ecs::GetAttribute(world.Store, scene::WorkspaceOf(world.Store), core::Name(name), value);
	};
	CHECK((!resumed("Stopped") && !resumed("Destroyed") && resumed("Kept")));
}

TEST_CASE("a request a host did not allow, or that is wrong, is refused", "[script][http]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	const auto refuses = [](World &world, const std::string &luau, const std::string &js, const char *why) {
		INFO(luau);
		const std::string said = world.Refusal("http:" + luau, "http." + js);
		INFO(said);
		CHECK(said.find("false") != std::string::npos);
		CHECK(said.find(why) != std::string::npos);
	};
	const auto everyForm = [&](World &world, const char *why) {
		refuses(world, "RequestAsync({ Url = 'http://a/' })", "RequestAsync({ Url: 'http://a/' })", why);
		refuses(world, "GetAsync('https://a/')", "GetAsync('https://a/')", why);
		refuses(world, "PostAsync('http://a/', 'b')", "PostAsync('http://a/', 'b')", why);
	};
	{
		// The default: no bridge at all.
		World world(language, false);
		everyForm(world, "this host allows no requests");
		everyForm(world, "--http-request HOST:PORT");
	}
	// A player's machine makes none, even when its host passes the bridge.
	for (const script::HostRole role : {script::HostRole::OfClient(), script::HostRole::OfBoth()}) {
		World client(language, true, role);
		everyForm(client, "only a server's scripts make requests");
		CHECK((client.Requests->Alive == 0 && client.Requests->Started.empty()));
	}

	World world(language);
	const auto field = [&](const std::string &name, const std::string &value, const char *why) {
		refuses(
			world,
			"RequestAsync({ Url = 'http://a/', " + name + " = " + value + " })",
			"RequestAsync({ Url: 'http://a/', " + name + ": " + value + " })",
			why
		);
	};
	const auto url = [&](const std::string &text, const char *why) {
		refuses(world, "GetAsync('" + text + "')", "GetAsync('" + text + "')", why);
	};
	url("http://forbidden/", "'forbidden:80' is not on the list");
	url("ftp://a/", "starts with http:// or https://");
	url("a.example/", "starts with http:// or https://");
	url("https:///path", "names no host");
	url("https://user:pw@a/", "user name");
	url("https://a/#part", "#fragment");
	url("https://a:0/", "port");
	url("https://a/" + std::string(3000, 'a'), "too large");
	field("Method", "5", "Method is a string");
	field("Headers", "'a'", "Headers is a table");
	field("Headers", language == Language::Luau ? "{ 'a' }" : "['a']", "Headers is a table");
	field("Headers", language == Language::Luau ? "{ a = 5 }" : "{ a: 5 }", "header 'a' is not a string");
	field("Body", "5", "expected");
	field("Body", language == Language::Luau ? "string.rep('a', 200001)" : "'a'.repeat(200001)", "too large");
	field("Binary", "'yes'", "Binary is true or false");
	field("Timeout", "0", "Timeout is in seconds");
	field("Timeout", "'5'", "Timeout is a number");
	field("Compress", "true", "no field 'Compress'");
	refuses(world, "RequestAsync({})", "RequestAsync({})", "need a Url");
	refuses(world, "RequestAsync('http://a/')", "RequestAsync('http://a/')", "");
	refuses(world, "GetAsync('http://a/', true)", "GetAsync('http://a/', true)", "takes a URL only");
	refuses(world, "PostAsync('http://a/')", "PostAsync('http://a/')", "");

	// A parallel pass reads the world and nothing outside it, `Get` in the name or
	// not.
	world.Run(
		"World:DefineComponent('Probe', { Count = 'number' }) "
		"local held = Instance.new('Folder') held.Parent = workspace "
		"held:SetComponent('Probe', { Count = 1 })",
		"World.DefineComponent('Probe', { Count: 'number' }); "
		"const held = Instance.new('Folder'); held.Parent = workspace; "
		"held.SetComponent('Probe', { Count: 1 });"
	);
	const std::string said = world.Refusal(
		"World:ForEachParallel('Probe', function() http:GetAsync('http://a/') end)",
		"World.ForEachParallel('Probe', () => http.GetAsync('http://a/'))"
	);
	INFO(said);
	CHECK(said.find("read-only callback may not make requests") != std::string::npos);
	CHECK(world.Requests->Started.empty());
}
