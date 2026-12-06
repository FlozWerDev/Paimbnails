#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include "../data/ProgressionBadges.hpp"
#include <vector>

namespace paimon::progression {

class BadgeDetailPopup : public PaimonPopup {
public:
    static BadgeDetailPopup* create(BadgeDef const& badge, BadgeContext const& ctx, BadgeBoard const& board);

protected:
    bool init(BadgeDef const& badge, BadgeContext const& ctx, BadgeBoard const& board);
    void buildLadder(BadgeDef const& badge, float y);
    void onStep(cocos2d::CCObject* sender);

    BadgeDef const* m_badge = nullptr;
    BadgeContext m_ctx;
    BadgeBoard m_board;
    std::vector<BadgeDef const*> m_chain;
};

} // namespace paimon::progression
