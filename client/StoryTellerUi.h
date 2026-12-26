/*
 * StoryTellerUi.h, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * minimal UI control surface for the Story Teller web overlay (pause flag + window state).
 * See docs/adr/0011-web-overlay-ui-injection.md in srcs/story-teller/docs/.
 */
#pragma once

#include <functional>
#include <string>

class StoryTellerUi
{
public:
	/// True while gameplay input is suppressed for an overlay modal.
	static bool isPaused();
	/// Updates the pause flag; emits raw `ui.paused` / `ui.resumed` when the value changes.
	static void setPaused(bool paused, const std::string & reason);
	/// Registers a callback returning the current native window state as a JSON object string.
	static void setWindowInfoProvider(std::function<std::string()> provider);
	/// Current window state JSON (`{}` when no provider is available).
	static std::string windowInfoJson();
	/// `{"paused": bool, "window": {...}}`
	static std::string statusJson();
};
