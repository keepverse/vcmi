/*
 * StoryTellerRpg.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared helpers for Story Teller RPG mode.
 */
#include "StdInc.h"
#include "StoryTellerRpg.h"

#include "StartInfo.h"

bool isRpgMode(const StartInfo * startInfo)
{
	return startInfo && startInfo->extraOptionsInfo.rpgMode;
}
