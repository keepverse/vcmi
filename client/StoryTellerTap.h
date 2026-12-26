/*
 * StoryTellerTap.h, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * broad async raw-event tap from the client to the local bridge Event Funnel.
 * See docs/adr/0008-event-funnel.md (P0) in srcs/story-teller/docs/.
 */
#pragma once

#include <memory>
#include <string>

struct CPackForClient;
struct CPackForServer;

class StoryTellerTap
{
public:
	static StoryTellerTap & get();

	/// Queue a raw event for the given client/server pack (non-blocking, dropped when bounded queue is full).
	void tapPack(const CPackForClient & pack);
	void tapPack(const CPackForServer & pack);
	/// Queue a lifecycle raw event (e.g. ClientStarted / ClientStopping).
	void lifecycle(const std::string & name);
	/// Queue an arbitrary raw event with a JSON object payload (e.g. ui.paused / ui.resumed).
	void event(const std::string & name, const std::string & payloadJson = "{}");
	/// Flush pending events best-effort and stop the worker thread.
	void shutdown();

private:
	StoryTellerTap();
	~StoryTellerTap();
	StoryTellerTap(const StoryTellerTap &) = delete;
	StoryTellerTap & operator=(const StoryTellerTap &) = delete;

	struct Impl;
	std::unique_ptr<Impl> impl;
};
