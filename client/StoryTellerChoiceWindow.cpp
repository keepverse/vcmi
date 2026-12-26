/*
 * StoryTellerChoiceWindow.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: text choice menu dialog for Story Teller RPG mode.
 */
#include "StdInc.h"
#include "StoryTellerChoiceWindow.h"

#include "CPlayerInterface.h"
#include "GameEngine.h"
#include "GameInstance.h"
#include "HeroMovementController.h"
#include "gui/Shortcut.h"
#include "gui/WindowHandler.h"
#include "media/ISoundPlayer.h"
#include "widgets/Buttons.h"
#include "widgets/Images.h"
#include "widgets/TextControls.h"
#include "windows/CMessage.h"
#include "../lib/CSoundBase.h"
#include "../lib/ConditionalWait.h"
#include "../lib/callback/CCallback.h"

#include <algorithm>
#include <array>

namespace
{
constexpr int SIDE_MARGIN = 24;
constexpr int TOP_MARGIN = 18;
constexpr int BOTTOM_MARGIN = 18;
constexpr int CONTENT_GAP = 16;
constexpr int BUTTON_GAP = 8;
}

StoryTellerChoiceWindow::StoryTellerChoiceWindow(const std::string & textValue, PlayerColor player, const std::vector<std::string> & options, QuestionID questionID, bool cancel, std::function<void(int32_t)> callback)
	: allowCancel(cancel)
	, onChoose(std::move(callback))
{
	OBJECT_CONSTRUCTION;
	ID = questionID;
	addUsedEvents(KEYBOARD);

	backgroundTexture = std::make_shared<CFilledTexture>(ImagePath::builtin("DiBoxBck"), pos);
	text = std::make_shared<CTextBox>(textValue, Rect(0, 0, 340, 100), 0, FONT_MEDIUM, ETextAlignment::CENTER, Colors::WHITE);

	static constexpr std::array<Point, 4> textAreaSizes = {
		Point(300, 72), Point(340, 136), Point(420, 200), Point(500, 200)
	};
	for(const auto & area : textAreaSizes)
	{
		text->resize(area);
		if(!text->slider)
			break;
	}
	if(!text->slider)
		text->trimToFit();

	int maxButtonWidth = 0;
	EShortcut key = EShortcut::SELECT_INDEX_1;
	for(size_t i = 0; i < options.size(); ++i)
	{
		auto button = std::make_shared<CButton>(
			Point(0, 0),
			AnimationPath::builtin("settingsWindow/button190"),
			CButton::tooltip(),
			[this, i]() { choose(static_cast<int32_t>(i + 1)); }
		);
		button->setTextOverlay(options[i], FONT_SMALL, Colors::YELLOW);
		button->setBorderColor(Colors::METALLIC_GOLD);
		if(i < 8)
		{
			button->assignedKey = key;
			key = vstd::next(key, 1);
		}
		maxButtonWidth = std::max(maxButtonWidth, button->pos.w);
		buttons.push_back(button);
	}

	int buttonsHeight = 0;
	if(!buttons.empty())
		buttonsHeight = static_cast<int>(buttons.size()) * buttons.front()->pos.h + (static_cast<int>(buttons.size()) - 1) * BUTTON_GAP;

	const int contentWidth = std::max(text->pos.w, maxButtonWidth);
	pos.w = contentWidth + 2 * SIDE_MARGIN;
	pos.h = TOP_MARGIN + text->pos.h + (buttons.empty() ? 0 : CONTENT_GAP + buttonsHeight) + BOTTOM_MARGIN;
	backgroundTexture->pos = pos;

	text->moveTo(Point((pos.w - text->pos.w) / 2, TOP_MARGIN));
	int y = TOP_MARGIN + text->pos.h + CONTENT_GAP;
	for(const auto & button : buttons)
	{
		button->moveTo(Point((pos.w - button->pos.w) / 2, y));
		y += button->pos.h + BUTTON_GAP;
	}
	center();
	fitToScreen(10);
}

void StoryTellerChoiceWindow::choose(int32_t answer)
{
	if(answered)
		return;
	answered = true;
	if(onChoose)
		onChoose(answer);
	else if(GAME && GAME->interface() && GAME->interface()->cb && ID.getNum() >= 0)
		GAME->interface()->cb->selectionMade(answer, ID);
	close();
}

void StoryTellerChoiceWindow::keyPressed(EShortcut key)
{
	if(key == EShortcut::GLOBAL_CANCEL && allowCancel)
		choose(0);
}

void CPlayerInterface::showChoiceDialog(const std::string & text, const std::vector<std::string> & options, QuestionID questionID, const int soundID, bool cancel)
{
	waitWhileDialog();
	closeActiveLevelUpDialog();

	movementController->requestMovementAbort();
	ENGINE->sound().playSound(static_cast<soundBase::soundID>(soundID));

	if(GAME->interface())
		GAME->interface()->showingDialog->setBusy();
	ENGINE->windows().createAndPushWindow<StoryTellerChoiceWindow>(text, playerID, options, questionID, cancel);
}
