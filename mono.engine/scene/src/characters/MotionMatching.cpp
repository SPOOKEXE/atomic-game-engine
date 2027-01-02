#include "../PropertyTags.hpp"
#include "BakedBytes.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/MotionMatching.hpp>

#include <array>
#include <span>
#include <string_view>

namespace engine::scene {
	namespace {
		constexpr std::string_view RAW_POSES = "atomic-poses-1:", PACKED_POSES = "atomic-poses-2:";
		// What a `MotionMatcher` holds: seconds, a half life that is never none,
		// and a share.
		constexpr detail::FloatRange WAIT{0.0f, 2.0f}, HALF_LIFE{0.01f, 2.0f}, THRESHOLD{0.0f, 1.0f};

		void WriteMatchers(core::ByteWriter &writer, const void *source, size_t count) {
			for (const MotionMatcher &row : std::span(static_cast<const MotionMatcher *>(source), count)) {
				writer.WriteUInt64(row.Database.Id);
				for (const core::Vector3 &wish : {row.DesiredVelocity, row.DesiredFacing})
					for (const float axis : {wish.X, wish.Y, wish.Z})
						writer.WriteFloat(axis);
				for (const float value :
					 {row.SearchInterval, row.TransitionTime, row.Responsiveness, row.ChangeThreshold})
					writer.WriteFloat(value);
				writer.WriteBool(row.FollowCharacter);
			}
		}

		// The two wishes come as they are: `game::MatchMotion` levels them, as it
		// does what a script sets.
		void ReadMatchers(core::ByteReader &reader, void *destination, size_t count) {
			for (MotionMatcher &row : std::span(static_cast<MotionMatcher *>(destination), count)) {
				row = {};
				row.Database.Id = reader.ReadUInt64();
				for (core::Vector3 *wish : {&row.DesiredVelocity, &row.DesiredFacing})
					for (float *axis : {&wish->X, &wish->Y, &wish->Z})
						*axis = reader.ReadFloat();
				if (!detail::ReadClamped(reader, row.SearchInterval, WAIT) ||
					!detail::ReadClamped(reader, row.TransitionTime, WAIT) ||
					!detail::ReadClamped(reader, row.Responsiveness, HALF_LIFE) ||
					!detail::ReadClamped(reader, row.ChangeThreshold, THRESHOLD)) {
					reader.Fail();
					return;
				}
				row.FollowCharacter = reader.ReadBool();
			}
		}
	}

	bool SetMotionDatabase(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes) {
		return detail::SetBakedBytes<MotionDatabase>(store, instance, bytes);
	}

	void RegisterMotionMatchingComponents() {
		detail::RegisterBakedBytes<MotionDatabase>("scene.MotionDatabase");
		ecs::Components::Register<MotionMatcher>("scene.MotionMatcher", WriteMatchers, ReadMatchers);
		detail::RegisterUnsavedRow<MotionMatcherState>("scene.MotionMatcherState");
	}

	void RegisterMotionMatchingClasses(ecs::ClassId instance, ecs::ClassId track) {
		using Classes = ecs::Classes;
		const ecs::ClassId database =
			Classes::Register("MotionDatabase", instance, std::array{ecs::Components::Of<MotionDatabase>()});
		Classes::Computed(
			database, detail::BakedTextProperty<MotionDatabase, RAW_POSES, PACKED_POSES>("Library")
		);
		Classes::Computed(database, detail::BakedSizeProperty<MotionDatabase>());
		TagDeclaredProperties(database, core::Name("Animation"));
		constexpr ecs::PropertyDoc DATABASE_DOCS[] = {
			{"Library", "The baked pose library, for saved games. Build or BuildLocomotion fills it."},
			{"DataSize", "Bytes in the baked pose library; 0 until it is built."},
		};
		Classes::Document(database, DATABASE_DOCS);

		const ecs::ClassId matcher =
			Classes::Register("MotionMatcher", track, std::array{ecs::Components::Of<MotionMatcher>()});
		Classes::Property<&MotionMatcher::Database>(matcher, "Database");
		Classes::Property<&MotionMatcher::DesiredVelocity>(matcher, "DesiredVelocity");
		Classes::Property<&MotionMatcher::DesiredFacing>(matcher, "DesiredFacing");
		Classes::ClampedProperty<&MotionMatcher::SearchInterval, WAIT.Low, WAIT.High>(
			matcher, "SearchInterval"
		);
		Classes::ClampedProperty<&MotionMatcher::TransitionTime, WAIT.Low, WAIT.High>(
			matcher, "TransitionTime"
		);
		Classes::ClampedProperty<&MotionMatcher::Responsiveness, HALF_LIFE.Low, HALF_LIFE.High>(
			matcher, "Responsiveness"
		);
		Classes::ClampedProperty<&MotionMatcher::ChangeThreshold, THRESHOLD.Low, THRESHOLD.High>(
			matcher, "ChangeThreshold"
		);
		Classes::Property<&MotionMatcher::FollowCharacter>(matcher, "FollowCharacter");
		TagDeclaredProperties(matcher, core::Name("Animation"));
		constexpr ecs::PropertyDoc MATCHER_DOCS[] = {
			{"Database", "The MotionDatabase searched. Its child Animations are the clips."},
			{"DesiredVelocity",
			 "Where to go, in metres a second in world space, when no character is followed."},
			{"DesiredFacing", "What to face when no character is followed; zero keeps the rig's facing."},
			{"SearchInterval", "Seconds between searches. A clip that is running out searches at once."},
			{"TransitionTime", "Seconds a change of clip is carried over by inertialisation."},
			{"Responsiveness",
			 "Seconds for the planned path to cover half of a change in speed or direction."},
			{"ChangeThreshold",
			 "How much cheaper another frame must be than carrying on, as a share, 0 to 1."},
			{"FollowCharacter",
			 "Read the movement from the character round the rig: its MoveDirection, WalkSpeed and facing."},
		};
		Classes::Document(matcher, MATCHER_DOCS);
	}
}
