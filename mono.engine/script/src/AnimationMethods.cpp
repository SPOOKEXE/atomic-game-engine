// See `AnimationMethods.hpp`.

#include "AnimationMethods.hpp"

#include "EffectMethods.hpp"
#include "SoundMethods.hpp"

#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/Signals.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		// Roblox's defaults for `Play`, `Stop` and `AdjustWeight`.
		constexpr double DEFAULT_FADE_SECONDS = 0.1;

		// `ScriptMethods.cpp`'s ownership rule, for the rows these methods write:
		// a client changes only its own local instances, a server never a
		// client's.
		void RequireAnimationOwnership(ScriptCall &call, ecs::Entity instance) {
			const bool client = call.Role().Client && !call.Role().Server;
			if (!client && !call.World().AdoptOnly() && ecs::IsClientLocalInstance(call.World(), instance)) {
				call.Raise("server scripts cannot change client-local instances");
			}
			if ((client || call.World().AdoptOnly()) &&
				!(ecs::Store::IsPredicted(instance) && ecs::IsClientLocalInstance(call.World(), instance))) {
				call.Raise("client scripts may only change their own local instances");
			}
		}

		const scene::AnimationTrack &RequireAnimationTrack(ScriptCall &call, const char *method) {
			const scene::AnimationTrack *track = call.World().Get<scene::AnimationTrack>(call.Subject());
			if (track == nullptr) {
				call.Raise((std::string(method) + " needs an AnimationTrack").c_str());
			}
			return *track;
		}

		// An optional finite number argument, or `fallback` when absent or nil.
		double OptionalAnimationNumber(ScriptCall &call, size_t index, double fallback, const char *method) {
			if (call.Arguments() <= index || call.IsNil(index)) {
				return fallback;
			}
			const double value = call.AsNumber(index);
			if (!std::isfinite(value)) {
				call.Raise((std::string(method) + ": argument " + std::to_string(index + 1) +
							" must be finite")
							   .c_str());
			}
			return value;
		}

		// The decoded clip in an `AnimationBuffer`, raising when it holds none.
		assets::AnimationData DecodedAnimationBuffer(ScriptCall &call, const char *method) {
			const scene::AnimationBuffer *buffer = call.World().Get<scene::AnimationBuffer>(call.Subject());
			if (buffer == nullptr) {
				call.Raise((std::string(method) + " needs an AnimationBuffer").c_str());
			}
			assets::AnimationData clip;
			core::ByteReader reader(buffer->Data);
			const assets::AnimationReadError error = assets::Animation::ReadChecked(reader, clip);
			if (error != assets::AnimationReadError::None || !reader.AtEnd()) {
				call.Raise((std::string(method) + ": the buffer holds no readable clip (" +
							assets::Describe(error) + ")")
							   .c_str());
			}
			return clip;
		}

		const ScriptValue *AnimationRecordField(const ScriptValue &record, std::string_view name) {
			for (const auto &[key, value] : record.Entries) {
				if (key == name) return &value;
			}
			return nullptr;
		}
	}

	void AnimatorLoadAnimation(ScriptCall &call) {
		ecs::Store &store = call.World();
		const ecs::Entity animator = call.Subject();
		if (store.Get<scene::Animator>(animator) == nullptr) {
			call.Raise("LoadAnimation needs an Animator");
		}
		// A client loads a track of its own on any animator, its character's
		// included: the track is a local row the authority never sees, which
		// is how a predicting client plays its locomotion ahead of the
		// authority. A server may not load onto a client's local animator.
		const bool client = call.Role().Client && !call.Role().Server;
		const bool local = client || store.AdoptOnly() || ecs::IsClientLocalInstance(store, animator);
		if (!client && !store.AdoptOnly() && ecs::IsClientLocalInstance(store, animator)) {
			call.Raise("server scripts cannot change client-local instances");
		}
		const ecs::Entity animation = call.AsInstance(0);
		const scene::AnimationClip *clip = store.Get<scene::AnimationClip>(animation);
		if (clip == nullptr) {
			call.Raise("LoadAnimation needs an Animation");
		}
		const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(scene::RigFor(store, animator));
		if (skeleton != nullptr && !scene::ClipFitsRig(*clip, *skeleton)) {
			call.Raise("LoadAnimation: the Animation's RigId does not match the animator's rig");
		}

		const ecs::ClassId trackClass = ecs::Classes::Find(core::Name("AnimationTrack"));
		const std::string_view name = store.InstanceNameOf(animation).Text();
		const ecs::Entity track =
			local ? store.CreatePredictedInstance(trackClass, name) : store.CreateInstance(trackClass, name);
		if (track == ecs::NULL_ENTITY) {
			call.Raise("LoadAnimation could not create an AnimationTrack in this world");
		}
		if (local) store.Set(track, ecs::ClientLocal{});
		// The script that loaded it holds the only handle, so a character that
		// walks into another world leaves it behind and the scripts there load
		// their own. Carried, each world would add a set until the body was too
		// large to leave the last one.
		store.Set(track, ecs::NotArchivable{});
		scene::AnimationTrack initial;
		initial.Clip = animation;
		store.Set(track, initial);
		if (!store.SetParent(track, animator)) {
			call.Raise("LoadAnimation could not parent the track under the animator");
		}
		call.ReturnInstance(track);
	}

	void AnimationTrackPlay(ScriptCall &call) {
		// One method table serves every class, and a `VideoFrame`, a `Sound` and a
		// `VisualEffect` have a `Play`.
		if (PlayVideo(call) || PlaySoundMethod(call) || PlayEffectMethod(call)) return;
		RequireAnimationTrack(call, "Play");
		RequireAnimationOwnership(call, call.Subject());
		const double fade = OptionalAnimationNumber(call, 0, DEFAULT_FADE_SECONDS, "Play");
		const double weight = OptionalAnimationNumber(call, 1, 1.0, "Play");
		const double speed = OptionalAnimationNumber(call, 2, 1.0, "Play");
		(void)scene::PlayAnimationTrack(
			call.World(),
			call.Subject(),
			static_cast<float>(fade),
			static_cast<float>(weight),
			static_cast<float>(speed)
		);
	}

	void AnimationTrackStop(ScriptCall &call) {
		if (StopSoundMethod(call) || StopEffectMethod(call)) return;
		RequireAnimationTrack(call, "Stop");
		RequireAnimationOwnership(call, call.Subject());
		const double fade = OptionalAnimationNumber(call, 0, DEFAULT_FADE_SECONDS, "Stop");
		(void)scene::StopAnimationTrack(call.World(), call.Subject(), static_cast<float>(fade));
	}

	void AnimationTrackAdjustSpeed(ScriptCall &call) {
		scene::AnimationTrack track = RequireAnimationTrack(call, "AdjustSpeed");
		RequireAnimationOwnership(call, call.Subject());
		const double speed = call.AsNumber(0);
		if (!std::isfinite(speed)) {
			call.Raise("AdjustSpeed: speed must be finite");
		}
		track.Speed = static_cast<float>(speed);
		call.World().Set(call.Subject(), track);
	}

	void AnimationTrackAdjustWeight(ScriptCall &call) {
		RequireAnimationTrack(call, "AdjustWeight");
		RequireAnimationOwnership(call, call.Subject());
		const double weight = call.AsNumber(0);
		if (!std::isfinite(weight)) {
			call.Raise("AdjustWeight: weight must be finite");
		}
		const double fade = OptionalAnimationNumber(call, 1, DEFAULT_FADE_SECONDS, "AdjustWeight");
		(void)scene::AdjustAnimationTrackWeight(
			call.World(), call.Subject(), static_cast<float>(weight), static_cast<float>(fade)
		);
	}

	void AnimationTrackGetMarkerReachedSignal(ScriptCall &call) {
		RequireAnimationTrack(call, "GetMarkerReachedSignal");
		const std::string name = call.AsBoundedString(0, assets::Animation::MAXIMUM_NAME_BYTES);
		if (name.empty()) {
			call.Raise("GetMarkerReachedSignal needs a marker name");
		}
		call.ReturnSignal(SignalKind::AnimationMarkerReached, core::Name(name));
	}

	void AnimationTrackSetMask(ScriptCall &call) {
		RequireAnimationTrack(call, "SetMask");
		RequireAnimationOwnership(call, call.Subject());
		std::vector<core::Name> bones;
		if (call.Arguments() > 0 && !call.IsNil(0)) {
			ScriptValue list;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, list, why) || (list.Tag != ValueTag::Array && list.Tag != ValueTag::Map) ||
				!list.Entries.empty()) {
				call.Raise("SetMask: bones must be a list of bone names");
			}
			if (list.Items.size() > scene::AnimationTrackLayer::MAXIMUM_MASK_BONES) {
				call.Raise("SetMask: too many bones");
			}
			for (const ScriptValue &item : list.Items) {
				if (item.Tag != ValueTag::String || item.Text.empty()) {
					call.Raise("SetMask: bones must be a list of bone names");
				}
				bones.emplace_back(item.Text);
			}
		}
		const bool descendants = call.Arguments() > 1 && call.OptionalBoolean(1, false);

		// Checked against the rig when one is known, so a typo fails here.
		const ecs::Store &store = call.World();
		const ecs::Entity rig = scene::RigFor(store, scene::AnimatorOfTrack(store, call.Subject()));
		core::Name missing;
		if (rig != ecs::NULL_ENTITY && !bones.empty() &&
			!scene::CompileAnimationMask(store, rig, bones, descendants, &missing)) {
			call.Raise(
				("SetMask: no bone named '" + std::string(missing.Text()) + "' under the rig").c_str()
			);
		}
		(void)scene::SetAnimationTrackMask(call.World(), call.Subject(), bones, descendants);
	}

	void AnimationTrackGetMask(ScriptCall &call) {
		RequireAnimationTrack(call, "GetMask");
		std::vector<std::string_view> names;
		if (const auto *layer = call.World().Get<scene::AnimationTrackLayer>(call.Subject())) {
			for (const core::Name &bone : layer->Mask) {
				names.push_back(bone.Text());
			}
		}
		call.ReturnStrings(names);
	}

	void AnimationBufferSetMarkers(ScriptCall &call) {
		RequireAnimationOwnership(call, call.Subject());
		assets::AnimationData clip = DecodedAnimationBuffer(call, "SetMarkers");
		ScriptValue list;
		CodecStatus why = CodecStatus::Ok;
		if (!call.ReadValue(0, list, why) || (list.Tag != ValueTag::Array && list.Tag != ValueTag::Map) ||
			!list.Entries.empty()) {
			call.Raise("SetMarkers: markers must be a list of { Name, Time }");
		}
		if (list.Items.size() > assets::Animation::MAXIMUM_MARKERS) {
			call.Raise("SetMarkers: MarkerCount");
		}

		std::vector<assets::AnimationMarker> markers;
		markers.reserve(list.Items.size());
		for (const ScriptValue &item : list.Items) {
			const ScriptValue *name =
				item.Tag == ValueTag::Map ? AnimationRecordField(item, "Name") : nullptr;
			const ScriptValue *time =
				item.Tag == ValueTag::Map ? AnimationRecordField(item, "Time") : nullptr;
			if (name == nullptr || time == nullptr || name->Tag != ValueTag::String ||
				time->Tag != ValueTag::Number) {
				call.Raise("SetMarkers: markers must be a list of { Name, Time }");
			}
			if (name->Text.empty() || name->Text.size() > assets::Animation::MAXIMUM_NAME_BYTES) {
				call.Raise("SetMarkers: MarkerName");
			}
			const float seconds = static_cast<float>(time->Number);
			if (!std::isfinite(seconds) || seconds < 0.0f || seconds > clip.Duration) {
				call.Raise(("SetMarkers: MarkerTime for '" + name->Text + "'").c_str());
			}
			markers.push_back(assets::AnimationMarker{name->Text, seconds});
		}
		// Same-time markers keep the order the script gave them.
		std::stable_sort(markers.begin(), markers.end(), [](const auto &left, const auto &right) {
			return left.Time < right.Time;
		});
		clip.Markers = std::move(markers);

		core::ByteWriter writer;
		if (!assets::Animation::Write(writer, clip)) {
			call.Raise("SetMarkers: InvalidClip");
		}
		call.ReturnBoolean(scene::SetAnimationBuffer(call.World(), call.Subject(), writer.Bytes()));
	}

	void AnimationBufferGetMarkers(ScriptCall &call) {
		ScriptValue list(ValueTag::Array);
		const scene::AnimationBuffer *buffer = call.World().Get<scene::AnimationBuffer>(call.Subject());
		if (buffer != nullptr && buffer->Data.empty()) {
			call.ReturnValue(list);
			return;
		}
		const assets::AnimationData clip = DecodedAnimationBuffer(call, "GetMarkers");
		list.Items.reserve(clip.Markers.size());
		for (const assets::AnimationMarker &marker : clip.Markers) {
			ScriptValue record(ValueTag::Map);
			ScriptValue name(ValueTag::String);
			name.Text = marker.Name;
			ScriptValue time(ValueTag::Number);
			time.Number = marker.Time;
			record.Entries = {{"Name", std::move(name)}, {"Time", std::move(time)}};
			list.Items.push_back(std::move(record));
		}
		call.ReturnValue(list);
	}
}
