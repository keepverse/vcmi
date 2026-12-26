/*
 * StoryTellerChoiceWindow.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: text choice menu dialog for Story Teller RPG mode.
 */
#pragma once

#include "windows/InfoWindows.h"
#include "gui/Shortcut.h"
#include "../lib/constants/EntityIdentifiers.h"

#include <string>
#include <vector>

class StoryTellerChoiceWindow : public CInfoWindow
{
	bool allowCancel;
	bool answered = false;

	void choose(int32_t answer);
	void keyPressed(EShortcut key) override;

public:
	StoryTellerChoiceWindow(const std::string & text, PlayerColor player, const std::vector<std::string> & options, QuestionID questionID, bool cancel);
};
