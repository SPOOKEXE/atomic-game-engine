#pragma once

// `HttpService`'s request methods, which live beside the table they fill.

namespace engine::script {
	class ScriptCall;

	// `RequestAsync({ Url, Method?, Headers?, Body?, Binary?, Timeout? })`
	// -> `{ Success, StatusCode, StatusMessage, Headers, Body }`
	void HttpRequestAsync(ScriptCall &call);

	// `GetAsync(url)` -> the body, or an error for a status outside 200 to 299.
	void HttpGetAsync(ScriptCall &call);

	// `PostAsync(url, data, contentType?)` -> the body, as `GetAsync`.
	void HttpPostAsync(ScriptCall &call);
}
