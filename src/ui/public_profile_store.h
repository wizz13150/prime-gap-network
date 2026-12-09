#pragma once
#include <QSettings>
#include <QRegularExpression>
#include <optional>
namespace pgn::ui {
inline constexpr int publicNameMaximumLength = 48;
inline QRegularExpression publicNameCharacters() {
    return QRegularExpression("^[\\p{L}\\p{M}\\p{N} ._'-]{0,48}$", QRegularExpression::UseUnicodePropertiesOption);
}
inline std::optional<QString> canonicalPublicName(const QString& draft) {
    if (draft.size() > publicNameMaximumLength || !publicNameCharacters().match(draft).hasMatch()) return {};
    auto name = draft.normalized(QString::NormalizationForm_C).trimmed();
    if (name.size() > publicNameMaximumLength) return {};
    if (name.isEmpty()) return QString("PGN");
    if (!QRegularExpression("[\\p{L}\\p{N}]").match(name).hasMatch()) return {};
    return name;
}
// Automatic and explicit saves use one synchronous, idempotent persistence path.
inline bool savePublicProfileDraft(QSettings& settings, const QString& draft) {
    const auto name = canonicalPublicName(draft);
    if (!name) return false;
    settings.setValue("public/profileDraft", draft);
    settings.setValue("public/profileName", *name);
    settings.setValue("public/profileChosen", !draft.trimmed().isEmpty());
    settings.sync();
    return settings.status() == QSettings::NoError && settings.value("public/profileName").toString() == *name && settings.value("public/profileDraft").toString() == draft;
}
// The network keeps an accepted name for good. Earlier versions stored "public/socialProfileName"
// as soon as the field lost focus, so that value is no consent and is not read any more.
inline QString confirmedSocialProfileName(const QSettings& settings) {
    const auto name=canonicalPublicName(settings.value("public/confirmedProfileName").toString());
    return name && *name!=QStringLiteral("PGN") ? *name : QString{};
}
inline bool confirmSavedSocialProfile(QSettings& settings,const QString& draft) {
    const auto name=canonicalPublicName(draft);
    if(!name||settings.status()!=QSettings::NoError||settings.value("public/profileName").toString()!=*name)return false;
    settings.setValue("public/confirmedProfileName",*name);
    // A new agreement asks the network again: an earlier refusal is forgotten.
    settings.remove("public/takenProfileName");
    settings.sync();
    return settings.status()==QSettings::NoError;
}
// Just before sending, Horizon found this name shown by another miner
// (social_name_availability.h). The agreement is withdrawn, so nothing is
// published, and the profile says why until another name is chosen.
inline void refusePublicNameAsTaken(QSettings& settings,const QString& label) {
    const auto name=canonicalPublicName(label);
    if(!name||*name==QStringLiteral("PGN"))return;
    if(confirmedSocialProfileName(settings)==*name)settings.remove("public/confirmedProfileName");
    settings.setValue("public/takenProfileName",*name);
    settings.sync();
}
inline bool publicNameTaken(const QSettings& settings) {
    const auto taken=settings.value("public/takenProfileName").toString();
    return !taken.isEmpty()&&settings.value("public/profileChosen",false).toBool()&&
        settings.value("public/profileName").toString()==taken&&confirmedSocialProfileName(settings)!=taken;
}
// The name the network was last seen to show for this profile. An observation, never a
// consent: nothing is published from it. An empty or invalid label forgets it.
inline void observePublicNameOnNetwork(QSettings& settings,const QString& label) {
    const auto name=canonicalPublicName(label);
    if(!name||*name==QStringLiteral("PGN")){
        if(settings.contains("public/networkProfileName")){settings.remove("public/networkProfileName");settings.sync();}
        return;
    }
    if(settings.value("public/networkProfileName").toString()==*name)return;
    settings.setValue("public/networkProfileName",*name);
    settings.sync();
}
// A chosen name that only lives on this device: nobody agreed to publish it and the
// network was not seen showing it. PGN, the default, is never published.
inline bool publicNameOnlySaved(const QSettings& settings) {
    if(!settings.value("public/profileChosen",false).toBool())return false;
    const auto name=canonicalPublicName(settings.value("public/profileName").toString());
    if(!name||*name==QStringLiteral("PGN"))return false;
    return confirmedSocialProfileName(settings)!=*name&&settings.value("public/networkProfileName").toString()!=*name;
}
}
