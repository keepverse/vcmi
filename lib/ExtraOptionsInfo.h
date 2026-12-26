/*
 * ExtraOptionsInfo.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

struct DLL_LINKAGE ExtraOptionsInfo
{
	bool cheatsAllowed = true;
	bool unlimitedReplay = false;
	/// if set, client stores every received netpack on disk so the whole game can be replayed later
	bool recordGame = false;
	/// Story Teller RPG mode: single hero, no town/army/other players, hero death is the only loss
	bool rpgMode = false;
	/// Story Teller RPG managed mode: enabled automatically by a live gateway handshake; FSM owns lifecycle
	bool rpgManaged = false;

	bool operator == (const ExtraOptionsInfo & other) const = default;

	template <typename Handler>
	void serialize(Handler &h)
	{
		h & cheatsAllowed;
		h & unlimitedReplay;
		if(h.hasFeature(Handler::Version::GAME_REPLAY_RECORDING))
			h & recordGame;
		else
			recordGame = false;
		if(h.hasFeature(Handler::Version::STORY_TELLER_RPG))
			h & rpgMode;
		else
			rpgMode = false;
		if(h.hasFeature(Handler::Version::STORY_TELLER_RPG_MANAGED))
			h & rpgManaged;
		else
			rpgManaged = false;
	}
};
