#pragma once
#include "ui/social_face_cache.h"
#include <optional>

namespace pgn::ui {
struct SocialPortraitRemoval {
    QString signer;
    qint64 published{};
    bool own{};
    bool operator==(const SocialPortraitRemoval&)const=default;
};

inline std::optional<SocialPortraitRemoval> socialPortraitRemoval(const social::gov::State& rules,
    const QString& actor,const QString& member,qint64 now){
    namespace gov=social::gov;
    if(!gov::memberText(actor)||!gov::memberText(member))return {};
    const auto& faces=SocialFaces::shared();
    const auto signer=faces.portraitSigner(member);
    if(!gov::memberText(signer))return {};
    const auto published=faces.directPortraitTime(signer);
    if(published<=0)return {};
    if(actor==signer)return SocialPortraitRemoval{signer,published,true};
    const auto at=qMax(now,rules.latest+1);
    // Both the person shown in the UI and the script actually signing the portrait must be in reach.
    // The deployed validators authorize the same noface operation and check it again on receipt.
    if(actor==member||!gov::refusal(rules,actor,gov::ops::removeFace(member,published),at).isEmpty()||
       !gov::refusal(rules,actor,gov::ops::removeFace(signer,published),at).isEmpty())return {};
    return SocialPortraitRemoval{signer,published,false};
}
}
