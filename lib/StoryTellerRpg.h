/*
 * StoryTellerRpg.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared helpers for Story Teller RPG mode.
 */
#pragma once

struct StartInfo;

/// True when the current game started in Story Teller RPG mode.
DLL_LINKAGE bool isRpgMode(const StartInfo * startInfo);
