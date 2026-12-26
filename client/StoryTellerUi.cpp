/*
 * StoryTellerUi.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * pause flag + raw ui.* events for the Story Teller web overlay.
 * See docs/adr/0011-web-overlay-ui-injection.md in srcs/story-teller/docs/.
 */
#include "StdInc.h"
#include "StoryTellerUi.h"
#include "StoryTellerTap.h"

#include <atomic>
#include <mutex>

namespace
{
std::atomic<bool> pausedFlag{false};
std::mutex providerMutex;
std::function<std::string()> windowInfoProvider;

std::string jsonEscape(const std::string & input)
{
	std::string out;
	out.reserve(input.size() + 8);
	for(unsigned char c : input)
	{
		switch(c)
		{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if(c < 0x20)
				{
					char buf[8];
					std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
					out += buf;
				}
				else
				{
					out += static_cast<char>(c);
				}
		}
	}
	return out;
}

std::string pausePayload(const std::string & reason)
{
	return "{\"reason\":\"" + jsonEscape(reason.empty() ? "console" : reason) + "\"}";
}
}

bool StoryTellerUi::isPaused()
{
	return pausedFlag.load(std::memory_order_relaxed);
}

void StoryTellerUi::setPaused(bool paused, const std::string & reason)
{
	const bool previous = pausedFlag.exchange(paused, std::memory_order_relaxed);
	if(previous == paused)
		return;
	StoryTellerTap::get().event(paused ? "ui.paused" : "ui.resumed", pausePayload(reason));
}

void StoryTellerUi::setWindowInfoProvider(std::function<std::string()> provider)
{
	std::lock_guard<std::mutex> lock(providerMutex);
	windowInfoProvider = std::move(provider);
}

std::string StoryTellerUi::windowInfoJson()
{
	std::function<std::string()> provider;
	{
		std::lock_guard<std::mutex> lock(providerMutex);
		provider = windowInfoProvider;
	}
	if(!provider)
		return "{}";
	return provider();
}

std::string StoryTellerUi::statusJson()
{
	return std::string("{\"paused\":") + (isPaused() ? "true" : "false") + ",\"window\":" + windowInfoJson() + "}";
}
