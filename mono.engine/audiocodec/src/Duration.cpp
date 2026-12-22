#include <engine/audio/Duration.hpp>
#include <engine/audio/Mp3.hpp>
#include <engine/audio/Wav.hpp>

namespace engine::audio {

	std::optional<double> AudioSeconds(std::span<const std::byte> bytes) {
		if (!IsWav(bytes)) return Mp3Seconds(bytes);
		const auto wav = InspectWav(bytes);
		if (!wav || !wav->Format.IsValid() || wav->Samples == 0) return std::nullopt;
		const double frames = static_cast<double>(wav->Samples / wav->Format.Channels);
		return frames / static_cast<double>(wav->Format.SampleRate);
	}
}
