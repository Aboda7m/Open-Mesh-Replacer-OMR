#pragma once

// The undress and dress motions as key tables, for playing them live (0.5.6, omr/motion/Carry.h). Made from the script that makes the premade clips: do not edit.
// Body frame: +X right, +Y forward, +Z up. Hands: weight (0: where the animation has the hand), then where the wrist goes; "head": the height is over the head bone.
#include <string_view>
#include <vector>

namespace OMR::Motion
{
	struct Key
	{
		float t, v;
	};
	struct HandKey
	{
		float t, w, x, y, z;
		bool  head;
	};
	struct LiveClip
	{
		std::string_view     event;            // the premade clip's animation event
		float                take, duration;   // seconds
		std::vector<Key>     drop, back, bend, neck, grip[2];
		float                elbow[2][3];      // outward, forward, up: where the elbow points, from the shoulder
		std::vector<HandKey> hand[2];          // left, right
	};

	[[nodiscard]] inline const std::vector<LiveClip>& LiveClips()
	{
		static const std::vector<LiveClip> clips{
			{ "OMR_UndressHead", 0.8f, 1.6f,
				{},  // drop
				{},  // back
				{},  // bend
				{ { 0.0f, 0.0f }, { 0.5f, 8.0f }, { 0.8f, -6.0f }, { 1.1f, 4.0f }, { 1.6f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.4f, 0.0f }, { 0.55f, 1.0f }, { 1.05f, 1.0f }, { 1.2f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.4f, 0.0f }, { 0.55f, 1.0f }, { 1.15f, 1.0f }, { 1.3f, 0.0f } } },  // grip
				{ { 20.0f, -6.0f, -6.0f }, { 20.0f, -6.0f, -6.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.25f, 1.0f, -20.0f, 22.0f, 98.0f, false }, { 0.45f, 1.0f, -9.0f, 4.0f, 4.0f, true }, { 0.8f, 1.0f, -8.0f, 6.0f, 12.0f, true }, { 1.05f, 1.0f, -10.0f, 18.0f, -6.0f, true }, { 1.25f, 0.5f, -16.0f, 8.0f, 90.0f, false }, { 1.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.25f, 1.0f, 20.0f, 22.0f, 98.0f, false }, { 0.45f, 1.0f, 9.0f, 4.0f, 4.0f, true }, { 0.8f, 1.0f, 8.0f, 6.0f, 12.0f, true }, { 1.05f, 1.0f, 14.0f, 20.0f, -4.0f, true }, { 1.25f, 0.8f, 24.0f, 14.0f, 92.0f, false }, { 1.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_UndressHands", 0.9f, 1.8f,
				{},  // drop
				{},  // back
				{ { 0.0f, 0.0f }, { 0.4f, 10.0f }, { 1.1f, 10.0f }, { 1.8f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.4f, 14.0f }, { 1.1f, 14.0f }, { 1.8f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.6f, 0.0f }, { 0.72f, 1.0f }, { 0.88f, 1.0f }, { 1.0f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.35f, 0.0f }, { 0.45f, 1.0f }, { 0.6f, 0.2f }, { 0.8f, 0.0f }, { 0.9f, 1.0f }, { 1.2f, 1.0f }, { 1.35f, 0.0f } } },  // grip
				{ { 16.0f, -10.0f, -12.0f }, { 16.0f, -10.0f, -12.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.3f, 1.0f, -2.0f, 20.0f, 86.0f, false }, { 0.45f, 1.0f, -2.0f, 20.0f, 86.0f, false }, { 0.6f, 1.0f, -2.0f, 21.0f, 86.0f, false }, { 0.75f, 1.0f, 8.0f, 24.0f, 87.0f, false }, { 0.9f, 1.0f, -8.0f, 26.0f, 86.0f, false }, { 1.15f, 0.6f, -16.0f, 16.0f, 76.0f, false }, { 1.8f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.3f, 1.0f, 2.0f, 20.0f, 88.0f, false }, { 0.45f, 1.0f, -4.0f, 22.0f, 88.0f, false }, { 0.6f, 1.0f, 6.0f, 26.0f, 86.0f, false }, { 0.75f, 1.0f, 6.0f, 22.0f, 86.0f, false }, { 0.9f, 1.0f, 2.0f, 20.0f, 84.0f, false }, { 1.15f, 1.0f, 24.0f, 18.0f, 74.0f, false }, { 1.8f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_UndressFeet", 1.0f, 2.0f,
				{ { 0.0f, 0.0f }, { 0.7f, 33.0f }, { 1.15f, 33.0f }, { 1.7f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.7f, 8.0f }, { 1.15f, 8.0f }, { 1.7f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.7f, 62.0f }, { 1.15f, 55.0f }, { 1.7f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.7f, 10.0f }, { 1.2f, 10.0f }, { 1.8f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.75f, 0.0f }, { 0.9f, 1.0f }, { 1.2f, 1.0f }, { 1.35f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.75f, 0.0f }, { 0.9f, 1.0f }, { 1.25f, 1.0f }, { 1.4f, 0.0f } } },  // grip
				{ { 14.0f, -4.0f, -6.0f }, { 14.0f, -4.0f, -6.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, -11.0f, 15.0f, 34.0f, false }, { 0.95f, 1.0f, -11.0f, 13.0f, 32.0f, false }, { 1.1f, 1.0f, -14.0f, 6.0f, 44.0f, false }, { 1.35f, 0.4f, -18.0f, 8.0f, 50.0f, false }, { 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, 12.0f, 15.0f, 34.0f, false }, { 0.95f, 1.0f, 12.0f, 13.0f, 32.0f, false }, { 1.1f, 1.0f, 17.0f, 6.0f, 44.0f, false }, { 1.35f, 0.7f, 26.0f, 10.0f, 50.0f, false }, { 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_UndressTop", 1.2f, 2.6f,
				{},  // drop
				{},  // back
				{ { 0.0f, 0.0f }, { 0.45f, 12.0f }, { 1.0f, -4.0f }, { 1.3f, -6.0f }, { 1.7f, 6.0f }, { 2.6f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.45f, 12.0f }, { 1.0f, 18.0f }, { 1.25f, -4.0f }, { 1.7f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.35f, 0.0f }, { 0.5f, 1.0f }, { 1.3f, 1.0f }, { 1.45f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.35f, 0.0f }, { 0.5f, 1.0f }, { 1.55f, 1.0f }, { 1.7f, 0.0f } } },  // grip
				{ { 18.0f, -6.0f, -10.0f }, { 18.0f, -6.0f, -10.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.45f, 1.0f, 6.0f, 10.0f, 78.0f, false }, { 0.8f, 1.0f, 4.0f, 14.0f, 100.0f, false }, { 1.2f, 1.0f, -3.0f, 6.0f, 14.0f, true }, { 1.45f, 0.6f, -12.0f, 14.0f, 104.0f, false }, { 1.7f, 0.2f, -18.0f, 8.0f, 80.0f, false }, { 2.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.45f, 1.0f, -6.0f, 10.0f, 78.0f, false }, { 0.8f, 1.0f, -4.0f, 14.0f, 100.0f, false }, { 1.2f, 1.0f, 3.0f, 6.0f, 14.0f, true }, { 1.5f, 1.0f, 20.0f, 20.0f, 110.0f, false }, { 1.75f, 0.6f, 30.0f, 18.0f, 86.0f, false }, { 2.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_UndressBottom", 1.4f, 2.8f,
				{ { 0.0f, 0.0f }, { 0.6f, 2.0f }, { 1.4f, 16.0f }, { 1.75f, 14.0f }, { 2.4f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 1.4f, 5.0f }, { 1.75f, 5.0f }, { 2.4f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.6f, 6.0f }, { 1.4f, 45.0f }, { 1.75f, 42.0f }, { 2.5f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 1.4f, 10.0f }, { 2.4f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.35f, 0.0f }, { 0.5f, 0.7f }, { 1.5f, 0.7f }, { 1.7f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.35f, 0.0f }, { 0.5f, 0.7f }, { 1.5f, 0.7f }, { 1.7f, 0.0f } } },  // grip
				{ { 16.0f, -12.0f, -4.0f }, { 16.0f, -12.0f, -4.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.4f, 1.0f, -14.0f, 2.0f, 74.0f, false }, { 0.6f, 1.0f, -14.0f, 4.0f, 72.0f, false }, { 1.4f, 1.0f, -12.0f, 12.0f, 50.0f, false }, { 1.65f, 1.0f, -13.0f, 11.0f, 48.0f, false }, { 2.2f, 0.5f, -20.0f, 4.0f, 66.0f, false }, { 2.8f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.4f, 1.0f, 14.0f, 2.0f, 74.0f, false }, { 0.6f, 1.0f, 14.0f, 4.0f, 72.0f, false }, { 1.4f, 1.0f, 12.0f, 12.0f, 50.0f, false }, { 1.65f, 1.0f, 13.0f, 11.0f, 48.0f, false }, { 2.2f, 0.5f, 20.0f, 4.0f, 66.0f, false }, { 2.8f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_DressBottom", 0.9f, 3.2f,
				{ { 0.0f, 0.0f }, { 0.75f, 40.0f }, { 1.05f, 40.0f }, { 1.6f, 12.0f }, { 2.5f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.75f, 10.0f }, { 1.05f, 10.0f }, { 1.6f, 4.0f }, { 2.5f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.75f, 68.0f }, { 1.05f, 62.0f }, { 1.6f, 40.0f }, { 2.5f, 4.0f }, { 3.2f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.8f, 12.0f }, { 1.6f, 10.0f }, { 2.6f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.8f, 0.0f }, { 0.9f, 1.0f }, { 2.45f, 0.7f }, { 2.65f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.8f, 0.0f }, { 0.9f, 1.0f }, { 2.45f, 0.7f }, { 2.65f, 0.0f } } },  // grip
				{ { 16.0f, -12.0f, -4.0f }, { 16.0f, -12.0f, -4.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, -0.0f, 0.0f, 0.0f, false }, { 0.85f, 1.0f, -10.0f, 26.0f, 22.0f, false }, { 1.0f, 1.0f, -12.0f, 24.0f, 24.0f, false }, { 1.6f, 1.0f, -13.0f, 11.0f, 48.0f, false }, { 2.4f, 1.0f, -14.0f, 4.0f, 72.0f, false }, { 2.7f, 0.5f, -16.0f, 2.0f, 76.0f, false }, { 3.2f, 0.0f, -0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.85f, 1.0f, 10.0f, 26.0f, 22.0f, false }, { 1.0f, 1.0f, 12.0f, 24.0f, 24.0f, false }, { 1.6f, 1.0f, 13.0f, 11.0f, 48.0f, false }, { 2.4f, 1.0f, 14.0f, 4.0f, 72.0f, false }, { 2.7f, 0.5f, 16.0f, 2.0f, 76.0f, false }, { 3.2f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_DressTop", 0.9f, 3.0f,
				{ { 0.0f, 0.0f }, { 0.75f, 34.0f }, { 1.05f, 34.0f }, { 1.6f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.75f, 8.0f }, { 1.05f, 8.0f }, { 1.6f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.75f, 60.0f }, { 1.05f, 55.0f }, { 1.6f, -4.0f }, { 2.0f, -6.0f }, { 2.4f, 8.0f }, { 3.0f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.8f, 10.0f }, { 1.5f, 16.0f }, { 1.9f, -6.0f }, { 2.4f, 6.0f }, { 3.0f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.8f, 0.0f }, { 0.9f, 1.0f }, { 2.3f, 1.0f }, { 2.45f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.8f, 0.0f }, { 0.9f, 1.0f }, { 2.3f, 1.0f }, { 2.45f, 0.0f } } },  // grip
				{ { 18.0f, -6.0f, -10.0f }, { 18.0f, -6.0f, -10.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, -0.0f, 0.0f, 0.0f, false }, { 0.85f, 1.0f, -9.0f, 24.0f, 26.0f, false }, { 1.0f, 1.0f, -9.0f, 22.0f, 28.0f, false }, { 1.6f, 1.0f, -4.0f, 8.0f, 14.0f, true }, { 1.95f, 1.0f, -6.0f, 10.0f, 100.0f, false }, { 2.3f, 1.0f, -8.0f, 10.0f, 80.0f, false }, { 2.6f, 0.5f, -14.0f, 8.0f, 78.0f, false }, { 3.0f, 0.0f, -0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.85f, 1.0f, 9.0f, 24.0f, 26.0f, false }, { 1.0f, 1.0f, 9.0f, 22.0f, 28.0f, false }, { 1.6f, 1.0f, 4.0f, 8.0f, 14.0f, true }, { 1.95f, 1.0f, 6.0f, 10.0f, 100.0f, false }, { 2.3f, 1.0f, 8.0f, 10.0f, 80.0f, false }, { 2.6f, 0.5f, 14.0f, 8.0f, 78.0f, false }, { 3.0f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_DressFeet", 0.8f, 2.4f,
				{ { 0.0f, 0.0f }, { 0.7f, 38.0f }, { 1.6f, 36.0f }, { 2.1f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.7f, 9.0f }, { 1.6f, 9.0f }, { 2.1f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.7f, 66.0f }, { 1.0f, 62.0f }, { 1.6f, 58.0f }, { 2.1f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.7f, 10.0f }, { 1.6f, 10.0f }, { 2.2f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 1.5f, 1.0f }, { 1.65f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 1.5f, 1.0f }, { 1.65f, 0.0f } } },  // grip
				{ { 14.0f, -4.0f, -6.0f }, { 14.0f, -4.0f, -6.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, -0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, -10.0f, 24.0f, 22.0f, false }, { 0.9f, 1.0f, -11.0f, 20.0f, 24.0f, false }, { 1.15f, 1.0f, -12.0f, 13.0f, 32.0f, false }, { 1.45f, 1.0f, -13.0f, 10.0f, 42.0f, false }, { 1.7f, 0.6f, -22.0f, 10.0f, 52.0f, false }, { 2.4f, 0.0f, -0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, 10.0f, 24.0f, 22.0f, false }, { 0.9f, 1.0f, 11.0f, 20.0f, 24.0f, false }, { 1.15f, 1.0f, 12.0f, 13.0f, 32.0f, false }, { 1.45f, 1.0f, 13.0f, 10.0f, 42.0f, false }, { 1.7f, 0.6f, 22.0f, 10.0f, 52.0f, false }, { 2.4f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_DressHands", 0.8f, 2.6f,
				{ { 0.0f, 0.0f }, { 0.7f, 34.0f }, { 1.0f, 34.0f }, { 1.5f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.7f, 8.0f }, { 1.0f, 8.0f }, { 1.5f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.7f, 60.0f }, { 1.0f, 55.0f }, { 1.5f, 10.0f }, { 2.1f, 10.0f }, { 2.6f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.7f, 10.0f }, { 1.5f, 14.0f }, { 2.1f, 14.0f }, { 2.6f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 1.75f, 1.0f }, { 1.9f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 1.6f, 1.0f }, { 1.7f, 0.3f }, { 1.9f, 1.0f }, { 2.05f, 0.0f } } },  // grip
				{ { 16.0f, -10.0f, -12.0f }, { 16.0f, -10.0f, -12.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, -6.0f, 24.0f, 26.0f, false }, { 0.95f, 1.0f, -6.0f, 22.0f, 28.0f, false }, { 1.4f, 1.0f, -2.0f, 20.0f, 86.0f, false }, { 1.6f, 1.0f, -2.0f, 20.0f, 86.0f, false }, { 1.8f, 1.0f, -8.0f, 26.0f, 87.0f, false }, { 2.0f, 1.0f, 2.0f, 22.0f, 86.0f, false }, { 2.2f, 0.6f, -16.0f, 18.0f, 80.0f, false }, { 2.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, 6.0f, 24.0f, 26.0f, false }, { 0.95f, 1.0f, 6.0f, 22.0f, 28.0f, false }, { 1.4f, 1.0f, 2.0f, 20.0f, 86.0f, false }, { 1.6f, 1.0f, -6.0f, 24.0f, 88.0f, false }, { 1.8f, 1.0f, 2.0f, 22.0f, 86.0f, false }, { 2.0f, 1.0f, 6.0f, 26.0f, 86.0f, false }, { 2.2f, 0.6f, 16.0f, 18.0f, 80.0f, false }, { 2.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
			{ "OMR_DressHead", 0.8f, 2.6f,
				{ { 0.0f, 0.0f }, { 0.7f, 34.0f }, { 1.0f, 34.0f }, { 1.5f, 0.0f } },  // drop
				{ { 0.0f, 0.0f }, { 0.7f, 8.0f }, { 1.0f, 8.0f }, { 1.5f, 0.0f } },  // back
				{ { 0.0f, 0.0f }, { 0.7f, 60.0f }, { 1.0f, 55.0f }, { 1.5f, 0.0f } },  // bend
				{ { 0.0f, 0.0f }, { 0.7f, 10.0f }, { 1.6f, -6.0f }, { 2.0f, 6.0f }, { 2.6f, 0.0f } },  // neck
				{ std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 2.05f, 1.0f }, { 2.2f, 0.0f } }, std::vector<Key>{ { 0.0f, 0.0f }, { 0.7f, 0.0f }, { 0.8f, 1.0f }, { 2.05f, 1.0f }, { 2.2f, 0.0f } } },  // grip
				{ { 20.0f, -6.0f, -6.0f }, { 20.0f, -6.0f, -6.0f } },  // elbows
				{ std::vector<HandKey>{ { 0.0f, 0.0f, -0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, -9.0f, 24.0f, 26.0f, false }, { 0.95f, 1.0f, -9.0f, 22.0f, 28.0f, false }, { 1.45f, 1.0f, -10.0f, 22.0f, 96.0f, false }, { 1.75f, 1.0f, -8.0f, 8.0f, 14.0f, true }, { 2.0f, 1.0f, -9.0f, 4.0f, 4.0f, true }, { 2.2f, 0.6f, -20.0f, 20.0f, 98.0f, false }, { 2.6f, 0.0f, -0.0f, 0.0f, 0.0f, false } },
				  std::vector<HandKey>{ { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false }, { 0.75f, 1.0f, 9.0f, 24.0f, 26.0f, false }, { 0.95f, 1.0f, 9.0f, 22.0f, 28.0f, false }, { 1.45f, 1.0f, 10.0f, 22.0f, 96.0f, false }, { 1.75f, 1.0f, 8.0f, 8.0f, 14.0f, true }, { 2.0f, 1.0f, 9.0f, 4.0f, 4.0f, true }, { 2.2f, 0.6f, 20.0f, 20.0f, 98.0f, false }, { 2.6f, 0.0f, 0.0f, 0.0f, 0.0f, false } } } },
		};
		return clips;
	}
	[[nodiscard]] inline const LiveClip* LiveClipOf(std::string_view a_event)
	{
		for (const auto& clip : LiveClips()) {
			if (clip.event == a_event) {
				return &clip;
			}
		}
		return nullptr;
	}
}
