/*
 * StoryTellerActivities.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side pending activity for universal RPG gateway interactions.
 */
#pragma once

#include "Activity.h"

#include <functional>
#include <string>

/// A single-player pending question backed by the external Engine Gateway.
/// The client resolves the request through the bridge and returns a structured
/// RpgResolution; the server applies it through the callback once this activity is removed.
class RpgInteractionActivity final : public Activity
{
public:
	static constexpr ActivityType TYPE = ActivityType::RpgInteraction;
	using Callback = std::function<void(const RpgResolution &)>;

	RpgInteractionActivity(CGameHandler * owner, PlayerColor player, std::string kind, Callback callback);
	~RpgInteractionActivity() override;

	bool endsByPlayerAnswer() const override;
	bool blocksPack(const CPackForServer * pack) const override;
	bool acceptsAnswer(int32_t answer) const override;
	bool acceptsJsonAnswer() const override;
	bool acceptsRpgResolution(const RpgResolution & resolution) const override;
	void onRemoval() override;

private:
	std::string kind;
	Callback callback;
};
