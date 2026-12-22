#pragma once

namespace engine::script {
	class ScriptCall;
	// Samples the accepted canonical atmosphere and returns an owned, physical-unit dictionary.
	void SampleWeather(ScriptCall &call);
	// Samples one `WeatherVortex` alone at its layer's presented time, which costs far less.
	void SampleWeatherVortex(ScriptCall &call);
}
