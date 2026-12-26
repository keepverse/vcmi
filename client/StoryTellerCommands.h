/*
 * StoryTellerCommands.h, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * agent automation and overlay console commands.
 */
#pragma once

#include <sstream>

namespace StoryTellerCommands
{
void handleAgentCommand(std::istringstream & singleWordBuffer);
void handleUiCommand(std::istringstream & singleWordBuffer);
void handleRpgCommand(std::istringstream & singleWordBuffer);
}
