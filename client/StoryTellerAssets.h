/*
 * StoryTellerAssets.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: loopback HTTP API that streams live VCMI assets and animations.
 */
#pragma once

class StoryTellerAssets
{
public:
	static StoryTellerAssets & get();

	void start();
	void stop();
	bool isRunning() const;
	int port() const;

private:
	StoryTellerAssets() = default;
	~StoryTellerAssets();
	StoryTellerAssets(const StoryTellerAssets &) = delete;
	StoryTellerAssets & operator=(const StoryTellerAssets &) = delete;

	struct Impl;
	Impl * impl = nullptr;
};
