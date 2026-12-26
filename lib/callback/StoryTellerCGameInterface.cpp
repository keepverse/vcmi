/*
 * StoryTellerCGameInterface.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: default non-human handling of RPG choice dialogs.
 */
#include "StdInc.h"
#include "CGameInterface.h"

#include "../networkPacks/Component.h"
#include "../networkPacks/PacksForClient.h"

void CGameInterface::showChoiceDialog(const std::string & text, const std::vector<std::string> & options, QuestionID questionID, const int soundID, bool cancel)
{
	showBlockingDialog(text, std::vector<Component>(), questionID, soundID, false, cancel, false);
}

void CGameInterface::showRpgInteraction(const RpgInteractionRequest & request)
{
	logGlobal->warn("RPG interaction request %d has no human interface to handle it", request.questionID.getNum());
}
